// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "config.h"
#if WEB_ENABLED
#include <WebServer.h>
#endif
#include "simulator.h"
#include "rt11_link.h"
#include "gpa100_ble.h"
#include "tciclient.h"

// Prototype LED assignments from IC-905 decoder LED_Control.h (PROTOTYPE).
static constexpr uint8_t LED_PINS[] = {35, 37, 39, 41, 2, 42, 40, 47};
static constexpr size_t LED_COUNT = sizeof(LED_PINS) / sizeof(LED_PINS[0]);
static uint8_t ledDuty = 19; // 8-bit PWM duty; default approximates 600/8192 from the prototype.
static Simulator sim;
static TCIClient tci("", 0);
static bool tciConfigured = false;
static WiFiServer server(SIM_TCP_PORT);
static WiFiClient client;
static bool wifiWasConnected = false;

struct LineBuffer {
    char data[128] = {};
    size_t length = 0;
    bool overflow = false;
};

static LineBuffer serialLine;
static LineBuffer clientLine;

static void showStatus(Print& out) {
    out.printf("SIM state=%s s1=%s s2=%s pa_ptt=%u ptt_controlled=%u "
               "tuning=%u rf=%u power=%u fault=%u fwd=%.3f rev=%.3f ",
               Simulator::stateName(sim.state()), sim.ampPath() ? "amp" : "bypass",
               sim.ampPath() ? "amp" : "bypass", sim.paPtt(), sim.controlledPtt(),
               sim.tuning(), sim.rfPresent(), sim.controlledPtt(), sim.fault(),
               sim.forward(), sim.reflected());
    if (sim.forward() > 0 && sim.reflected() < sim.forward()) {
        const float gamma = sqrtf(sim.reflected() / sim.forward());
        out.printf("swr=%.2f\n", (1 + gamma) / (1 - gamma));
    } else {
        out.println("swr=unknown");
    }
}

static bool parseNumber(const char* token, float& value) {
    if (!token) return false;
    char* end = nullptr;
    value = strtof(token, &end);
    return end != token && *end == '\0' && std::isfinite(value);
}

static void updateLeds();

static Preferences prefs;

static void loadTciTarget() {
    prefs.begin("rt11", true);
    String host = prefs.getString("tci_host", "");
    const uint16_t port = prefs.getUShort("tci_port", 0);
    prefs.end();
    tciConfigured = host.length() && port;
    if (tciConfigured) tci.setAddress("ws://" + host + ":" + String(port));
    else Serial.println("TCI target not set: use 'tci HOST PORT'");
}

static bool saveTciTarget(const char* host, uint16_t port) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putString("tci_host", host) && prefs.putUShort("tci_port", port);
    prefs.end();
    return ok;
}

// Password for the web page (user "admin") and the TCP console. Stored in flash.
static const char kDefaultPassword[] = "0000";
static String password = kDefaultPassword;
static bool clientAuthed = false;  // TCP console session has logged in

static void loadPassword() {
    prefs.begin("rt11", true);
    password = prefs.getString("pwd", kDefaultPassword);
    prefs.end();
}

static bool savePassword() {
    prefs.begin("rt11", false);
    const bool ok = prefs.putString("pwd", password) > 0;
    prefs.end();
    return ok;
}

static void loadDim() {
    prefs.begin("rt11", true);
    ledDuty = prefs.getUChar("dim", ledDuty);
    prefs.end();
}

static bool saveDim(uint8_t duty) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putUChar("dim", duty) == 1;
    prefs.end();
    return ok;
}

// The tune feature (RT-11 control and TCI tune handling) is off until enabled with
// 'rt11 enable'; the amplifier band following works without it.
static bool tuneEnabled = false;

static void loadTuneEnabled() {
    prefs.begin("rt11", true);
    tuneEnabled = prefs.getBool("tune", false);
    prefs.end();
}

static bool saveTuneEnabled(bool enabled) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putBool("tune", enabled) == 1;
    prefs.end();
    return ok;
}

#if RT11_HW_ENABLED
static Rt11Link rt11;
static bool rt11SimTune = false; // link tune started on behalf of the simulator
static bool rt11Bench = false;   // link tune started from the console

// Grounds (true) or releases (false) a tuner control line.
static void rt11Drive(uint8_t pin, bool ground) {
#if RT11_OUT_VIA_DRIVER
    digitalWrite(pin, ground ? HIGH : LOW);
#else
    digitalWrite(pin, ground ? LOW : HIGH);
#endif
}

static void rt11Begin() {
    // Write the released level before enabling the output so the tuner never sees a ground.
    rt11Drive(RT11_PIN_BYPASS, false);
    rt11Drive(RT11_PIN_TUNE, false);
#if RT11_OUT_VIA_DRIVER
    pinMode(RT11_PIN_BYPASS, OUTPUT);
    pinMode(RT11_PIN_TUNE, OUTPUT);
#else
    pinMode(RT11_PIN_BYPASS, OUTPUT_OPEN_DRAIN);
    pinMode(RT11_PIN_TUNE, OUTPUT_OPEN_DRAIN);
#endif
    pinMode(RT11_PIN_TUNE_LED, INPUT_PULLUP);
    pinMode(RT11_PIN_SWR_LED, INPUT_PULLUP);
}

// The ULN2803A inverts, so a tuner LED line that is on reads LOW.
static bool rt11LedOn(uint8_t pin) { return digitalRead(pin) == LOW; }

static void rt11Loop() {
    if (!tuneEnabled) return;
    const uint32_t now = millis();
    // The simulator reaches Tuning after the quiet line; the carrier (ptt) must be on.
    if (sim.state() == Simulator::State::Tuning && sim.ptt() && !rt11.busy() && !rt11SimTune &&
        !rt11Bench && rt11.requestTune(now)) {
        rt11SimTune = true;
        Serial.println("RT-11 tune pulse requested");
    }
    rt11.update(now, rt11LedOn(RT11_PIN_TUNE_LED), rt11LedOn(RT11_PIN_SWR_LED));
    rt11Drive(RT11_PIN_TUNE, rt11.tunePinLow());
    rt11Drive(RT11_PIN_BYPASS, rt11.bypassPinLow());
    if (rt11SimTune && sim.state() != Simulator::State::Tuning) {
        rt11.abort();
        rt11SimTune = false;
    }
    const Rt11Link::Result result = rt11.takeResult();
    if (result == Rt11Link::Result::None) return;
    Serial.printf("RT-11 tune %s swr=%s\n", result == Rt11Link::Result::Success ? "ok" : "failed",
                  Rt11Link::swrName(rt11.swr()));
    if (rt11SimTune) sim.finishTune(result == Rt11Link::Result::Success);
    rt11SimTune = false;
    rt11Bench = false;
}
#endif

static bool validHost(const char* host) {
    if (!*host || strlen(host) > 63) return false;
    for (const char* p = host; *p; ++p)
        if (!isalnum(static_cast<unsigned char>(*p)) && *p != '.' && *p != '-') return false;
    return true;
}

static void handleLine(char* line, Print& out) {
    char* save = nullptr;
    const char* command = strtok_r(line, " \t", &save);
    const char* arg = strtok_r(nullptr, " \t", &save);
    const char* arg2 = strtok_r(nullptr, " \t", &save);
    const char* extra = strtok_r(nullptr, " \t", &save);
    if (!command) return;

    bool accepted = false;
#if SIM_TCP_ENABLED
    // The TCP console is locked until the password is given with 'login'.
    if (&out == &client && !clientAuthed && strcmp(command, "login")) {
        out.println("ERROR login required: login PASSWORD");
        return;
    }
#endif
    if (!strcmp(command, "login") && arg && !arg2) {
        if (password == arg) {
            clientAuthed = true;
            out.println("OK logged in");
        } else {
            delay(1000);  // slows password guessing
            out.println("ERROR wrong password");
        }
        return;
    } else if (!strcmp(command, "passwd")) {
        if (arg && !strcmp(arg, "reset") && !arg2) {
            // Recovery needs physical access: only accepted on the USB serial port.
            if (&out != &Serial) {
                out.println("ERROR passwd reset is only accepted on the USB serial port");
                return;
            }
            password = kDefaultPassword;
            out.println(savePassword() ? "OK password reset to default" : "ERROR could not save to flash");
            return;
        }
        if (!arg || !arg2 || extra) {
            out.println("ERROR usage: passwd OLD NEW");
            return;
        }
        if (password != arg) {
            delay(1000);
            out.println("ERROR wrong password");
            return;
        }
        const size_t length = strlen(arg2);
        if (length < 4 || length > 32) {
            out.println("ERROR new password must be 4 to 32 characters, no spaces");
            return;
        }
        password = arg2;
        out.println(savePassword() ? "OK password changed" : "ERROR could not save to flash");
        return;
    }
    if (!strcmp(command, "status") && !arg) {
        showStatus(out);
        return;
    } else if (!strcmp(command, "help") && !arg) {
        out.println("SIM commands: status | power on/off | ptt on/off | rf FWD REV | tune | done ok/fail | reset |         ledtest | tci [HOST PORT] | dim [0-255] | rt11 [enable|disable|tune|bypass|abort] | amp [freq HZ] | passwd OLD NEW | passwd reset (USB serial only) | login PASSWORD (TCP)");
                return;
            } else if (!strcmp(command, "dim") && !arg2) {
                if (arg) {
                    char* end = nullptr;
                    const long level = strtol(arg, &end, 10);
                    if (*end || level < 0 || level > 255) {
                        out.println("ERROR usage: dim 0-255");
                        return;
                    }
                    if (!saveDim(static_cast<uint8_t>(level))) {
                        out.println("ERROR could not save to flash");
                        return;
                    }
                    ledDuty = static_cast<uint8_t>(level);
                    updateLeds();
                    out.println("OK saved");
                }
                out.printf("LED dim level %u (0-255)\n", ledDuty);
        return;
    } else if (!strcmp(command, "tci") && !extra) {
        if (arg) {
            char* end = nullptr;
            const long port = arg2 ? strtol(arg2, &end, 10) : 0;
            if (!arg2 || *end || port < 1 || port > 65535 || !validHost(arg)) {
                out.println("ERROR usage: tci HOST PORT");
                return;
            }
            if (!saveTciTarget(arg, static_cast<uint16_t>(port))) {
                out.println("ERROR could not save to flash");
                return;
            }
            tciConfigured = true;
            tci.disconnect();
            tci.setAddress(String("ws://") + arg + ":" + String(port));
            if (WiFi.status() == WL_CONNECTED) tci.connect();
            out.println("OK saved; reconnecting");
        }
        out.printf("TCI target %s\n", tciConfigured ? tci.getAddress().c_str() : "(not set)");
        return;
    } else if (!extra && !strcmp(command, "power") && arg && !arg2) {
        if (!strcmp(arg, "on")) accepted = sim.setPower(true);
        else if (!strcmp(arg, "off")) accepted = sim.setPower(false);
    } else if (!extra && !strcmp(command, "ptt") && arg && !arg2) {
        if (!strcmp(arg, "on")) accepted = sim.setPtt(true);
        else if (!strcmp(arg, "off")) accepted = sim.setPtt(false);
    } else if (!extra && !strcmp(command, "rf") && arg && arg2) {
        float forward, reflected;
        if (parseNumber(arg, forward) && parseNumber(arg2, reflected))
            accepted = sim.setPowerReadings(forward, reflected);
    } else if (!arg && !strcmp(command, "tune")) {
        accepted = sim.startTune();
    } else if (!extra && !strcmp(command, "done") && arg && !arg2) {
        if (!strcmp(arg, "ok")) accepted = sim.finishTune(true);
        else if (!strcmp(arg, "fail")) accepted = sim.finishTune(false);
    } else if (!strcmp(command, "amp") && !extra) {
#if GPA100_BLE_ENABLED
        if (arg && !strcmp(arg, "scan") && !arg2) {
            out.println("scanning 8 s...");
            gpa100ble::scan(out, 8);
            return;
        }
        if (arg && !strcmp(arg, "freq") && arg2) {
            // Bench test without TCI: report a frequency to the amplifier.
            char* end = nullptr;
            const unsigned long long hz = strtoull(arg2, &end, 10);
            if (*end || !hz) {
                out.println("ERROR usage: amp freq HZ");
                return;
            }
            gpa100ble::setFrequency(hz);
        } else if (arg) {
            out.println("ERROR usage: amp [freq HZ]");
            return;
        }
        out.printf("GPA-100 BLE connected=%u ready=%u frequency=%llu Hz\n", gpa100ble::connected(),
                   gpa100ble::ready(), static_cast<unsigned long long>(gpa100ble::frequency()));
        gpa100ble::printStats(out);
#else
        out.println("GPA-100 BLE disabled (set GPA100_BLE_ENABLED 1)");
#endif
        return;
    } else if (!strcmp(command, "rt11") && !arg2) {
        if (arg && (!strcmp(arg, "enable") || !strcmp(arg, "disable"))) {
            const bool enable = !strcmp(arg, "enable");
#if RT11_HW_ENABLED
            if (enable && !tuneEnabled) rt11Begin();
            if (!enable) {
                rt11.abort();
                rt11SimTune = rt11Bench = false;
                rt11Drive(RT11_PIN_TUNE, false);
                rt11Drive(RT11_PIN_BYPASS, false);
            }
#else
            if (enable) {
                out.println("ERROR RT-11 hardware not built in (RT11_HW_ENABLED 0)");
                return;
            }
#endif
            tuneEnabled = enable;
            if (!saveTuneEnabled(enable)) out.println("WARNING could not save to flash");
        } else if (arg && !tuneEnabled) {
            out.println("ERROR tune feature is disabled: use 'rt11 enable'");
            return;
        }
        out.printf("Tune feature %s\n", tuneEnabled ? "enabled" : "disabled");
#if RT11_HW_ENABLED
        if (arg && (!strcmp(arg, "enable") || !strcmp(arg, "disable"))) {
            // handled above
        } else if (arg && !strcmp(arg, "tune")) {
            // Bench use: requires RF from the radio's own tune carrier.
            if (rt11.requestTune(millis())) rt11Bench = true;
            else out.println("ERROR link busy");
        } else if (arg && !strcmp(arg, "bypass")) {
            if (!rt11.requestBypass(millis())) out.println("ERROR link busy");
        } else if (arg && !strcmp(arg, "abort")) {
            rt11.abort();
            rt11SimTune = rt11Bench = false;
        } else if (arg) {
            out.println("ERROR usage: rt11 [enable|disable|tune|bypass|abort]");
            return;
        }
        out.printf("RT-11 link state=%s swr=%s tune_led=%u swr_led=%u\n",
                   Rt11Link::stateName(rt11.state()), Rt11Link::swrName(rt11.swr()),
                   rt11LedOn(RT11_PIN_TUNE_LED), rt11LedOn(RT11_PIN_SWR_LED));
#else
        out.println("RT-11 hardware disabled (build with RT11_HW_ENABLED=1)");
#endif
        return;
    } else if (!arg && !strcmp(command, "reset")) {
        accepted = sim.resetFault();
    } else if (!arg && !strcmp(command, "ledtest")) {
        // Lights one LED at a time to map GPIOs to physical positions.
        for (size_t i = 0; i < LED_COUNT; ++i) {
            for (size_t j = 0; j < LED_COUNT; ++j) ledcWrite(j, j == i ? ledDuty : 0);
            out.printf("LED %u GPIO %u\n", static_cast<unsigned>(i + 1), LED_PINS[i]);
            delay(1500);
        }
        updateLeds();
        out.println("OK ledtest done");
        return;
    }
    out.println(accepted ? "OK simulated" : "ERROR invalid command or state");
    showStatus(out);
}

static void readLines(Stream& input, Print& output, LineBuffer& line) {
    while (input.available()) {
        const char c = static_cast<char>(input.read());
        if (c == '\n') {
            if (line.overflow) output.println("ERROR line too long");
            else {
                line.data[line.length] = '\0';
                handleLine(line.data, output);
            }
            line.length = 0;
            line.overflow = false;
        } else if (c != '\r' && !line.overflow) {
            if (line.length + 1 < sizeof(line.data)) line.data[line.length++] = c;
            else line.overflow = true;
        }
    }
}

static void updateLeds() {
    // With the RT-11 hardware enabled the 10G LED mirrors the tuner's 1.5 SWR LED line.
#if RT11_HW_ENABLED
    const bool tunerSwrLed = tuneEnabled ? rt11LedOn(RT11_PIN_SWR_LED) : sim.rfPresent();
#else
    const bool tunerSwrLed = sim.rfPresent();
#endif
    const bool leds[LED_COUNT] = {
        sim.ampPath(), sim.ampPath(), sim.paPtt(), sim.controlledPtt(),
        sim.tuning(), tunerSwrLed, sim.controlledPtt(), sim.fault()
    };
    for (size_t i = 0; i < LED_COUNT; ++i) {
        // The prototype's green power LED is deliberately dimmer.
        const uint8_t dimmer = ledDuty ? (ledDuty / 3 ? ledDuty / 3 : 1) : 0;
        ledcWrite(i, leds[i] ? (i == 6 ? dimmer : ledDuty) : 0);
    }
}

#if WEB_ENABLED
// Collects console output so a command's reply can be returned over HTTP.
class StringPrint : public Print {
public:
    String text;
    size_t write(uint8_t c) override { text += static_cast<char>(c); return 1; }
    size_t write(const uint8_t* data, size_t length) override { text.concat(reinterpret_cast<const char*>(data), length); return length; }
};

static WebServer web(WEB_PORT);

static const char kWebPage[] PROGMEM = R"html(<!doctype html>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>TCI-BLE-CI-V-Bridge</title>
<style>body{font-family:sans-serif;max-width:50em;margin:1em auto;padding:0 1em}
pre{background:#eee;padding:.5em;white-space:pre-wrap}input{width:70%}</style>
<h1>TCI-BLE-CI-V-Bridge</h1>
<h2>Status</h2><pre id=s>...</pre>
<h2>Command</h2>
<form id=f><input id=c autofocus placeholder="help"> <button>Send</button></form>
<pre id=o></pre>
<script>
async function st(){try{s.textContent=await(await fetch('/status')).text()}catch(e){s.textContent='no response'}}
f.onsubmit=async e=>{e.preventDefault();o.textContent='...';
o.textContent=await(await fetch('/cmd',{method:'POST',body:new URLSearchParams({c:c.value})})).text();
c.value='';st()};
st();setInterval(st,2000);
</script>)html";

static void runCommand(const char* text, Print& out) {
    char line[128];
    strlcpy(line, text, sizeof(line));
    handleLine(line, out);
}

static bool webAuthorized() {
    if (web.authenticate("admin", password.c_str())) return true;
    delay(1000);  // slows password guessing
    web.requestAuthentication(BASIC_AUTH, "TCI-BLE-CI-V-Bridge");
    return false;
}

static void webBegin() {
    web.on("/", HTTP_GET, [] {
        if (webAuthorized()) web.send_P(200, "text/html", kWebPage);
    });
    web.on("/status", HTTP_GET, [] {
        if (!webAuthorized()) return;
        StringPrint out;
        for (const char* cmd : {"status", "tci", "amp", "rt11"}) runCommand(cmd, out);
        web.send(200, "text/plain", out.text);
    });
    web.on("/cmd", HTTP_POST, [] {
        if (!webAuthorized()) return;
        StringPrint out;
        runCommand(web.arg("c").c_str(), out);
        web.send(200, "text/plain", out.text.length() ? out.text : String("(no output)"));
    });
    web.begin();
}
#endif

void setup() {
    Serial.begin(115200);
    for (size_t i = 0; i < LED_COUNT; ++i) {
        ledcSetup(i, 4000, 8);
        ledcAttachPin(LED_PINS[i], i);
    }
    loadDim();
    loadPassword();
    loadTuneEnabled();
#if GPA100_BLE_ENABLED
    gpa100ble::begin(GPA100_BLE_ADDR);
#endif
#if RT11_HW_ENABLED
    if (tuneEnabled) rt11Begin();
#endif
    updateLeds();
    loadTciTarget();
    Serial.println("\nTCI-BLE-CI-V-Bridge - tuner/PTT/RF control is simulated unless tune is enabled");
    Serial.println("Enter help for commands.");
    showStatus(Serial);

    tci.setStatusChangeCallback([](TCIClient::Status status) {
        Serial.printf("TCI status=%s\n", status == TCIClient::Status::Connected ? "connected" :
                      status == TCIClient::Status::Connecting ? "connecting" : "disconnected");
    });
    tci.setRawCallback([](const char* msg, size_t len) {
        // Skip high-rate RX meter traffic; log everything else for protocol discovery.
        if (len >= 3 && !strncasecmp(msg, "rx_", 3)) return;
        Serial.printf("TCI RAW %.*s\n", static_cast<int>(len > 160 ? 160 : len), msg);
    });
    tci.setTrxCallback([](uint32_t trx, bool tx) {
        if (trx != 0) return;
        // A tune still waiting for quiet when PTT drops was requested after keying
        // (Thetis order); the operator has released, so cancel rather than start late.
        if (!tx && sim.cancelTune()) Serial.println("TCI tune cancelled: PTT dropped before line was quiet");
        const bool ok = sim.setPtt(tx);
        Serial.printf("TCI trx=%u tx=%u -> sim ptt %s\n", static_cast<unsigned>(trx), tx,
                      ok ? "accepted" : "rejected");
    });
    tci.setTuneCallback([](uint32_t trx, bool on) {
        if (trx != 0 || !tuneEnabled) return;
        static bool tuneStarted = false;
        if (on) {
            tuneStarted = sim.startTune();
            Serial.printf("TCI tune=1 -> %s\n", !tuneStarted ? "tune ignored: sim not ready" :
                          sim.state() == Simulator::State::WaitQuiet ? "tune waiting for quiet line" :
                          "sim tune started");
        } else if (tuneStarted) {
            tuneStarted = false;
#if RT11_HW_ENABLED
            rt11.abort();
            const bool ok = sim.cancelTune() || (sim.state() == Simulator::State::Tuning && sim.finishTune(false));
#else
            const bool ok = sim.cancelTune() || (sim.state() == Simulator::State::Tuning && sim.finishTune(true));
#endif
            Serial.printf("TCI tune=0 -> %s\n", ok ? "sim tune ended or cancelled" : "no active tune");
        }
    });
    tci.setVfoChangedCallback([](uint32_t receiver, uint32_t channel, double frequency) {
        Serial.printf("TCI VFO receiver=%u channel=%u frequency=%.0f Hz (monitor only)\n",
                      static_cast<unsigned>(receiver), static_cast<unsigned>(channel), frequency);
#if GPA100_BLE_ENABLED
        // Amplifier follows the main VFO (receiver 0, VFO A).
        if (receiver == 0 && channel == 0) gpa100ble::setFrequency(static_cast<uint64_t>(frequency));
#endif
    });
    if (SIM_WIFI_SSID[0]) {
        WiFi.mode(WIFI_STA);
        WiFi.disconnect();
        delay(100);
        const int found = WiFi.scanNetworks();
        Serial.printf("Wi-Fi scan found %d networks\n", found);
        for (int i = 0; i < found; ++i)
            Serial.printf("  scan: \"%s\" ch%d rssi=%d\n", WiFi.SSID(i).c_str(),
                          static_cast<int>(WiFi.channel(i)), static_cast<int>(WiFi.RSSI(i)));
        WiFi.scanDelete();
        WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
            Serial.printf("Wi-Fi disconnect reason=%u\n", info.wifi_sta_disconnected.reason);
        }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
        WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
        WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
        WiFi.setAutoReconnect(true);
        WiFi.begin(SIM_WIFI_SSID, SIM_WIFI_PASSWORD);
        WiFi.setTxPower(WIFI_POWER_8_5dBm);
        Serial.println("Wi-Fi connecting");
    } else {
        Serial.println("Wi-Fi disabled: configure config.local.h to enable");
    }
}

void loop() {
    const bool connected = WiFi.status() == WL_CONNECTED;
    if (connected != wifiWasConnected) {
        wifiWasConnected = connected;
        if (connected) {
            Serial.printf("Wi-Fi connected: %s\n", WiFi.localIP().toString().c_str());
            if (tciConfigured) tci.connect();
#if SIM_TCP_ENABLED
            server.begin();
            Serial.printf("Simulation TCP listening on %u (trusted LAN only)\n", SIM_TCP_PORT);
#endif
#if WEB_ENABLED
            webBegin();
            Serial.printf("Web page at http://%s:%u/ (trusted LAN only)\n", WiFi.localIP().toString().c_str(), WEB_PORT);
#endif
        } else {
            tci.disconnect();
            client.stop();
            clientLine = LineBuffer{};
            Serial.println("Wi-Fi disconnected");
        }
    }
    static uint32_t lastWifiReport = 0;
    if (SIM_WIFI_SSID[0] && !connected && millis() - lastWifiReport > 10000) {
        lastWifiReport = millis();
        Serial.printf("Wi-Fi status=%d (1=no SSID, 4=connect failed/wrong password, 6=wrong password/disconnected)\n",
                      static_cast<int>(WiFi.status()));
    }
    tci.loop();
#if GPA100_BLE_ENABLED
    gpa100ble::loop();
#endif
#if RT11_HW_ENABLED
    rt11Loop();
#endif
    readLines(Serial, Serial, serialLine);
#if WEB_ENABLED
    if (connected) web.handleClient();
#endif
#if SIM_TCP_ENABLED
    if (!client || !client.connected()) {
        client.stop();
        clientLine = LineBuffer{};
        client = server.available();
        if (client) {
            clientAuthed = false;
            client.println("TCI-BLE-CI-V-Bridge. Password required: login PASSWORD");
        }
    }
    if (client && client.connected()) readLines(client, client, clientLine);
#endif
    updateLeds();
    delay(5);
}

// SPDX-License-Identifier: GPL-3.0-or-later
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include "config.h"
#if WEB_ENABLED
#include <WebServer.h>
#endif
#include "simulator.h"
#include "tuner_link.h"
#include "gpa100_ble.h"
#include "antenna_switch.h"
#include "atr1000.h"
#include "tciclient.h"
#if DISPLAY_ENABLED
#include "status_display.h"
#endif

// Prototype LED assignments from IC-905 decoder LED_Control.h (PROTOTYPE).
static constexpr uint8_t LED_PINS[] = {35, 37, 39, 41, 2, 42, 40, 47};
static constexpr size_t LED_COUNT = sizeof(LED_PINS) / sizeof(LED_PINS[0]);
#if DISPLAY_ENABLED
static uint8_t ledDuty = 128; // LCD backlight level (the 'dim' command)
#else
static uint8_t ledDuty = 19; // 8-bit PWM duty; default approximates 600/8192 from the prototype.
#endif
static Simulator sim;
static TCIClient tci("", 0);
static bool tciConfigured = false;
static bool trxKeyed = false;   // TCI trx 0 transmitting
static bool tuneKeyed = false;  // TCI trx 0 tune active
static bool tciPttKnown = false;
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

static Preferences prefs;  // namespace "rt11" is the original name, kept so saved settings survive

struct TciTarget {
    String host;
    String name;
    uint16_t port = 0;
};
static constexpr uint8_t kTciTargets = 3;
static TciTarget tciTargets[kTciTargets];
static const char* const kDefaultRigNames[] = {"Rig #1", "Rig #2", "Rig #3"};
static const char* tciRigName(uint8_t slot) {
    return tciTargets[slot].name.length() ? tciTargets[slot].name.c_str() : kDefaultRigNames[slot];
}
static bool validHost(const char* host);
static bool validRigName(const String& name) {
    if (name.isEmpty() || name.length() > 10) return false;
    for (size_t i = 0; i < name.length(); ++i)
        if (name[i] < 32 || name[i] > 126 || name[i] == '|') return false;
    return true;
}

static bool saveTciHistory(const TciTarget* targets) {
    String saved;
    for (uint8_t i = 0; i < kTciTargets; ++i)
        if (targets[i].port)
            saved += targets[i].host + ":" + String(targets[i].port) + "|" + targets[i].name + "\n";
    if (!prefs.begin("rt11", false)) return false;
    const bool ok = prefs.putString("tci_recent", saved) == saved.length();
    prefs.end();
    return ok;
}

static void loadTciTarget() {
    prefs.begin("rt11", true);
    String saved = prefs.getString("tci_recent", "");
    if (saved.isEmpty()) {
        const String host = prefs.getString("tci_host", "");
        const uint16_t port = prefs.getUShort("tci_port", 0);
        if (host.length() && port) saved = host + ":" + String(port) + "\n";
    }
    prefs.end();
    uint8_t count = 0;
    while (saved.length() && count < kTciTargets) {
        const int newline = saved.indexOf('\n');
        String entry = newline < 0 ? saved : saved.substring(0, newline);
        saved = newline < 0 ? String() : saved.substring(newline + 1);
        const int separator = entry.indexOf('|');
        String name = separator < 0 ? String() : entry.substring(separator + 1);
        if (separator >= 0) entry = entry.substring(0, separator);
        if (name.length() && !validRigName(name)) {
            Serial.println("ERROR invalid saved TCI rig name");
            name = "";
        }
        const int colon = entry.lastIndexOf(':');
        const String host = colon > 0 ? entry.substring(0, colon) : String();
        const String portText = colon > 0 ? entry.substring(colon + 1) : String();
        char* end = nullptr;
        const long port = strtol(portText.c_str(), &end, 10);
        if (!validHost(host.c_str()) || portText.isEmpty() || *end || port < 1 || port > 65535) {
            Serial.println("ERROR invalid saved TCI history entry");
            continue;
        }
        bool duplicate = false;
        for (uint8_t i = 0; i < count; ++i)
            if (tciTargets[i].host.equalsIgnoreCase(host) && tciTargets[i].port == port) duplicate = true;
        if (!duplicate) {
            tciTargets[count].host = host;
            tciTargets[count].name = name;
            tciTargets[count++].port = static_cast<uint16_t>(port);
        }
    }
    tciConfigured = count > 0;
    if (tciConfigured) tci.setAddress("ws://" + tciTargets[0].host + ":" + String(tciTargets[0].port));
    else Serial.println("TCI target not set: use 'tci HOST PORT'");
}

static bool saveTciTarget(const char* host, uint16_t port) {
    TciTarget next[kTciTargets];
    next[0].host = host;
    next[0].port = port;
    uint8_t count = 1;
    for (const auto& target : tciTargets) {
        if (target.host.equalsIgnoreCase(host) && target.port == port) next[0].name = target.name;
        else if (target.port && count < kTciTargets)
            next[count++] = target;
    }
    const bool ok = saveTciHistory(next);
    if (ok)
        for (uint8_t i = 0; i < kTciTargets; ++i) tciTargets[i] = next[i];
    return ok;
}

static bool activateTciTarget(const String& host, uint16_t port, Print& out) {
    if (!saveTciTarget(host.c_str(), port)) {
        out.println("ERROR could not save TCI target/history to flash");
        return false;
    }
    tciConfigured = true;
    tci.disconnect();
    tci.setAddress("ws://" + host + ":" + String(port));
    if (WiFi.status() == WL_CONNECTED) tci.connect();
    out.println(WiFi.status() == WL_CONNECTED ? "OK saved; connecting" : "OK saved; waiting for Wi-Fi");
    return true;
}

// Wi-Fi credentials: saved in flash with the 'wifi' command (USB serial only); the compile-time
// SIM_WIFI_SSID/SIM_WIFI_PASSWORD from config.local.h are used until something is saved.
static String wifiSsid = SIM_WIFI_SSID;
static String wifiPass = SIM_WIFI_PASSWORD;
static bool wifiBssidPinned = false;
static uint8_t wifiBssid[6] = {};
static bool wifiStaticIp = false;
static IPAddress wifiIpAddr, wifiMaskAddr, wifiGwAddr;
static bool wifiTxPowerAuto = true;
static int8_t wifiManualQdbm = 0;      // 8..80 when manual
static int8_t wifiAutoSavedQdbm = 0;   // 8..80 when auto settled
static bool wifiTxBackoffActive = false;
static bool wifiTxGaveUp = false;
static int8_t wifiTxOrigQdbm = 80;
static volatile uint32_t wifiLinkIssues = 0;
static volatile uint8_t wifiDisconnectReason = 0;

#if DISPLAY_ENABLED
static String wifiOfflineReason() {
    if (wifiSsid.isEmpty()) return "Not configured";
    switch (wifiDisconnectReason) {
    case WIFI_REASON_NO_AP_FOUND: return "AP not found";
    case WIFI_REASON_AUTH_FAIL: return "Auth failed";
    case WIFI_REASON_AUTH_EXPIRE: return "Auth expired";
    case WIFI_REASON_ASSOC_EXPIRE: return "AP timed out";
    case WIFI_REASON_ASSOC_LEAVE: return "AP disconnected";
    case WIFI_REASON_ASSOC_FAIL: return "AP rejected link";
    case WIFI_REASON_CONNECTION_FAIL: return "Connect failed";
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: return "Auth timeout";
    case WIFI_REASON_BEACON_TIMEOUT: return "AP signal lost";
    default: break;
    }
    switch (WiFi.status()) {
    case WL_NO_SSID_AVAIL: return "AP not found";
    case WL_CONNECT_FAILED: return "Connect failed";
    case WL_CONNECTION_LOST: return "Link lost";
    default:
        return wifiDisconnectReason ? "Link lost (" + String(wifiDisconnectReason) + ")" : "Connecting...";
    }
}
#endif

static void loadWifi() {
    prefs.begin("rt11", true);
    wifiSsid = prefs.getString("wssid", SIM_WIFI_SSID);
    wifiPass = prefs.getString("wpass", SIM_WIFI_PASSWORD);
    wifiBssidPinned = (prefs.getBytes("wbssid", wifiBssid, 6) == 6);
    wifiStaticIp = prefs.getBool("wip_st", false);
    if (wifiStaticIp) {
        wifiIpAddr = IPAddress(prefs.getUInt("wip", 0));
        wifiMaskAddr = IPAddress(prefs.getUInt("wmask", 0));
        wifiGwAddr = IPAddress(prefs.getUInt("wgw", 0));
        if (static_cast<uint32_t>(wifiIpAddr) == 0 || static_cast<uint32_t>(wifiMaskAddr) == 0) {
            wifiStaticIp = false;
        }
    }
    const int8_t manual = prefs.getChar("wtxpwr", 0);
    const int8_t autoSaved = prefs.getChar("wautopwr", 0);
    prefs.end();
    if (manual >= 8 && manual <= 80) {
        wifiTxPowerAuto = false;
        wifiManualQdbm = manual;
        wifiAutoSavedQdbm = 0;
        wifiTxBackoffActive = false;
    } else {
        wifiTxPowerAuto = true;
        wifiManualQdbm = 0;
        wifiAutoSavedQdbm = (autoSaved >= 8 && autoSaved <= 80) ? autoSaved : 0;
        wifiTxBackoffActive = (wifiAutoSavedQdbm >= 8 && wifiAutoSavedQdbm < 80);
    }
}

static void applyInitialWifiTxPower() {
    if (!wifiTxPowerAuto && wifiManualQdbm >= 8 && wifiManualQdbm <= 80) {
        esp_wifi_set_max_tx_power(wifiManualQdbm);
        Serial.printf("Wi-Fi TX power: %d.%02d dBm (manual, restored)\n",
                      wifiManualQdbm / 4, (wifiManualQdbm % 4) * 25);
    } else if (wifiAutoSavedQdbm >= 8 && wifiAutoSavedQdbm <= 80) {
        esp_wifi_set_max_tx_power(wifiAutoSavedQdbm);
        Serial.printf("Wi-Fi TX power: auto (restored last resolved %d.%02d dBm)\n",
                      wifiAutoSavedQdbm / 4, (wifiAutoSavedQdbm % 4) * 25);
    } else {
        esp_wifi_set_max_tx_power(80);
        Serial.println("Wi-Fi TX power: auto (starting at 20.00 dBm; steps 20->14->11->8 dBm)");
    }
}

static bool saveWifiManualTxPower(int8_t qdbm) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putChar("wtxpwr", qdbm) == 1;
    prefs.end();
    if (ok) {
        wifiTxPowerAuto = false;
        wifiManualQdbm = qdbm;
        wifiTxBackoffActive = false;
    }
    return ok;
}

static void saveWifiAutoTxPower(int8_t qdbm) {
    prefs.begin("rt11", false);
    if (qdbm >= 8 && qdbm <= 80) prefs.putChar("wautopwr", qdbm);
    else prefs.remove("wautopwr");
    prefs.end();
    wifiAutoSavedQdbm = qdbm;
}

static void resetWifiAutoTxPower() {
    prefs.begin("rt11", false);
    prefs.remove("wtxpwr");
    prefs.remove("wautopwr");
    prefs.end();
    wifiTxPowerAuto = true;
    wifiManualQdbm = 0;
    wifiAutoSavedQdbm = 0;
    wifiTxBackoffActive = false;
    wifiTxGaveUp = false;
    wifiTxOrigQdbm = 80;
    wifiLinkIssues = 0;
    esp_wifi_set_max_tx_power(80);
}

static bool logInfoEnabled();
static bool logWarnEnabled();

static void maybeAdjustWifiTxPower() {
    static constexpr int8_t kSteps[] = {80, 56, 44, 32};  // 20, 14, 11, 8 dBm
    if (!wifiTxPowerAuto || WiFi.status() != WL_CONNECTED) return;
    int8_t curQdbm = 80;
    if (esp_wifi_get_max_tx_power(&curQdbm) != ESP_OK) return;
    const int8_t rssi = static_cast<int8_t>(WiFi.RSSI());
    const uint32_t issues = wifiLinkIssues;
    wifiLinkIssues = 0;

    if (!wifiTxGaveUp && rssi >= -65 && issues > 0) {
        int8_t nextQdbm = 0;
        for (int8_t step : kSteps) {
            if (step < curQdbm) {
                nextQdbm = step;
                break;
            }
        }
        if (nextQdbm >= 32) {
            if (!wifiTxBackoffActive) {
                wifiTxOrigQdbm = curQdbm;
                wifiTxBackoffActive = true;
            }
            if (esp_wifi_set_max_tx_power(nextQdbm) == ESP_OK && logWarnEnabled()) {
                Serial.printf("Wi-Fi auto TX power: %d.%02d -> %d.%02d dBm (RSSI=%d dBm, link_issues=%u)\n",
                              curQdbm / 4, (curQdbm % 4) * 25, nextQdbm / 4, (nextQdbm % 4) * 25,
                              rssi, static_cast<unsigned>(issues));
            }
        } else if (wifiTxBackoffActive) {
            esp_wifi_set_max_tx_power(wifiTxOrigQdbm);
            if (logWarnEnabled()) {
                Serial.printf("Wi-Fi auto TX power: 8 dBm did not clear drops; reverting to %d.%02d dBm\n",
                              wifiTxOrigQdbm / 4, (wifiTxOrigQdbm % 4) * 25);
            }
            wifiTxBackoffActive = false;
            wifiTxGaveUp = true;
        }
        return;
    }

    if (wifiTxBackoffActive && issues == 0 && tci.isConnected() && wifiAutoSavedQdbm != curQdbm) {
        saveWifiAutoTxPower(curQdbm);
        if (logInfoEnabled()) {
            Serial.printf("Wi-Fi auto TX power: settled at %d.%02d dBm; saved for next boot\n",
                          curQdbm / 4, (curQdbm % 4) * 25);
        }
    }

    if (wifiTxBackoffActive && rssi <= -70 && curQdbm < wifiTxOrigQdbm) {
        int8_t nextQdbm = wifiTxOrigQdbm;
        for (size_t i = sizeof(kSteps) / sizeof(kSteps[0]); i-- > 0;) {
            if (kSteps[i] > curQdbm && kSteps[i] <= wifiTxOrigQdbm) {
                nextQdbm = kSteps[i];
                break;
            }
        }
        if (esp_wifi_set_max_tx_power(nextQdbm) == ESP_OK) {
            if (logInfoEnabled()) {
                Serial.printf("Wi-Fi auto TX power: weak RSSI (%d dBm), raising %d.%02d -> %d.%02d dBm\n",
                              rssi, curQdbm / 4, (curQdbm % 4) * 25, nextQdbm / 4, (nextQdbm % 4) * 25);
            }
            if (nextQdbm >= wifiTxOrigQdbm) {
                wifiTxBackoffActive = false;
                saveWifiAutoTxPower(0);
            }
        }
    }
}

static bool saveWifi(const char* ssid, const char* pass) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putString("wssid", ssid) > 0 && (!*pass || prefs.putString("wpass", pass) > 0);
    if (!*pass) prefs.putString("wpass", "");
    prefs.end();
    return ok;
}

static void clearWifi() {
    prefs.begin("rt11", false);
    prefs.remove("wssid");
    prefs.remove("wpass");
    prefs.remove("wbssid");
    prefs.remove("wip_st");
    prefs.remove("wip");
    prefs.remove("wmask");
    prefs.remove("wgw");
    prefs.end();
    wifiBssidPinned = false;
    wifiStaticIp = false;
}

static bool parseMacAddr(const char* text, uint8_t out[6]) {
    unsigned int b[6] = {};
    int consumed = 0;
    if (sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x%n",
               &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &consumed) != 6 || text[consumed] != '\0') {
        return false;
    }
    for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(b[i]);
    return true;
}

static bool saveWifiBssid(const uint8_t bssid[6]) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putBytes("wbssid", bssid, 6) == 6;
    prefs.end();
    if (ok) {
        memcpy(wifiBssid, bssid, 6);
        wifiBssidPinned = true;
    }
    return ok;
}

static void clearWifiBssid() {
    prefs.begin("rt11", false);
    prefs.remove("wbssid");
    prefs.end();
    wifiBssidPinned = false;
    memset(wifiBssid, 0, sizeof(wifiBssid));
}

static bool saveWifiStaticIp(const IPAddress& ip, const IPAddress& mask, const IPAddress& gw) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putBool("wip_st", true) &&
                    prefs.putUInt("wip", static_cast<uint32_t>(ip)) > 0 &&
                    prefs.putUInt("wmask", static_cast<uint32_t>(mask)) > 0 &&
                    prefs.putUInt("wgw", static_cast<uint32_t>(gw)) > 0;
    prefs.end();
    if (ok) {
        wifiStaticIp = true;
        wifiIpAddr = ip;
        wifiMaskAddr = mask;
        wifiGwAddr = gw;
    }
    return ok;
}

static void clearWifiStaticIp() {
    prefs.begin("rt11", false);
    prefs.putBool("wip_st", false);
    prefs.end();
    wifiStaticIp = false;
}

static void startWifiConnection(bool scanOnBoot) {
    tci.disconnect();
    WiFi.mode(WIFI_STA);
    WiFi.disconnect(false, true);
    if (!wifiSsid.length()) {
        Serial.println("Wi-Fi not configured: use 'wifi set SSID PASSWORD' on the USB serial port");
        return;
    }
    if (scanOnBoot) {
        delay(100);
        const int found = WiFi.scanNetworks();
        Serial.printf("Wi-Fi scan found %d networks\n", found);
        for (int i = 0; i < found; ++i)
            Serial.printf("  scan: \"%s\" ch%d rssi=%d\n", WiFi.SSID(i).c_str(),
                          static_cast<int>(WiFi.channel(i)), static_cast<int>(WiFi.RSSI(i)));
        WiFi.scanDelete();
    }
    static bool eventRegistered = false;
    if (!eventRegistered) {
        eventRegistered = true;
        WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
            ++wifiLinkIssues;
            wifiDisconnectReason = info.wifi_sta_disconnected.reason;
            if (logWarnEnabled()) {
                Serial.printf("Wi-Fi disconnect reason=%u\n", info.wifi_sta_disconnected.reason);
            }
        }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    }
    WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
    WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
    WiFi.setAutoReconnect(true);
    if (wifiStaticIp) {
        WiFi.config(wifiIpAddr, wifiGwAddr, wifiMaskAddr);
        Serial.printf("Wi-Fi static IP %s mask %s gw %s\n",
                      wifiIpAddr.toString().c_str(), wifiMaskAddr.toString().c_str(),
                      wifiGwAddr.toString().c_str());
    } else {
        WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE);
    }
    if (wifiBssidPinned) {
        Serial.printf("Wi-Fi pinning BSSID %02x:%02x:%02x:%02x:%02x:%02x\n",
                      wifiBssid[0], wifiBssid[1], wifiBssid[2],
                      wifiBssid[3], wifiBssid[4], wifiBssid[5]);
        WiFi.begin(wifiSsid.c_str(), wifiPass.c_str(), 0, wifiBssid);
    } else {
        WiFi.begin(wifiSsid.c_str(), wifiPass.c_str());
    }
#if !GPA100_BLE_ENABLED
    WiFi.setSleep(false);  // disable modem sleep when BLE is off
#endif
    applyInitialWifiTxPower();
    Serial.println("Wi-Fi connecting");
}

static uint32_t authCooldownUntilMs = 0;
static bool authRateLimited() {
    return authCooldownUntilMs != 0 && static_cast<int32_t>(millis() - authCooldownUntilMs) < 0;
}
static void setAuthCooldown() {
    authCooldownUntilMs = millis() + 1000;
}
#if LEDS_ENABLED
static bool ledTestActive = false;
static size_t ledTestIndex = 0;
static uint32_t ledTestNextMs = 0;
#endif

enum class LogPreset { Off, Error, Warn, Tci, Info };
static LogPreset currentLogPreset = LogPreset::Info;

static const char* logPresetName(LogPreset p) {
    switch (p) {
    case LogPreset::Off:   return "off";
    case LogPreset::Error: return "error";
    case LogPreset::Warn:  return "warn";
    case LogPreset::Tci:   return "tci";
    case LogPreset::Info:
    default:               return "info";
    }
}

static void applyLogPreset(LogPreset p) {
    currentLogPreset = p;
    switch (p) {
    case LogPreset::Off:   esp_log_level_set("*", ESP_LOG_NONE); break;
    case LogPreset::Error: esp_log_level_set("*", ESP_LOG_ERROR); break;
    case LogPreset::Warn:  esp_log_level_set("*", ESP_LOG_WARN); break;
    case LogPreset::Tci:   esp_log_level_set("*", ESP_LOG_WARN); break;
    case LogPreset::Info:  esp_log_level_set("*", ESP_LOG_INFO); break;
    }
}

static bool logInfoEnabled() { return currentLogPreset == LogPreset::Info; }

static void loadLogPreset() {
    prefs.begin("rt11", true);
    const uint8_t v = prefs.getUChar("loglvl", static_cast<uint8_t>(LogPreset::Info));
    prefs.end();
    applyLogPreset(v <= static_cast<uint8_t>(LogPreset::Info) ? static_cast<LogPreset>(v) : LogPreset::Info);
}

static bool saveLogPreset(LogPreset p) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putUChar("loglvl", static_cast<uint8_t>(p)) == 1;
    prefs.end();
    return ok;
}
static bool logTciEnabled() { return currentLogPreset == LogPreset::Info || currentLogPreset == LogPreset::Tci; }
static bool logWarnEnabled() { return currentLogPreset != LogPreset::Off && currentLogPreset != LogPreset::Error; }

// Login credentials for the web page and TCP console.
// Stored as a random 16-byte salt + 1000-round SHA-256 hash in flash (never plaintext).
// Initial setup and password resets are restricted to the USB serial console ('web auth').
static constexpr size_t kAuthSaltLen = 16;
static constexpr size_t kAuthHashLen = 32;
static constexpr int kAuthHashRounds = 1000;
struct WebAuthState {
    bool configured = false;
    char user[33] = {};
    uint8_t salt[kAuthSaltLen] = {};
    uint8_t hash[kAuthHashLen] = {};
};
static WebAuthState webAuth;
static bool clientAuthed = false;  // TCP console session has logged in

static void computePasswordHash(const uint8_t salt[kAuthSaltLen], const char* pass,
                                uint8_t outHash[kAuthHashLen]) {
    uint8_t digest[kAuthHashLen] = {};
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    mbedtls_sha256_starts(&ctx, 0);
    mbedtls_sha256_update(&ctx, salt, kAuthSaltLen);
    mbedtls_sha256_update(&ctx, reinterpret_cast<const uint8_t*>(pass), strlen(pass));
    mbedtls_sha256_finish(&ctx, digest);
    for (int round = 1; round < kAuthHashRounds; ++round) {
        mbedtls_sha256_starts(&ctx, 0);
        mbedtls_sha256_update(&ctx, digest, kAuthHashLen);
        mbedtls_sha256_update(&ctx, salt, kAuthSaltLen);
        mbedtls_sha256_finish(&ctx, digest);
    }
    mbedtls_sha256_free(&ctx);
    memcpy(outHash, digest, kAuthHashLen);
    memset(digest, 0, sizeof(digest));
}

static bool constantTimeEq(const uint8_t* a, const uint8_t* b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    return diff == 0;
}

static bool verifyPassword(const char* pass) {
    if (!webAuth.configured || !pass) return false;
    uint8_t candidate[kAuthHashLen] = {};
    computePasswordHash(webAuth.salt, pass, candidate);
    const bool ok = constantTimeEq(candidate, webAuth.hash, kAuthHashLen);
    memset(candidate, 0, sizeof(candidate));
    return ok;
}

static void loadPassword() {
    webAuth = {};
    prefs.begin("rt11", true);
    const String u = prefs.getString("wuser", "");
    const size_t slen = prefs.getBytes("wsalt", webAuth.salt, kAuthSaltLen);
    const size_t hlen = prefs.getBytes("whash", webAuth.hash, kAuthHashLen);
    prefs.end();
    if (u.length() > 0 && u.length() < sizeof(webAuth.user) &&
        slen == kAuthSaltLen && hlen == kAuthHashLen) {
        strlcpy(webAuth.user, u.c_str(), sizeof(webAuth.user));
        webAuth.configured = true;
    }
}

static bool saveWebAuth(const char* user, const char* pass) {
    const size_t ulen = user ? strlen(user) : 0;
    const size_t plen = pass ? strlen(pass) : 0;
    if (ulen == 0 || ulen >= sizeof(webAuth.user) || strchr(user, ':') ||
        plen < 6 || plen > 63) {
        return false;
    }
    WebAuthState next{};
    next.configured = true;
    strlcpy(next.user, user, sizeof(next.user));
    esp_fill_random(next.salt, kAuthSaltLen);
    computePasswordHash(next.salt, pass, next.hash);
    prefs.begin("rt11", false);
    const bool ok = prefs.putString("wuser", next.user) > 0 &&
                    prefs.putBytes("wsalt", next.salt, kAuthSaltLen) == kAuthSaltLen &&
                    prefs.putBytes("whash", next.hash, kAuthHashLen) == kAuthHashLen;
    prefs.remove("pwd");  // remove any legacy plaintext password
    prefs.end();
    if (ok) webAuth = next;
    return ok;
}

static void clearWebAuth() {
    prefs.begin("rt11", false);
    prefs.remove("wuser");
    prefs.remove("wsalt");
    prefs.remove("whash");
    prefs.remove("pwd");
    prefs.end();
    webAuth = {};
    clientAuthed = false;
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

// The tune feature (tuner control and TCI tune handling) is off until enabled with
// 'tuner enable'; the amplifier band following works without it.
static bool tuneEnabled = false;
static bool txFreqSeen = false;
static bool atrEnabled = false;
static bool atrFrequencyOnly = false;
static bool atrTaskStarted = false;
static char atrHost[64] = {};
static atr1000::PttGate atrPttGate;

static antenna_switch::Config antennaConfig =
    antenna_switch::defaultConfig(ANTENNA_SWITCH_BAND_LINE_COUNT);
static uint64_t antennaFrequencyHz = 0;
static int antennaBandIndex = -1;
static bool antennaPttActive = false;

static constexpr int ANTENNA_PINS[] = {
    ANTENNA_SWITCH_PIN_0, ANTENNA_SWITCH_PIN_1, ANTENNA_SWITCH_PIN_2,
    ANTENNA_SWITCH_PIN_3, ANTENNA_SWITCH_PIN_4, ANTENNA_SWITCH_PIN_5,
    ANTENNA_SWITCH_PIN_6
};

static constexpr bool usableAntennaPin(int pin) {
    return pin >= 0 && pin <= 48 && pin != 0 && pin != 3 && pin != 19 && pin != 20 &&
           pin != 43 && pin != 44 && pin != 45 && pin != 46 &&
           pin != PIN_RESERVED_FWD_ADC && pin != PIN_RESERVED_REV_ADC &&
           pin != PIN_RESERVED_I2C_SDA && pin != PIN_RESERVED_I2C_SCL &&
           pin != PIN_RESERVED_BTN_TUNE && pin != PIN_RESERVED_BTN_BYPASS &&
           pin != PIN_RESERVED_BTN_AUTO && pin != PIN_RESERVED_ENC_A &&
           pin != PIN_RESERVED_ENC_B && pin != PIN_RESERVED_ENC_BTN &&
           pin != TUNER_PIN_BYPASS && pin != TUNER_PIN_TUNE &&
           pin != TUNER_PIN_TUNE_LED && pin != TUNER_PIN_SWR_LED &&
           pin != 35 && pin != 37 && pin != 39 && pin != 41 &&
           pin != 2 && pin != 42 && pin != 40 && pin != 47;
}

#if ANTENNA_SWITCH_ENABLED
static_assert(ANTENNA_SWITCH_BAND_LINE_COUNT >= 1 &&
                  ANTENNA_SWITCH_BAND_LINE_COUNT <= antenna_switch::kBandLineCount,
              "ANTENNA_SWITCH_BAND_LINE_COUNT must be between 1 and 6");
static_assert((ANTENNA_SWITCH_BAND_LINE_COUNT < 1 || usableAntennaPin(ANTENNA_SWITCH_PIN_0)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 2 || usableAntennaPin(ANTENNA_SWITCH_PIN_1)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 3 || usableAntennaPin(ANTENNA_SWITCH_PIN_2)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 4 || usableAntennaPin(ANTENNA_SWITCH_PIN_3)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 5 || usableAntennaPin(ANTENNA_SWITCH_PIN_4)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 6 || usableAntennaPin(ANTENNA_SWITCH_PIN_5)) &&
                  usableAntennaPin(ANTENNA_SWITCH_PIN_6),
              "Assign exposed GPIOs to the configured band lines and PTT");
static_assert((ANTENNA_SWITCH_BAND_LINE_COUNT < 2 ||
               ANTENNA_SWITCH_PIN_0 != ANTENNA_SWITCH_PIN_1) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 3 ||
                   (ANTENNA_SWITCH_PIN_0 != ANTENNA_SWITCH_PIN_2 &&
                    ANTENNA_SWITCH_PIN_1 != ANTENNA_SWITCH_PIN_2)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 4 ||
                   (ANTENNA_SWITCH_PIN_0 != ANTENNA_SWITCH_PIN_3 &&
                    ANTENNA_SWITCH_PIN_1 != ANTENNA_SWITCH_PIN_3 &&
                    ANTENNA_SWITCH_PIN_2 != ANTENNA_SWITCH_PIN_3)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 5 ||
                   (ANTENNA_SWITCH_PIN_0 != ANTENNA_SWITCH_PIN_4 &&
                    ANTENNA_SWITCH_PIN_1 != ANTENNA_SWITCH_PIN_4 &&
                    ANTENNA_SWITCH_PIN_2 != ANTENNA_SWITCH_PIN_4 &&
                    ANTENNA_SWITCH_PIN_3 != ANTENNA_SWITCH_PIN_4)) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 6 ||
                   (ANTENNA_SWITCH_PIN_0 != ANTENNA_SWITCH_PIN_5 &&
                    ANTENNA_SWITCH_PIN_1 != ANTENNA_SWITCH_PIN_5 &&
                    ANTENNA_SWITCH_PIN_2 != ANTENNA_SWITCH_PIN_5 &&
                    ANTENNA_SWITCH_PIN_3 != ANTENNA_SWITCH_PIN_5 &&
                    ANTENNA_SWITCH_PIN_4 != ANTENNA_SWITCH_PIN_5)) &&
                  ANTENNA_SWITCH_PIN_6 != ANTENNA_SWITCH_PIN_0 &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 2 ||
                   ANTENNA_SWITCH_PIN_6 != ANTENNA_SWITCH_PIN_1) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 3 ||
                   ANTENNA_SWITCH_PIN_6 != ANTENNA_SWITCH_PIN_2) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 4 ||
                   ANTENNA_SWITCH_PIN_6 != ANTENNA_SWITCH_PIN_3) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 5 ||
                   ANTENNA_SWITCH_PIN_6 != ANTENNA_SWITCH_PIN_4) &&
                  (ANTENNA_SWITCH_BAND_LINE_COUNT < 6 ||
                   ANTENNA_SWITCH_PIN_6 != ANTENNA_SWITCH_PIN_5),
              "Antenna switch GPIO assignments must be distinct");
#endif

static void updateAntennaOutputs() {
    bool levels[antenna_switch::kOutputLineCount];
    antenna_switch::outputLevels(antennaConfig, antennaBandIndex, antennaPttActive, levels);
#if ANTENNA_SWITCH_ENABLED
    for (size_t i = 0; i < antennaConfig.bandLineCount; ++i) {
        digitalWrite(ANTENNA_PINS[i], levels[i] ? HIGH : LOW);
    }
    digitalWrite(ANTENNA_PINS[antenna_switch::kPttLineIndex],
                 levels[antenna_switch::kPttLineIndex] ? HIGH : LOW);
#else
    (void)levels;
#endif
}

static void setAntennaFrequency(uint64_t frequencyHz) {
    antennaFrequencyHz = frequencyHz;
    antennaBandIndex = frequencyHz ? antenna_switch::findBand(antennaConfig, frequencyHz) : -1;
    updateAntennaOutputs();
}

static void setAntennaPtt(bool active) {
    antennaPttActive = active;
    updateAntennaOutputs();
}

static void updateAtrInput() {
    atr1000::update(atrEnabled, atrFrequencyOnly, atrHost, WiFi.status() == WL_CONNECTED, tci.isConnected(),
                    tciPttKnown, trxKeyed || tuneKeyed, antennaFrequencyHz, antennaConfig);
}

static void syncTciPtt() {
    const bool requested = trxKeyed || tuneKeyed;
    const bool ready = WiFi.status() == WL_CONNECTED && tci.isConnected() &&
        tciPttKnown && atrTaskStarted &&
        atr1000::pttAllowed(antennaFrequencyHz, antennaConfig, atrFrequencyOnly);
    const bool permitted = atrPttGate.update(atrEnabled, requested, ready);
    if (antennaPttActive != (trxKeyed && permitted))
        setAntennaPtt(trxKeyed && permitted);
#if GPA100_BLE_ENABLED
    gpa100ble::setPtt(requested && permitted);
#endif
}

static void loadAtrSettings() {
    if (!prefs.begin("atr1000", false)) {
        atrEnabled = true;
        Serial.println("ERROR cannot read ATR-1000 settings; bridge PTT inhibited");
        return;
    }
    atrEnabled = prefs.getBool("enabled", false);
    atrFrequencyOnly = prefs.getBool("freqonly", false);
    const String host = prefs.getString("host", "");
    prefs.end();
    if (host.length() >= sizeof(atrHost) || (host.length() && !validHost(host.c_str()))) {
        Serial.println("ERROR invalid saved ATR-1000 host");
        return;
    }
    strlcpy(atrHost, host.c_str(), sizeof(atrHost));
}

static bool saveAtrEnabled(bool enabled) {
    if (!prefs.begin("atr1000", false)) return false;
    const bool ok = prefs.putBool("enabled", enabled) == 1;
    prefs.end();
    return ok;
}

static bool saveAtrFrequencyOnly(bool enabled) {
    if (!prefs.begin("atr1000", false)) return false;
    const bool ok = prefs.putBool("freqonly", enabled) == 1;
    prefs.end();
    return ok;
}

static bool saveAtrHost(const char* host) {
    if (!prefs.begin("atr1000", false)) return false;
    const bool ok = prefs.putString("host", host) == strlen(host);
    prefs.end();
    return ok;
}

static bool clearAtrBypassRecovery() {
    if (!prefs.begin("atr1000", false)) return false;
    const bool ok = !prefs.isKey("bypass") || prefs.remove("bypass");
    prefs.end();
    return ok;
}

static uint64_t tciFrequencyHz(double frequency) {
    if (!std::isfinite(frequency) || frequency <= 0 ||
        frequency >= static_cast<double>(std::numeric_limits<uint64_t>::max())) {
        return 0;
    }
    return static_cast<uint64_t>(frequency);
}

static void antennaSwitchBegin() {
#if ANTENNA_SWITCH_ENABLED
    bool levels[antenna_switch::kOutputLineCount];
    antenna_switch::outputLevels(antennaConfig, -1, false, levels);
    for (size_t i = 0; i < antennaConfig.bandLineCount; ++i) {
        pinMode(ANTENNA_PINS[i], OUTPUT);
        digitalWrite(ANTENNA_PINS[i], levels[i] ? HIGH : LOW);
    }
    pinMode(ANTENNA_PINS[antenna_switch::kPttLineIndex], OUTPUT);
    digitalWrite(ANTENNA_PINS[antenna_switch::kPttLineIndex],
                 levels[antenna_switch::kPttLineIndex] ? HIGH : LOW);
#endif
    setAntennaFrequency(0);
}

static void loadAntennaConfig() {
    prefs.begin("antsw", true);
    const size_t storedSize = prefs.getBytesLength("config");
    const size_t readSize = storedSize == sizeof(antennaConfig)
                                ? prefs.getBytes("config", &antennaConfig, sizeof(antennaConfig))
                                : 0;
    prefs.end();
    if (storedSize && (storedSize != sizeof(antennaConfig) || readSize != sizeof(antennaConfig) ||
                       antennaConfig.bandLineCount != ANTENNA_SWITCH_BAND_LINE_COUNT ||
                       !antenna_switch::validConfig(antennaConfig))) {
        antennaConfig = antenna_switch::defaultConfig(ANTENNA_SWITCH_BAND_LINE_COUNT);
        Serial.println("WARNING invalid antenna switch settings; using defaults");
    }
}

static bool saveAntennaConfig(const antenna_switch::Config& config) {
    if (config.bandLineCount != ANTENNA_SWITCH_BAND_LINE_COUNT ||
        !antenna_switch::validConfig(config)) {
        return false;
    }
    prefs.begin("antsw", false);
    const bool saved = prefs.putBytes("config", &config, sizeof(config)) == sizeof(config);
    prefs.end();
    if (!saved) return false;
    antennaConfig = config;
    setAntennaFrequency(antennaFrequencyHz);
    return true;
}

static void showAntennaStatus(Print& out) {
    out.printf("Antenna switch built=%u mode=%s PTT=%u band_polarity=",
               ANTENNA_SWITCH_ENABLED, antenna_switch::modeName(antennaConfig.mode),
               antennaPttActive);
    for (size_t i = 0; i < antennaConfig.bandLineCount; ++i) {
        out.printf("%c", antennaConfig.activeHigh[i] ? 'H' : 'L');
    }
    out.printf(" ptt_polarity=%c", antennaConfig.activeHigh[antenna_switch::kPttLineIndex] ? 'H' : 'L');
    out.printf(" frequency=%llu Hz ", static_cast<unsigned long long>(antennaFrequencyHz));
    if (antennaBandIndex < 0) {
        out.println("band=unmatched band_outputs=inactive");
        return;
    }
    const antenna_switch::Band& band = antennaConfig.bands[antennaBandIndex];
    out.printf("band=%s output=%u\n", band.name, band.output);
}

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

#if GPA100_BLE_ENABLED
static void loadAmpPttBlock() {
    prefs.begin("rt11", true);
    // Falls back to the old on/off "ampblk" flag: block on = HF only, block off = always.
    const uint8_t legacy = prefs.getBool("ampblk", true) ? gpa100ble::PttMode::HfOnly : gpa100ble::PttMode::On;
    gpa100ble::setPttMode(prefs.getUChar("amppm", legacy));
    prefs.end();
}

static bool saveAmpPttMode(uint8_t mode) {
    prefs.begin("rt11", false);
    const bool ok = prefs.putUChar("amppm", mode) == 1;
    prefs.end();
    return ok;
}

static void loadAmpAddress() {
    prefs.begin("rt11", true);
    const String addr = prefs.getString("ampaddr", GPA100_BLE_ADDR);
    const uint8_t type = prefs.getUChar("ampatype", 0);
    prefs.end();
    gpa100ble::begin(addr.c_str(), type);
}

static bool saveAmpAddress() {
    prefs.begin("rt11", false);
    const bool ok = prefs.putString("ampaddr", gpa100ble::address()) > 0 &&
                    prefs.putUChar("ampatype", gpa100ble::addressType()) == 1;
    prefs.end();
    return ok;
}
#endif

#if TUNER_HW_ENABLED
static TunerLink tuner;
static bool tunerSimTune = false; // link tune started on behalf of the simulator
static bool tunerBench = false;   // link tune started from the console

// Grounds (true) or releases (false) a tuner control line.
static void tunerDrive(uint8_t pin, bool ground) {
#if TUNER_OUT_VIA_DRIVER
    digitalWrite(pin, ground ? HIGH : LOW);
#else
    digitalWrite(pin, ground ? LOW : HIGH);
#endif
}

static void tunerBegin() {
    // Write the released level before enabling the output so the tuner never sees a ground.
    tunerDrive(TUNER_PIN_BYPASS, false);
    tunerDrive(TUNER_PIN_TUNE, false);
#if TUNER_OUT_VIA_DRIVER
    pinMode(TUNER_PIN_BYPASS, OUTPUT);
    pinMode(TUNER_PIN_TUNE, OUTPUT);
#else
    pinMode(TUNER_PIN_BYPASS, OUTPUT_OPEN_DRAIN);
    pinMode(TUNER_PIN_TUNE, OUTPUT_OPEN_DRAIN);
#endif
    pinMode(TUNER_PIN_TUNE_LED, INPUT_PULLUP);
    pinMode(TUNER_PIN_SWR_LED, INPUT_PULLUP);
}

// The ULN2803A inverts, so a tuner LED line that is on reads LOW.
static bool tunerLedOn(uint8_t pin) { return digitalRead(pin) == LOW; }

static void tunerLoop() {
    if (!tuneEnabled) return;
    const uint32_t now = millis();
    // The simulator reaches Tuning after the quiet line; the carrier (ptt) must be on.
    if (sim.state() == Simulator::State::Tuning && sim.ptt() && !tuner.busy() && !tunerSimTune &&
        !tunerBench && tuner.requestTune(now)) {
        tunerSimTune = true;
        Serial.println("Tuner tune pulse requested");
    }
    tuner.update(now, tunerLedOn(TUNER_PIN_TUNE_LED), tunerLedOn(TUNER_PIN_SWR_LED));
    tunerDrive(TUNER_PIN_TUNE, tuner.tunePinLow());
    tunerDrive(TUNER_PIN_BYPASS, tuner.bypassPinLow());
    if (tunerSimTune && sim.state() != Simulator::State::Tuning) {
        tuner.abort();
        tunerSimTune = false;
    }
    const TunerLink::Result result = tuner.takeResult();
    if (result == TunerLink::Result::None) return;
    Serial.printf("Tuner tune %s swr=%s\n", result == TunerLink::Result::Success ? "ok" : "failed",
                  TunerLink::swrName(tuner.swr()));
    if (tunerSimTune) sim.finishTune(result == TunerLink::Result::Success);
    tunerSimTune = false;
    tunerBench = false;
}
#endif

static bool validHost(const char* host) {
    if (!*host || strlen(host) > 63) return false;
    for (const char* p = host; *p; ++p)
        if (!isalnum(static_cast<unsigned char>(*p)) && *p != '.' && *p != '-') return false;
    return true;
}

static void handleLine(char* line, Print& out) {
    const String originalLine(line);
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
        if (!webAuth.configured) {
            out.println("ERROR login not configured: run 'web auth USER PASSWORD' on USB serial console");
        } else if (authRateLimited()) {
            out.println("ERROR too many failed logins; wait 1 s");
        } else if (verifyPassword(arg)) {
            clientAuthed = true;
            out.println("OK logged in");
        } else {
            setAuthCooldown();
            out.println("ERROR wrong password");
        }
        return;
    } else if (!strcmp(command, "web")) {
        if (!arg) {
            if (webAuth.configured) {
                out.printf("Web UI login: configured (user: %s); set/reset via USB serial 'web auth USER PASSWORD'\n",
                           webAuth.user);
            } else {
                out.println("Web UI login: NOT configured (locked — run 'web auth USER PASSWORD' on USB serial)");
            }
            return;
        }
        if (&out != &Serial) {
            out.println("ERROR web auth/clear is only accepted on the USB serial console");
            return;
        }
        if (!strcmp(arg, "clear") && !arg2) {
            clearWebAuth();
            out.println("OK web login cleared; Web UI is now locked until 'web auth USER PASSWORD' is run");
            return;
        }
        if (!strcmp(arg, "auth") && arg2 && extra) {
            const char* trailing = strtok_r(nullptr, " \t", &save);
            if (trailing) {
                out.println("ERROR usage: web auth USER PASSWORD (no spaces)");
                return;
            }
            if (saveWebAuth(arg2, extra)) {
                out.printf("OK web login saved for user '%s' (salted SHA-256 hash in flash)\n", webAuth.user);
            } else {
                out.println("ERROR user must be 1-32 chars (no ':') and password 6-63 chars");
            }
            return;
        }
        out.println("ERROR usage: web | web auth USER PASSWORD | web clear (USB serial only)");
        return;
    } else if (!strcmp(command, "passwd")) {
        out.println("ERROR use 'web auth USER PASSWORD' on the USB serial console to set or reset login credentials");
        return;
    }
    if (!strcmp(command, "status") && !arg) {
        showStatus(out);
        return;
    } else if (!strcmp(command, "antenna") && !arg) {
        showAntennaStatus(out);
        return;
    } else if (!strcmp(command, "atr")) {
        if (!arg) {
            out.printf("ATR-1000 decoder=%s mode=%s host=%s TCI_PTT=%s\n",
                       atrEnabled ? "enabled" : "disabled", atrFrequencyOnly ? "frequency-only" : "memory",
                       atrHost[0] ? atrHost : "(not set)",
                       tciPttKnown ? (trxKeyed || tuneKeyed ? "transmit" : "receive") : "unknown");
            atr1000::status(out);
            out.printf("ATR-1000 PTT gate=%s\n",
                       !atrEnabled ? "off" :
                       (tci.isConnected() && tciPttKnown && WiFi.status() == WL_CONNECTED &&
                        atrTaskStarted && atr1000::pttAllowed(antennaFrequencyHz, antennaConfig, atrFrequencyOnly))
                           ? "ready" : "inhibited");
        } else if (!strcmp(arg, "host") && arg2 && !extra && validHost(arg2)) {
            if (atrEnabled) out.println("ERROR disable ATR-1000 decoder before changing host");
            else if (!saveAtrHost(arg2)) out.println("ERROR could not save ATR-1000 host");
            else { strlcpy(atrHost, arg2, sizeof(atrHost)); out.println("OK ATR-1000 host saved"); }
        } else if (!strcmp(arg, "clear-bypass") && !arg2) {
            if (atrEnabled) out.println("ERROR disable ATR-1000 decoder before clearing bypass recovery");
            else if (!clearAtrBypassRecovery()) out.println("ERROR could not clear bypass recovery");
            else out.println("OK bypass recovery cleared; tuner state was not changed");
        } else if (!strcmp(arg, "mode") && arg2 && !extra &&
                   (!strcmp(arg2, "memory") || !strcmp(arg2, "frequency"))) {
            const bool frequencyOnly = !strcmp(arg2, "frequency");
            if (atrEnabled) out.println("ERROR disable ATR-1000 decoder before changing mode");
            else if (!saveAtrFrequencyOnly(frequencyOnly)) out.println("ERROR could not save ATR-1000 mode");
            else {
                atrFrequencyOnly = frequencyOnly;
                updateAtrInput();
                out.printf("OK ATR-1000 mode=%s\n", frequencyOnly ? "frequency-only" : "memory");
            }
        } else if ((!strcmp(arg, "enable") || !strcmp(arg, "disable")) && !arg2) {
            const bool enabled = !strcmp(arg, "enable");
            if (trxKeyed || tuneKeyed) out.println("ERROR release TCI PTT before changing decoder state");
            else if (enabled && (!atrHost[0] || !atrTaskStarted))
                out.println("ERROR set ATR-1000 host and ensure the client task is running");
            else if (!saveAtrEnabled(enabled)) out.println("ERROR could not save ATR-1000 setting");
            else {
                atrEnabled = enabled;
                updateAtrInput();
                syncTciPtt();
#if GPA100_BLE_ENABLED
                if (!enabled && tci.isConnected() && antennaFrequencyHz)
                    gpa100ble::setFrequency(antennaFrequencyHz);
#endif
                out.printf("OK ATR-1000 decoder %s\n", enabled ? "enabled" : "disabled");
            }
        } else out.println("ERROR usage: atr | atr host HOST | atr mode memory|frequency | atr enable | atr disable | atr clear-bypass");
        return;
    } else if (!strcmp(command, "reboot") && !arg) {
        out.println("Rebooting...");
        out.flush();
        delay(200);
        ESP.restart();
        return;
    } else if ((!strcmp(command, "help") || !strcmp(command, "?")) && !arg) {
        out.printf(
            "--- TCI-BLE-CI-V-Bridge Console Help ---\n"
            "  help | ?                    Show this help menu\n"
            "  status                      Show simulator, LED, and system status\n"
            "  reboot                      Restart the device\n"
            "  log [off|error|warn|tci|info]\n"
            "                              Show or set log output (current: %s)\n"
            "  tci [HOST PORT|list|1-3]    Show, set/save, or select a recent TCI server\n"
            "  tci name NUMBER NAME       Name a saved server (max 10 characters)\n"
            "  wifi [set SSID PASS|clear]  Show or set/clear Wi-Fi (USB serial only)\n"
            "  wifi bssid <mac|auto>       Pin/save AP BSSID or auto\n"
            "  wifi ip <ip> [mask] [gw]    Set/save static IPv4 (or 'wifi ip dhcp')\n"
            "  wifi txpower <2-20|auto>    Pin/save TX power (dBm) or enable auto backoff\n"
            "  web [auth USER PASS|clear]  Show or set/clear Web UI login (USB serial only)\n"
            "  amp [status|scan|scan list|addr|pttmode|freq|probe|civ|debug|ptt reset]\n"
            "                              GPA-100 BLE amplifier control\n"
            "  antenna                     Show frequency-to-antenna output selection\n"
            "  atr [host HOST|mode memory|frequency|enable|disable|clear-bypass]  ATR-1000 decoder\n"
            "  tuner [enable|disable|tune|bypass|abort]\n"
            "  dim [0-255]                 Show or set LED / LCD backlight brightness\n"
            "  power|ptt|rf|tune|done|reset|ledtest  Simulator & bench controls\n"
            "Tip: run 'log off' or 'log error' to keep menus from scrolling off screen.\n",
            logPresetName(currentLogPreset));
        return;
    } else if (!strcmp(command, "log") && !arg2) {
        if (!arg) {
            out.printf("Log level: %s (options: off | error | warn | tci | info).\n",
                       logPresetName(currentLogPreset));
            return;
        }
        if (!strcmp(arg, "off")) applyLogPreset(LogPreset::Off);
        else if (!strcmp(arg, "error")) applyLogPreset(LogPreset::Error);
        else if (!strcmp(arg, "warn")) applyLogPreset(LogPreset::Warn);
        else if (!strcmp(arg, "tci")) applyLogPreset(LogPreset::Tci);
        else if (!strcmp(arg, "info")) applyLogPreset(LogPreset::Info);
        else {
            out.printf("Invalid log level '%s'. Use: log [off|error|warn|tci|info]\n", arg);
            return;
        }
        out.printf("Log level set to %s%s.\n", logPresetName(currentLogPreset),
                   saveLogPreset(currentLogPreset) ? " (saved)" : " (WARNING could not save to flash)");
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
    } else if (!strcmp(command, "wifi")) {
        if (arg && (!strcmp(arg, "txpower") || !strcmp(arg, "tx")) && arg2 && !extra) {
            if (!strcmp(arg2, "auto")) {
                resetWifiAutoTxPower();
                out.println("Wi-Fi TX power set to auto (starting at 20.00 dBm; steps 20->14->11->8 dBm).");
                return;
            }
            char* end = nullptr;
            const long dbm = strtol(arg2, &end, 10);
            if (end == arg2 || *end != '\0' || dbm < 2 || dbm > 20) {
                out.println("ERROR usage: wifi txpower <2-20|auto>");
                return;
            }
            const int8_t qdbm = static_cast<int8_t>(dbm * 4);
            if (esp_wifi_set_max_tx_power(qdbm) != ESP_OK) {
                out.println("ERROR failed to set Wi-Fi TX power");
                return;
            }
            int8_t actual = qdbm;
            esp_wifi_get_max_tx_power(&actual);
            saveWifiManualTxPower(qdbm);
            out.printf("Wi-Fi max TX power set to %d.%02d dBm (manual, saved).\n",
                       actual / 4, (actual % 4) * 25);
            return;
        }
        if (arg && !strcmp(arg, "bssid") && arg2 && !extra) {
            if (!strcmp(arg2, "auto")) {
                clearWifiBssid();
                out.println("OK Wi-Fi BSSID set to auto (saved); reconnecting");
                startWifiConnection(false);
                return;
            }
            uint8_t bssid[6] = {};
            if (!parseMacAddr(arg2, bssid)) {
                out.println("ERROR usage: wifi bssid aa:bb:cc:dd:ee:ff | wifi bssid auto");
                return;
            }
            if (!saveWifiBssid(bssid)) {
                out.println("ERROR could not save BSSID to flash");
                return;
            }
            out.printf("OK Wi-Fi BSSID pinned to %02x:%02x:%02x:%02x:%02x:%02x (saved); reconnecting\n",
                       bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
            startWifiConnection(false);
            return;
        }
        if (arg && !strcmp(arg, "ip") && arg2) {
            if (!strcmp(arg2, "dhcp") && !extra) {
                clearWifiStaticIp();
                out.println("OK Wi-Fi IP set to DHCP (saved); reconnecting");
                startWifiConnection(false);
                return;
            }
            const char* gwArg = strtok_r(nullptr, " \t", &save);
            IPAddress ip, mask, gw;
            if (!ip.fromString(arg2) || static_cast<uint32_t>(ip) == 0) {
                out.println("ERROR invalid IPv4 address; usage: wifi ip <ip> [mask] [gw] | wifi ip dhcp");
                return;
            }
            if (extra) {
                if (!mask.fromString(extra) || static_cast<uint32_t>(mask) == 0) {
                    out.println("ERROR invalid netmask");
                    return;
                }
            } else {
                mask = (WiFi.status() == WL_CONNECTED && static_cast<uint32_t>(WiFi.subnetMask()) != 0)
                           ? WiFi.subnetMask() : IPAddress(255, 255, 255, 0);
            }
            if (gwArg) {
                if (!gw.fromString(gwArg)) {
                    out.println("ERROR invalid gateway");
                    return;
                }
            } else if (WiFi.status() == WL_CONNECTED && static_cast<uint32_t>(WiFi.gatewayIP()) != 0) {
                gw = WiFi.gatewayIP();
            } else {
                gw = IPAddress(ip[0], ip[1], ip[2], 1);
            }
            if (!saveWifiStaticIp(ip, mask, gw)) {
                out.println("ERROR could not save static IP to flash");
                return;
            }
            out.printf("OK static IP saved: %s mask %s gw %s; reconnecting\n",
                       ip.toString().c_str(), mask.toString().c_str(), gw.toString().c_str());
            startWifiConnection(false);
            return;
        }
        // Credentials are only accepted on the USB serial port so they never cross the network.
        if (arg && &out != &Serial) {
            out.println("ERROR wifi SSID/password/clear are only accepted on the USB serial port");
            return;
        }
        if (arg && !strcmp(arg, "clear") && !arg2 && !extra) {
            clearWifi();
            loadWifi();
            out.println("OK Wi-Fi settings cleared");
            startWifiConnection(false);
            return;
        } else if (arg && !strcmp(arg, "set") && arg2) {
            const char* trailing = strtok_r(nullptr, " \t", &save);
            if (trailing) {
                out.println("ERROR usage: wifi set SSID [PASSWORD] (no spaces)");
                return;
            }
            const char* newSsid = arg2;
            const char* newPass = extra ? extra : "";
            if (strlen(newSsid) > 32 || strlen(newPass) > 63 ||
                (strlen(newPass) > 0 && strlen(newPass) < 8)) {
                out.println("ERROR SSID 1-32 chars and WPA2 password 8-63 chars (or omit for open network)");
                return;
            }
            if (!saveWifi(newSsid, newPass)) {
                out.println("ERROR could not save to flash");
                return;
            }
            wifiSsid = newSsid;
            wifiPass = newPass;
            out.println("OK Wi-Fi credentials saved; reconnecting");
            startWifiConnection(false);
            return;
        } else if (arg) {
            out.println("ERROR unknown wifi subcommand; use: wifi | wifi set SSID PASSWORD | wifi clear | wifi txpower <2-20|auto> | wifi bssid <mac|auto> | wifi ip <ip|dhcp>");
            return;
        }
        int8_t qdbm = 0;
        const bool havePwr = (esp_wifi_get_max_tx_power(&qdbm) == ESP_OK);
        out.printf("Wi-Fi SSID: %s; BSSID: %s (%s); RSSI: %d dBm; IP (%s): %s\n",
                   wifiSsid.length() ? wifiSsid.c_str() : "(not set)",
                   WiFi.status() == WL_CONNECTED ? WiFi.BSSIDstr().c_str() : "none",
                   wifiBssidPinned ? "pinned" : "auto",
                   WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0,
                   wifiStaticIp ? "static" : "DHCP",
                   WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString().c_str() : "none");
        if (havePwr) {
            out.printf("Wi-Fi max TX power: %d.%02d dBm (%s; raw=%d quarter-dBm).\n",
                       qdbm / 4, (qdbm % 4) * 25,
                       wifiTxPowerAuto ? "auto" : "manual, saved", qdbm);
        }
        return;
    } else if (!strcmp(command, "tci")) {
        if (arg && !strcmp(arg, "name")) {
            String name = extra ? originalLine.substring(extra - line) : String();
            name.trim();
            if (!arg2 || strlen(arg2) != 1 || arg2[0] < '1' || arg2[0] > '3' || !validRigName(name)) {
                out.println("ERROR usage: tci name NUMBER NAME (1-10 printable ASCII characters, no '|')");
                return;
            }
            const uint8_t slot = arg2[0] - '1';
            if (!tciTargets[slot].port) {
                out.println("ERROR no TCI server saved in that slot");
                return;
            }
            TciTarget next[kTciTargets];
            for (uint8_t i = 0; i < kTciTargets; ++i) next[i] = tciTargets[i];
            next[slot].name = name;
            if (!saveTciHistory(next)) {
                out.println("ERROR could not save rig name to flash");
                return;
            }
            tciTargets[slot].name = name;
            out.println("OK rig name saved");
        } else if (extra) {
            out.println("ERROR usage: tci [HOST PORT|list|1-3] or tci name NUMBER NAME");
            return;
        } else if (arg && !arg2 && strcmp(arg, "list")) {
            if (strlen(arg) != 1 || arg[0] < '1' || arg[0] > '3') {
                out.println("ERROR usage: tci [HOST PORT|list|1-3]");
                return;
            }
            const auto target = tciTargets[arg[0] - '1'];
            if (!target.port) {
                out.println("ERROR no TCI server saved in that slot");
                return;
            }
            if (!activateTciTarget(target.host, target.port, out)) return;
        } else if (arg && arg2) {
            char* end = nullptr;
            const long port = arg2 ? strtol(arg2, &end, 10) : 0;
            if (!arg2 || *end || port < 1 || port > 65535 || !validHost(arg)) {
                out.println("ERROR usage: tci HOST PORT");
                return;
            }
            if (!activateTciTarget(String(arg), static_cast<uint16_t>(port), out)) return;
        }
        out.printf("TCI target %s %s\n", tciConfigured ? tciRigName(0) : "",
                   tciConfigured ? tci.getAddress().c_str() : "(not set)");
        for (uint8_t i = 0; i < kTciTargets; ++i) {
            if (tciTargets[i].port)
                out.printf("  %u: %s %s:%u%s\n", i + 1,
                           tciRigName(i),
                           tciTargets[i].host.c_str(), tciTargets[i].port,
                           i == 0 ? " (active)" : "");
            else out.printf("  %u: (empty)\n", i + 1);
        }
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
        if (arg && !strcmp(arg, "scan") && arg2 && !strcmp(arg2, "list")) {
            if (gpa100ble::scanning()) out.println("BLE scan still in progress; try 'amp scan list' in a few seconds");
            else gpa100ble::printScan(out);
            return;
        }
        if (arg && !strcmp(arg, "scan") && !arg2) {
            if (gpa100ble::scanning()) {
                out.println("BLE scan already in progress; run 'amp scan list' when done");
                return;
            }
            gpa100ble::requestScan(8);
            out.println("OK BLE scan started (8 s, non-blocking); run 'amp scan list' when complete");
            return;
        }
        if (arg && !strcmp(arg, "addr") && arg2) {
            char* end = nullptr;
            const unsigned long number = strtoul(arg2, &end, 10);
            const bool ok = !*end ? gpa100ble::selectScan(number) : gpa100ble::setAddress(arg2);
            if (!ok) {
                out.println("ERROR usage: amp addr NUMBER (from amp scan) | amp addr AA:BB:CC:DD:EE:FF");
                return;
            }
            out.println(saveAmpAddress() ? "OK saved; reconnecting" : "WARNING could not save to flash");
        }
        if (arg && !strcmp(arg, "addr")) {
            out.printf("GPA-100 BLE target %s type=%u\n", gpa100ble::address(), gpa100ble::addressType());
            return;
        }
        if (arg && !strcmp(arg, "probe") && !arg2) {
            out.println(gpa100ble::startProbe() ? "probing; watch for GPA-100 BLE RX frames other than 1C 00 / 03"
                                                : "ERROR not connected or already probing");
            return;
        }
        if (arg && !strcmp(arg, "civ") && arg2) {
            // Hex command body without framing, e.g. "1C0100" sends FE FE E0 A4 1C 00 FD.
            uint8_t body[16];
            size_t n = 0;
            const size_t chars = strlen(arg2);
            bool valid = chars && chars % 2 == 0 && chars / 2 <= sizeof(body);
            for (size_t i = 0; valid && i < chars; i += 2) {
                char pair[3] = {arg2[i], arg2[i + 1], 0};
                char* end = nullptr;
                body[n++] = static_cast<uint8_t>(strtoul(pair, &end, 16));
                valid = !*end;
            }
            out.println(valid && gpa100ble::sendCiv(body, n) ? "OK queued" : "ERROR usage: amp civ HEXBYTES (connected, max 16 bytes)");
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
        } else if (arg && !strcmp(arg, "pttmode") &&
                   !(arg2 && (!strcmp(arg2, "off") || !strcmp(arg2, "on") || !strcmp(arg2, "vhf") || !strcmp(arg2, "hf")))) {
            out.println("ERROR usage: amp pttmode off|on|vhf|hf");
            return;
        } else if (arg && !strcmp(arg, "pttmode")) {
            const uint8_t mode = !strcmp(arg2, "off")  ? gpa100ble::PttMode::Off
                                 : !strcmp(arg2, "on") ? gpa100ble::PttMode::On
                                 : !strcmp(arg2, "vhf") ? gpa100ble::PttMode::VhfOnly
                                                        : gpa100ble::PttMode::HfOnly;
            gpa100ble::setPttMode(mode);
            if (!saveAmpPttMode(mode)) out.println("WARNING could not save to flash");
        } else if (arg && !strcmp(arg, "debug") && arg2 && (!strcmp(arg2, "on") || !strcmp(arg2, "off"))) {
            gpa100ble::setCivDebug(!strcmp(arg2, "on"));
        } else if (arg && !strcmp(arg, "ptt") && arg2 && !strcmp(arg2, "reset")) {
            gpa100ble::resetPttStats();
        } else if (arg) {
            out.println("ERROR usage: amp [freq HZ | pttmode off|on|vhf|hf | ptt reset | probe | civ HEX | debug on|off | scan | addr [NUMBER|AA:BB:CC:DD:EE:FF]]");
            return;
        }
        out.printf("GPA-100 BLE connected=%u ready=%u frequency=%llu Hz\n", gpa100ble::connected(),
                   gpa100ble::ready(), static_cast<unsigned long long>(gpa100ble::frequency()));
        gpa100ble::printStats(out);
#else
        out.println("GPA-100 BLE disabled (set GPA100_BLE_ENABLED 1)");
#endif
        return;
    } else if ((!strcmp(command, "tuner") || !strcmp(command, "rt11")) && !arg2) {
        if (arg && (!strcmp(arg, "enable") || !strcmp(arg, "disable"))) {
            const bool enable = !strcmp(arg, "enable");
#if TUNER_HW_ENABLED
            if (enable && !tuneEnabled) tunerBegin();
            if (!enable) {
                tuner.abort();
                tunerSimTune = tunerBench = false;
                tunerDrive(TUNER_PIN_TUNE, false);
                tunerDrive(TUNER_PIN_BYPASS, false);
            }
#else
            if (enable) {
                out.println("ERROR tuner hardware not built in (TUNER_HW_ENABLED 0)");
                return;
            }
#endif
            tuneEnabled = enable;
            if (!saveTuneEnabled(enable)) out.println("WARNING could not save to flash");
        } else if (arg && !tuneEnabled) {
            out.println("ERROR tune feature is disabled: use 'tuner enable'");
            return;
        }
        out.printf("Tune feature %s\n", tuneEnabled ? "enabled" : "disabled");
#if TUNER_HW_ENABLED
        if (arg && (!strcmp(arg, "enable") || !strcmp(arg, "disable"))) {
            // handled above
        } else if (arg && !strcmp(arg, "tune")) {
            // Bench use: requires RF from the radio's own tune carrier.
            if (tuner.requestTune(millis())) tunerBench = true;
            else out.println("ERROR link busy");
        } else if (arg && !strcmp(arg, "bypass")) {
            if (!tuner.requestBypass(millis())) out.println("ERROR link busy");
        } else if (arg && !strcmp(arg, "abort")) {
            tuner.abort();
            tunerSimTune = tunerBench = false;
        } else if (arg) {
            out.println("ERROR usage: tuner [enable|disable|tune|bypass|abort]");
            return;
        }
        out.printf("Tuner link state=%s swr=%s tune_led=%u swr_led=%u\n",
                   TunerLink::stateName(tuner.state()), TunerLink::swrName(tuner.swr()),
                   tunerLedOn(TUNER_PIN_TUNE_LED), tunerLedOn(TUNER_PIN_SWR_LED));
#else
        out.println("Tuner hardware disabled (build with TUNER_HW_ENABLED=1)");
#endif
        return;
    } else if (!arg && !strcmp(command, "reset")) {
        accepted = sim.resetFault();
    } else if (!arg && !strcmp(command, "ledtest")) {
#if LEDS_ENABLED
        ledTestActive = true;
        ledTestIndex = 0;
        ledTestNextMs = 0;
        out.println("OK ledtest started (non-blocking)");
#else
        out.println("ERROR no status LEDs in this build");
#endif
        return;
    }
    out.println(accepted ? "OK simulated" : "ERROR invalid command or state");
    showStatus(out);
}

static bool inSecretArg(const char* data, size_t len) {
    auto countSpaces = [](const char* s, size_t n) {
        size_t spaces = 0;
        for (size_t i = 0; i < n; ++i) {
            if (s[i] == ' ') ++spaces;
        }
        return spaces;
    };
    if (len >= 6 && !strncmp(data, "login ", 6)) return true;
    if (len >= 9 && !strncmp(data, "wifi set ", 9) && countSpaces(data, len) >= 3) return true;
    if (len >= 9 && !strncmp(data, "web auth ", 9) && countSpaces(data, len) >= 3) return true;
    return false;
}

static void readLines(Stream& input, Print& output, LineBuffer& line) {
    const bool isSerial = (&output == &Serial);
    static bool skipLf = false;
    while (input.available()) {
        const char c = static_cast<char>(input.read());
        if (isSerial && skipLf) {
            skipLf = false;
            if (c == '\n') continue;
        }
        if (c == '\r' || c == '\n') {
            if (isSerial) {
                skipLf = (c == '\r');
                output.print("\n");
            } else if (c == '\r') {
                continue;
            }
            if (line.overflow) {
                output.println("ERROR line too long");
            } else if (line.length > 0) {
                line.data[line.length] = '\0';
                handleLine(line.data, output);
            }
            memset(line.data, 0, sizeof(line.data));
            line.length = 0;
            line.overflow = false;
            if (isSerial) output.print("> ");
        } else if ((c == '\b' || c == 127) && isSerial) {
            if (line.length > 0) {
                const bool wasSecret = inSecretArg(line.data, line.length - 1);
                --line.length;
                if (!wasSecret) output.print("\b \b");
            }
        } else if (c >= 32 && c <= 126 && !line.overflow) {
            if (line.length + 1 < sizeof(line.data)) {
                const bool secret = inSecretArg(line.data, line.length);
                line.data[line.length++] = c;
                if (isSerial && !secret) output.write(static_cast<uint8_t>(c));
            } else {
                line.overflow = true;
            }
        }
    }
}

static void updateLeds() {
#if DISPLAY_ENABLED
    statusdisplay::Info info{};
    info.wifiUp = WiFi.status() == WL_CONNECTED;
    info.tciUp = tci.isConnected();
    info.tx = trxKeyed;
    info.tune = tuneKeyed;
    info.fault = sim.fault();
    info.rssi = info.wifiUp ? WiFi.RSSI() : 0;
    static String ipText;
    ipText = info.wifiUp ? WiFi.localIP().toString() : String();
    info.ip = ipText.c_str();
    info.brightness = ledDuty;
#if GPA100_BLE_ENABLED
    info.bleEnabled = true;
    info.bleUp = gpa100ble::connected();
    info.freqHz = gpa100ble::frequency();
    info.ampPttBlocked = gpa100ble::pttBlockedAtFrequency();
    info.ampPttMode = gpa100ble::pttModeName(gpa100ble::getPttMode());
    gpa100ble::PttDelays delays{};
    gpa100ble::pttDelays(delays);
    info.keyDownMaxUs = delays.keyDownMaxUs;
    info.keyUpMaxUs = delays.keyUpMaxUs;
    info.keyDownCount = delays.keyDownCount;
    info.keyUpCount = delays.keyUpCount;
#else
    info.freqHz = antennaFrequencyHz;
#endif
    const String wifiReason = info.wifiUp ? String() : wifiOfflineReason();
    info.wifiReason = wifiReason.c_str();
    for (uint8_t i = 0; i < kTciTargets; ++i) {
        info.tciHosts[i] = tciTargets[i].host.c_str();
        info.tciNames[i] = tciRigName(i);
        info.tciPorts[i] = tciTargets[i].port;
    }
    const uint8_t selected = statusdisplay::update(info);
    if (selected) {
        const auto target = tciTargets[selected - 1];
        statusdisplay::selectionStarted(activateTciTarget(target.host, target.port, Serial));
    }
#endif
#if LEDS_ENABLED
    if (ledTestActive) {
        const uint32_t nowMs = millis();
        if (ledTestNextMs == 0 || static_cast<int32_t>(nowMs - ledTestNextMs) >= 0) {
            if (ledTestIndex >= LED_COUNT) {
                ledTestActive = false;
                Serial.println("OK ledtest done");
            } else {
                for (size_t j = 0; j < LED_COUNT; ++j) ledcWrite(j, j == ledTestIndex ? ledDuty : 0);
                Serial.printf("LED %u GPIO %u\n", static_cast<unsigned>(ledTestIndex + 1), LED_PINS[ledTestIndex]);
                ++ledTestIndex;
                ledTestNextMs = nowMs + 1500;
                return;
            }
        } else {
            return;
        }
    }
    // With the tuner hardware enabled the 10G LED mirrors the tuner's 1.5 SWR LED line.
#if TUNER_HW_ENABLED
    const bool tunerSwrLed = tuneEnabled ? tunerLedOn(TUNER_PIN_SWR_LED) : sim.rfPresent();
#else
    const bool tunerSwrLed = sim.rfPresent();
#endif
    // Green power LED doubles as a link indicator while the tuner is not controlling PTT:
    // solid = TCI and amplifier BLE both up, slow blink = TCI only, fast blink = BLE only, off = neither.
    const bool tciUp = tci.isConnected();
#if GPA100_BLE_ENABLED
    const bool bleUp = gpa100ble::connected();
#else
    const bool bleUp = true;
#endif
    const uint32_t blinkPhase = millis();
    const bool linkLed = tciUp && bleUp ? true : tciUp ? (blinkPhase / 500) % 2 == 0 :
                         bleUp ? (blinkPhase / 125) % 2 == 0 : false;
    // Red LED: solid while TCI is transmitting or tuning, flashing on a simulator fault (fault wins).
    const bool txLed = sim.fault() ? (blinkPhase / 250) % 2 == 0 : trxKeyed || tuneKeyed;
    const bool leds[LED_COUNT] = {
        sim.ampPath(), sim.ampPath(), false, false,
        sim.tuning(), tunerSwrLed, sim.controlledPtt() || linkLed, txLed
    };
    for (size_t i = 0; i < LED_COUNT; ++i) {
        // The prototype's green power LED is deliberately dimmer.
        const uint8_t dimmer = ledDuty ? (ledDuty / 3 ? ledDuty / 3 : 1) : 0;
        ledcWrite(i, leds[i] ? (i == 6 ? dimmer : ledDuty) : 0);
    }
#endif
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

static void appendUnsigned(String& text, uint64_t value) {
    char number[24];
    snprintf(number, sizeof(number), "%llu", static_cast<unsigned long long>(value));
    text += number;
}

static String antennaConfigJson() {
    String json;
    json.reserve(128 + antennaConfig.count * 96);
    json = "{\"mode\":\"";
    json += antennaConfig.mode == antenna_switch::Mode::Parallel ? "parallel" : "encoded";
    json += "\",\"bandLineCount\":";
    json += String(antennaConfig.bandLineCount);
    json += ",\"ptt\":";
    json += antennaPttActive ? "true" : "false";
    json += ",\"polarities\":[";
    for (size_t i = 0; i < antenna_switch::kOutputLineCount; ++i) {
        if (i) json += ',';
        json += antennaConfig.activeHigh[i] ? "true" : "false";
    }
    json += "],\"bands\":[";
    for (size_t i = 0; i < antennaConfig.count; ++i) {
        const antenna_switch::Band& band = antennaConfig.bands[i];
        if (i) json += ',';
        json += "{\"name\":\"";
        json += band.name;
        json += "\",\"lowHz\":";
        appendUnsigned(json, band.lowHz);
        json += ",\"highHz\":";
        appendUnsigned(json, band.highHz);
        json += ",\"output\":";
        json += String(band.output);
        json += '}';
    }
    json += "]}";
    return json;
}

static bool parseUnsignedText(const String& text, uint64_t& value, int base = 10) {
    if (!text.length() || text[0] == '-' || text[0] == '+') return false;
    char* end = nullptr;
    errno = 0;
    const unsigned long long parsed = strtoull(text.c_str(), &end, base);
    if (errno == ERANGE || end == text.c_str() || *end) return false;
    value = static_cast<uint64_t>(parsed);
    return true;
}

static bool parseAntennaConfigBody(const String& body, antenna_switch::Config& config) {
    if (!body.length() || body.length() > 4096) return false;
    config = {};
    config.version = antenna_switch::kConfigVersion;
    config.mode = antenna_switch::Mode::Parallel;
    config.bandLineCount = ANTENNA_SWITCH_BAND_LINE_COUNT;
    bool modeSeen = false;
    bool polaritySeen[antenna_switch::kOutputLineCount] = {};
    size_t start = 0;
    while (start < body.length()) {
        size_t end = body.indexOf('\n', start);
        if (end == static_cast<size_t>(-1)) end = body.length();
        String line = body.substring(start, end);
        line.trim();
        start = end + 1;
        if (!line.length()) continue;
        if (line.startsWith("mode=")) {
            if (modeSeen) return false;
            const String mode = line.substring(5);
            if (mode == "parallel") config.mode = antenna_switch::Mode::Parallel;
            else if (mode == "encoded") config.mode = antenna_switch::Mode::Encoded4Bit;
            else return false;
            modeSeen = true;
        } else if (line.startsWith("polarity")) {
            if (line.length() < 11 || line[8] < '0' ||
                line[8] >= '0' + antenna_switch::kOutputLineCount || line[9] != '=') {
                return false;
            }
            const size_t index = static_cast<size_t>(line[8] - '0');
            if (polaritySeen[index]) return false;
            const String polarity = line.substring(10);
            if (polarity == "1") config.activeHigh[index] = 1;
            else if (polarity == "0") config.activeHigh[index] = 0;
            else return false;
            polaritySeen[index] = true;
        } else if (line.startsWith("band=")) {
            if (config.count >= antenna_switch::kMaxBands) return false;
            String fields[4];
            size_t fieldStart = 5;
            for (size_t field = 0; field < 3; ++field) {
                const size_t separator = line.indexOf('|', fieldStart);
                if (separator == static_cast<size_t>(-1)) return false;
                fields[field] = line.substring(fieldStart, separator);
                fieldStart = separator + 1;
            }
            if (line.indexOf('|', fieldStart) != static_cast<size_t>(-1)) return false;
            fields[3] = line.substring(fieldStart);
            antenna_switch::Band& band = config.bands[config.count];
            if (fields[0].length() >= sizeof(band.name) ||
                !parseUnsignedText(fields[1], band.lowHz) ||
                !parseUnsignedText(fields[2], band.highHz)) {
                return false;
            }
            strlcpy(band.name, fields[0].c_str(), sizeof(band.name));
            const bool hex = fields[3].startsWith("0x") || fields[3].startsWith("0X");
            uint64_t output = 0;
            if (!parseUnsignedText(fields[3], output, hex ? 16 : 10) || output > 255) {
                return false;
            }
            band.output = static_cast<uint8_t>(output);
            ++config.count;
        } else {
            return false;
        }
    }
    if (!modeSeen) return false;
    for (bool seen : polaritySeen) {
        if (!seen) return false;
    }
    return antenna_switch::validConfig(config);
}

static const char kWebPage[] PROGMEM = R"html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>TCI-BLE-CI-V-Bridge</title>
<style>
body{font-family:system-ui,sans-serif;max-width:56em;margin:1em auto;padding:0 1em;color:#1b1f23;background:#fafafa}
h1{margin:.2em 0 .1em}
h2{margin:1.1em 0 .4em;font-size:1.1em;border-bottom:1px solid #ddd;padding-bottom:.2em}
.note{color:#555;font-size:.9em;margin:.2em 0 .8em}
.nav{display:flex;gap:.5em;flex-wrap:wrap;margin:.6em 0 1em}
.nav a{text-decoration:none;padding:.35em .75em;border:1px solid #bbb;border-radius:4px;background:#fff;color:#1b1f23;font-size:.9em}
.nav a:hover{background:#e8e8e8}
.nav a.active{background:#1b1f23;color:#fff;border-color:#1b1f23}
pre{background:#111;color:#e6edf3;padding:.75em;border-radius:6px;white-space:pre-wrap;overflow-x:auto;font-size:.9em}
.row{display:flex;gap:.4em;flex-wrap:wrap;align-items:center;margin:.4em 0}
input{padding:.35em .5em;border:1px solid #bbb;border-radius:4px;flex:1;min-width:14em}
button{padding:.38em .7em;border:1px solid #888;border-radius:4px;background:#f0f0f0;cursor:pointer}
button:hover{background:#e2e2e2}
</style>
</head>
<body>
<h1>TCI-BLE-CI-V-Bridge</h1>
<p class="note">ESP32-S3 TCI-to-GPA-100 BLE (CI-V) &amp; Antenna Switch Bridge — HTTP Basic login enabled.</p>
<nav class="nav">
  <a href="/" class="active">Status</a>
  <a href="/control">Controls (all commands)</a>
  <a href="/antenna">Antenna switch settings</a>
</nav>
<h2>Status <button type="button" onclick="st()">Refresh</button></h2>
<pre id=s>Loading...</pre>
<h2>Console Command</h2>
<div class="row">
  <button type="button" onclick="run('status')">Status</button>
  <button type="button" onclick="run('wifi')">Wi-Fi</button>
  <button type="button" onclick="run('tci')">TCI</button>
  <button type="button" onclick="run('amp')">Amp</button>
  <button type="button" onclick="run('antenna')">Antenna</button>
  <button type="button" onclick="run('atr')">ATR-1000</button>
  <button type="button" onclick="run('tuner')">Tuner</button>
  <button type="button" onclick="run('log')">Log Level</button>
  <button type="button" onclick="run('help')">Help</button>
</div>
<form id=f class="row"><input id=c autofocus placeholder="help | status | tci | amp | antenna"> <button type="submit">Send</button></form>
<pre id=o></pre>
<script>
async function st(){try{s.textContent=await(await fetch('/status')).text()}catch(e){s.textContent='No response'}}
async function run(cmd){
  const t=(cmd||'').trim();if(!t)return;
  o.textContent='> '+t+'\n...';
  try{o.textContent='> '+t+'\n'+await(await fetch('/cmd',{method:'POST',body:new URLSearchParams({c:t})})).text()}
  catch(e){o.textContent='> '+t+'\nRequest failed.'}
  st();
}
f.onsubmit=e=>{e.preventDefault();const v=c.value;c.value='';run(v)};
st();setInterval(st,3000);
</script>
</body>
</html>)html";

static const char kAntennaPage[] PROGMEM = R"html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Antenna switch - TCI-BLE-CI-V-Bridge</title>
<style>
body{font-family:system-ui,sans-serif;max-width:68em;margin:1em auto;padding:0 1em;color:#1b1f23;background:#fafafa}
h1{margin:.2em 0 .1em}
h2{margin:1.1em 0 .4em;font-size:1.1em;border-bottom:1px solid #ddd;padding-bottom:.2em}
.note{color:#555;font-size:.9em;margin:.2em 0 .8em}
.nav{display:flex;gap:.5em;flex-wrap:wrap;margin:.6em 0 1em}
.nav a{text-decoration:none;padding:.35em .75em;border:1px solid #bbb;border-radius:4px;background:#fff;color:#1b1f23;font-size:.9em}
.nav a:hover{background:#e8e8e8}
.nav a.active{background:#1b1f23;color:#fff;border-color:#1b1f23}
.card{background:#fff;border:1px solid #ddd;border-radius:6px;padding:.75em;margin:.75em 0}
.row{display:flex;gap:.4em;flex-wrap:wrap;align-items:center;margin:.5em 0}
table{border-collapse:collapse;width:100%;margin:.6em 0;background:#fff}
th,td{border:1px solid #ddd;padding:.4em .5em;text-align:left}
th{background:#f0f0f0;font-weight:600}
input,select{padding:.32em .45em;border:1px solid #bbb;border-radius:4px}
input{max-width:12em}input[type=number]{width:11em}
button{padding:.38em .7em;border:1px solid #888;border-radius:4px;background:#f0f0f0;cursor:pointer}
button:hover{background:#e2e2e2}
pre{background:#111;color:#e6edf3;padding:.75em;border-radius:6px;white-space:pre-wrap;overflow-x:auto;font-size:.9em;min-height:1.5em}
</style>
</head>
<body>
<h1>Antenna switch settings</h1>
<nav class="nav">
  <a href="/">Status</a>
  <a href="/control">Controls (all commands)</a>
  <a href="/antenna" class="active">Antenna switch settings</a>
</nav>
<p class="note">Frequencies are in MHz. Bounds are low-inclusive and high-exclusive. Unmatched
frequencies deactivate the band outputs. Custom ranges support transverters up to 122 GHz.
The dedicated PTT output follows TCI state regardless of frequency; band outputs remain selected in receive.</p>
<form id=form>
<div class="card">
<label><strong>Output mode:</strong>
<select id=mode><option value=parallel>Parallel (one active line)</option>
<option value=encoded>Encoded 4-bit (0-15)</option></select></label>
<table><thead><tr><th>Band</th><th>Low (MHz)</th><th>High (MHz, exclusive)</th>
<th id=outputHeading>Output (1-5)</th><th></th></tr></thead><tbody id=rows></tbody></table>
<div class="row">
  <button type=button id=add>Add band</button>
  <button type=submit>Save settings</button>
</div>
</div>
<div class="card">
<h2>GPIO line polarity</h2>
<table><thead><tr><th>Line</th><th>Signal</th><th>Polarity</th></tr></thead><tbody>
<tr><td>1</td><td>Parallel output 1 / encoded bit 0</td><td><select id=polarity0><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
<tr><td>2</td><td>Parallel output 2 / encoded bit 1</td><td><select id=polarity1><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
<tr><td>3</td><td>Parallel output 3 / encoded bit 2</td><td><select id=polarity2><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
<tr><td>4</td><td>Parallel output 4 / encoded bit 3</td><td><select id=polarity3><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
<tr><td>5</td><td>Parallel output 5 / unused in encoded mode</td><td><select id=polarity4><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
<tr id=line6Row><td>6</td><td id=line6Signal>Optional sixth band output / unused in encoded mode</td><td><select id=polarity5><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
<tr><td><span id=pttLineNumber>6</span></td><td>PTT only</td><td><select id=polarity6><option value=1>Active high</option><option value=0>Active low</option></select></td></tr>
</tbody></table>
</div>
</form>
<pre id=message></pre>
<script>
const rows=document.getElementById('rows'),message=document.getElementById('message');
const mode=document.getElementById('mode');
let bandLineCount=5;
function addBand(b={name:'',lowHz:0,highHz:0,output:1}){
 if(rows.children.length>=32){message.textContent='Maximum of 32 bands';return}
 const tr=document.createElement('tr');
 const fields=[
  ['text',b.name,15,'Band name'],
  ['number',(b.lowHz/1e6).toFixed(6),null,'Low MHz'],
  ['number',(b.highHz/1e6).toFixed(6),null,'High MHz'],
  ['text',String(b.output),8,'1-'+bandLineCount+' or 0-15 / 0x...']
 ];
 for(const [type,value,max,placeholder] of fields){
  const td=document.createElement('td'),input=document.createElement('input');
  input.type=type;input.value=value;input.placeholder=placeholder;
  if(type==='number'){input.step='0.000001'}
  if(max)input.maxLength=max;
  td.appendChild(input);tr.appendChild(td);
 }
 const td=document.createElement('td'),remove=document.createElement('button');
 remove.type='button';remove.textContent='Remove';
 remove.onclick=()=>tr.remove();td.appendChild(remove);tr.appendChild(td);rows.appendChild(tr);
}
function updateMode(){document.getElementById('outputHeading').textContent=
 mode.value==='parallel'?'Output (1-'+bandLineCount+')':'4-bit pattern (0-15 or 0x...)'}
mode.onchange=updateMode;
document.getElementById('add').onclick=()=>addBand();
async function load(){
 const response=await fetch('/antenna/config');
 if(!response.ok)throw new Error(await response.text());
 const config=await response.json();mode.value=config.mode;
 bandLineCount=config.bandLineCount;
 document.getElementById('line6Row').hidden=bandLineCount<6;
 document.getElementById('pttLineNumber').textContent=String(bandLineCount+1);
 document.getElementById('line6Signal').textContent=bandLineCount>=6?
  'Parallel output 6 / unused in encoded mode':'Unused (no sixth band GPIO assigned)';
 config.polarities.forEach((activeHigh,i)=>
  document.getElementById('polarity'+i).value=activeHigh?'1':'0');
 config.bands.forEach(addBand);updateMode();
}
document.getElementById('form').onsubmit=async event=>{
 event.preventDefault();message.textContent='Saving...';
 const lines=['mode='+mode.value];
 for(let i=0;i<7;i++)lines.push('polarity'+i+'='+document.getElementById('polarity'+i).value);
 for(const tr of rows.children){
  const [name,low,high,output]=Array.from(tr.querySelectorAll('input')).map(i=>i.value.trim());
  if(!name||!Number.isFinite(Number(low))||!Number.isFinite(Number(high))){
   message.textContent='Each band needs a name and numeric frequency limits';return;
  }
  const lowHz=Math.round(Number(low)*1e6),highHz=Math.round(Number(high)*1e6);
  lines.push('band='+name+'|'+lowHz+'|'+highHz+'|'+output);
 }
 try{
  const response=await fetch('/antenna/save',{method:'POST',
   headers:{'Content-Type':'text/plain'},body:lines.join('\n')});
  message.textContent=await response.text();
 }catch(error){message.textContent='Save failed: '+error}
};
load().catch(error=>message.textContent='Could not load settings: '+error);
</script>
</body>
</html>)html";

static const char kControlPage[] PROGMEM = R"html(<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Controls - TCI-BLE-CI-V-Bridge</title>
<style>
body{font-family:system-ui,sans-serif;max-width:60em;margin:1em auto;padding:0 1em;color:#1b1f23;background:#fafafa}
h1{margin:.2em 0 .1em}
h2{margin:1.1em 0 .4em;font-size:1.1em;border-bottom:1px solid #ddd;padding-bottom:.2em}
.nav{display:flex;gap:.5em;flex-wrap:wrap;margin:.6em 0 1em}
.nav a{text-decoration:none;padding:.35em .75em;border:1px solid #bbb;border-radius:4px;background:#fff;color:#1b1f23;font-size:.9em}
.nav a:hover{background:#e8e8e8}
.nav a.active{background:#1b1f23;color:#fff;border-color:#1b1f23}
fieldset{background:#fff;border:1px solid #ddd;border-radius:6px;padding:.6em .8em;margin:.8em 0}
legend{font-weight:600;padding:0 .35em}
form{margin:.35em 0;display:flex;flex-wrap:wrap;gap:.4em;align-items:center;padding:.25em .4em;border-radius:4px}
form span{color:#555;flex:1 1 14em;font-size:.92em}
input{width:9em;padding:.32em .45em;border:1px solid #bbb;border-radius:4px}
button{padding:.38em .75em;border:1px solid #888;border-radius:4px;background:#f0f0f0;cursor:pointer}
button:hover{background:#e2e2e2}
pre{background:#111;color:#e6edf3;padding:.75em;border-radius:6px;white-space:pre-wrap;overflow-x:auto;position:sticky;bottom:0;border:1px solid #333;min-height:3em;font-size:.9em}
</style>
</head>
<body>
<h1>Controls</h1>
<nav class="nav">
  <a href="/">Status</a>
  <a href="/control" class="active">Controls (all commands)</a>
  <a href="/antenna">Antenna switch settings</a>
</nav>
<div id=groups></div>
<h2>Last reply</h2><pre id=out>(none)</pre>
<script>
// [button label, command template ({} = a field), description, field placeholders, confirm?]
const G=[
['Status',[
 ['status','status','Simulator and LED state'],
 ['antenna','antenna','Frequency to antenna output selection'],
 ['help','help','Console help text']]],
['TCI server',[
 ['Show recent','tci list','Last 3 unique host:port combinations, numbered 1-3; slot 1 is active'],
 ['Select','tci {}','Select a number from Show recent; saved and moved to slot 1',['1-3']],
 ['Name rig','tci name {} {}','Name a saved slot without reconnecting (max 10 characters; spaces allowed)',['1-3','rig name']],
 ['Set','tci {} {}','Host and port, saved to flash',['host','port']]]],
['Wi-Fi',[
 ['Status','wifi','Show SSID, BSSID, RSSI, IP mode, and TX power'],
 ['TX power dBm','wifi txpower {}','Pin/save max Wi-Fi TX power (2-20 dBm)',['2-20']],
 ['TX power auto','wifi txpower auto','Enable automatic backoff (20->14->11->8 dBm)'],
 ['Pin BSSID','wifi bssid {}','Pin/save AP BSSID (aa:bb:cc:dd:ee:ff), reconnects live',['aa:bb:cc:dd:ee:ff']],
 ['BSSID auto','wifi bssid auto','Clear pinned BSSID, reconnects live'],
 ['Static IP','wifi ip {}','Set/save static IPv4 (inherits mask/gw), reconnects live',['192.168.x.y']],
 ['DHCP','wifi ip dhcp','Switch back to DHCP, reconnects live']]],
['GPA-100 amplifier',[
 ['Status','amp','Link status, PTT delay statistics and poll counters'],
 ['Reset delay stats','amp ptt reset','Clear the PTT delay statistics'],
 ['PTT off','amp pttmode off','Never send CI-V PTT to the amp over BLE; GPIO PTT is not affected (saved)'],
 ['PTT on','amp pttmode on','Send BLE CI-V PTT on every frequency (saved)'],
 ['PTT VHF only','amp pttmode vhf','Send BLE CI-V PTT only at or above 50 MHz; GPIO PTT is not affected (saved)'],
 ['PTT HF only','amp pttmode hf','DEFAULT. Send BLE CI-V PTT only below 50 MHz; GPIO PTT is not affected (saved)'],
 ['Send frequency','amp freq {}','Test frequency in Hz',['Hz']],
 ['Scan BLE','amp scan','Start 8 s non-blocking BLE scan; then click Scan results'],
 ['Scan results','amp scan list','Show numbered BLE devices from the last scan (* = looks like a GPA-100)'],
 ['Show amp address','amp addr','Current BLE address the bridge connects to'],
 ['Select amp','amp addr {}','Number from the last scan, or an address AA:BB:CC:DD:EE:FF; saved, reconnects',['number or address']],
 ['Probe','amp probe','Send read-only CI-V queries; replies appear in the serial log'],
 ['CI-V debug on','amp debug on','Log every received CI-V frame to the serial log (not saved)'],
 ['CI-V debug off','amp debug off','DEFAULT. Do not log received CI-V frames'],
 ['Send CI-V','amp civ {}','Hex command bytes, e.g. 1C0100. Can change amp state',['hex'],true]]],
['Tuner',[
 ['Status','tuner','Tune feature and tuner link state'],
 ['Enable','tuner enable','Enable the tune feature (saved)'],
 ['Disable','tuner disable','DEFAULT. Disable the tune feature (saved)'],
 ['Tune','tuner tune','Bench tune; needs RF from the radio'],
 ['Bypass','tuner bypass','Bench bypass'],
 ['Abort','tuner abort','Abort a tune']]],
['ATR-1000 decoder',[
 ['Status','atr','Decoder, memory confirmation and forward-power status'],
 ['Set host','atr host {}','Tuner IP address or host; set while decoder is disabled',['host']],
 ['Enable','atr enable','Enable selected ATR mode and bridge PTT gate (saved)'],
 ['Disable','atr disable','DEFAULT. Disable ATR following and PTT gate (saved)'],
 ['Memory mode','atr mode memory','Recall matching memories and use automatic bypass (saved; disable decoder first)'],
 ['Frequency-only mode','atr mode frequency','No memory recalls or automatic bypass; PTT depends only on frequency and band (saved; disable decoder first)',[],true],
 ['Clear bypass recovery','atr clear-bypass','Forget saved bypass recovery; decoder must be disabled and tuner is not changed',[],true]]],
['Simulator',[
 ['Power on','power on','Simulated RT-11 power on'],
 ['Power off','power off','Simulated RT-11 power off'],
 ['PTT on','ptt on','Simulated PTT'],
 ['PTT off','ptt off','Simulated PTT release'],
 ['RF readings','rf {} {}','Forward and reflected power',['fwd','rev']],
 ['Tune','tune','Start a simulated tune'],
 ['Done ok','done ok','Finish the tune successfully'],
 ['Done fail','done fail','Finish the tune with a failure'],
 ['Reset fault','reset','Clear a simulator fault']]],
['LEDs',[
 ['Show dim','dim','Current LED / LCD backlight brightness'],
 ['Set dim','dim {}','Brightness 0-255, saved (default 19 LEDs, 128 AtomS3 LCD)',['0-255']],
 ['LED test','ledtest','Light each LED in turn (about 12 s, prototype only)']]]];
const groups=document.getElementById('groups'),out=document.getElementById('out');
// Rows whose option is active when the /status text matches.
const ACT={'amp pttmode off':/pttmode=off/,'amp pttmode on':/pttmode=on/,'amp pttmode vhf':/pttmode=vhf/,'amp pttmode hf':/pttmode=hf/,
 'tuner enable':/Tune feature enabled/,'tuner disable':/Tune feature disabled/,
 'atr enable':/ATR-1000 decoder=enabled/,'atr disable':/ATR-1000 decoder=disabled/,
 'atr mode memory':/mode=memory\b/,'atr mode frequency':/mode=frequency-only\b/,
 'amp debug on':/civdebug=on/,'amp debug off':/civdebug=off/};
const rows=[];
async function refresh(){
 let t;try{t=await(await fetch('/status')).text()}catch(e){return}
 for(const [f,tpl] of rows){
  const on=ACT[tpl]&&ACT[tpl].test(t);
  f.style.background=on?'#cfe8ff':'';
  f.title=on?'Active':'';
 }
 const m=/LED dim level (\d+)/.exec(t);
 if(m)for(const [f,tpl] of rows)if(tpl==='dim {}')f.lastChild.textContent='Brightness 0-255, saved (default 19 LEDs, 128 AtomS3 LCD, now '+m[1]+')';
}
for(const [title,items] of G){
 const fs=document.createElement('fieldset'),lg=document.createElement('legend');
 lg.textContent=title;fs.appendChild(lg);
 for(const [label,tpl,desc,fields=[],confirmFirst,secret] of items){
  const f=document.createElement('form'),b=document.createElement('button'),d=document.createElement('span');
  b.textContent=label;d.textContent=desc;if(desc.startsWith('DEFAULT.')){d.style.fontWeight='bold';d.style.color='#060'}f.appendChild(b);
  const inputs=fields.map(p=>{const i=document.createElement('input');
   i.placeholder=p;if(tpl==='tci name {} {}'&&p==='rig name')i.maxLength=10;
   if(secret)i.type='password';f.appendChild(i);return i});
  f.appendChild(d);
  f.onsubmit=async e=>{e.preventDefault();
   let c=tpl;
   for(const i of inputs){const v=i.value.trim();
    const rigName=tpl==='tci name {} {}'&&i.placeholder==='rig name';
    if(!v||(!rigName&&/\s/.test(v))){out.textContent='Fill in '+i.placeholder+(rigName?'':' (no spaces)');return}
    if(rigName&&(v.length>10||/[^\x20-\x7e]|\|/.test(v))){
     out.textContent='Rig name: 1-10 printable ASCII characters, no |';return}
    c=c.replace('{}',()=>v)}
   if(confirmFirst&&!confirm('Send "'+c+'"?'))return;
   out.textContent='$ '+(secret?tpl.split(' ')[0]+' ...':c)+'\n...';
   try{const r=await fetch('/cmd',{method:'POST',body:new URLSearchParams({c})});
    out.textContent='$ '+(secret?tpl.split(' ')[0]+' ...':c)+'\n'+await r.text()}
   catch(x){out.textContent='No response: '+x}
   if(secret)inputs.forEach(i=>i.value='');refresh()};
  rows.push([f,tpl]);
  fs.appendChild(f);
 }
 groups.appendChild(fs);
}
refresh();setInterval(refresh,3000);
</script>
</body>
</html>)html";

static void runCommand(const char* text, Print& out) {
    char line[128];
    strlcpy(line, text, sizeof(line));
    handleLine(line, out);
}

static bool webAuthorized() {
    if (!webAuth.configured) {
        web.send(403, "text/plain",
                 "Web UI locked: set username and password on the USB serial console using 'web auth USER PASSWORD'.\n");
        return false;
    }
    if (authRateLimited()) {
        web.send(429, "text/plain", "Too many failed login attempts; wait 1 second and retry.\n");
        return false;
    }
    const String hdr = web.header("Authorization");
    if (hdr.startsWith("Basic ")) {
        uint8_t decoded[120] = {};
        size_t outLen = 0;
        const char* b64 = hdr.c_str() + 6;
        if (mbedtls_base64_decode(decoded, sizeof(decoded) - 1, &outLen,
                                  reinterpret_cast<const uint8_t*>(b64), strlen(b64)) == 0) {
            decoded[outLen] = '\0';
            char* colon = strchr(reinterpret_cast<char*>(decoded), ':');
            if (colon) {
                *colon = '\0';
                const bool ok = (strcmp(reinterpret_cast<const char*>(decoded), webAuth.user) == 0) &&
                                verifyPassword(colon + 1);
                memset(decoded, 0, sizeof(decoded));
                if (ok) return true;
            }
        }
        memset(decoded, 0, sizeof(decoded));
    }
    setAuthCooldown();  // non-blocking rate limit so TCI loop is never stalled
    web.requestAuthentication(BASIC_AUTH, "TCI-BLE-CI-V-Bridge");
    return false;
}

static void webBegin() {
    static bool webStarted = false;
    if (webStarted) return;
    webStarted = true;
    static const char* kAuthHeaders[] = {"Authorization"};
    web.collectHeaders(kAuthHeaders, 1);
    web.on("/", HTTP_GET, [] {
        if (webAuthorized()) web.send_P(200, "text/html", kWebPage);
    });
    web.on("/antenna", HTTP_GET, [] {
        if (webAuthorized()) web.send_P(200, "text/html", kAntennaPage);
    });
    web.on("/control", HTTP_GET, [] {
        if (!webAuthorized()) return;
        // Hide groups for hardware this build does not have; runs after the page script built them.
        String hide = "<script>const OFF=[";
        if (!TUNER_HW_ENABLED) hide += "'Tuner',";
        if (!TUNER_HW_ENABLED && !LEDS_ENABLED) hide += "'Simulator',";
        if (!LEDS_ENABLED && !DISPLAY_ENABLED) hide += "'LEDs',";
        hide += "];for(const l of document.querySelectorAll('legend'))if(OFF.includes(l.textContent))l.parentNode.remove();";
        if (!LEDS_ENABLED && DISPLAY_ENABLED)
            hide += "for(const l of document.querySelectorAll('legend'))if(l.textContent==='LEDs')"
                    "{l.textContent='Display';for(const b of l.parentNode.querySelectorAll('button'))"
                    "if(b.textContent==='LED test')b.parentNode.remove()}";
        hide += "</script>";
        web.setContentLength(CONTENT_LENGTH_UNKNOWN);
        web.send(200, "text/html", "");
        web.sendContent_P(kControlPage);
        web.sendContent(hide);
        web.sendContent("");
    });
    web.on("/antenna/config", HTTP_GET, [] {
        if (!webAuthorized()) return;
        web.send(200, "application/json", antennaConfigJson());
    });
    web.on("/antenna/save", HTTP_POST, [] {
        if (!webAuthorized()) return;
        antenna_switch::Config candidate{};
        if (!parseAntennaConfigBody(web.arg("plain"), candidate)) {
            web.send(400, "text/plain", "Invalid settings. Check frequency ranges, names, and output values.");
            return;
        }
        if (!saveAntennaConfig(candidate)) {
            web.send(500, "text/plain", "Could not save antenna switch settings to flash.");
            return;
        }
        web.send(200, "text/plain", "Settings saved.");
    });
    web.on("/status", HTTP_GET, [] {
        if (!webAuthorized()) return;
        StringPrint out;
        for (const char* cmd : {"status", "antenna", "tci", "amp", "tuner", "atr", "dim"}) runCommand(cmd, out);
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
#if DISPLAY_ENABLED
    statusdisplay::begin();
#endif
#if LEDS_ENABLED
    for (size_t i = 0; i < LED_COUNT; ++i) {
        ledcSetup(i, 4000, 8);
        ledcAttachPin(LED_PINS[i], i);
    }
#endif
    loadDim();
    loadLogPreset();
    loadPassword();
    loadTuneEnabled();
    loadAntennaConfig();
    loadAtrSettings();
    atrTaskStarted = atr1000::begin();
    if (!atrTaskStarted) Serial.println("ERROR could not start ATR-1000 client task");
    antennaSwitchBegin();
#if GPA100_BLE_ENABLED
    loadAmpPttBlock();
    loadAmpAddress();
#endif
#if TUNER_HW_ENABLED
    if (tuneEnabled) tunerBegin();
#endif
    updateLeds();
    loadWifi();
    loadTciTarget();
    Serial.println("\nTCI-BLE-CI-V-Bridge - tuner/PTT/RF control is simulated unless tune is enabled");
    Serial.println("Console ready. Type 'help' for commands (use 'log off' to pause log scrolling).");
    showStatus(Serial);

    tci.setStatusChangeCallback([](TCIClient::Status status) {
        static bool tciEverConnected = false;
        if (status == TCIClient::Status::Connected) {
            tciEverConnected = true;
        } else {
            if (tciEverConnected) ++wifiLinkIssues;
            txFreqSeen = false;
            setAntennaFrequency(0);
            setAntennaPtt(false);
            trxKeyed = tuneKeyed = false;
            tciPttKnown = false;
            updateAtrInput();
            syncTciPtt();
        }
        if (logTciEnabled()) {
            Serial.printf("TCI status=%s\n", status == TCIClient::Status::Connected ? "connected" :
                          status == TCIClient::Status::Connecting ? "connecting" : "disconnected");
        }
    });
    tci.setRawCallback([](const char* msg, size_t len) {
        // Skip high-rate RX meter traffic; log everything else for protocol discovery.
        if (!logInfoEnabled()) return;
        if (len >= 3 && !strncasecmp(msg, "rx_", 3)) return;
        Serial.printf("TCI RAW %.*s\n", static_cast<int>(len > 160 ? 160 : len), msg);
    });
    tci.setTrxCallback([](uint32_t trx, bool tx) {
        if (trx != 0) return;
        trxKeyed = tx;
        tciPttKnown = true;
        updateAtrInput();
        syncTciPtt();
        // A tune still waiting for quiet when PTT drops was requested after keying
        // (Thetis order); the operator has released, so cancel rather than start late.
        if (!tx && sim.cancelTune() && logTciEnabled()) {
            Serial.println("TCI tune cancelled: PTT dropped before line was quiet");
        }
        const bool ok = sim.setPtt(tx);
        if (logTciEnabled()) {
            Serial.printf("TCI trx=%u tx=%u -> sim ptt %s\n", static_cast<unsigned>(trx), tx,
                          ok ? "accepted" : "rejected");
        }
    });
    tci.setTuneCallback([](uint32_t trx, bool on) {
        // Tune keys the transmitter without a TRX message, so the amp must follow it too.
        if (trx == 0) {
            tuneKeyed = on;
            updateAtrInput();
            syncTciPtt();
        }
        if (trx != 0 || !tuneEnabled) return;
        static bool tuneStarted = false;
        if (on) {
            tuneStarted = sim.startTune();
            if (logTciEnabled()) {
                Serial.printf("TCI tune=1 -> %s\n", !tuneStarted ? "tune ignored: sim not ready" :
                              sim.state() == Simulator::State::WaitQuiet ? "tune waiting for quiet line" :
                              "sim tune started");
            }
        } else if (tuneStarted) {
            tuneStarted = false;
#if TUNER_HW_ENABLED
            tuner.abort();
            const bool ok = sim.cancelTune() || (sim.state() == Simulator::State::Tuning && sim.finishTune(false));
#else
            const bool ok = sim.cancelTune() || (sim.state() == Simulator::State::Tuning && sim.finishTune(true));
#endif
            if (logTciEnabled()) {
                Serial.printf("TCI tune=0 -> %s\n", ok ? "sim tune ended or cancelled" : "no active tune");
            }
        }
    });
    tci.setVfoChangedCallback([](uint32_t receiver, uint32_t channel, double frequency) {
        if (logTciEnabled()) {
            Serial.printf("TCI VFO receiver=%u channel=%u frequency=%.0f Hz (monitor only)\n",
                          static_cast<unsigned>(receiver), static_cast<unsigned>(channel), frequency);
        }
        const uint64_t frequencyHz = tciFrequencyHz(frequency);
        if (receiver == 0 && channel == 0 && !txFreqSeen) setAntennaFrequency(frequencyHz);
        updateAtrInput();
#if GPA100_BLE_ENABLED
        // Fallback when the server never reports tx_frequency: follow the main VFO (receiver 0, VFO A).
        //if (receiver == 0 && channel == 0 && !txFreqSeen && frequencyHz && !atrEnabled)
        if (receiver == 0 && channel == 0 && !txFreqSeen && frequencyHz)
            gpa100ble::setFrequency(frequencyHz);
#endif
    });
    tci.setTxFrequencyCallback([](double frequency) {
        txFreqSeen = true;
        const uint64_t frequencyHz = tciFrequencyHz(frequency);
        setAntennaFrequency(frequencyHz);
        updateAtrInput();
#if GPA100_BLE_ENABLED
        // The TX frequency is VFO B when split is on, otherwise VFO A, so the amp band follows split.
        //if (frequencyHz && !atrEnabled) gpa100ble::setFrequency(frequencyHz);
        if (frequencyHz) gpa100ble::setFrequency(frequencyHz);
#endif
    });
    startWifiConnection(true);
    Serial.print("> ");
}

void loop() {
    const bool connected = WiFi.status() == WL_CONNECTED;
    if (connected != wifiWasConnected) {
        wifiWasConnected = connected;
        if (connected) {
            wifiDisconnectReason = 0;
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
    if (wifiSsid.length() && !connected && millis() - lastWifiReport > 10000) {
        lastWifiReport = millis();
        if (logWarnEnabled()) {
            Serial.printf("Wi-Fi status=%d (1=no SSID, 4=connect failed/wrong password, 6=wrong password/disconnected)\n",
                          static_cast<int>(WiFi.status()));
        }
    }
    static uint32_t lastTxPowerCheck = 0;
    if (connected && millis() - lastTxPowerCheck >= 10000) {
        lastTxPowerCheck = millis();
        maybeAdjustWifiTxPower();
    }
    updateAtrInput();
    tci.loop();
    updateAtrInput();
    syncTciPtt();
#if GPA100_BLE_ENABLED
    if (atrEnabled && !trxKeyed && !tuneKeyed && antennaFrequencyHz &&
        atr1000::pttAllowed(antennaFrequencyHz, antennaConfig, atrFrequencyOnly))
        gpa100ble::setFrequency(antennaFrequencyHz);
    gpa100ble::loop();
#endif
#if TUNER_HW_ENABLED
    tunerLoop();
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
    delay(1);
}

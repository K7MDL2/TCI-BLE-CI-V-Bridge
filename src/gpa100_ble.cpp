// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpa100_ble.h"

#include "config.h"

#if GPA100_BLE_ENABLED
#include <Arduino.h>
#include <NimBLEDevice.h>

#include "gpa100_civ.h"

namespace gpa100ble {
namespace {

// The GPA-100 is a BLE serial bridge (service 0xFFE0, characteristic 0xFFE1) that advertises
// and waits for a controller; this board connects to it and sends CI-V frequency frames.
const NimBLEUUID kServiceUuid("ffe0");
const NimBLEUUID kCharUuid("ffe1");
constexpr uint32_t kRetryMs = 1000;

NimBLEAddress* amplifier = nullptr;
char targetAddr[18] = "";             // current target, lowercase text
uint8_t volatile targetType = 0;
char pendingAddr[18] = "";            // handed to the BLE task, which applies it
uint8_t volatile pendingType = 0;
bool volatile addrChanged = false;

constexpr size_t kMaxScan = 24;
struct ScanEntry {
    char addr[18];
    char name[33];
    uint8_t type;
    int8_t rssi;
    bool gpa;
};
ScanEntry scanList[kMaxScan];
size_t volatile scanCount = 0;
uint32_t scanSeconds = 8;
bool volatile scanRequested = false;
bool volatile scanBusy = false;
NimBLEClient* client = nullptr;
NimBLERemoteCharacteristic* volatile uart = nullptr;
uint64_t volatile currentHz = 0;
bool volatile pendingFrequency = false;
bool volatile currentPtt = false;     // requested by TCI
bool sentPtt = false;                 // last state written to the amp (BLE task only)
uint8_t volatile pttMode = PttMode::HfOnly;  // which frequencies get CI-V PTT
uint32_t volatile pttRequestUs = 0;   // when currentPtt last changed

// Console-requested CI-V bodies (command + data, no framing). A single slot written by the main
// loop (rawLen last) and drained by the BLE task.
uint8_t rawBody[16];
size_t volatile rawLen = 0;
bool volatile probing = false;
bool volatile civDebug = false;       // log every received CI-V frame (off by default; not saved)

// Read-only CI-V queries (IC-705 style) for finding out what the amp answers. Each entry is
// length-prefixed. Setters and anything that could change radio state are deliberately absent.
const uint8_t kProbe[] = {
    1, 0x02, 1, 0x03, 1, 0x04, 1, 0x0F, 1, 0x10, 1, 0x11, 1, 0x12, 1, 0x1B,
    2, 0x19, 0x00,
    2, 0x1C, 0x00, 2, 0x1C, 0x01, 2, 0x1C, 0x02, 2, 0x1C, 0x03,
    2, 0x15, 0x01, 2, 0x15, 0x02, 2, 0x15, 0x05, 2, 0x15, 0x07, 2, 0x15, 0x08, 2, 0x15, 0x11,
    2, 0x15, 0x12, 2, 0x15, 0x13,
    2, 0x14, 0x01, 2, 0x14, 0x02, 2, 0x14, 0x03, 2, 0x14, 0x06, 2, 0x14, 0x0A, 2, 0x14, 0x0B,
    2, 0x14, 0x0C, 2, 0x14, 0x0D, 2, 0x14, 0x0E, 2, 0x14, 0x0F,
    2, 0x16, 0x02, 2, 0x16, 0x12, 2, 0x16, 0x22, 2, 0x16, 0x40, 2, 0x16, 0x41, 2, 0x16, 0x42,
    2, 0x16, 0x43, 2, 0x16, 0x44, 2, 0x16, 0x45, 2, 0x16, 0x46, 2, 0x16, 0x47, 2, 0x16, 0x48,
    2, 0x16, 0x4F, 2, 0x16, 0x50,
};
size_t probePos = 0;
uint32_t probeLastMs = 0;

struct PttStats {
    uint32_t count = 0, lastUs = 0, maxUs = 0;
    uint64_t sumUs = 0;
};
PttStats keyDown, keyUp;
uint32_t pttBlocked = 0;
uint8_t rxBuf[128];
size_t rxLen = 0;
portMUX_TYPE rxMux = portMUX_INITIALIZER_UNLOCKED;
uint32_t notifications = 0, repliesSent = 0, writeFailures = 0;
uint8_t lastRx[33];  // [0] = length, then the bytes of the latest notification

void onNotify(NimBLERemoteCharacteristic*, uint8_t* data, size_t length, bool) {
    // Runs on the BLE host task; replies are written from loop().
    portENTER_CRITICAL(&rxMux);
    ++notifications;
    lastRx[0] = static_cast<uint8_t>(length < sizeof(lastRx) ? length : sizeof(lastRx));
    memcpy(lastRx + 1, data, lastRx[0]);
    if (rxLen + length <= sizeof(rxBuf)) {
        memcpy(rxBuf + rxLen, data, length);
        rxLen += length;
    }
    portEXIT_CRITICAL(&rxMux);
}

void reply(const uint8_t* data, size_t length, void*) {
    if (uart->writeValue(data, length, !uart->canWriteNoResponse())) {
        ++repliesSent;
    } else {
        ++writeFailures;
    }
}

void processRequests() {
    uint8_t buf[sizeof(rxBuf)];
    size_t n;
    portENTER_CRITICAL(&rxMux);
    n = rxLen;
    memcpy(buf, rxBuf, n);
    rxLen = 0;
    portEXIT_CRITICAL(&rxMux);
    if (n) {
        if (civDebug) {
            Serial.print("GPA-100 BLE RX:");
            for (size_t i = 0; i < n; i++) Serial.printf(" %02X", buf[i]);
            Serial.println();
        }
        gpa100::handleData(buf, n, currentHz, reply, nullptr, sentPtt);
    }
}

bool pttBlockedByBand() {
    switch (pttMode) {
        case PttMode::Off: return true;
        case PttMode::On: return false;
        case PttMode::VhfOnly: return GPA100_PTT_MAX_HZ && currentHz < GPA100_PTT_MAX_HZ;
        default: return GPA100_PTT_MAX_HZ && currentHz >= GPA100_PTT_MAX_HZ;
    }
}

// Writes the amp's PTT state when it differs from what TCI wants, and records the delay from the
// TCI request to the write being acknowledged (a lower bound on when the amp sees it).
void syncPtt() {
    const bool blocked = pttBlockedByBand();
    const bool want = currentPtt && !blocked;
    static bool blockedLogged = false;
    if (!currentPtt) blockedLogged = false;
    if (currentPtt && blocked && !blockedLogged) {
        blockedLogged = true;
        ++pttBlocked;
        Serial.printf("GPA-100 BLE ptt withheld at %llu Hz (mode %s, limit %llu Hz)\n",
                      static_cast<unsigned long long>(currentHz), pttModeName(pttMode),
                      static_cast<unsigned long long>(GPA100_PTT_MAX_HZ));
    }
    if (want == sentPtt) return;
    const uint32_t requestUs = pttRequestUs;
    uint8_t frame[gpa100::kPttFrameSize];
    const size_t n = gpa100::buildPttFrame(want, gpa100::kControllerAddress, frame);
    const bool ok = uart->writeValue(frame, n, !uart->canWriteNoResponse());
    const uint32_t delayUs = micros() - requestUs;
    if (!ok) {
        Serial.printf("GPA-100 BLE ptt %s write failed\n", want ? "on" : "off");
        return;
    }
    sentPtt = want;
    PttStats& s = want ? keyDown : keyUp;
    ++s.count;
    s.lastUs = delayUs;
    s.sumUs += delayUs;
    if (delayUs > s.maxUs) s.maxUs = delayUs;
    Serial.printf("GPA-100 BLE ptt %s sent, %u.%01u ms after TCI\n", want ? "on" : "off", delayUs / 1000,
                  (delayUs % 1000) / 100);
}

void writeCiv(const uint8_t* body, size_t n) {
    uint8_t frame[24];
    size_t len = 0;
    frame[len++] = 0xFE;
    frame[len++] = 0xFE;
    frame[len++] = gpa100::kControllerAddress;
    frame[len++] = gpa100::kRadioAddress;
    for (size_t i = 0; i < n; ++i) frame[len++] = body[i];
    frame[len++] = 0xFD;
    const bool ok = uart->writeValue(frame, len, !uart->canWriteNoResponse());
    Serial.print("GPA-100 CI-V TX:");
    for (size_t i = 0; i < len; ++i) Serial.printf(" %02X", frame[i]);
    Serial.println(ok ? "" : " (write failed)");
}

void serviceCiv() {
    if (rawLen) {
        writeCiv(rawBody, rawLen);
        rawLen = 0;
        return;
    }
    if (!probing || millis() - probeLastMs < 300) return;  // leave room for the amp's reply
    if (probePos >= sizeof(kProbe)) {
        probing = false;
        Serial.println("GPA-100 CI-V probe done");
        return;
    }
    const size_t n = kProbe[probePos];
    writeCiv(kProbe + probePos + 1, n);
    probePos += n + 1;
    probeLastMs = millis();
}

bool sendFrequency() {
    uint8_t frame[gpa100::kFrequencyFrameSize];
    const size_t n = gpa100::buildFrequencyFrame(currentHz, gpa100::kControllerAddress, frame);
    const bool ok = uart->writeValue(frame, n, !uart->canWriteNoResponse());
    Serial.printf("GPA-100 BLE frequency %llu Hz %s\n", static_cast<unsigned long long>(currentHz),
                  ok ? "sent" : "write failed");
    return ok;
}

bool connectAmplifier() {
    if (!client) {
        client = NimBLEDevice::createClient();
        client->setConnectTimeout(5);
    }
    if (!client->connect(*amplifier)) {
        Serial.println("GPA-100 BLE connect failed");
        return false;
    }
    NimBLERemoteService* service = client->getService(kServiceUuid);
    NimBLERemoteCharacteristic* characteristic = service ? service->getCharacteristic(kCharUuid) : nullptr;
    if (!characteristic) {
        Serial.println("GPA-100 BLE: FFE0/FFE1 not found");
        client->disconnect();
        return false;
    }
    if (characteristic->canNotify()) characteristic->subscribe(true, onNotify);
    Serial.println("GPA-100 BLE connected");
    pendingFrequency = currentHz != 0;
    sentPtt = false;  // a new link starts in receive; syncPtt() re-keys if TCI is transmitting
    uart = characteristic;  // published last: connected() gates all use of uart
    return true;
}

void runScan() {
    NimBLEScan* scanner = NimBLEDevice::getScan();
    scanner->setActiveScan(true);
    scanner->setInterval(100);
    scanner->setWindow(99);
    NimBLEScanResults results = scanner->start(scanSeconds, false);
    size_t n = 0;
    // Devices offering the amp's serial service first, then the rest, so the amp is never cut off.
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < results.getCount() && n < kMaxScan; i++) {
            NimBLEAdvertisedDevice d = results.getDevice(i);
            const bool gpa = d.isAdvertisingService(kServiceUuid);
            if (gpa != (pass == 0)) continue;
            ScanEntry& e = scanList[n++];
            strlcpy(e.addr, d.getAddress().toString().c_str(), sizeof(e.addr));
            strlcpy(e.name, d.getName().c_str(), sizeof(e.name));
            e.type = d.getAddressType();
            e.rssi = d.getRSSI();
            e.gpa = gpa;
        }
    }
    scanCount = n;
    scanner->clearResults();
}

void applyAddress() {
    addrChanged = false;
    delete amplifier;
    amplifier = new NimBLEAddress(std::string(pendingAddr), pendingType);
    Serial.printf("GPA-100 BLE target %s\n", pendingAddr);
    if (client && client->isConnected()) client->disconnect();
}

// All BLE work runs in this task: connection attempts and writes block for seconds, and the main
// loop can stall for seconds in the TCI WebSocket connect, which would starve the amp's polling.
void bleTask(void*) {
    uint32_t retryMs = kRetryMs;
    for (;;) {
        if (addrChanged) {
            applyAddress();
            retryMs = kRetryMs;
        }
        if (scanRequested) {
            scanRequested = false;
            runScan();
            scanBusy = false;
        }
        if (!connected()) {
            uart = nullptr;
            // Avoid 2.4 GHz BLE connect contention while the radio is actively keyed.
            if (currentPtt) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            if (connectAmplifier()) {
                retryMs = kRetryMs;
            } else {
                // Sleep in 200 ms slices so addrChanged / scanRequested respond promptly.
                const uint32_t waitEnd = millis() + retryMs;
                while (millis() < waitEnd && !addrChanged && !scanRequested) {
                    vTaskDelay(pdMS_TO_TICKS(200));
                }
                if (retryMs < 5000) retryMs = 5000;
                else if (retryMs < 15000) retryMs = 15000;
            }
            continue;
        }
        retryMs = kRetryMs;
        processRequests();
        syncPtt();
        serviceCiv();
        if (pendingFrequency) {
            pendingFrequency = false;
            if (!sendFrequency()) pendingFrequency = true;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

}  // namespace

void begin(const char* address, uint8_t type) {
    NimBLEDevice::init("");
    strlcpy(targetAddr, address, sizeof(targetAddr));
    targetType = type;
    amplifier = new NimBLEAddress(std::string(address), type);
    Serial.printf("GPA-100 BLE target %s\n", address);
    xTaskCreate(bleTask, "gpa100_ble", 6144, nullptr, 1, nullptr);
}

void setFrequency(uint64_t hz) {
    if (hz == currentHz) return;
    currentHz = hz;
    pendingFrequency = true;
}

void setPtt(bool tx) {
    if (tx == currentPtt) return;
    pttRequestUs = micros();
    currentPtt = tx;
}

bool sendCiv(const uint8_t* body, size_t length) {
    if (!length || length > sizeof(rawBody) || rawLen || !connected()) return false;
    memcpy(rawBody, body, length);
    rawLen = length;
    return true;
}

bool startProbe() {
    if (probing || !connected()) return false;
    probePos = 0;
    probeLastMs = millis();
    probing = true;
    return true;
}

void setPttMode(uint8_t mode) { pttMode = mode <= PttMode::HfOnly ? mode : PttMode::HfOnly; }
uint8_t getPttMode() { return pttMode; }
const char* pttModeName(uint8_t mode) {
    switch (mode) {
        case PttMode::Off: return "off";
        case PttMode::On: return "on";
        case PttMode::VhfOnly: return "vhf";
        default: return "hf";
    }
}
bool pttWithheldNow() { return currentPtt && pttBlockedByBand(); }
bool pttBlockedAtFrequency() { return pttBlockedByBand(); }

void pttDelays(PttDelays& d) {
    d.keyDownMaxUs = keyDown.maxUs;
    d.keyUpMaxUs = keyUp.maxUs;
    d.keyDownCount = keyDown.count;
    d.keyUpCount = keyUp.count;
}
void setCivDebug(bool on) { civDebug = on; }
bool civDebugEnabled() { return civDebug; }

void resetPttStats() {
    keyDown = PttStats();
    keyUp = PttStats();
    pttBlocked = 0;
}

bool connected() { return client && client->isConnected() && uart; }
bool ready() { return connected(); }
uint64_t frequency() { return currentHz; }

void printStats(Print& out) {
    const PttStats* all[] = {&keyDown, &keyUp};
    const char* names[] = {"key-down", "key-up"};
    for (int i = 0; i < 2; ++i) {
        const PttStats& s = *all[i];
        out.printf("GPA-100 PTT %s delay (TCI to BLE ack): n=%u last=%u.%01u ms avg=%u.%01u ms max=%u.%01u ms\n",
                   names[i], s.count, s.lastUs / 1000, (s.lastUs % 1000) / 100,
                   static_cast<unsigned>(s.count ? s.sumUs / s.count / 1000 : 0),
                   static_cast<unsigned>(s.count ? (s.sumUs / s.count % 1000) / 100 : 0), s.maxUs / 1000,
                   (s.maxUs % 1000) / 100);
    }
    out.printf("GPA-100 PTT pttmode=%s civdebug=%s withheld=%u (VHF = at or above %llu Hz)\n", pttModeName(pttMode),
               civDebug ? "on" : "off", pttBlocked, static_cast<unsigned long long>(GPA100_PTT_MAX_HZ));
    out.printf("GPA-100 BLE rx=%u replies=%u writeFailures=%u canWriteNR=%u lastRx:", notifications, repliesSent,
               writeFailures, uart ? uart->canWriteNoResponse() : 0);
    for (uint8_t i = 0; i < lastRx[0]; i++) out.printf(" %02X", lastRx[1 + i]);
    out.println();
}

void requestScan(uint32_t seconds) {
    if (scanBusy) return;
    scanSeconds = seconds;
    scanBusy = true;
    scanRequested = true;
}

bool scanning() { return scanBusy; }

void printScan(Print& out) {
    out.printf("BLE scan: %u devices (* = offers the GPA-100 serial service, > = current target)\n",
               static_cast<unsigned>(scanCount));
    for (size_t i = 0; i < scanCount; i++) {
        const ScanEntry& e = scanList[i];
        out.printf("%2u%c%c %s type=%u rssi=%d name=\"%s\"\n", static_cast<unsigned>(i + 1), e.gpa ? '*' : ' ',
                   !strcasecmp(e.addr, targetAddr) ? '>' : ' ', e.addr, e.type, e.rssi, e.name);
    }
    out.printf("Current target %s%s. A connected amp does not advertise, so it will not be listed.\n", targetAddr,
               connected() ? " (connected)" : "");
    out.println("Nothing is changed unless you enter: amp addr NUMBER");
}

bool selectScan(size_t number) {
    if (number < 1 || number > scanCount) return false;
    return setAddress(scanList[number - 1].addr);
}

bool setAddress(const char* text) {
    unsigned b[6];
    char tail = 0;
    if (!text || sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x%c", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &tail) != 6)
        return false;
    uint8_t type = 0;
    char normalized[18];
    snprintf(normalized, sizeof(normalized), "%02x:%02x:%02x:%02x:%02x:%02x", b[0], b[1], b[2], b[3], b[4], b[5]);
    for (size_t i = 0; i < scanCount; i++)
        if (!strcasecmp(scanList[i].addr, normalized)) type = scanList[i].type;
    strlcpy(pendingAddr, normalized, sizeof(pendingAddr));
    pendingType = type;
    strlcpy(targetAddr, normalized, sizeof(targetAddr));
    targetType = type;
    addrChanged = true;
    return true;
}

const char* address() { return targetAddr; }
uint8_t addressType() { return targetType; }

void loop() {}

}  // namespace gpa100ble
#endif

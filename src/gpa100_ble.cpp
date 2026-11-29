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
constexpr uint32_t kRetryMs = 5000;

NimBLEAddress* amplifier = nullptr;
NimBLEClient* client = nullptr;
NimBLERemoteCharacteristic* volatile uart = nullptr;
uint64_t currentHz = 0;
bool pendingFrequency = false;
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
    if (n) gpa100::handleData(buf, n, currentHz, reply, nullptr);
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
    uart = characteristic;  // published last: connected() gates all use of uart
    return true;
}

// Connection attempts block for seconds, so they run here instead of in loop(), which must keep
// servicing the TCI WebSocket (its heartbeat would otherwise time out and drop the TCI link).
void connectTask(void*) {
    for (;;) {
        if (!connected()) {
            uart = nullptr;
            connectAmplifier();
        }
        vTaskDelay(pdMS_TO_TICKS(kRetryMs));
    }
}

}  // namespace

void begin(const char* address) {
    NimBLEDevice::init("");
    amplifier = new NimBLEAddress(std::string(address), BLE_ADDR_PUBLIC);
    Serial.printf("GPA-100 BLE target %s\n", address);
    xTaskCreate(connectTask, "gpa100_conn", 6144, nullptr, 1, nullptr);
}

void setFrequency(uint64_t hz) {
    if (hz == currentHz) return;
    currentHz = hz;
    pendingFrequency = true;
}

bool connected() { return client && client->isConnected() && uart; }
bool ready() { return connected(); }
uint64_t frequency() { return currentHz; }

void printStats(Print& out) {
    out.printf("GPA-100 BLE rx=%u replies=%u writeFailures=%u canWriteNR=%u lastRx:", notifications, repliesSent,
               writeFailures, uart ? uart->canWriteNoResponse() : 0);
    for (uint8_t i = 0; i < lastRx[0]; i++) out.printf(" %02X", lastRx[1 + i]);
    out.println();
}

void scan(Print& out, uint32_t seconds) {
    NimBLEScan* scanner = NimBLEDevice::getScan();
    scanner->setActiveScan(true);
    scanner->setInterval(100);
    scanner->setWindow(99);
    NimBLEScanResults results = scanner->start(seconds, false);
    out.printf("BLE scan: %d devices\n", results.getCount());
    for (int i = 0; i < results.getCount(); i++) {
        NimBLEAdvertisedDevice d = results.getDevice(i);
        out.printf("%s type=%u rssi=%d name=\"%s\" %s\n", d.getAddress().toString().c_str(), d.getAddressType(),
                   d.getRSSI(), d.getName().c_str(), d.haveServiceUUID() ? d.getServiceUUID().toString().c_str() : "");
    }
    scanner->clearResults();
}

void loop() {
    if (!amplifier) return;
    if (!connected()) return;
    processRequests();
    if (pendingFrequency) {
        pendingFrequency = false;
        if (!sendFrequency()) pendingFrequency = true;
    }
}

}  // namespace gpa100ble
#endif

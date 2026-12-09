// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

// Color status screen for the M5Stack AtomS3 (128x128 LCD); the screen is also a push button
// that steps through the pages.
namespace statusdisplay {

struct Info {
    bool wifiUp;
    bool tciUp;
    bool bleEnabled;
    bool bleUp;
    bool tx;            // TCI transmit
    bool tune;          // TCI tune
    bool fault;
    bool ampPttBlocked; // CI-V PTT to the amp is withheld at the current frequency
    const char* ampPttMode; // "off", "on", "vhf" or "hf"; null when BLE is disabled
    uint64_t freqHz;
    int rssi;
    const char* ip;
    uint8_t brightness; // 0-255
    uint32_t keyDownMaxUs, keyUpMaxUs, keyDownCount, keyUpCount;
    const char* wifiReason;
    const char* tciHosts[3];
    const char* tciNames[3];
    uint16_t tciPorts[3];
};

void begin();
// Call every loop pass to publish status and receive server-selection requests.
// A dedicated task polls the button every 5 ms and redraws at about 10 frames per second.
// Returns a requested server slot (1-3), or zero.
uint8_t update(const Info& info);
void selectionStarted(bool saved);

}  // namespace statusdisplay

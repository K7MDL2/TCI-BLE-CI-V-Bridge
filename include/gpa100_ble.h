// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <Print.h>

// BLE client that connects to the Xiegu GPA-100 amplifier (a BLE serial bridge) and reports
// the SDR frequency as an IC-705 CI-V frame so the amplifier changes band.
namespace gpa100ble {

// address: the amplifier's public BLE address, e.g. "aa:aa:1c:05:21:da".
void begin(const char* address);
// Latest SDR frequency in Hz; sent to the amplifier when it changes and it is connected.
void setFrequency(uint64_t hz);
// Keys or unkeys the amplifier (CI-V 1C 00); sent when connected, withheld at or above GPA100_PTT_MAX_HZ.
void setPtt(bool tx);
// Which frequencies get CI-V PTT. VHF means at or above GPA100_PTT_MAX_HZ. Default HfOnly; main.cpp persists it.
namespace PttMode {
enum : uint8_t { Off = 0, On = 1, VhfOnly = 2, HfOnly = 3 };
}
void setPttMode(uint8_t mode);
uint8_t getPttMode();
const char* pttModeName(uint8_t mode);  // "off", "on", "vhf" or "hf"
// True when CI-V PTT would currently be withheld because the TX frequency is at or above the limit.
bool pttBlockedAtFrequency();
bool pttWithheldNow();
struct PttDelays {
    uint32_t keyDownMaxUs, keyUpMaxUs, keyDownCount, keyUpCount;
};
// Worst-case TCI-to-BLE-ack delays seen since boot or the last resetPttStats().
void pttDelays(PttDelays& d);
// Logs every received CI-V frame as "GPA-100 BLE RX:" when on. Off by default and not saved.
void setCivDebug(bool on);
bool civDebugEnabled();
// Queues one CI-V frame (body = command and data, framed as A4 to E0); false if busy or not connected.
bool sendCiv(const uint8_t* body, size_t length);
// Sends a list of read-only CI-V queries about 300 ms apart; replies show as "GPA-100 BLE RX:".
bool startProbe();
// Clears the PTT delay statistics shown by printStats().
void resetPttStats();
bool connected();
bool ready();  // connected and serial characteristic found
uint64_t frequency();
// Blocking diagnostic: list nearby BLE advertisers.
void scan(Print& out, uint32_t seconds);
void printStats(Print& out);
void loop();

}  // namespace gpa100ble

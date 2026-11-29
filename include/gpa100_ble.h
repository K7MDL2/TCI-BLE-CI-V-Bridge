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
bool connected();
bool ready();  // connected and serial characteristic found
uint64_t frequency();
// Blocking diagnostic: list nearby BLE advertisers.
void scan(Print& out, uint32_t seconds);
void printStats(Print& out);
void loop();

}  // namespace gpa100ble

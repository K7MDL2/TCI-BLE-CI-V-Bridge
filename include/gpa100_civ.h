// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>

// CI-V framing for the Xiegu GPA-100, which follows an IC-705 (address 0xA4). The amplifier
// picks its band from the radio frequency, so the ESP32 plays the IC-705 and reports the
// SDR frequency from TCI. Platform-independent so it can be host tested.
namespace gpa100 {

constexpr uint8_t kRadioAddress = 0xA4;
constexpr uint8_t kControllerAddress = 0xE0;
constexpr size_t kFrequencyFrameSize = 11;

// FE FE <dest> A4 03 <5 byte BCD, least significant first> FD. Returns the size written.
size_t buildFrequencyFrame(uint64_t hz, uint8_t dest, uint8_t* out);

constexpr size_t kPttFrameSize = 8;

// FE FE <dest> A4 1C 00 <01 transmit | 00 receive> FD. Returns the size written.
size_t buildPttFrame(bool tx, uint8_t dest, uint8_t* out);

// Called once per reply frame.
using SendFn = void (*)(const uint8_t* data, size_t length, void* context);

// Parses frames in data (each ends in 0xFD) and answers the Icom BLE pairing handshake
// (FE F1 00 61..63) and CI-V reads of frequency (03) and transceiver ID (19 00).
// Returns true if the frames ended with the CI-V access-granted reply (the link is ready).
bool handleData(const uint8_t* data, size_t length, uint64_t hz, SendFn send, void* context, bool tx = false);

}  // namespace gpa100

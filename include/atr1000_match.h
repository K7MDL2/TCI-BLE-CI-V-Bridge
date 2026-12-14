// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "antenna_switch.h"
#include <cstddef>
#include <cstdint>

namespace atr1000 {

constexpr size_t kMaxMemories = 80;

struct Memory {
    uint16_t frequencyKHz;
    uint8_t inductor;
    uint8_t capacitor;
    uint8_t topology;
};

// Returns a one-based slot, or zero when no unambiguous match exists.
uint8_t matchMemory(const antenna_switch::Config& bands, uint64_t frequencyHz,
                    const Memory* memories, size_t count);

}  // namespace atr1000

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "atr1000_match.h"
#include <Arduino.h>

namespace atr1000 {

struct PttGate {
    bool wasRequested = false;
    bool latched = false;

    bool update(bool enabled, bool requested, bool ready) {
        if (!requested) latched = false;
        else if (!wasRequested) latched = !enabled || ready;
        wasRequested = requested;
        return !enabled || latched;
    }
};

bool begin();
void update(bool enabled, bool frequencyOnly, const char* host, bool wifiConnected, bool tciConnected,
            bool pttKnown, bool transmitting, uint64_t frequencyHz,
            const antenna_switch::Config& bands);
bool pttAllowed(uint64_t frequencyHz, const antenna_switch::Config& bands, bool frequencyOnly = false);
void status(Print& out);

}  // namespace atr1000

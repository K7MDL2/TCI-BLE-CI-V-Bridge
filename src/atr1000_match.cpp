// SPDX-License-Identifier: GPL-3.0-or-later
#include "atr1000_match.h"

namespace atr1000 {

uint8_t matchMemory(const antenna_switch::Config& bands, uint64_t frequencyHz,
                    const Memory* memories, size_t count) {
    if (!memories || count > kMaxMemories) return 0;
    const int bandIndex = antenna_switch::findBand(bands, frequencyHz);
    if (bandIndex < 0) return 0;
    const antenna_switch::Band& band = bands.bands[bandIndex];
    uint8_t lower = 0, upper = 0, nearest = 0;
    uint64_t nearestDistance = UINT64_MAX;
    size_t matches = 0;
    for (size_t i = 0; i < count; ++i) {
        const uint64_t label = static_cast<uint64_t>(memories[i].frequencyKHz) * 1000;
        if (!label || label < band.lowHz || label >= band.highHz) continue;
        for (size_t j = 0; j < i; ++j) {
            if (memories[j].frequencyKHz == memories[i].frequencyKHz) return 0;
        }
        const uint8_t slot = static_cast<uint8_t>(i + 1);
        if (!lower || memories[i].frequencyKHz < memories[lower - 1].frequencyKHz) lower = slot;
        if (!upper || memories[i].frequencyKHz > memories[upper - 1].frequencyKHz) upper = slot;
        const uint64_t distance = label > frequencyHz ? label - frequencyHz : frequencyHz - label;
        if (distance < nearestDistance ||
            (distance == nearestDistance &&
             memories[i].frequencyKHz < memories[nearest - 1].frequencyKHz)) {
            nearest = slot;
            nearestDistance = distance;
        }
        ++matches;
    }
    if (matches == 2) {
        const uint64_t midpoint = band.lowHz + (band.highHz - band.lowHz) / 2;
        return frequencyHz < midpoint ? lower : upper;
    }
    return nearest;
}

}  // namespace atr1000

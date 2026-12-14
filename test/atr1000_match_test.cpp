// SPDX-License-Identifier: GPL-3.0-or-later
#include "atr1000_match.h"
#include <cassert>

int main() {
    const auto bands = antenna_switch::defaultConfig();
    atr1000::Memory memories[atr1000::kMaxMemories] = {};
    memories[0].frequencyKHz = 14100;
    memories[79].frequencyKHz = 14275;
    assert(atr1000::matchMemory(bands, 14174999, memories, 80) == 1);
    assert(atr1000::matchMemory(bands, 14175000, memories, 80) == 80);
    assert(atr1000::matchMemory(bands, 7000000, memories, 80) == 0);
    assert(atr1000::matchMemory(bands, 14350000, memories, 80) == 0);
    memories[1].frequencyKHz = 14200;
    assert(atr1000::matchMemory(bands, 14150000, memories, 80) == 1);
    assert(atr1000::matchMemory(bands, 14150001, memories, 80) == 2);
    assert(atr1000::matchMemory(bands, 14300000, memories, 80) == 80);
    memories[2].frequencyKHz = 14200;
    assert(atr1000::matchMemory(bands, 14100000, memories, 80) == 0);
    return 0;
}

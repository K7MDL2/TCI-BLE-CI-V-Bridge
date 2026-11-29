// SPDX-License-Identifier: GPL-3.0-or-later
#include "antenna_switch.h"

#include <cassert>
#include <cstring>

int main() {
    using namespace antenna_switch;

    Config config = defaultConfig();
    assert(validConfig(config));
    assert(config.mode == Mode::Parallel);
    assert(config.bandLineCount == kBandLineCount);
    for (size_t i = 0; i < kOutputLineCount; ++i) assert(config.activeHigh[i] == 1);
    assert(config.count >= 10);
    for (size_t i = 0; i < config.count; ++i) assert(config.bands[i].output == 1);

    assert(findBand(config, 1800000) == 0);
    assert(findBand(config, 1999999) == 0);
    assert(findBand(config, 2000000) == -1);
    assert(findBand(config, 145000000) >= 0);
    assert(findBand(config, 1440000000) == -1);
    bool levels[kOutputLineCount];
    outputLevels(config, 0, false, levels);
    assert(levels[0]);
    for (size_t i = 1; i < kOutputLineCount; ++i) assert(!levels[i]);
    outputLevels(config, -1, false, levels);
    for (bool level : levels) assert(!level);
    outputLevels(config, -1, true, levels);
    assert(levels[6]);
    for (size_t i = 0; i < kBandLineCount; ++i) assert(!levels[i]);
    config.bands[0].output = 6;
    outputLevels(config, 0, false, levels);
    for (size_t i = 0; i < 5; ++i) assert(!levels[i]);
    assert(levels[5]);
    config.bands[0].output = 1;
    config.activeHigh[0] = 0;
    outputLevels(config, 0, false, levels);
    assert(!levels[0]);
    for (size_t i = 1; i < kOutputLineCount; ++i) assert(!levels[i]);
    config.activeHigh[0] = 1;
    config.activeHigh[1] = 0;
    outputLevels(config, -1, false, levels);
    assert(!levels[0] && levels[1]);
    for (size_t i = 2; i < kOutputLineCount; ++i) assert(!levels[i]);
    config.activeHigh[1] = 1;
    config.activeHigh[6] = 0;
    outputLevels(config, -1, false, levels);
    assert(levels[6]);
    outputLevels(config, -1, true, levels);
    assert(!levels[6]);
    config.activeHigh[6] = 1;

    config.bands[1].lowHz = config.bands[0].highHz - 1;
    assert(!validConfig(config));
    config = defaultConfig();
    config.bands[0].output = 7;
    assert(!validConfig(config));

    config = defaultConfig(5);
    assert(config.bandLineCount == 5);
    assert(validConfig(config));
    config.bands[0].output = 5;
    assert(validConfig(config));
    outputLevels(config, 0, false, levels);
    assert(!levels[0] && !levels[1] && !levels[2] && !levels[3] && levels[4]);
    assert(!levels[5] && !levels[6]);
    outputLevels(config, 0, true, levels);
    assert(levels[4] && levels[6]);
    assert(!levels[5]);
    config.bands[0].output = 6;
    assert(!validConfig(config));
    config = defaultConfig();
    config.mode = Mode::Encoded4Bit;
    config.bands[0].output = 0xA;
    assert(validConfig(config));
    outputLevels(config, 0, false, levels);
    assert(!levels[0] && levels[1] && !levels[2] && levels[3]);
    assert(!levels[4] && !levels[5] && !levels[6]);
    config.activeHigh[1] = 0;
    outputLevels(config, 0, true, levels);
    assert(!levels[0] && !levels[1] && !levels[2] && levels[3]);
    assert(!levels[4] && !levels[5] && levels[6]);
    config.activeHigh[1] = 1;
    config.bands[0].output = 16;
    assert(!validConfig(config));

    config = defaultConfig();
    config.bandLineCount = static_cast<uint8_t>(kBandLineCount + 1);
    assert(!validConfig(config));
    config = defaultConfig();
    config.activeHigh[6] = 2;
    assert(!validConfig(config));
    config = defaultConfig();
    config.count = static_cast<uint8_t>(kMaxBands + 1);
    assert(!validConfig(config));
    config = defaultConfig();
    std::strcpy(config.bands[0].name, "bad|name");
    assert(!validConfig(config));

    config = defaultConfig();
    Band& transverter = config.bands[config.count++];
    std::strcpy(transverter.name, "122GHz");
    transverter.lowHz = 121900000000ULL;
    transverter.highHz = 122100000000ULL;
    transverter.output = 1;
    assert(validConfig(config));
    assert(findBand(config, 122000000000ULL) == config.count - 1);
}

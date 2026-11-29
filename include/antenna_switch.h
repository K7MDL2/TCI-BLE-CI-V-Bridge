// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace antenna_switch {

constexpr size_t kMaxBands = 32;
constexpr size_t kBandLineCount = 6;
constexpr size_t kOutputLineCount = 7;
constexpr size_t kPttLineIndex = 6;
constexpr uint8_t kConfigVersion = 3;

enum class Mode : uint8_t {
    Parallel = 0,
    Encoded4Bit = 1,
};

struct Band {
    char name[16];
    uint64_t lowHz;
    uint64_t highHz;
    uint8_t output;
};

struct Config {
    uint8_t version;
    Mode mode;
    uint8_t activeHigh[kOutputLineCount];
    uint8_t bandLineCount;
    uint8_t count;
    Band bands[kMaxBands];
};

Config defaultConfig(uint8_t bandLineCount = kBandLineCount);
bool validConfig(const Config& config);
int findBand(const Config& config, uint64_t frequencyHz);
void outputLevels(const Config& config, int bandIndex, bool ptt, bool levels[kOutputLineCount]);
const char* modeName(Mode mode);

}  // namespace antenna_switch

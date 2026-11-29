// SPDX-License-Identifier: GPL-3.0-or-later
#include "antenna_switch.h"

#include <cstring>

namespace antenna_switch {
namespace {

struct DefaultBand {
    const char* name;
    uint64_t lowHz;
    uint64_t highHz;
};

constexpr DefaultBand kDefaultBands[] = {
    {"160m", 1800000, 2000000},
    {"80m", 3500000, 4000000},
    {"60m", 5330500, 5406500},
    {"40m", 7000000, 7300000},
    {"30m", 10100000, 10150000},
    {"20m", 14000000, 14350000},
    {"17m", 18068000, 18168000},
    {"15m", 21000000, 21450000},
    {"12m", 24890000, 24990000},
    {"10m", 28000000, 29700000},
    {"6m", 50000000, 54000000},
    {"2m", 144000000, 148000000},
    {"1.25m", 222000000, 225000000},
    {"70cm", 420000000, 450000000},
    {"33cm", 902000000, 928000000},
    {"23cm", 1240000000, 1300000000},
};

bool validName(const char* name) {
    if (!name || !*name || !std::memchr(name, '\0', 16)) return false;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p; ++p) {
        if (!( (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
               (*p >= '0' && *p <= '9') || *p == ' ' || *p == '-' || *p == '_' || *p == '.')) {
            return false;
        }
    }
    return true;
}

}  // namespace

Config defaultConfig(uint8_t bandLineCount) {
    Config config{};
    config.version = kConfigVersion;
    config.mode = Mode::Parallel;
    for (size_t i = 0; i < kOutputLineCount; ++i) config.activeHigh[i] = 1;
    config.bandLineCount = bandLineCount;
    config.count = sizeof(kDefaultBands) / sizeof(kDefaultBands[0]);
    for (size_t i = 0; i < config.count; ++i) {
        Band& band = config.bands[i];
        std::strncpy(band.name, kDefaultBands[i].name, sizeof(band.name) - 1);
        band.lowHz = kDefaultBands[i].lowHz;
        band.highHz = kDefaultBands[i].highHz;
        band.output = 1;
    }
    return config;
}

bool validConfig(const Config& config) {
    if (config.version != kConfigVersion ||
        (config.mode != Mode::Parallel && config.mode != Mode::Encoded4Bit) ||
        config.bandLineCount == 0 || config.bandLineCount > kBandLineCount ||
        config.count > kMaxBands) {
        return false;
    }
    for (size_t i = 0; i < kOutputLineCount; ++i) {
        if (config.activeHigh[i] > 1) return false;
    }
    for (size_t i = 0; i < config.count; ++i) {
        const Band& band = config.bands[i];
        if (!validName(band.name) || band.lowHz >= band.highHz ||
            (config.mode == Mode::Parallel &&
             (band.output < 1 || band.output > config.bandLineCount)) ||
            (config.mode == Mode::Encoded4Bit && band.output > 15)) {
            return false;
        }
        for (size_t j = 0; j < i; ++j) {
            const Band& prior = config.bands[j];
            if (band.lowHz < prior.highHz && prior.lowHz < band.highHz) return false;
        }
    }
    return true;
}

int findBand(const Config& config, uint64_t frequencyHz) {
    for (size_t i = 0; i < config.count; ++i) {
        if (frequencyHz >= config.bands[i].lowHz && frequencyHz < config.bands[i].highHz) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void outputLevels(const Config& config, int bandIndex, bool ptt, bool levels[kOutputLineCount]) {
    const bool matched = bandIndex >= 0 && static_cast<size_t>(bandIndex) < config.count;
    const uint8_t output = matched ? config.bands[bandIndex].output : 0;
    for (size_t i = 0; i < kOutputLineCount; ++i) {
        bool active = false;
        if (i == kPttLineIndex) {
            active = ptt;
        } else if (matched && i < config.bandLineCount && config.mode == Mode::Parallel) {
            active = output == i + 1;
        } else if (matched && config.mode == Mode::Encoded4Bit && i < 4) {
            active = (output & (1U << i)) != 0;
        }
        levels[i] = config.activeHigh[i] ? active : !active;
    }
}

const char* modeName(Mode mode) {
    return mode == Mode::Encoded4Bit ? "encoded-4-bit" : "parallel";
}

}  // namespace antenna_switch

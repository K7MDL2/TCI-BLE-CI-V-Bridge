// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpa100_civ.h"

#include <cstdio>
#include <cstring>
#include <vector>

static std::vector<std::vector<uint8_t>> sent;
static void capture(const uint8_t* d, size_t n, void*) { sent.emplace_back(d, d + n); }

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

int main() {
    uint8_t f[gpa100::kFrequencyFrameSize];
    gpa100::buildFrequencyFrame(21011600, 0xE0, f);
    const uint8_t expect[] = {0xFE, 0xFE, 0xE0, 0xA4, 0x03, 0x00, 0x16, 0x01, 0x21, 0x00, 0xFD};
    CHECK(!std::memcmp(f, expect, sizeof(expect)));
    gpa100::buildFrequencyFrame(144200000, 0xE0, f);
    CHECK(f[5] == 0x00 && f[6] == 0x00 && f[7] == 0x20 && f[8] == 0x44 && f[9] == 0x01);

    uint8_t p[gpa100::kPttFrameSize];
    const uint8_t pttOn[] = {0xFE, 0xFE, 0xE0, 0xA4, 0x1C, 0x00, 0x01, 0xFD};
    CHECK(gpa100::buildPttFrame(true, 0xE0, p) == sizeof(pttOn) && !std::memcmp(p, pttOn, sizeof(pttOn)));
    CHECK(gpa100::buildPttFrame(false, 0xE0, p) == 8 && p[6] == 0x00 && p[7] == 0xFD);

    // Pairing handshake: 61 and 62 are echoed, 63 answers paired then access granted.
    const uint8_t hello[] = {0xFE, 0xF1, 0x00, 0x61, 'x', 0xFD};
    CHECK(!gpa100::handleData(hello, sizeof(hello), 0, capture, nullptr));
    CHECK(sent.size() == 1 && sent[0][3] == 0x61);
    sent.clear();
    const uint8_t token[] = {0xFE, 0xF1, 0x00, 0x63, 0xEE, 0x39, 0x09, 0x10, 0xFD};
    CHECK(gpa100::handleData(token, sizeof(token), 0, capture, nullptr));
    CHECK(sent.size() == 2 && sent[0][4] == 0x01 && sent[1][3] == 0x64);
    sent.clear();

    // Frequency read answered to the asker, even with two frames in one write.
    const uint8_t read[] = {0xFE, 0xFE, 0xA4, 0xE0, 0x03, 0xFD, 0xFE, 0xFE, 0xA4, 0xE0, 0x19, 0x00, 0xFD};
    gpa100::handleData(read, sizeof(read), 7074000, capture, nullptr);
    CHECK(sent.size() == 2 && sent[0].size() == 11 && sent[0][2] == 0xE0 && sent[0][5] == 0x00 &&
          sent[0][6] == 0x40 && sent[0][7] == 0x07 && sent[0][8] == 0x07);
    CHECK(sent[1].size() == 8 && sent[1][6] == 0xA4);
    sent.clear();

    // Transmit-status poll (1C 00) is answered with the current PTT state.
    const uint8_t poll[] = {0xFE, 0xFE, 0xA4, 0xE0, 0x1C, 0x00, 0xFD};
    gpa100::handleData(poll, sizeof(poll), 0, capture, nullptr);
    const uint8_t rx[] = {0xFE, 0xFE, 0xE0, 0xA4, 0x1C, 0x00, 0x00, 0xFD};
    CHECK(sent.size() == 1 && sent[0].size() == sizeof(rx) && !std::memcmp(sent[0].data(), rx, sizeof(rx)));
    sent.clear();
    gpa100::handleData(poll, sizeof(poll), 0, capture, nullptr, true);
    CHECK(sent.size() == 1 && sent[0][6] == 0x01);
    sent.clear();

    // Frames for other addresses and garbage get no reply.
    const uint8_t other[] = {0xFE, 0xFE, 0x94, 0xE0, 0x03, 0xFD, 0x01, 0x02};
    gpa100::handleData(other, sizeof(other), 0, capture, nullptr);
    CHECK(sent.empty());

    if (!failures) std::printf("gpa100_civ tests passed\n");
    return failures ? 1 : 0;
}

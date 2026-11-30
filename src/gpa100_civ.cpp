// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpa100_civ.h"

namespace gpa100 {

size_t buildFrequencyFrame(uint64_t hz, uint8_t dest, uint8_t* out) {
    out[0] = 0xFE;
    out[1] = 0xFE;
    out[2] = dest;
    out[3] = kRadioAddress;
    out[4] = 0x03;
    for (int i = 0; i < 5; ++i) {
        const uint8_t low = hz % 10;
        hz /= 10;
        const uint8_t high = hz % 10;
        hz /= 10;
        out[5 + i] = static_cast<uint8_t>((high << 4) | low);
    }
    out[10] = 0xFD;
    return kFrequencyFrameSize;
}

size_t buildPttFrame(bool tx, uint8_t dest, uint8_t* out) {
    const uint8_t frame[] = {0xFE, 0xFE, dest, kRadioAddress, 0x1C, 0x00, static_cast<uint8_t>(tx ? 0x01 : 0x00), 0xFD};
    for (size_t i = 0; i < sizeof(frame); ++i) out[i] = frame[i];
    return sizeof(frame);
}

bool handleData(const uint8_t* data, size_t length, uint64_t hz, SendFn send, void* context, bool tx) {
    bool granted = false;
    size_t start = 0;
    for (size_t i = 0; i < length; ++i) {
        if (data[i] != 0xFD) continue;
        const uint8_t* f = data + start;
        const size_t n = i - start + 1;
        start = i + 1;
        if (n >= 5 && f[0] == 0xFE && f[1] == 0xF1 && f[2] == 0x00) {
            const uint8_t reply[] = {0xFE, 0xF1, 0x00, f[3], 0xFD};
            const uint8_t paired[] = {0xFE, 0xF1, 0x00, 0x63, 0x01, 0xFD};
            const uint8_t access[] = {0xFE, 0xF1, 0x00, 0x64, 0xFD};
            if (f[3] == 0x63) {
                send(paired, sizeof(paired), context);
                send(access, sizeof(access), context);
                granted = true;
            } else if (f[3] == 0x61 || f[3] == 0x62) {
                send(reply, sizeof(reply), context);
            }
        } else if (n >= 6 && f[0] == 0xFE && f[1] == 0xFE && f[2] == kRadioAddress) {
            uint8_t out[kFrequencyFrameSize];
            if (f[4] == 0x03) {
                send(out, buildFrequencyFrame(hz, f[3], out), context);
            } else if (f[4] == 0x1C && n >= 7 && f[5] == 0x00) {
                // Transmit status: report the current PTT state, or the amp unkeys on its next poll.
                const uint8_t status[] = {0xFE, 0xFE, f[3], kRadioAddress, 0x1C, 0x00, static_cast<uint8_t>(tx ? 1 : 0), 0xFD};
                send(status, sizeof(status), context);
            } else if (f[4] == 0x19 && n >= 7 && f[5] == 0x00) {
                const uint8_t id[] = {0xFE, 0xFE, f[3], kRadioAddress, 0x19, 0x00, kRadioAddress, 0xFD};
                send(id, sizeof(id), context);
            }
        }
    }
    return granted;
}

}  // namespace gpa100

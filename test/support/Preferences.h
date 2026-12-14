// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

class Preferences {
public:
    static uint8_t bytes[128];
    static size_t length;
    static bool available;
    bool begin(const char*, bool) { return available; }
    void end() {}
    size_t getBytesLength(const char*) { return length; }
    size_t getBytes(const char*, void* out, size_t size) {
        if (size != length) return 0;
        std::memcpy(out, bytes, size);
        return size;
    }
    size_t putBytes(const char*, const void* data, size_t size) {
        if (size > sizeof(bytes)) return 0;
        std::memcpy(bytes, data, size);
        length = size;
        return size;
    }
    bool remove(const char*) { length = 0; return true; }
};

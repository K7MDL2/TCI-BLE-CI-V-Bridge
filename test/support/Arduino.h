// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

extern uint32_t testNow;
inline uint32_t millis() { return testNow; }
inline size_t strlcpy(char* dst, const char* src, size_t size) {
    const size_t n = std::strlen(src);
    if (size) {
        const size_t copy = n < size - 1 ? n : size - 1;
        std::memcpy(dst, src, copy);
        dst[copy] = 0;
    }
    return n;
}
struct Print {
    template <typename... Args> void printf(const char*, Args...) {}
    void println(const char*) {}
};
extern Print Serial;
using portMUX_TYPE = int;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(mux) (void)(mux)
#define portEXIT_CRITICAL(mux) (void)(mux)
#define pdMS_TO_TICKS(ms) (ms)
#define pdPASS 1
inline void vTaskDelay(uint32_t) {}
inline int xTaskCreate(void (*)(void*), const char*, int, void*, int, void*) { return pdPASS; }

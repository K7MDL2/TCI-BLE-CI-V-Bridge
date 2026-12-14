// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <vector>
enum WStype_t { WStype_CONNECTED, WStype_DISCONNECTED, WStype_ERROR, WStype_BIN };
struct WebSocketsClient {
    std::function<void(WStype_t, uint8_t*, size_t)> callback;
    std::vector<std::vector<uint8_t>> sent;
    void onEvent(std::function<void(WStype_t, uint8_t*, size_t)> cb) { callback = cb; }
    void setReconnectInterval(unsigned long) {}
    void setBinaryPayloadLimit(size_t) {}
    void begin(const char*, uint16_t, const char*, const char*) {}
    void disconnect() {}
    void loop() {}
    bool sendBIN(const uint8_t* data, size_t size) {
        sent.emplace_back(data, data + size);
        return true;
    }
};

// Host stub: what uart_protocol.cpp needs of a WebSocket.
#pragma once
#include <stddef.h>
#include <stdint.h>
struct AsyncWebSocket {
    size_t count() const { return 0; }
    void   binaryAll(const uint8_t*, size_t) {}
    bool   availableForWriteAll() const { return true; }
};

/**
 * @file ws_outbox.h
 * @brief What waits for the WebSocket clients: frames in pieces of some KB, one piece on its way at a time
 *
 * AsyncWebSocket sends the next message only when the other end has confirmed the last one, 100 ms and more with a phone at the access
 * point of the device. With one message for each frame its queue grew faster than it went, in the internal RAM, until nothing was left of
 * that. Here the frames wait instead, and all that came together goes with the next message. No Arduino code: test/host/test_ws_out.cpp.
 */
#pragma once
#include <memory>
#include <string.h>
#include <vector>
#include <esp_heap_caps.h>
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"      // CONFIG_SPIRAM: every file must see the same answer
#endif

class WsOutbox {
public:
#ifdef CONFIG_SPIRAM
    static constexpr size_t PIECE = 4096, PIECES = 16;      // malloc() takes them from the PSRAM, see setup()
#else
    static constexpr size_t PIECE = 1400, PIECES = 12;
#endif
    static constexpr uint32_t GONE_MS = 8000;               // a client that confirms nothing for so long is let go

    static constexpr int CONNECTED = 1;                     // WS_CONNECTED, whose header not everybody needs

    size_t waiting() const { return _bytes; }
    void   clear() { while (_count) pop(); _full = _held = false; }

    /** A whole frame. Without room for it the clients that hold everything up are let go with the next pump(). */
    void add(const uint8_t* head, size_t headLen, const uint8_t* data, size_t dataLen, uint8_t crc) {
        const size_t len = headLen + dataLen + 1;
        if (!_count || last().size() + len > PIECE) {
            if (_count == PIECES || heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < 3 * PIECE) { _full = true; return; }
            _piece[(_first + _count) % PIECES] = std::make_shared<std::vector<uint8_t>>();
            _count++;
            last().reserve(PIECE);
        }
        std::vector<uint8_t>& p = last();
        p.insert(p.end(), head, head + headLen);
        if (dataLen) p.insert(p.end(), data, data + dataLen);
        p.push_back(crc);
        _bytes += len;
    }

    /** Sends the next piece if all clients have confirmed the last one. may(number of a client): it may hear this, see access.h */
    template <class Ws, class May> void pump(Ws& ws, uint32_t now, May may) {
        const auto hears = [&](auto& c) { return c.status() == CONNECTED && may(c.id()); };
        bool anyone = false, busy = false;
        for (auto& c : ws.getClients()) if (hears(c)) { anyone = true; busy = busy || c.queueLen(); }
        if (!anyone) { clear(); return; }
        if (!busy) {
            _held = false;
            if (!_count) return;
            for (auto& c : ws.getClients()) if (hears(c)) c.binary(_piece[_first]);
            pop();
            return;
        }
        if (!_held) { _held = true; _since = now; }
        if (!_full && now - _since < GONE_MS) return;
        for (auto& c : ws.getClients()) if (hears(c) && c.queueLen()) c.close();
        _full = _held = false;
    }

private:
    std::shared_ptr<std::vector<uint8_t>> _piece[PIECES];
    size_t   _first = 0, _count = 0, _bytes = 0;
    uint32_t _since = 0;
    bool     _held = false, _full = false;

    std::vector<uint8_t>& last() { return *_piece[(_first + _count - 1) % PIECES]; }
    void pop() { _bytes -= _piece[_first]->size(); _piece[_first].reset(); _first = (_first + 1) % PIECES; _count--; }
};

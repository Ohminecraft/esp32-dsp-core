// Host stub: a WebSocket as AsyncWebSocket.cpp 3.3 has it. Each client has a queue, and only one message of it is on its way: the next one goes
// when the other end has confirmed that one (_runQueue()).
#pragma once
#include <deque>
#include <list>
#include <memory>
#include <string>
#include <vector>
#include <stddef.h>
#include <stdint.h>
enum AwsClientStatus { WS_DISCONNECTED, WS_CONNECTED, WS_DISCONNECTING };
using AsyncWebSocketSharedBuffer = std::shared_ptr<std::vector<uint8_t>>;
struct AsyncWebSocketClient {
    AwsClientStatus state = WS_CONNECTED;
    std::deque<AsyncWebSocketSharedBuffer> queue;
    std::vector<std::string> got;               // one entry per message
    AwsClientStatus status() const { return state; }
    size_t queueLen() const { return queue.size(); }
    void   close(uint16_t = 0, const char* = nullptr) { state = WS_DISCONNECTING; }
    void   confirm() { if (!queue.empty()) { got.emplace_back((const char*)queue.front()->data(), queue.front()->size()); queue.pop_front(); } }
};
struct AsyncWebSocket {
    std::list<AsyncWebSocketClient> clients;
    std::list<AsyncWebSocketClient>& getClients() { return clients; }
    size_t count() const { size_t n = 0; for (auto& c : clients) n += c.state == WS_CONNECTED; return n; }
    void   binaryAll(AsyncWebSocketSharedBuffer b) { for (auto& c : clients) if (c.state == WS_CONNECTED) c.queue.push_back(b); }
    void   binaryAll(const uint8_t* d, size_t n) { binaryAll(std::make_shared<std::vector<uint8_t>>(d, d + n)); }
    bool   availableForWriteAll() const { return true; }
};

// Host stub: a WebSocket as AsyncWebSocket.cpp 3.3 has it. Each client has a queue, and only one message of it is on its way: the next one goes
// when the other end has confirmed that one (_runQueue()). And as much of the server as web_server.cpp uses.
#pragma once
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <vector>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
enum AwsClientStatus { WS_DISCONNECTED, WS_CONNECTED, WS_DISCONNECTING };
enum AwsFrameType { WS_CONTINUATION, WS_TEXT, WS_BINARY };
enum AwsEventType { WS_EVT_CONNECT, WS_EVT_DISCONNECT, WS_EVT_PING, WS_EVT_PONG, WS_EVT_ERROR, WS_EVT_DATA };
struct AwsFrameInfo { uint8_t message_opcode; uint32_t num; uint8_t final, masked, opcode; uint64_t len; uint8_t mask[4]; uint64_t index; };
using AsyncWebSocketSharedBuffer = std::shared_ptr<std::vector<uint8_t>>;
struct HostIp { struct Text { const char* c_str() const { return "host"; } }; Text toString() const { return {}; } };
struct AsyncWebSocketClient {
    AwsClientStatus state = WS_CONNECTED;
    std::deque<AsyncWebSocketSharedBuffer> queue;
    std::vector<std::string> got;               // one entry per message
    uint32_t number = 0;
    uint32_t id() const { return number; }
    HostIp remoteIP() const { return {}; }
    AwsClientStatus status() const { return state; }
    size_t queueLen() const { return queue.size(); }
    void   close(uint16_t = 0, const char* = nullptr) { state = WS_DISCONNECTING; }
    void   confirm() { if (!queue.empty()) { got.emplace_back((const char*)queue.front()->data(), queue.front()->size()); queue.pop_front(); } }
    bool   binary(AsyncWebSocketSharedBuffer b) { queue.push_back(b); return true; }
    bool   binary(const uint8_t* d, size_t n) { return binary(std::make_shared<std::vector<uint8_t>>(d, d + n)); }
};
struct AsyncWebSocket;
typedef std::function<void(AsyncWebSocket*, AsyncWebSocketClient*, AwsEventType, void*, uint8_t*, size_t)> HostWsEvent;
struct AsyncWebSocket {
    std::list<AsyncWebSocketClient> clients;
    HostWsEvent event;
    AsyncWebSocket(const char* = "") {}
    void onEvent(HostWsEvent e) { event = e; }
    void cleanupClients() {}
    std::list<AsyncWebSocketClient>& getClients() { return clients; }
    size_t count() const { size_t n = 0; for (auto& c : clients) n += c.state == WS_CONNECTED; return n; }
    bool   availableForWriteAll() const { return true; }
};
enum { HTTP_GET = 1, HTTP_POST = 2, HTTP_ANY = 255 };
struct AsyncWebHeader { struct Value { int indexOf(const char*) const { return -1; } }; Value value() const { return {}; } };
struct AsyncWebServerResponse { int code; void addHeader(const char*, const char*) {} };
struct AsyncWebServerRequest {
    int how = HTTP_GET, code = 0;
    std::string path;
    struct Url { std::string s; bool startsWith(const char* p) const { return s.compare(0, strlen(p), p) == 0; } };
    AsyncWebServerResponse res;
    Url url() const { return { path }; }
    int method() const { return how; }
    const AsyncWebHeader* getHeader(const char*) { return nullptr; }
    void send(int c, const char* = "", const char* = "") { code = c; }
    void send(AsyncWebServerResponse* r) { code = r->code; }
    AsyncWebServerResponse* beginResponse(int c, const char* = "", const uint8_t* = nullptr, size_t = 0) { res.code = c; return &res; }
};
typedef std::function<void(AsyncWebServerRequest*)> HostRequest;
struct HostRoute {
    std::string path; int how; HostRequest then; std::function<void(AsyncWebServerRequest*, uint8_t*, size_t, size_t, size_t)> body; std::function<bool(AsyncWebServerRequest*)> filter;
    HostRoute& setFilter(std::function<bool(AsyncWebServerRequest*)> f) { filter = f; return *this; }
};
struct AsyncWebServer {
    std::list<HostRoute> routes;
    HostRequest other;
    AsyncWebSocket* ws = nullptr;
    static inline AsyncWebServer* last;
    AsyncWebServer(int) { last = this; }
    HostRoute& on(const char* p, int how, HostRequest then, std::nullptr_t = nullptr, decltype(HostRoute::body) body = nullptr) { routes.push_back({ p, how, then, body }); return routes.back(); }
    void onNotFound(HostRequest then) { other = then; }
    void addHandler(AsyncWebSocket* w) { ws = w; }
    void begin() {}
    void end() {}
    /** The first route that fits, as the server does it. Returns the code. */
    int request(int how, const char* path, std::string body = "") {
        AsyncWebServerRequest r; r.how = how; r.path = path;
        for (auto& o : routes) {
            const bool all = o.path.back() == '*';
            if (!(o.how & how) || (all ? r.path.compare(0, o.path.size() - 1, o.path, 0, o.path.size() - 1) != 0 : o.path != r.path) || (o.filter && !o.filter(&r))) continue;
            if (o.body && body.size()) o.body(&r, (uint8_t*)body.data(), body.size(), 0, body.size());
            o.then(&r);
            return r.code;
        }
        other(&r);
        return r.code;
    }
};

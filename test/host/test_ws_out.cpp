// What the device sends to the app over WiFi (UartProtocol, ws_outbox.h) when the other end confirms slowly, as a phone at the access point of
// the device does. Messages below 1 KB are in the internal RAM: with one for each frame they took all of it, and the firmware crashed.
#include <Arduino.h>
#include <ESPAsyncWebServer.h>
#include <hal/usb_serial_jtag_ll.h>
#include "control/uart_protocol.h"

HardwareSerial Serial, Serial0, Serial2;
uint32_t g_ms = 0;
static int fails = 0;
static void check(bool ok, const char* name, double is) { printf("%s  WebSocket: %s (%g)\n", ok ? "PASS" : "FAIL", name, is); if (!ok) fails++; }

template <class P> static void pump(P& p) { if constexpr (requires { p.pumpWs(); }) p.pumpWs(); }       // each ms, on the control task

static size_t internalBytes(AsyncWebSocket& ws) {
    size_t n = 0;
    for (auto& c : ws.clients) for (auto& b : c.queue) n += 80 + (b->capacity() < 1024 ? b->capacity() : 0);      // 80: what belongs to a message
    return n;
}
static std::string all(const AsyncWebSocketClient& c) { std::string s; for (auto& m : c.got) s += m; return s; }
static bool wholeFrames(const AsyncWebSocketClient& c) {
    for (auto& m : c.got) {
        size_t i = 0;
        while (i + 7 <= m.size() && (uint8_t)m[i] == 0xAA && (uint8_t)m[i + 1] == 0x55) i += 7 + (uint8_t)m[i + 4] + 256 * (uint8_t)m[i + 5];
        if (i != m.size()) return false;
    }
    return true;
}

struct Device {
    UartProtocol p; AsyncWebSocket ws; std::string sent; uint32_t n = 0; size_t most = 0;
    Device(int clients) { p.init(); p.setWebSocket(&ws); ws.clients.resize(clients); }
    void frame(size_t len) {
        uint8_t d[64]; for (size_t i = 0; i < len; i++) d[i] = (uint8_t)(n * 7 + i);
        const size_t was = Serial.out.size();
        p.sendFrame(0x59, 0xF0, d, (uint16_t)len); n++;
        sent += Serial.out.substr(was);
    }
    // `every[k]`: client k confirms so often (ms), 0 = never
    void run(uint32_t ms, uint32_t framesPerS, std::vector<uint32_t> every) {
        for (uint32_t t = 1; t <= ms; t++) {
            g_ms++;
            for (uint32_t k = g_ms * framesPerS / 1000 - (g_ms - 1) * framesPerS / 1000; k; k--) frame(5);
            pump(p);
            size_t i = 0;
            for (auto& c : ws.clients) { const uint32_t e = every[i++]; if (e && g_ms % e == 0) c.confirm(); }
            most = std::max(most, internalBytes(ws));
        }
    }
};

int main() {
    {   Device d(1); auto& phone = d.ws.clients.front();
        d.run(20000, 150, { 120 });                             // the System tab and the log open
        check(d.most < 3000, "a slow phone: most bytes in the internal RAM", (double)d.most);
        d.run(1000, 0, { 120 });
        check(all(phone) == d.sent && wholeFrames(phone), "everything arrives, in order, in whole frames", (double)phone.got.size()); }
    {   Device d(1); auto& c = d.ws.clients.front();
        d.run(1000, 20, { 5 });
        check(all(c) == d.sent && c.got.size() >= 18, "a fast one gets each frame at once", (double)c.got.size()); }
    {   Device d(1); auto& c = d.ws.clients.front();
        d.p.startBatch(); for (int i = 0; i < 600; i++) d.frame(60); d.p.endBatch();
        const size_t bytes = d.sent.size();
        d.run(3000, 0, { 100 });
        check(all(c) == d.sent && wholeFrames(c), "a state dump at once, bytes", (double)bytes);
        check(c.got.size() < 15, "in few messages", (double)c.got.size()); }
    {   Device d(2); auto &here = d.ws.clients.front(), &gone = d.ws.clients.back();
        d.run(5000, 150, { 20, 150 });
        d.run(20000, 150, { 20, 0 });                           // the second one goes to sleep or out of reach
        check(gone.state != WS_CONNECTED && d.most < 3000, "one that no longer answers is let go, most bytes in the internal RAM", (double)d.most);
        d.run(200, 0, { 20, 0 });
        check(here.state == WS_CONNECTED && all(here) == d.sent, "and the other one misses nothing", (double)here.got.size()); }
    {   Device d(1); auto& c = d.ws.clients.front();
        d.run(6000, 1500, { 0 });
        d.frame(5);
        check(c.state != WS_CONNECTED && d.ws.count() == 0, "more than there is room for: let go as well", c.state);
        d.ws.clients.clear(); d.ws.clients.resize(1); d.sent.clear();
        d.run(100, 20, { 5 });
        check(all(d.ws.clients.front()) == d.sent, "a new one gets nothing of what the old one missed", (double)d.sent.size()); }
    return fails ? 1 : 0;
}

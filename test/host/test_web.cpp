// The WebSocket of the device with its password (access.*) and the firmware that comes over WiFi (fw_update.*).
//   web.exe          tests without an app
//   web.exe serve    a device for test_web.mjs: join|leave <app>, send <app> <hex>, ms <n>, old | trial | bad, flash. It answers with lines "to <app> <hex>" and "."
#include <Arduino.h>
#include <hal/usb_serial_jtag_ll.h>
#include <iostream>
#include <sstream>
#include "fake_nvs.h"
#include "control/wifi/web_server.h"
#include "utils/firmware_info.h"

void logPrintf(Print*, const char*, ...) {}

HardwareSerial Serial, Serial0, Serial2;
uint32_t g_ms = 0;
static int fails = 0;
static void check(bool ok, const char* name, double is = 0) { printf("%s  web: %s (%g)\n", ok ? "PASS" : "FAIL", name, is); if (!ok) fails++; }

static UartProtocol g_uart;
static std::vector<int> g_commands;             // what reached the ParamController
static int g_joined = 0;                        // POST /api/wifi/...
int  WiFiManager::getScanCount() const { return 0; }
void WiFiManager::startScan() {}
void WiFiManager::setSTAMode(const char*, const char*, IPAddress, IPAddress, IPAddress) { g_joined++; }
void WiFiManager::setAPMode() { g_joined++; }
void ParamController::handleCommand(const UartCommand& c) {
    g_commands.push_back(c.cmd);
    if (c.cmd != 0x0A) return;
    FirmwareInfo::report(g_uart); g_access.report(g_uart); g_update.report(g_uart); g_uart.sendAck(0xF0, 0);
}

static WiFiManager g_wifi;
alignas(ParamController) static uint8_t g_params[sizeof(ParamController)];
static DspWebServer g_server;
static AsyncWebSocket& ws() { return *AsyncWebServer::last->ws; }
static AsyncWebSocketClient* app(uint32_t id) { for (auto& c : ws().clients) if (c.number == id) return &c; return nullptr; }
static void join(uint32_t id) { ws().clients.emplace_back(); ws().clients.back().number = id; ws().event(&ws(), app(id), WS_EVT_CONNECT, nullptr, nullptr, 0); }
static void leave(uint32_t id) { ws().event(&ws(), app(id), WS_EVT_DISCONNECT, nullptr, nullptr, 0); ws().clients.remove_if([id](auto& c) { return c.number == id; }); }

/** A message as it comes out of the network: in pieces of a TCP segment; frames: cut into so many WebSocket frames, which a browser may do */
static void message(uint32_t id, std::string m, size_t frames = 1, size_t piece = 1436) {
    const size_t each = (m.size() + frames - 1) / frames;
    for (size_t f = 0, at = 0; f < frames; f++) {
        AwsFrameInfo i = {};
        i.message_opcode = WS_BINARY; i.opcode = f ? WS_CONTINUATION : WS_BINARY; i.num = (uint32_t)f; i.final = f + 1 == frames; i.len = std::min(each, m.size() - at);
        for (; i.index < i.len; ) {
            const size_t n = std::min(piece, (size_t)(i.len - i.index));
            ws().event(&ws(), app(id), WS_EVT_DATA, &i, (uint8_t*)&m[at], n);
            at += n; i.index += n;
        }
    }
}
static std::string frame(uint8_t cmd, std::string data = "") {
    std::string f = { (char)0xAA, 0x55, (char)cmd, (char)0xF0, (char)data.size(), (char)(data.size() >> 8) };
    f += data;
    char crc = 0; for (size_t i = 2; i < f.size(); i++) crc ^= f[i];
    return f + crc;
}
static std::string num(uint32_t v) { return std::string((const char*)&v, 4); }

static bool g_silent = false, g_wifiGood = true;
static int  g_loud = 0;                         // writes to the flash while there was sound
static FwUpdate::Action g_action = FwUpdate::NOTHING;
static void ms(uint32_t n) {
    for (; n; n--) {
        g_ms++;
        const size_t was = g_ota.flash.size();
        if (const auto a = g_update.service(g_silent, g_wifiGood, g_ms, g_uart)) g_action = a;
        g_loud += !g_silent && g_ota.flash.size() != was;
        g_silent = g_update.writing() && g_ms % 3 == 0 ? true : g_update.writing() && g_silent;      // it takes a moment to fade out
        g_uart.pumpWs(); g_server.loop();
        for (auto& c : ws().clients) c.confirm();
    }
}
/** The data of the last frame `cmd` that came to an app, "?" = none; they are taken */
static std::string last(uint32_t id, uint8_t cmd) {
    std::string r = "?";
    for (auto& m : app(id)->got) for (size_t i = 0; i + 7 <= m.size(); ) { const size_t n = (uint8_t)m[i + 4] + 256 * (uint8_t)m[i + 5]; if ((uint8_t)m[i + 2] == cmd) r = m.substr(i + 6, n); i += 7 + n; }
    app(id)->got.clear();
    return r;
}

static std::string image(size_t size, uint16_t chip = 9, uint16_t format = FirmwareInfo::DATA_FORMAT) {
    std::string b(size - 32, 0);
    for (size_t i = 0; i < b.size(); i++) b[i] = (char)(i * 7 + i / 251);
    b[0] = (char)0xE9; b[12] = (char)chip; b[13] = 0;
    FirmwareInfo is = FirmwareInfo::own; is.dataFormat = format;
    memcpy(&b[0x120], &is, sizeof(is));
    uint8_t h[32]; Sha256().add(b.data(), b.size()).end(h);
    return b.append((const char*)h, 32);
}
/** Sends all blocks as fast as they may go. Returns the last report. */
static std::string install(uint32_t id, const std::string& b, size_t until = SIZE_MAX) {
    message(id, frame(CMD_UPDATE, "\1" + num((uint32_t)b.size())));
    ms(2);
    std::string r = last(id, CMD_UPDATE_REPORT);
    for (size_t at = 0; at < std::min(b.size(), until) && r.size() == 12 && r[0] == 1; ) {
        const uint32_t written = *(const uint32_t*)&r[4];
        for (; at < b.size() && at - written < (size_t)(uint8_t)r[2] * 4096; at += 4096) message(id, frame(CMD_UPDATE_DATA, num((uint32_t)at) + b.substr(at, 4096)), at == 8192 ? 3 : 1);
        for (int i = 0; i < 20; i++) { ms(1); const std::string n = last(id, CMD_UPDATE_REPORT); if (n != "?") { r = n; break; } }
    }
    for (int i = 0; i < 50 && r[0] == 1; i++) { ms(1); const std::string n = last(id, CMD_UPDATE_REPORT); if (n != "?") r = n; }
    return r;
}
static std::string login(uint32_t id, const std::string& key) {
    message(id, frame(CMD_ACCESS, std::string(1, 0))); ms(2);
    const std::string r = last(id, CMD_ACCESS_REPORT);
    uint8_t p[32]; Sha256::hmac((const uint8_t*)key.data(), 32, (const uint8_t*)r.data() + 10, 16, p);
    message(id, frame(CMD_ACCESS, "\1" + std::string((const char*)p, 32))); ms(2);
    return last(id, CMD_ACCESS_REPORT);
}

static void tests() {
    {   uint8_t h[32]; const char* text = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        Sha256().add(text, 56).end(h);
        check(h[0] == 0x24 && h[1] == 0x8d && h[31] == 0xc1, "SHA-256 as in FIPS 180-4");
        Sha256::hmac((const uint8_t*)"Jefe", 4, (const uint8_t*)"what do ya want for nothing?", 28, h);
        check(h[0] == 0x5b && h[1] == 0xdc && h[31] == 0x43, "HMAC as in RFC 4231"); }

    // ── Password ──
    const std::string key(32, 'k'), salt = "saltsalt";
    join(1); join(2);
    message(1, frame(0x01, "123")); message(2, frame(0x0A));
    ms(2);
    check(g_commands.size() == 2 && last(1, CMD_ACCESS_REPORT) == std::string(1, 0) && last(2, 0xFE) != "?", "no password: everybody may", (double)g_commands.size());
    check(AsyncWebServer::last->request(HTTP_POST, "/api/wifi/ap") == 200 && g_joined == 1, "and the HTTP commands work");
    message(1, frame(CMD_ACCESS, "\2" + salt + key));
    ms(3);
    check(last(1, CMD_ACCESS_REPORT) == "\2", "who sets a password stays");
    const std::string told = last(2, CMD_ACCESS_REPORT);
    check(told.size() == 26 && told[0] == 1 && told.substr(2, 8) == salt, "the others are told to log in", (double)told.size());
    g_commands.clear();
    message(2, frame(0x01, "123")); message(2, frame(0x08, "1")); message(2, frame(CMD_ACCESS, "\3")); message(2, frame(CMD_ACCESS, "\2" + salt + key)); message(2, frame(CMD_UPDATE, "\1" + num(5000)));
    g_uart.sendFrame(0x5A, 0xF0, (const uint8_t*)"secret", 6);
    ms(5);
    check(g_commands.empty() && g_access.isSet() && !g_update.writing(), "until then nothing of them gets through", (double)g_commands.size());
    check(last(2, 0x5A) == "?" && last(1, 0x5A) == "secret", "and they hear nothing");
    check(AsyncWebServer::last->request(HTTP_POST, "/api/wifi/ap") == 403 && AsyncWebServer::last->request(HTTP_GET, "/api/info") == 403 && g_joined == 1 && AsyncWebServer::last->request(HTTP_GET, "/") == 200, "HTTP: only the page");
    for (int i = 0; i < 200; i++) message(2, frame(0x39));
    check(app(2)->queueLen() < 8, "one that asks and asks does not fill the memory", (double)app(2)->queueLen());
    ms(20); last(2, 0);
    const std::string no = login(2, std::string(32, 'x'));
    check(no[0] == 1 && no[1] == 2 && no.substr(10) != told.substr(10), "a wrong one: wait, and other random bytes", no[1]);
    check(login(2, key)[0] == 1, "the right one too early does not count");
    ms(2000);
    check(login(2, key) == "\2", "then it does");
    message(2, frame(0x0A)); ms(3);
    check(last(2, CMD_ACCESS_REPORT) == "\2" && g_commands.size() == 1, "and the app is in");
    join(3);
    std::string w;
    for (int i = 0; i < 5; i++) { w = login(3, std::string(32, 'x')); ms(2000); }
    check(w[1] == 30 && login(3, key)[0] == 1, "after five wrong ones it takes 30 s", w[1]);
    ms(28000);
    check(login(3, key) == "\2", "but not for ever");
    leave(3); join(3);
    check(login(3, std::string(32, 'k')) == "\2" && login(3, key) != "\1", "a new connection has to log in again");
    {   Access again; again.begin(); again.joined(9); check(again.isSet() && !again.may(9) && again.may(Access::USB), "it is still there after a restart"); }
    g_access.command(Access::USB, (const uint8_t*)("\2newsalt!" + key).data(), 41, g_uart);
    ms(3);
    check(last(1, CMD_ACCESS_REPORT)[0] == 1 && last(2, CMD_ACCESS_REPORT).substr(2, 8) == "newsalt!", "a new one, over USB: all of them log in again");
    check(login(1, key) == "\2", "with the new salt");
    g_access.command(Access::USB, (const uint8_t*)"\3", 1, g_uart);
    ms(3);
    check(!g_access.isSet() && g_access.may(2) && !g_nvs["access"].count("key") && last(2, CMD_ACCESS_REPORT) == std::string(1, 0), "none any more, over USB: everybody may, and they are told");

    // ── Firmware ──
    const std::string good = image(300000);
    check(install(1, good)[0] == 2 && g_ota.flash.size() == good.size() && !memcmp(g_ota.flash.data(), good.data(), good.size()) && g_ota.next, "every byte of it is in the other partition", (double)g_ota.flash.size());
    check(g_action == FwUpdate::RESTART && g_update.writing() && !g_loud, "then the device restarts, silent all the time", g_loud);
    const auto fresh = [] { g_update.~FwUpdate(); new (&g_update) FwUpdate(); const bool there = g_ota.there; g_ota = HostOta(); g_ota.there = there; g_action = FwUpdate::NOTHING; g_update.begin(); ms(1); for (auto& c : ws().clients) c.got.clear(); };
    const size_t heap = g_heap.bytes;
    struct Bad { const char* name; std::string file; uint8_t error; };
    std::string broken = good; broken[200000] ^= 1;
    for (const Bad& b : { Bad{ "one wrong bit", broken, FwUpdate::DAMAGED }, { "for the other chip", image(20000, 0), FwUpdate::OTHER_CHIP }, { "another data format", image(20000, 9, 99), FwUpdate::OTHER_FORMAT },
                          { "something else", std::string(20000, 'x'), FwUpdate::NOT_FIRMWARE }, { "a few bytes", good.substr(0, 100), FwUpdate::NOT_FIRMWARE } }) {
        fresh();
        const std::string r = install(1, b.file);
        check(r[0] == 0 && r[1] == b.error && !g_ota.next && !g_update.writing() && g_action == FwUpdate::NOTHING, (std::string("not installed: ") + b.name).c_str(), r[1]);
    }
    fresh(); g_ota.broken = true;
    check(install(1, good)[1] == FwUpdate::BAD_FLASH && !g_update.writing(), "the flash does not take it: the music goes on");
    fresh();
    check(install(1, std::string(0x350001, 'x'))[1] == FwUpdate::TOO_LARGE && !g_update.writing(), "too large");
    fresh(); install(1, good, 100000); leave(1); ms(5);
    check(!g_update.writing() && g_ota.aborted == 1 && !g_ota.next, "the app goes away in the middle: the music goes on");
    join(1); fresh(); install(1, good, 100000);
    message(2, frame(CMD_UPDATE_DATA, num(0) + good.substr(0, 4096))); message(2, frame(CMD_UPDATE, "\2"));
    ms(100);
    check(g_update.writing(), "another app cannot disturb it");
    ms(15000);
    check(!g_update.writing() && last(1, CMD_UPDATE_REPORT)[1] == FwUpdate::STOPPED, "nothing for 15 s: given up");
    message(1, frame(CMD_UPDATE, "\1" + num(300000))); ms(5); message(1, frame(CMD_UPDATE, "\2")); ms(5);
    check(!g_update.writing(), "stopped by the user");
    check(g_heap.bytes <= heap, "its memory is free again", (double)g_heap.bytes);
    g_ota.there = false; fresh();
    const std::string r = install(1, good);
    check(r[0] == 0 && r[1] == FwUpdate::NO_ROOM && *(const uint32_t*)&r[8] == 0, "the partition table of 2.0: needs USB once");
    g_ota.there = true;

    // ── On trial ──
    const auto trial = [&] { fresh(); g_ota.state = ESP_OTA_IMG_PENDING_VERIFY; g_ms = 1000; g_update.begin(); };
    trial(); ms(13000);
    check(!g_ota.kept && !g_update.writing() && install(1, good)[1] == FwUpdate::STOPPED, "a new firmware is on trial, and takes no other one yet");
    ms(3000);
    check(g_ota.kept == 1 && !g_update.writing(), "WiFi runs after 15 s: it stays", g_ota.kept);
    trial(); g_wifiGood = false; ms(100000);
    check(!g_ota.kept && g_action == FwUpdate::NOTHING, "WiFi does not run: it waits");
    ms(20000);
    check(!g_ota.kept && g_action == FwUpdate::GO_BACK, "and goes back to the one before after two minutes");
}

static void serve() {
    std::string l, what;
    while (std::getline(std::cin, l)) {
        std::istringstream in(l); uint32_t id = 0; std::string hex;
        in >> what;
        if (what == "join" && in >> id) join(id);
        else if (what == "leave" && in >> id) leave(id);
        else if (what == "ms" && in >> id) ms(id);
        else if (what == "old") { g_ota.there = false; g_update.begin(); }
        else if (what == "flash") { uint8_t h[32]; Sha256().add(g_ota.flash.data(), g_ota.flash.size()).end(h); printf("flash %d ", g_action); for (uint8_t b : h) printf("%02x", b); printf("\n"); }
        else if (what == "send" && in >> id >> hex) { std::string m; for (size_t i = 0; i + 1 < hex.size(); i += 2) m += (char)std::stoi(hex.substr(i, 2), nullptr, 16); message(id, m); ms(2); }
        for (auto& c : ws().clients) { for (auto& m : c.got) { printf("to %u ", c.number); for (uint8_t b : m) printf("%02x", b); printf("\n"); } c.got.clear(); }
        printf(".\n"); fflush(stdout);
    }
}

int main(int argc, char**) {
    g_uart.init();
    g_access.begin(); g_update.begin();
    g_server.init(&g_wifi, &g_uart, (ParamController*)g_params);
    if (argc > 1) serve(); else tests();
    return fails ? 1 : 0;
}

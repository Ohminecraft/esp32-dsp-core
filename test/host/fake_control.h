// The device as the app sees it: the real command dispatcher, presets, graph commands and pipeline of the firmware, with
// commands going in as frames and the answers collected. WiFi, battery, log and system settings do nothing.
// Also builds with firmware v20 (test_protocol.cpp).
#pragma once
#include <mutex>
#include <string>
#include <vector>
#include "fake_nvs.h"
#include "control/param/param_controller.h"
#include "control/bt_at.h"
#include "control/chain_cmd.h"
#include "control/log_stream.h"
#include "control/system_control.h"
#include <map>

#ifdef _WIN32
extern "C" __declspec(dllimport) unsigned int __stdcall timeBeginPeriod(unsigned int);     // the queue sleeps 1 ms, not 15
#endif

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}
volatile bool g_inNvsSaving = false, g_usingWifi = false;
volatile uint16_t s_cpu_usage = 0;
volatile uint16_t s_coreLoad[2] = { 125, 0xFFFF };
volatile uint8_t  s_heapPct = 0;
volatile uint32_t s_fs = 48000;

void   WiFiManager::startScan() {}
String WiFiManager::getScanEntry(uint8_t) const { return String(std::string()); }
void   WiFiManager::setSTAMode(const char*, const char*, IPAddress, IPAddress, IPAddress) {}
void   WiFiManager::setAPMode() {}
void   WiFiManager::setAPMode(const char*, const char*) {}
void   WiFiManager::buildStatusPayload(uint8_t*, uint16_t&) const {}
#ifndef HOST_WIFI                                            // test_screens.cpp has a network
void   WiFiManager::getApCredentials(char*, size_t, char*, size_t) const {}
IPAddress WiFiManager::getIP() const { return IPAddress(); }
#endif
void   WiFiManager::getStaCredentials(char*, size_t, char*, size_t) const {}

#ifndef REAL_SYSTEM
SystemControl g_system;
static bool g_hasSystem = false;                             // cli_device.cpp: at least one setting, so that the CLI shows them
static std::map<uint8_t, float> g_sys = { { 1, 0 }, { 11, 1000 }, { 12, 5000 }, { 13, 30 }, { 14, -45 }, { 15, -45 }, { 16, -45 }, { 17, -45 }, { 0x86, 9 }, { 0x87, 1 }, { 0x88, 1800 }, { 0x8A, -23.5f }, { 18, 0 }, { 27, -45 }, { 28, -45 }, { 29, 10 }, { 30, -16 }, { 31, 16 }, { 32, -16 }, { 33, 16 }, { 34, -16 }, { 35, 16 }, { 36, 2 }, { 37, 1 }, { 38, 1 } };      // brownout, power button, ms
void SystemControl::report(UartProtocol& u) {
    for (auto& s : g_sys) if (g_hasSystem) { uint8_t p[5] = { s.first }; memcpy(p + 1, &s.second, 4); u.sendFrame(0x5A, MODULE_ID_SYSTEM, p, 5); }
}
bool SystemControl::set(uint8_t key, float v) { g_sys[key] = v; return true; }
#if __has_include("control/quiet_pins.h")
void SystemControl::prepareInstall() { _installing = true; }
#endif
#if __has_include("control/panel.h")
static float g_step = 1, g_low = -16, g_high = 16;           // of the knob, and the range of the tone
float SystemControl::toneMin(uint8_t) const { return g_low; }
float SystemControl::toneMax(uint8_t) const { return g_high; }
float SystemControl::knobStep(Knob) const { return g_step; }
#endif
#endif
#ifdef REAL_BT
static bool g_music = false, g_btHeard = true;
bool SystemControl::musicPlaying() const { return g_music; }
bool SystemControl::bluetoothHeard() const { return g_btHeard; }
#endif
#if __has_include("audio/sound_player.h") && !defined(REAL_SOUNDS)
#include "audio/sound_player.h"
void SoundPlayer::command(const UartCommand&, UartProtocol&) {}
void SoundPlayer::report(UartProtocol&) {}
SoundPlayer g_sounds;
static std::vector<int> g_played;                            // slots
static float g_playLevel = 0;
bool SoundPlayer::play(uint8_t slot, bool) { g_played.push_back(slot); return true; }
void SoundPlayer::setLevel(uint8_t, float db) { g_playLevel = db; }
#endif
void logStreamControl(const uint8_t*, uint16_t) {}
void logStreamReportCapability(UartProtocol&) {}

// ── Answers ──
typedef std::vector<uint8_t> Bytes;
struct Frame {
    uint8_t cmd, module; Bytes data;
    bool operator==(const Frame& f) const { return cmd == f.cmd && module == f.module && data == f.data; }
};
typedef std::vector<Frame> Frames;
static thread_local Frames g_sent;                           // by this thread since the last command
static std::recursive_mutex g_tx;                            // a batch keeps the other tasks out, as in uart_protocol.cpp
static uint32_t g_frameUs = 0;                               // time one frame takes
void UartProtocol::sendFrame(uint8_t cmd, uint8_t module, const uint8_t* d, uint16_t n) {
    std::lock_guard<std::recursive_mutex> one(g_tx);
    g_sent.push_back({ cmd, module, Bytes(d, d + n) });
    for (const uint32_t t0 = aq_micros(); aq_micros() - t0 < g_frameUs;) {}
}
void UartProtocol::sendAck(uint8_t module, uint8_t status, const uint8_t* d, uint16_t n) {
    Bytes b{ status }; b.insert(b.end(), d, d + n); sendFrame(CMD_ACK_RESPONSE, module, b.data(), (uint16_t)b.size());
}
void UartProtocol::sendError(uint8_t code) { sendFrame(CMD_ERROR, 0, &code, 1); }
void UartProtocol::startBatch() { g_tx.lock(); }
void UartProtocol::endBatch()   { g_tx.unlock(); }

// ── The device ──
static UartProtocol    uart;
static DspPipeline*    pl;
static PresetManager   pm;
static ParamController pc;
static AudioCmdQueue   q;                                    // without an audio task commands run at once

#if defined(USING_AT_COMMAND_FOR_BT) && !defined(REAL_BT)
// A Bluetooth module: repeats every line it gets and says OK, a few bytes at a time as a UART delivers them. It does not answer
// AT+SILENT, does not end the line after AT+PROMPT, and sends a control character after AT+CTRL.
static void fromModule(const std::string& s) {
    for (size_t i = 0; i < s.size(); i += 7) {
        const std::string part = '\0' + s.substr(i, 7);      // 0: received from the module
        uart.sendFrame(CMD_BT_AT_RX, MODULE_ID_SYSTEM, (const uint8_t*)part.data(), (uint16_t)part.size());
    }
}
size_t BtAt::write(const uint8_t* d, size_t n) {
    static std::string in;
    in.append((const char*)d, n);
    for (size_t e; (e = in.find("\r\n")) != std::string::npos;) {
        const std::string line = in.substr(0, e);
        in.erase(0, e + 2);
        if (line == "AT+PROMPT") fromModule("ready>");
        else if (line == "AT+CTRL") fromModule("a\x01z\r\n");
        else if (line != "AT+SILENT") fromModule("got " + line + "\r\n\r\nOK\r\n");
    }
    return n;
}
void BtAt::reportCapability(UartProtocol& u) {
    const uint8_t p[5] = { 1, 0x00, 0xC2, 0x01, 0x00 };      // 115200
    u.sendFrame(CMD_REPORT_BT_AT, MODULE_ID_SYSTEM, p, sizeof(p));
}
#endif

static void startDevice(int32_t rate = 48000) {
#ifdef _WIN32
    timeBeginPeriod(1);
#endif
    pl = new (calloc(1, sizeof(DspPipeline))) DspPipeline;   // zeroed memory, like the static instance on the board
    pl->init(rate, 2);
    pm.init(); pm.setAudioQueue(&q);
    pc.init(pl, &uart, &pm); pc.setAudioQueue(&q);
}
/** A command as the control task runs it. One from the WebSocket task (control = false) leaves the answers of queued commands to
    the control task. */
static const Frames& send(uint8_t cmd, uint8_t module = MODULE_ID_SYSTEM, const Bytes& data = {}, bool control = true) {
    UartCommand c = {}; c.cmd = cmd; c.moduleId = module; c.dataLen = (uint16_t)data.size(); c.valid = true;
    if (data.size()) memcpy(c.data, data.data(), data.size());
    g_sent.clear(); pc.handleCommand(c);
    if (control) pc.flushResults();
    return g_sent;
}

/** Virtual Bass, which v20 has and this firmware has not: its two IDs. */
static bool isVirtualBass(uint8_t id) { return id == 0x0F || id == 0x15; }
/** Answers as hex lines, to compare them with those of firmware v20. */
static void print(const Frames& frames) {
    for (Frame f : frames) {
        if (isVirtualBass(f.module)) continue;
        if (f.cmd == CMD_REPORT_ENABLE_MASK) f.data.back() &= f.module == MODULE_ID_SYSTEM ? (uint8_t)~0x40 : (uint8_t)~0x20;
        if (f.cmd == CMD_REPORT_CHAIN_ORDER) for (size_t i = f.data.size(); i-- > 2;) if (isVirtualBass(f.data[i])) f.data.erase(f.data.begin() + i);
        if (f.cmd >= 0x5B && f.cmd <= 0x5F) continue;        // effect graph and list of blocks: v20 has neither
        if (f.cmd == 0x6D || f.cmd == 0x71 || f.cmd == 0x74) continue;     // nor does it say its version, nor has it a test signal or a comparison
        if (f.cmd == CMD_SET_PARAM && f.data[0] >= 0x40) continue;       // form of the filters, hidden parameters: neither
        if (f.cmd == CMD_SET_PARAM && f.module == MODULE_ID_COMPANDER && f.data[0] >= 0x10) continue;      // its curve and the rest of the new ones
        if (f.cmd == CMD_SET_PARAM && f.module == MODULE_ID_EXCITER && f.data[0] == 3) continue;           // oversampling
#ifdef USING_SUB_OUT
        if (f.cmd == CMD_REPORT_ISF && f.data[0] == 1 && !pl->getSubGain().isEnabled()) continue;    // stands still: v20 keeps its last reading
#endif
        printf("  %02x %02x ", f.cmd, f.module);
        for (uint8_t b : f.data) printf("%02x", b);
        printf("\n");
    }
}

static Bytes f32(std::initializer_list<float> v) { Bytes b; for (float x : v) { uint8_t t[4]; memcpy(t, &x, 4); b.insert(b.end(), t, t + 4); } return b; }
static Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

// ── Random commands ──
struct Rng {
    uint32_t s;
    uint32_t next()   { s = s * 1664525u + 1013904223u; return s >> 8; }
    int   pick(int n) { return (int)(next() % (uint32_t)n); }
    float step(int a, int b, float unit) { return (float)(a + pick(b - a + 1)) * unit; }     // times 0.25: exact in every format of v20
};
struct Command { uint8_t cmd; Bytes data; };

/** A command that makes sense for a block of the kind of the built-in block `like`. Some have an index that does not exist. */
static Command randomCommand(Rng& r, uint8_t like) {
    auto band = [&](uint8_t cmd, uint8_t flag = 0) {
        const uint8_t i = (uint8_t)(r.pick(11) | flag);
        return Command{ cmd, f32({ r.step(-48, 48, 0.25f) }) + Bytes{ i, (uint8_t)r.pick(2), (uint8_t)r.pick(5) }
                             + f32({ r.step(20, 20000, 1), r.step(-48, 48, 64), r.step(300, 10000, 1) }) };
    };
    if (r.pick(12) == 0) return { (uint8_t)(r.pick(4) ? CMD_ENABLE_MODULE : CMD_DISABLE_MODULE), {} };
    switch (like) {
        case MODULE_ID_PRE_EQ: case MODULE_ID_EQ_DSP_1: case MODULE_ID_EQ_DSP_2: case MODULE_ID_SUB_EQ: return band(CMD_SET_EQ_BAND);
        case MODULE_ID_LEFTRIGHT_EQ: return band(CMD_SET_EQ_BAND, r.pick(2) ? 0x80 : 0);
        case MODULE_ID_DYNAMIC_EQ: case MODULE_ID_SUB_DYNAMIC_EQ:
            if (r.pick(3)) return band(r.pick(2) ? CMD_SET_DYNEQ_LOW_BAND : CMD_SET_DYNEQ_HIGH_BAND);
            return { CMD_SET_DYNEQ_THRESH, f32({ r.step(-80, -20, 1), r.step(-40, -10, 1), r.step(-20, 0, 1), r.step(1, 100, 1), r.step(1, 500, 1), r.step(0, 100, 0.1f) }) };
        case MODULE_ID_ISF_1: case MODULE_ID_ISF_2:
            switch (r.pick(4)) {
                case 0:  return { CMD_SET_ISF_PRESET, Bytes{ (uint8_t)r.pick(11) } + f32({ r.step(-384, 0, 0.25f), r.step(-48, 48, 0.25f) }) };
                case 1:  return { CMD_SET_ISF_CONFIG, Bytes{ (uint8_t)r.pick(11) } + f32({ r.step(0, 1000, 1), r.step(0, 2000, 1), r.pick(3) ? -9999.0f : r.step(-60, 0, 1), r.step(-10, 100, 0.1f) }) };
                default: return { CMD_SET_ISF_BAND_PARAMS, Bytes{ (uint8_t)r.pick(11), (uint8_t)r.pick(11), (uint8_t)r.pick(2), (uint8_t)r.pick(5) }
                                                         + f32({ r.step(20, 20000, 1), r.step(-48, 48, 64), r.step(300, 10000, 1) }) };
            }
        default: {
            const bool drc = like == MODULE_ID_DRC || like == MODULE_ID_SUB_DRC;
            const uint8_t p = (uint8_t)(!drc ? r.pick(10) : r.pick(4) ? 0x20 + r.pick(0x20) : r.pick(6));
            const float v[] = { r.step(0, 10, 1), r.step(0, 100, 1), r.step(-240, 96, 0.25f), r.step(20, 20000, 1), r.step(100, 2000, 1), r.step(0, 100, 0.1f) };
            return { CMD_SET_PARAM, Bytes{ p } + f32({ v[r.pick(6)] }) };
        }
    }
}

// Host test of the mute logic and the stored settings (src/control/system_control.cpp), on a fake clock, pin and NVS.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <vector>
#include <Arduino.h>
#include "config.h"
#include "pin_config.h"
#include "control/quiet_pins.h"
#include "control/sys_cmd.h"
#include "control/system_control.h"
#include "control/uart_protocol.h"
#include "control/param/settings_manager.h"
#include "control/wifi/wifi_switch.h"
#include "utils/log_buffer.h"
#define private public
#include "effects/dsp_pipeline.h"
#undef private

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  system: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

// ── Fakes ───────────────────────────────────────────────────────────────────
uint32_t g_ms = 0;
static int g_pin = -1, g_mutePin = -1;              // the level of the mute output; what the firmware set, which counts while it is not held
static std::set<int> g_held;
static std::vector<uint8_t> g_ready;                // CMD_INSTALL_READY
static int g_readyCount = 0;
static std::vector<uint8_t> g_blob, g_power;        // NVS "sys"/"cfg" and "sys"/"power"
static std::vector<uint8_t>& stored(const char* key) { return strcmp(key, "cfg") ? g_power : g_blob; }
static std::map<int, float> g_report;
HardwareSerial Serial, Serial0;
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t pin, uint8_t level) { if (pin != MUTE_PIN) return; g_mutePin = level; if (!g_held.count(pin)) g_pin = level; }
esp_err_t gpio_hold_en(gpio_num_t pin) { g_held.insert(pin); return ESP_OK; }
esp_err_t gpio_hold_dis(gpio_num_t pin) { g_held.erase(pin); if (pin == MUTE_PIN) g_pin = g_mutePin; return ESP_OK; }
void logPrintf(Print*, const char*, ...) {}
esp_err_t nvs_open(const char*, nvs_open_mode_t mode, nvs_handle_t* h) { *h = 1; return mode == NVS_READONLY && g_blob.empty() && g_power.empty() ? ESP_ERR_NVS_NOT_FOUND : ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t, const char* key, void* out, size_t* len) {
    const std::vector<uint8_t>& b = stored(key);
    if (b.empty()) return ESP_ERR_NVS_NOT_FOUND;
    if (*len < b.size()) return ESP_ERR_NVS_INVALID_LENGTH;                 // what an older firmware gets from a longer blob
    memcpy(out, b.data(), b.size()); *len = b.size(); return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char* key, const void* d, size_t n) { stored(key).assign((const uint8_t*)d, (const uint8_t*)d + n); return ESP_OK; }
esp_err_t nvs_erase_key(nvs_handle_t, const char* key) { stored(key).clear(); return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
void UartProtocol::sendFrame(uint8_t cmd, uint8_t, const uint8_t* d, uint16_t n) {
    if (cmd == CMD_INSTALL_READY) { g_ready.assign(d, d + n); g_readyCount++; return; }
    float v; memcpy(&v, d + 1, 4); g_report[d[0]] = v; }
bool SettingsManager::getWifiEnabled() { return false; }
void SettingsManager::setWifiEnabled(bool) {}

// ── Helpers ─────────────────────────────────────────────────────────────────
static UartProtocol uart;
static bool muted() { return g_pin == MUTE_PIN_LOGIC; }
static float reported(SystemControl& s, int key) { g_report.clear(); s.report(uart); return g_report.count(key) ? g_report[key] : -1.0f; }
// WiFi with this much internal RAM free, and what its parts take of it. `did`: d driver, s server, o off again
struct FakeWifi {
    size_t room, driverTakes = 40 * 1024; bool works = true; std::string did;
    size_t freeBytes() const { return room; }
    bool   driver() { did += 'd'; room -= driverTakes; return works; }
    void   server() { did += 's'; }
    void   off()    { did += 'o'; room += driverTakes; }
};
// The control task calls updateMute() every millisecond. Returns how long the pin stayed muted from now on.
static uint32_t mutedFor(SystemControl& s, uint32_t limitMs = 70000) {
    for (uint32_t t = 0; t < limitMs; t++) { s.updateMute(); if (!muted()) return t; g_ms++; }
    return limitMs;
}
static void run(SystemControl& s, uint32_t ms) { while (ms--) { g_ms++; s.updateMute(); } }
struct Playing : SystemControl {                    // audio running and the pin released
    explicit Playing(uint32_t now = 100000) { g_ms = now; muteEarly(); begin(nullptr, nullptr); setClock(true); updateMute(); autoOff(); }
};
// What main.cpp does around a restart of the pipeline
static void restart(SystemControl& s, bool newRate) {
    s.setClock(false); s.updateMute(); g_ms += 40;
    if (newRate) s.rateChanged();
    s.setClock(true);
}

/** Minutes until the device is to be switched off, called as the control task does; the input gets blocks of this peak. -1 = not within a day. */
static int offAfter(SystemControl& s, float peak, uint8_t* why, bool fed = true) {
    const float block[2] = { peak, -peak };
    for (int sec = 0; sec < 25 * 3600; sec++) {
        for (int i = 0; fed && i < 40; i++) s.feedLevel(block, 2);
        s.updateMute();
        if ((*why = s.autoOff())) return (sec + 30) / 60;
        g_ms += 1000;
    }
    return -1;
}
static void minutes(SystemControl& s, int n, float peak) { const float b[2] = { peak, peak }; for (int i = 0; i < n * 60; i++) { for (int k = 0; k < 40; k++) s.feedLevel(b, 2); s.updateMute(); s.autoOff(); g_ms += 1000; } }

static void autoOff() {
    uint8_t why = 0;
    { Playing s; check(offAfter(s, 0.0f, &why) == 30 && why == 4, "power: no music for 30 minutes switches off"); }
    { Playing s; check(offAfter(s, 0.0002f, &why) == 30, "power: noise below the mute level is no music"); }
    { Playing s; check(offAfter(s, 0.01f, &why) == -1, "power: music keeps it on"); }
    { Playing s; s.setClock(false); check(offAfter(s, 0.0f, &why, false) == 30 && why == 2, "power: no clock for 30 minutes switches off"); }
    { SystemControl s; g_ms = 0; s.muteEarly(); s.begin(nullptr, nullptr); check(offAfter(s, 0.0f, &why, false) == 30 && why == 2, "power: no clock since the start"); }
    { Playing s; minutes(s, 20, 0.0f); minutes(s, 1, 0.1f); check(offAfter(s, 0.0f, &why) == 30, "power: music starts the time again"); }
    { Playing s; s.setClock(false); minutes(s, 29, 0.0f); s.setClock(true); check(offAfter(s, 0.0f, &why) == 30 && why == 4, "power: a clock that comes back starts the time again"); }
    { Playing s((uint32_t)-600000); minutes(s, 1, 0.1f); check(offAfter(s, 0.0f, &why) == 30, "power: works across the wrap of millis()"); }
    for (float source : { 0.0f, 2.0f }) { Playing s; s.set(SYS_KEY_MUTE_SOURCE, source); check(offAfter(s, 0.01f, &why) == -1 && offAfter(s, 0.0f, &why) == 30, "power: works with every mute source"); g_blob.clear(); }
    { Playing s; minutes(s, 20, 0.0f); check(s.set(SYS_KEY_AUTO_OFF_MIN, 5) && s.autoOff() == 0 && offAfter(s, 0.0f, &why) == 5, "power: another time counts from when it is set"); }
    { Playing s; check(reported(s, SYS_KEY_AUTO_OFF_MIN) == 5 && offAfter(s, 0.0f, &why) == 5, "power: the time is stored"); }
    { Playing s; s.set(SYS_KEY_AUTO_OFF_MIN, 0); check(offAfter(s, 0.0f, &why) == -1, "power: 0 = never"); g_power.clear(); }

    { Playing s; check(reported(s, SYS_KEY_POWER_ON_MS) == 1000 && reported(s, SYS_KEY_POWER_OFF_MS) == 5000 && s.powerOffMs() == 5000, "power button: 1 s on, 5 s off");
      check(!s.set(SYS_KEY_POWER_ON_MS, 10001) && !s.set(SYS_KEY_POWER_ON_MS, -1) && !s.set(SYS_KEY_POWER_OFF_MS, 999) && !s.set(SYS_KEY_POWER_OFF_MS, 20001)
            && !s.set(SYS_KEY_AUTO_OFF_MIN, 1441) && !s.set(SYS_KEY_AUTO_OFF_MIN, -1), "power: values outside the range are refused");
      check(s.set(SYS_KEY_POWER_ON_MS, 0) && s.set(SYS_KEY_POWER_OFF_MS, 2000), "power button: times are accepted"); }
    { Playing s; s.report(uart); check(!g_report.count(SYS_KEY_STARTUP_DB) && !s.set(SYS_KEY_STARTUP_DB, -20), "sounds: no level where there is no room for them");
      s.setSoundsAvailable(); check(reported(s, SYS_KEY_STARTUP_DB) == -45 && reported(s, SYS_KEY_SHUTDOWN_DB) == -45, "sounds: -45 dB");
      check(!s.set(SYS_KEY_STARTUP_DB, 1) && !s.set(SYS_KEY_SHUTDOWN_DB, -61) && s.set(SYS_KEY_STARTUP_DB, -20) && s.set(SYS_KEY_SHUTDOWN_DB, 0), "sounds: -60 to 0 dB"); }
    { Playing s; check(s.soundDb(0) == -20 && s.soundDb(1) == 0 && s.powerOffMs() == 2000, "sounds: levels are stored"); }
    { Playing s; const float half[2] = { 0.1f, -0.5f }, none[2] = { 0, 0 }; reported(s, SYS_KEY_AUX_DB); s.feedAux(half, 2);
      check(fabsf(reported(s, SYS_KEY_AUX_DB) + 6.02f) < 0.01f && reported(s, SYS_KEY_LEVEL_DB) == -140.0f, "second input: its level, on its own");
      g_ms += 400; s.feedAux(none, 2); check(reported(s, SYS_KEY_AUX_DB) == -140.0f, "second input: silence");
      run(s, 11000); s.feedAux(half, 2); check(reported(s, SYS_KEY_AUX_DB) == -140.0f, "second input: measured only while somebody looks"); }
    {   // A graph that uses the second input: the louder one of those that are heard counts
        DspPipeline* pl = (DspPipeline*)calloc(1, sizeof(DspPipeline));         // only what is asked for: which inputs its graph lets through
        const float loud[2] = { 0.1f, 0.1f }, none[2] = { 0, 0 };
        auto play = [&](SystemControl& s, const float* in, const float* aux, uint32_t ms) { for (uint32_t t = 0; t < ms; t++) { if (t % 5 == 0) { s.feedLevel(in, 2); s.feedAux(aux, 2); } g_ms++; s.updateMute(); } return muted(); };
        auto start = [&](SystemControl& s, uint8_t heard, float source) { g_ms = 100000; s.muteEarly(); s.begin(pl, nullptr); s.set(SYS_KEY_MUTE_SOURCE, source); s.setClock(true); s.updateMute(); s.autoOff(); pl->_heard = heard; };
        const std::vector<uint8_t> asSet = g_power; { Playing s; s.set(SYS_KEY_SOURCE, 2); }
        { SystemControl s; start(s, GRAPH_INPUT_MAIN | GRAPH_INPUT_AUX, 2);
          check(!play(s, none, loud, 10000), "second input: music there keeps the mute by level open"); check(!play(s, loud, none, 10000), "second input: the first one does so, too");
          check(!play(s, none, none, 2900) && play(s, none, none, 200), "second input: both silent, muted after mute_ms"); check(!s.musicPlaying(), "second input: silent");
          play(s, none, loud, 500); check(!muted() && !s.musicPlaying(), "second input: opens the mute, but says nothing about Bluetooth"); }
        { SystemControl s; start(s, GRAPH_INPUT_MAIN, 2); play(s, loud, loud, 100); check(!muted() && play(s, none, loud, 4000), "second input: not heard, so it does not count"); }
        { SystemControl s; start(s, GRAPH_INPUT_AUX, 2); check(play(s, loud, none, 4000), "second input: only this one is heard, the other one does not count"); check(!play(s, none, loud, 100), "second input: and this one does"); }
        auto off = [&](uint8_t heard, const float* in, const float* aux) { SystemControl s; start(s, heard, 1); s.autoOff();
            for (int sec = 0; sec < 3 * 3600; sec++) { for (int i = 0; i < 40; i++) { s.feedLevel(in, 2); s.feedAux(aux, 2); } s.updateMute(); if (s.autoOff()) return (sec + 30) / 60; g_ms += 1000; } return -1; };
        check(off(3, none, loud) == -1 && off(3, none, none) == 30, "power: music at the second input keeps it on");
        check(off(1, none, loud) == 30 && off(2, loud, none) == 30, "power: not an input that is not heard");

        // The source: picked at the inputs, whatever the graph looks like
        g_power = asSet;
        const std::vector<uint8_t> before = g_power;
        const int N = 64; float in[2 * N], aux[2 * N]; 
        auto block = [&](SystemControl& s) { for (float& x : in) x = 0.25f; for (float& x : aux) x = 0.5f; s.pickSource(in, aux, N); };
        auto heard = [&](SystemControl& s, float a, float b) { block(s); block(s); return in[0] == a && in[2 * N - 1] == a && aux[0] == b && aux[2 * N - 1] == b; };
        { SystemControl s; start(s, 3, 1); check(reported(s, SYS_KEY_SOURCE) == 0 && heard(s, 0.25f, 0), "source: Bluetooth by default"); check(s.set(SYS_KEY_SOURCE, 2) && heard(s, 0.25f, 0.5f), "source: both");
          check(s.set(SYS_KEY_SOURCE, 0) && heard(s, 0.25f, 0), "source: only Bluetooth"); check(s.bluetoothHeard(), "source: Bluetooth and nothing else"); check(s.set(SYS_KEY_SOURCE, 1) && heard(s, 0, 0.5f), "source: only AUX");
          check(!s.bluetoothHeard() && s.set(SYS_KEY_SOURCE, 2) && !s.bluetoothHeard(), "source: not with AUX or both");
          s.set(SYS_KEY_SOURCE, 0); block(s); float step = 0; for (int i = 2; i < 2 * N; i++) step = std::max(step, std::max(fabsf(in[i] - in[i - 2]), fabsf(aux[i] - aux[i - 2])));
          check(step < 0.6f / N && fabsf(in[0]) < 0.01f && fabsf(aux[0] - 0.5f) < 0.01f && fabsf(in[2 * N - 1] - 0.25f) < 0.01f && aux[2 * N - 1] < 0.01f && in[10] == in[11], "source: changes over within a block, without a step");
          check(!s.set(SYS_KEY_SOURCE, 3) && !s.set(SYS_KEY_SOURCE, -1) && !s.set(SYS_KEY_SOURCE, 0.5f), "source: 0 to 2 only"); s.set(SYS_KEY_SOURCE, 1); }
        { SystemControl s; start(s, 1, 1); check(reported(s, SYS_KEY_SOURCE) == 1 && heard(s, 0.25f, 0.5f), "source: stored; a graph without AUX IN plays Bluetooth all the same"); check(s.bluetoothHeard(), "source: ... and that is Bluetooth and nothing else");
          pl->_heard = 2; check(heard(s, 0, 0.5f), "source: a graph that lets only AUX IN through"); check(s.set(SYS_KEY_SOURCE, 0) && !s.bluetoothHeard(), "source: ... Bluetooth is not heard"); s.set(SYS_KEY_SOURCE, 1); }
        { SystemControl s; auto gate = [&] { for (float& x : in) x = 0.25f; s.gateBluetooth(in, N); }; gate(); check(in[0] == 0.25f && in[2 * N - 1] == 0.25f, "music that waits: it does not at first");
          float last = 0.25f, step = 0; int blocks = 0; auto run = [&] { gate(); for (int i = 0; i < 2 * N; i += 2) { step = std::max(step, fabsf(in[i] - last)); last = in[i]; if (in[i + 1] != in[i]) step = 9; } };
          s.holdBluetooth(true); run(); check(last == 0 && step < 0.6f / N, "music that waits: silent within a block, without a step"); run(); check(in[0] == 0 && in[2 * N - 1] == 0, "music that waits: silent");
          s.holdBluetooth(false); step = 0; while (last < 0.25f && blocks < 1000) { run(); blocks++; } check(blocks * N == 8192 && last == 0.25f && step < 0.25f / 8000, "music that waits: comes back slowly"); run(); check(in[0] == 0.25f && in[2 * N - 1] == 0.25f, "music that waits: ... unchanged after that"); }
        check(off(3, loud, none) == 30 && off(3, none, loud) == -1, "source: automatic off goes by the one picked");
        { SystemControl s; start(s, 3, 2); check(play(s, loud, none, 4000), "source: mute by level, too"); check(s.musicPlaying(), "source: Bluetooth music that is not heard still is music for the question who is connected");
          s.soundPlaying(); s.updateMute(); check(!muted(), "source: a sound of the device opens the mute"); s.set(SYS_KEY_DEFAULTS, 0); check(reported(s, SYS_KEY_SOURCE) == 0, "sys defaults: the source, too"); }
        g_power = before; g_blob.clear();
        free(pl); g_blob.clear();
    }
    { Playing s; s.setSoundsAvailable(); check(reported(s, SYS_KEY_CONNECT_DB) == -45 && s.set(SYS_KEY_CONNECT_DB, -5) && s.set(SYS_KEY_DISCONNECT_DB, -7) && s.soundDb(2) == -5, "sounds: Bluetooth has levels of its own"); }
    { Playing s; check(s.soundDb(0) == -20 && s.soundDb(1) == 0 && s.soundDb(2) == -5 && s.soundDb(3) == -7, "sounds: all four levels are stored"); }
    { const std::vector<uint8_t> all = g_power;
      { Playing s; s.setSoundsAvailable(); s.report(uart); check(!g_report.count(SYS_KEY_SOURCE_DB) && !s.set(SYS_KEY_SOURCE_DB, -20), "sounds for the source: no level where there is no room for them"); }
      { Playing s; s.setSoundsAvailable(true); check(reported(s, SYS_KEY_SOURCE_DB) == -45 && s.soundDb(5) == -45 && !s.set(SYS_KEY_SOURCE_DB, 1) && !s.set(SYS_KEY_SOURCE_DB, -61) && s.set(SYS_KEY_SOURCE_DB, -8), "sounds for the source: -45 dB, one level for both"); }
      { Playing s; s.setSoundsAvailable(true); check(s.soundDb(4) == -8 && s.soundDb(5) == -8 && s.soundDb(3) == -7 && reported(s, SYS_KEY_SOURCE) == 0, "sounds for the source: stored"); s.set(SYS_KEY_DEFAULTS, 0); check(s.soundDb(4) == -45, "sys defaults: that, too"); }
      g_power = all; g_blob.clear(); }
    { const std::vector<uint8_t> all = g_power;
      // Range of the tone and steps of the knob: for the encoder, the potentiometers and the TFT menu
    { const std::vector<uint8_t> all = g_power; g_power.clear();
      { Playing s; g_report.clear(); s.report(uart); check(!g_report.count(SYS_KEY_BASS_MIN) && !g_report.count(SYS_KEY_STEP_VOLUME) && !s.set(SYS_KEY_BASS_MIN, -6) && !s.set(SYS_KEY_STEP_VOLUME, 1), "tone: nothing to set without knobs"); }
      { Playing s; s.setKnobs(true, true); check(s.toneMin(0) == -16 && s.toneMax(2) == 16 && s.knobStep(SystemControl::KNOB_VOLUME) == 2 && s.knobStep(SystemControl::KNOB_TONE) == 1 && s.knobStep(SystemControl::KNOB_SUB) == 1, "tone: -16 to 16 dB, steps of 2, 1 and 1 dB");
        check(s.set(SYS_KEY_MID_MIN, -7.4f) && s.set(SYS_KEY_MID_MAX, 24) && s.set(SYS_KEY_STEP_SUB, 0.26f) && s.toneMin(1) == -7 && s.toneMax(1) == 24 && s.toneMin(0) == -16 && fabsf(s.knobStep(SystemControl::KNOB_SUB) - 0.3f) < 1e-6f, "tone: whole dB, steps of 0.1 dB"); }
      { Playing s; s.setKnobs(true, false); check(s.toneMin(1) == -7 && reported(s, SYS_KEY_MID_MAX) == 24 && fabsf(reported(s, SYS_KEY_STEP_SUB) - 0.3f) < 1e-6f && reported(s, SYS_KEY_STEP_TONE) == -1 && !s.set(SYS_KEY_STEP_TONE, 1), "tone: stored; no step for a tone that only potentiometers change"); s.set(SYS_KEY_DEFAULTS, 0); check(s.toneMin(1) == -16 && s.knobStep(SystemControl::KNOB_SUB) == 1, "sys defaults: the tone, too"); }
      g_power = all; g_blob.clear(); }
    { Playing s; g_report.clear(); s.report(uart); check(!g_report.count(SYS_KEY_PAIRING_DB) && !g_report.count(SYS_KEY_PAIRING_S) && !s.set(SYS_KEY_PAIRING_DB, -20) && !s.set(SYS_KEY_PAIRING_S, 5), "sound for pairing: nothing to set where there is no room for it"); }
      { Playing s; s.setSoundsAvailable(); check(reported(s, SYS_KEY_PAIRING_DB) == -45 && reported(s, SYS_KEY_PAIRING_S) == 10 && s.soundDb(6) == -45 && s.pairingS() == 10, "sound for pairing: -45 dB, every 10 s");
        check(!s.set(SYS_KEY_PAIRING_DB, 1) && !s.set(SYS_KEY_PAIRING_DB, -61) && !s.set(SYS_KEY_PAIRING_S, -1) && !s.set(SYS_KEY_PAIRING_S, 301) && s.set(SYS_KEY_PAIRING_DB, -9) && s.set(SYS_KEY_PAIRING_S, 0), "sound for pairing: -60 to 0 dB, 0 to 300 s"); }
      { Playing s; check(s.soundDb(6) == -9 && s.pairingS() == 0 && s.soundDb(3) == -7 && s.soundDb(4) == -45, "sound for pairing: stored"); }
      { const std::vector<uint8_t> now = g_power; g_power.resize(16); g_power[3] &= 1 | 32; Playing s; check(s.soundDb(6) == -45 && s.pairingS() == 10 && s.soundDb(3) == -7, "sound for pairing: a shorter record still counts"); g_power = now; }
      { Playing s; s.set(SYS_KEY_DEFAULTS, 0); check(s.soundDb(6) == -45 && s.pairingS() == 10, "sys defaults: pairing, too"); }
      g_power = all; g_blob.clear(); }
    { const std::vector<uint8_t> all = g_power; g_power.resize(14); Playing s; check(s.soundDb(3) == -7 && reported(s, SYS_KEY_SOURCE) == 0, "source: the record of the version before still counts"); g_power = all; }
    { const std::vector<uint8_t> all = g_power; g_power.resize(12); g_power[2] &= 31; Playing s; check(s.soundDb(1) == 0 && s.soundDb(2) == -45, "sounds: the record with two levels still counts"); g_power = all; }
    { const std::vector<uint8_t> all = g_power; g_power.resize(10); g_power[2] &= 7; Playing s; check(s.powerOffMs() == 2000 && s.soundDb(0) == -45, "power: the shorter record of the version before still counts"); g_power = all; }
    {   // Up to 2026-12-31 the sounds went through the volume and the effects: a level from then would be much louder now
        const std::vector<uint8_t> all = g_power;
        { Playing s; s.setSoundsAvailable(true); s.set(SYS_KEY_STARTUP_DB, -7); s.set(SYS_KEY_CONNECT_DB, -52); s.set(SYS_KEY_SOURCE_DB, -40); s.set(SYS_KEY_PAIRING_DB, -60); }
        g_power[3] &= (uint8_t)~32;
        { Playing s; s.setSoundsAvailable(true); check(s.soundDb(0) == -45 && s.soundDb(4) == -45, "sounds: a level from when they went through the volume is at most the one of the factory"); check(s.soundDb(2) == -52 && s.soundDb(6) == -60, "sounds: ... a lower one stays"); s.set(SYS_KEY_STARTUP_DB, -7); }
        { Playing s; check(s.soundDb(0) == -7 && s.soundDb(4) == -45 && s.soundDb(2) == -52, "sounds: what is set now counts as it is"); }
        g_power = all; g_blob.clear(); }
    { SystemControl s; check(s.readPowerOnMs() == 0 && s.powerOffMs() == 2000 && g_blob.empty(), "power button: read before anything else has started, in a record of its own");
      Playing p; p.set(SYS_KEY_DEFAULTS, 0); check(p.powerOffMs() == 5000, "sys defaults: button and time too"); }
    { SystemControl s; check(s.readPowerOnMs() == 1000, "sys defaults: stored"); g_power.clear(); g_blob.clear(); }
}

// Is music playing? For the question whether a Bluetooth device is still there
static void music() {
    const float loud[2] = { 0.1f, 0.1f }, quiet[2] = { 0.0001f, 0.0001f };
    auto blocks = [](SystemControl& s, const float* b, int ms) { for (int i = 0; i < ms; i += 5) { g_ms += 5; s.feedLevel(b, 2); s.updateMute(); } };
    for (float off : { 0.0f, 30.0f }) for (float source : { 0.0f, 1.0f, 2.0f }) {
        Playing s; s.set(SYS_KEY_AUTO_OFF_MIN, off); s.set(SYS_KEY_MUTE_SOURCE, source); s.needLevel(true);
        const bool before = s.musicPlaying(); blocks(s, loud, 200); const bool during = s.musicPlaying();
        blocks(s, quiet, 700); const bool shortGap = s.musicPlaying(); blocks(s, quiet, 500);
        check(!before && during && shortGap && !s.musicPlaying(), "music: there while it plays, gone a second after it, with every mute source and without automatic off");
        blocks(s, loud, 200); s.setClock(false); check(!s.musicPlaying(), "music: none without a clock");
        g_power.clear(); g_blob.clear();
    }
}

int main() {
    music();
    autoOff();
    { Playing s; check(!muted(), "first clock after boot releases the pin at once"); }
    { Playing s; restart(s, false); check(mutedFor(s) == 0, "same sample rate again: released at once"); }
    { Playing s; restart(s, true); check(mutedFor(s) == 3000, "new sample rate: muted for 3000 ms by default"); }
    { Playing s; check(s.set(SYS_KEY_RATE_MUTE_MS, 5000) && (restart(s, true), mutedFor(s) == 5000), "new sample rate: muted for the time set");
      g_blob.clear(); }
    { Playing s; restart(s, true); run(s, 2000); restart(s, true); check(mutedFor(s) == 3000, "a second change starts the time again"); }
    { Playing s((uint32_t)-1000); restart(s, true); check(mutedFor(s) == 3000, "works across the wrap of millis()"); }
    { Playing s; restart(s, true); run(s, 1000); s.setClock(false); run(s, 10000); s.setClock(true);
      check(mutedFor(s) == 0, "an old hold is over when the clock comes back later"); }

    { Playing s; s.holdMute(2200); check(mutedFor(s) == 2200, "clock gap: muted while the rate is being measured"); }
    { Playing s; s.holdMute(2200); run(s, 1600); restart(s, true); check(mutedFor(s) == 3000, "clock gap, then a new rate: the full time from the restart"); }
    { Playing s; s.set(SYS_KEY_RATE_MUTE_MS, 100); s.holdMute(2200); run(s, 1600); restart(s, true);
      check(mutedFor(s) == 100, "a short time set is not stretched by the clock gap before it"); g_blob.clear(); }
    { Playing s; restart(s, true); s.holdMute(100); check(mutedFor(s) == 3000, "a shorter hold does not cut a longer one"); }

    { Playing s; s.set(SYS_KEY_MUTE_SOURCE, 0); restart(s, true); s.holdMute(2200); check(mutedFor(s) == 0, "mute_source off: no automatic mute"); g_blob.clear(); }
    { Playing s; s.set(SYS_KEY_MUTE_SOURCE, 2); const float loud[2] = { 0.5f, 0.5f };
      restart(s, true); s.feedLevel(loud, 2); run(s, 2990); s.feedLevel(loud, 2); s.updateMute(); const bool m = muted(); run(s, 20);
      check(m && !muted(), "mute_source level: signal does not end the hold early"); g_blob.clear(); }
    { Playing s; restart(s, true); s.updateMute(); const bool during = s.holding(); run(s, 3000);
      check(during && !s.holding(), "digital silence lasts as long as the hold"); }
    { Playing s; s.set(SYS_KEY_MUTE_SOURCE, 0); restart(s, true); check(!s.holding(), "mute_source off: no digital silence"); g_blob.clear(); }
    { Playing s; restart(s, true); s.shutdownMute(); check(mutedFor(s, 10000) == 10000, "shutdown stays muted"); }

    for (float source : { 0.0f, 1.0f, 2.0f }) {      // an app is about to restart the chip into its bootloader, which drives no pins
        Playing s; s.set(SYS_KEY_MUTE_SOURCE, source); const float loud[2] = { 0.5f, 0.5f };
        auto pass = [&](uint32_t ms, bool drained) { while (ms--) { g_ms++; s.feedLevel(loud, 2); s.updateMute(); s.serviceInstall(drained, uart); } };
        const std::set<int> pins = { MUTE_PIN, I2S_IN_OUT_DATA_OUT_PIN, I2S_SUB_DATA_OUT_PIN };
        g_ready.clear(); g_readyCount = 0; pass(5, true);
        const bool before = !s.holding() && !muted() && g_held.empty() && !g_readyCount;
        s.prepareInstall(); pass(60, false);
        check(before && s.holding() && !muted() && g_held.empty() && !g_readyCount, "firmware update: the output fades out before the pin mutes");
        pass(1, true);
        check(muted() && g_held == pins && g_readyCount == 1 && std::set<int>(g_ready.begin(), g_ready.end()) == pins, "firmware update: then mute and data lines are held, and the app knows which");
        pass(8000, true); s.prepareInstall(); pass(9000, true);
        check(muted() && g_held == pins && s.holding() && g_readyCount == 2, "firmware update: asked again, answered again, and the time starts anew");
        pass(1100, true);
        check(g_held.empty() && !muted() && !s.holding() && g_readyCount == 2, "firmware update: the chip was not restarted, so the music goes on");
        g_blob.clear();
    }
    {   Playing s; s.prepareInstall(); s.serviceInstall(true, uart);        // the new firmware starts with the pins still held
        SystemControl next; next.muteEarly(); const bool still = muted() && g_held.size() == 3; QuietPins::hold(false);
        check(still && muted() && g_held.empty(), "firmware update: the new one takes over without a gap"); }

    { Playing s; const float nan = NAN;
      check(!s.set(SYS_KEY_RATE_MUTE_MS, 99) && !s.set(SYS_KEY_RATE_MUTE_MS, 60001) && !s.set(SYS_KEY_RATE_MUTE_MS, nan)
            && s.set(SYS_KEY_RATE_MUTE_MS, 100) && s.set(SYS_KEY_RATE_MUTE_MS, 60000), "accepts 100..60000 ms only"); }
    { Playing s; check(reported(s, SYS_KEY_RATE_MUTE_MS) == 60000, "stored and loaded again");
      check(g_blob.size() == 16, "stored record has the size v20 can read");
      s.set(SYS_KEY_DEFAULTS, 0); check(reported(s, SYS_KEY_RATE_MUTE_MS) == 3000, "sys defaults: back to 3000 ms"); }
    {   // written by v20: mute_source level, mute_ms 7000 set; the two bytes used now were 0
        const uint8_t v20[16] = { 0x59, 0x53, 5, 0, 2, 1, 0, 0, 0x44, 0xFD, 0, 0, 0x58, 0x1B, 0, 0 };
        g_blob.assign(v20, v20 + 16); Playing s;
        check(reported(s, SYS_KEY_RATE_MUTE_MS) == 3000 && reported(s, SYS_KEY_MUTE_MS) == 7000 && reported(s, SYS_KEY_MUTE_SOURCE) == 2, "settings stored by v20 still load"); }

    {   SystemControl s; g_ms = 900; s.setStartInfo(9, 1);
        const float none = reported(s, SYS_KEY_FIRST_CLOCK); const bool there = g_report.count(SYS_KEY_FIRST_CLOCK);
        check(reported(s, SYS_KEY_RESET_REASON) == 9 && reported(s, SYS_KEY_LAST_OFF) == 1, "says why it started and what switched it off before");
        g_ms = 1800; s.setClock(true); g_ms = 5000; s.setClock(false); s.setClock(true);
        check(there && none == -1 && reported(s, SYS_KEY_FIRST_CLOCK) == 1800, "says when the first clock came"); }

    {   FakeWifi w{ 100 * 1024 };
        check(WifiSwitch::start(w) && w.did == "ds", "WiFi starts when there is room: driver, then server"); }
    {   FakeWifi w{ WifiSwitch::BEFORE_DRIVER - 1 };
        check(!WifiSwitch::start(w) && w.did.empty(), "too little internal RAM: WiFi is not even tried"); }
    {   FakeWifi w{ WifiSwitch::BEFORE_DRIVER }; w.driverTakes = w.room - WifiSwitch::BEFORE_SERVER + 1;
        check(!WifiSwitch::start(w) && w.did == "do" && w.room == WifiSwitch::BEFORE_DRIVER, "the driver took more than expected: off again, no server, everything given back"); }
    {   FakeWifi w{ 100 * 1024 }; w.works = false;
        check(!WifiSwitch::start(w) && w.did == "do", "the driver did not start: off again"); }
    {   Playing s; const float fine = reported(s, SYS_KEY_WIFI_AVAIL);
        s.setWifiNoRoom(true); const float none = reported(s, SYS_KEY_WIFI_AVAIL);
        s.setWifiNoRoom(false);
        check(fine == 1 && none == 2 && reported(s, SYS_KEY_WIFI_AVAIL) == 1, "the app is told that WiFi did not find enough memory"); }
    return fails ? 1 : 0;
}

// Host test of the mute logic and the stored settings (src/control/system_control.cpp), on a fake clock, pin and NVS.
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <vector>
#include <Arduino.h>
#include "config.h"
#include "pin_config.h"
#include "control/sys_cmd.h"
#include "control/system_control.h"
#include "control/uart_protocol.h"
#include "control/param/settings_manager.h"
#include "utils/log_buffer.h"

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  system: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

// ── Fakes ───────────────────────────────────────────────────────────────────
uint32_t g_ms = 0;
static int g_pin = -1;
static std::vector<uint8_t> g_blob;                 // NVS "sys"/"cfg"
static std::map<int, float> g_report;
HardwareSerial Serial, Serial0;
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t pin, uint8_t level) { if (pin == MUTE_PIN) g_pin = level; }
void logPrintf(Print*, const char*, ...) {}
esp_err_t nvs_open(const char*, nvs_open_mode_t mode, nvs_handle_t* h) { *h = 1; return mode == NVS_READONLY && g_blob.empty() ? ESP_ERR_NVS_NOT_FOUND : ESP_OK; }
esp_err_t nvs_get_blob(nvs_handle_t, const char*, void* out, size_t* len) {
    if (*len < g_blob.size()) return ESP_ERR_NVS_INVALID_LENGTH;            // what an older firmware gets from a longer blob
    memcpy(out, g_blob.data(), g_blob.size()); *len = g_blob.size(); return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char*, const void* d, size_t n) { g_blob.assign((const uint8_t*)d, (const uint8_t*)d + n); return ESP_OK; }
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
void UartProtocol::sendFrame(uint8_t, uint8_t, const uint8_t* d, uint16_t) { float v; memcpy(&v, d + 1, 4); g_report[d[0]] = v; }
bool SettingsManager::getWifiEnabled() { return false; }
void SettingsManager::setWifiEnabled(bool) {}

// ── Helpers ─────────────────────────────────────────────────────────────────
static UartProtocol uart;
static bool muted() { return g_pin == MUTE_PIN_LOGIC; }
static float reported(SystemControl& s, int key) { g_report.clear(); s.report(uart); return g_report.count(key) ? g_report[key] : -1.0f; }
// The control task calls updateMute() every millisecond. Returns how long the pin stayed muted from now on.
static uint32_t mutedFor(SystemControl& s, uint32_t limitMs = 70000) {
    for (uint32_t t = 0; t < limitMs; t++) { s.updateMute(); if (!muted()) return t; g_ms++; }
    return limitMs;
}
static void run(SystemControl& s, uint32_t ms) { while (ms--) { g_ms++; s.updateMute(); } }
struct Playing : SystemControl {                    // audio running and the pin released
    explicit Playing(uint32_t now = 100000) { g_ms = now; muteEarly(); begin(nullptr, nullptr); setClock(true); updateMute(); }
};
// What main.cpp does around a restart of the pipeline
static void restart(SystemControl& s, bool newRate) {
    s.setClock(false); s.updateMute(); g_ms += 40;
    if (newRate) s.rateChanged();
    s.setClock(true);
}

int main() {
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
    return fails ? 1 : 0;
}

/** @file system_control.cpp — see system_control.h */
#include "system_control.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <nvs.h>
#include <nvs_flash.h>

#include "config.h"
#include "pin_config.h"
#include "sys_cmd.h"
#include "uart_protocol.h"
#include "param/settings_manager.h"
#include "../effects/dsp_pipeline.h"
#include "../utils/debug_log.h"

#define TAG "SYSTEM"

#ifndef MUTE_PIN
#define MUTE_PIN -1
#endif
#ifndef MUTE_PIN_LOGIC
#define MUTE_PIN_LOGIC LOW
#endif
#ifndef SYS_DEFAULT_MUTE_SOURCE
#define SYS_DEFAULT_MUTE_SOURCE 1
#endif
#ifndef SYS_DEFAULT_MUTE_DB
#define SYS_DEFAULT_MUTE_DB (-70.0f)
#endif
#ifndef SYS_DEFAULT_MUTE_MS
#define SYS_DEFAULT_MUTE_MS 3000
#endif
#ifndef SYS_DEFAULT_RATE_MUTE_MS
#define SYS_DEFAULT_RATE_MUTE_MS 3000
#endif
#ifndef SYS_DEFAULT_DUAL_CORE
#define SYS_DEFAULT_DUAL_CORE 1
#endif

SystemControl g_system;

namespace {
// updateMute() runs on the control task and on the sync task: decision and pin write must not interleave
portMUX_TYPE s_muteLock = portMUX_INITIALIZER_UNLOCKED;
constexpr uint8_t  SRC_OFF = 0, SRC_CLOCK = 1, SRC_LEVEL = 2;
constexpr uint16_t F_MUTE_SOURCE = 1, F_MUTE_DB = 2, F_MUTE_MS = 4, F_DUAL = 8, F_GUARD = 16, F_RATE_MUTE = 32;
constexpr uint16_t BLOB_MAGIC = 0x5359;
constexpr float    UNMUTE_HYSTERESIS = 1.4125f;     // +3 dB above the mute threshold to open again

// Append new fields at the end: a shorter blob from an older firmware still loads.
struct SysBlob {
    uint16_t magic;
    uint16_t setMask;
    uint8_t  muteSource, dualCore, guard, pad0;
    int16_t  muteDbX10;
    uint16_t rateMuteMs;        // was padding (0) up to v20: same size, so v20 still reads the record
    uint32_t muteMs;
};
}

void SystemControl::muteEarly() {
#if MUTE_PIN >= 0
    pinMode(MUTE_PIN, OUTPUT);
    digitalWrite(MUTE_PIN, MUTE_PIN_LOGIC);
    _pinMuted = 1;
#endif
}

void SystemControl::loadDefaults() {
    _setMask    = 0;
    _muteSource = SYS_DEFAULT_MUTE_SOURCE;
    _muteDb     = SYS_DEFAULT_MUTE_DB;
    _muteMs     = SYS_DEFAULT_MUTE_MS;
    _rateMuteMs = SYS_DEFAULT_RATE_MUTE_MS;
    _dualCore   = SYS_DEFAULT_DUAL_CORE != 0;
#ifdef USING_OUTPUT_GUARD
    _guard = true;
#else
    _guard = false;
#endif
}

void SystemControl::load() {
    loadDefaults();
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READONLY, &h) != ESP_OK) return;       // nothing stored yet
    SysBlob b;
    memset(&b, 0, sizeof(b));
    size_t len = sizeof(b);
    const esp_err_t e = nvs_get_blob(h, "cfg", &b, &len);
    nvs_close(h);
    if (e != ESP_OK || b.magic != BLOB_MAGIC) return;

    _setMask = b.setMask;
    if (_setMask & F_MUTE_SOURCE) _muteSource = b.muteSource <= SRC_LEVEL ? b.muteSource : SRC_CLOCK;
    if (_setMask & F_MUTE_DB)     _muteDb     = (float)b.muteDbX10 / 10.0f;
    if (_setMask & F_MUTE_MS)     _muteMs     = b.muteMs;
    if (_setMask & F_RATE_MUTE)   _rateMuteMs = b.rateMuteMs;
    if (_setMask & F_DUAL)        _dualCore   = b.dualCore != 0;
    if (_setMask & F_GUARD)       _guard      = b.guard != 0;
}

void SystemControl::save() {
    SysBlob b;
    memset(&b, 0, sizeof(b));
    b.magic      = BLOB_MAGIC;
    b.setMask    = _setMask;
    b.muteSource = _muteSource;
    b.dualCore   = _dualCore ? 1 : 0;
    b.guard      = _guard ? 1 : 0;
    b.muteDbX10  = (int16_t)lroundf(_muteDb * 10.0f);
    b.muteMs     = _muteMs;
    b.rateMuteMs = _rateMuteMs;
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) != ESP_OK) {
        LOG_WARN(TAG, "settings not saved: nvs_open failed");
        return;
    }
    nvs_set_blob(h, "cfg", &b, sizeof(b));
    nvs_commit(h);
    nvs_close(h);
}

void SystemControl::applyLevels() {
    _thresholdLin = powf(10.0f, _muteDb / 20.0f);
}

void SystemControl::begin(DspPipeline* pipeline, SettingsManager* settings) {
    _pipeline = pipeline;
    _settings = settings;
    load();
    applyLevels();
    if (_pipeline) _pipeline->setOutputGuard(_guard);
}

uint8_t SystemControl::effectiveSource() const {
#ifdef USE_MASTER_MODE
    return _muteSource == SRC_CLOCK ? SRC_LEVEL : _muteSource;     // the clock is ours: it is never absent
#else
    return _muteSource;
#endif
}

// Audio task, once per block. One pass over the input, only while somebody needs the level.
void IRAM_ATTR SystemControl::feedLevel(const float* samples, size_t total) {
    if (effectiveSource() != SRC_LEVEL && !_metering) return;
    float peak = 0.0f;
    for (size_t i = 0; i < total; i++) {
        const float a = fabsf(samples[i]);
        if (a > peak) peak = a;
    }
    const uint32_t now = millis();
    const float threshold = _mutedByLevel ? _thresholdLin * UNMUTE_HYSTERESIS : _thresholdLin;
    if (peak >= threshold) { _lastLoudMs = now; _haveSignal = true; }
    if (peak >= _peakHold || now - _peakHoldMs > 300) { _peakHold = peak; _peakHoldMs = now; }
}

void SystemControl::setClock(bool present) {
    _clock = present;
    if (present) _started = true;
}

// Any task, the audio task included: only sets the deadline, updateMute() drives the pin
void SystemControl::holdMute(uint32_t ms) {
    portENTER_CRITICAL(&s_muteLock);
    const uint32_t until = millis() + ms;
    if (!_hold || (int32_t)(until - _holdUntilMs) > 0) _holdUntilMs = until;
    _hold = true;
    portEXIT_CRITICAL(&s_muteLock);
}

bool SystemControl::holding() const {
    return _hold && effectiveSource() != SRC_OFF;
}

// The new rate is known, so this replaces what is left of the hold for the clock gap, also when it is shorter
void SystemControl::rateChanged() {
    portENTER_CRITICAL(&s_muteLock);
    _holdUntilMs = millis() + _rateMuteMs;
    _hold = true;
    portEXIT_CRITICAL(&s_muteLock);
}

void SystemControl::shutdownMute() {
    _shutdown = true;
    updateMute();
}

void SystemControl::updateMute() {
    portENTER_CRITICAL(&s_muteLock);
    const uint8_t src = effectiveSource();
    bool quiet = false;
    if (src == SRC_LEVEL) {
        const bool     have = _haveSignal;
        const uint32_t last = _lastLoudMs;       // read before millis(), or a newer value makes the difference wrap
        const uint32_t now  = millis();
        quiet = !have || (uint32_t)(now - last) >= _muteMs;
    }
    _mutedByLevel = quiet;
    if (_metering && (int32_t)(millis() - _meterUntilMs) >= 0) _metering = false;

    if (_hold && (int32_t)(millis() - _holdUntilMs) >= 0) _hold = false;

    const bool muted = _shutdown || !_started || (src != SRC_OFF && (!_clock || _hold)) || quiet;
    const bool changed = (int8_t)muted != _pinMuted;
    if (changed) {
        _pinMuted = muted ? 1 : 0;
#if MUTE_PIN >= 0
        digitalWrite(MUTE_PIN, muted ? MUTE_PIN_LOGIC : !MUTE_PIN_LOGIC);
#endif
    }
    portEXIT_CRITICAL(&s_muteLock);
#if MUTE_PIN >= 0
    if (changed) LOG_INFO(TAG, "Mute pin: %s", muted ? "muted" : "released");
#endif
}

bool SystemControl::set(uint8_t key, float v) {
    if (v != v) return false;
    const bool on = v != 0.0f;
    switch (key) {
        case SYS_KEY_MUTE_SOURCE:
            if (v != 0.0f && v != 1.0f && v != 2.0f) return false;
            _muteSource = (uint8_t)v; _setMask |= F_MUTE_SOURCE; break;
        case SYS_KEY_MUTE_DB:
            if (v < -96.0f || v > 0.0f) return false;
            _muteDb = v; _setMask |= F_MUTE_DB; applyLevels(); break;
        case SYS_KEY_MUTE_MS:
            if (v < 100.0f || v > 600000.0f) return false;
            _muteMs = (uint32_t)v; _setMask |= F_MUTE_MS; break;
        case SYS_KEY_RATE_MUTE_MS:
            if (v < 100.0f || v > 60000.0f) return false;
            _rateMuteMs = (uint16_t)v; _setMask |= F_RATE_MUTE; break;
        case SYS_KEY_DUAL_CORE:
            _dualCore = on; _setMask |= F_DUAL; break;
        case SYS_KEY_OUTPUT_GUARD:
            _guard = on; _setMask |= F_GUARD;
            if (_pipeline) _pipeline->setOutputGuard(on);
            break;
        case SYS_KEY_WIFI:
#ifdef ONLY_SERIAL
            return false;
#else
            if (!_settings) return false;
            _settings->setWifiEnabled(on);
            _wifiAtMs = millis() + 300; _wifiPending = true;
            return true;                            // stored by the settings manager
#endif
        case SYS_KEY_REBOOT:
            _rebootAtMs = millis() + 300; _rebootPending = true;
            return true;
        case SYS_KEY_DEFAULTS:
            loadDefaults();
            applyLevels();
            if (_pipeline) _pipeline->setOutputGuard(_guard);
            break;
        default:
            return false;
    }
    save();
    return true;
}

void SystemControl::report(UartProtocol& uart) {
    _meterUntilMs = millis() + 10000;               // the next report has a live level even without mute by level
    _metering = true;

    auto send = [&](uint8_t key, float value) {
        uint8_t p[5];
        p[0] = key;
        memcpy(&p[1], &value, 4);                   // little-endian on both ends
        uart.sendFrame(CMD_SYS_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
    };
    send(SYS_KEY_MUTE_SOURCE, (float)_muteSource);
    send(SYS_KEY_MUTE_DB, _muteDb);
    send(SYS_KEY_MUTE_MS, (float)_muteMs);
    send(SYS_KEY_RATE_MUTE_MS, (float)_rateMuteMs);
    send(SYS_KEY_DUAL_CORE, _dualCore ? 1.0f : 0.0f);
    send(SYS_KEY_OUTPUT_GUARD, _guard ? 1.0f : 0.0f);
    send(SYS_KEY_WIFI, (_settings && _settings->getWifiEnabled()) ? 1.0f : 0.0f);
    send(SYS_KEY_MUTED, _pinMuted == 0 ? 0.0f : 1.0f);
    const float peak = _peakHold;
    send(SYS_KEY_LEVEL_DB, peak > 1.0e-7f ? 20.0f * log10f(peak) : -140.0f);
    send(SYS_KEY_MUTE_PIN, (float)MUTE_PIN);
    send(SYS_KEY_DUAL_AVAIL, _dualAvail ? 1.0f : 0.0f);
#ifdef USE_MASTER_MODE
    send(SYS_KEY_MASTER, 1.0f);
#else
    send(SYS_KEY_MASTER, 0.0f);
#endif
#ifdef ONLY_SERIAL
    send(SYS_KEY_WIFI_AVAIL, 0.0f);
#else
    send(SYS_KEY_WIFI_AVAIL, 1.0f);
#endif
}

bool SystemControl::takeWifiRequest() {
    if (!_wifiPending || (int32_t)(millis() - _wifiAtMs) < 0) return false;
    _wifiPending = false;
    return true;
}

bool SystemControl::takeRebootRequest() {
    if (!_rebootPending || (int32_t)(millis() - _rebootAtMs) < 0) return false;
    _rebootPending = false;
    return true;
}

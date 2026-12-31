/** @file system_control.cpp — see system_control.h */
#include "system_control.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <nvs.h>
#include <nvs_flash.h>

#include "config.h"
#include "pin_config.h"
#include "quiet_pins.h"
#include "soft_latch.h"
#include "sys_cmd.h"
#include "uart_protocol.h"
#include "param/settings_manager.h"
#include "../effects/dsp_pipeline.h"
#include "../utils/debug_log.h"

#define TAG "SYSTEM"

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

#ifndef SHUTDOWN_COUNTDOWN_MS
#define SHUTDOWN_COUNTDOWN_MS 5000
#endif
#ifndef AUTO_SHUTDOWN_TIMER_MS
#define AUTO_SHUTDOWN_TIMER_MS 1800000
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

// Power button, automatic off, sounds. New fields at the end, as in SysBlob. Not in SysBlob: older firmware refuses a longer one with all its settings.
constexpr bool     HAS_LATCH = POWER_PIN_OUT >= 0 && POWER_PIN_OFF >= 0;
constexpr uint16_t POWER_MAGIC = 0x5057;
constexpr uint16_t F_POWER_ON = 1, F_POWER_OFF = 2, F_AUTO_OFF = 4, F_SOUND = 8, F_SOURCE = 128, F_SOURCE_DB = 256, F_PAIRING_DB = 512, F_PAIRING_S = 1024, F_TONE = 2048, F_STEP = 4096,      // F_SOUND << slot; F_TONE, F_STEP: all of them
                   F_DIRECT = 8192;     // the levels of the sounds are those at the output. Up to 2026-12-31 the volume and the effects came behind them
constexpr uint8_t  IDLE_BLOCKS = 16;                // only for the automatic off and musicPlaying(): every 16th block is measured (at most 93 ms apart)
struct PowerBlob { uint16_t magic, setMask, onMs, offMs, autoOffMin; int8_t soundDb[4]; uint8_t source; int8_t sourceDb, pairingDb; uint16_t pairingS; int8_t toneRange[3][2]; uint8_t knobStep[3]; };
constexpr int8_t  TONE_RANGE_DB = 16, TONE_LIMIT_DB = 24;
constexpr uint8_t KNOB_STEP[3] = { 20, 10, 10 };    // 0.1 dB: volume, tone, sub
constexpr uint32_t MUSIC_GAP_MS = 1000;
constexpr uint32_t INSTALL_MS = 10000;              // so long after CMD_INSTALL the app has restarted the chip, or never will
constexpr uint8_t  SOURCE_MIX = 2;                  // value + 1 = GRAPH_INPUT_* of what is heard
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

void SystemControl::loadPower() {
    _powerSet   = 0;
    _powerOnMs  = 1000;
    _powerOffMs = SHUTDOWN_COUNTDOWN_MS;
    _autoOffMin = AUTO_SHUTDOWN_TIMER_MS / 60000;
    for (volatile int8_t& db : _soundDb) db = SOUND_LEVEL_DB;
    _sourceDb = _pairingDb = SOUND_LEVEL_DB;
    _pairingS = 10;
    _source = 0;
    for (int i = 0; i < 3; i++) { _toneRange[i][0] = -TONE_RANGE_DB; _toneRange[i][1] = TONE_RANGE_DB; _knobStep[i] = KNOB_STEP[i]; }
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READONLY, &h) != ESP_OK) return;
    PowerBlob b = {};
    size_t len = sizeof(b);
    const esp_err_t e = nvs_get_blob(h, "power", &b, &len);
    nvs_close(h);
    if (e != ESP_OK || b.magic != POWER_MAGIC) return;
    _powerSet = b.setMask;
    if (_powerSet & F_POWER_ON)  _powerOnMs  = b.onMs;
    if (_powerSet & F_POWER_OFF) _powerOffMs = b.offMs;
    if (_powerSet & F_AUTO_OFF)  _autoOffMin = b.autoOffMin;
    auto level = [this](int8_t db) { return (_powerSet & F_DIRECT) || db < SOUND_LEVEL_DB ? db : SOUND_LEVEL_DB; };      // one from then would be much louder now
    for (int i = 0; i < 4; i++) if (_powerSet & (F_SOUND << i)) _soundDb[i] = level(b.soundDb[i]);
    if ((_powerSet & F_SOURCE) && b.source <= SOURCE_MIX) _source = b.source;
    if (_powerSet & F_SOURCE_DB)  _sourceDb  = level(b.sourceDb);
    if (_powerSet & F_PAIRING_DB) _pairingDb = level(b.pairingDb);
    if (_powerSet & F_PAIRING_S)  _pairingS  = b.pairingS;
    for (int i = 0; i < 3; i++) {
        if (_powerSet & F_TONE) { _toneRange[i][0] = b.toneRange[i][0]; _toneRange[i][1] = b.toneRange[i][1]; }
        if ((_powerSet & F_STEP) && b.knobStep[i]) _knobStep[i] = b.knobStep[i];
    }
}

void SystemControl::savePower() {
    _powerSet |= F_DIRECT;
    PowerBlob b = { POWER_MAGIC, _powerSet, _powerOnMs, _powerOffMs, _autoOffMin, { _soundDb[0], _soundDb[1], _soundDb[2], _soundDb[3] }, _source, _sourceDb, _pairingDb, _pairingS };
    for (int i = 0; i < 3; i++) { b.toneRange[i][0] = _toneRange[i][0]; b.toneRange[i][1] = _toneRange[i][1]; b.knobStep[i] = _knobStep[i]; }
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) != ESP_OK) {
        LOG_WARN(TAG, "settings not saved: nvs_open failed");
        return;
    }
    nvs_set_blob(h, "power", &b, sizeof(b));
    nvs_commit(h);
    nvs_close(h);
}

float SystemControl::toneMin(uint8_t tone) const { return _toneRange[tone][0]; }
float SystemControl::toneMax(uint8_t tone) const { return _toneRange[tone][1]; }
float SystemControl::knobStep(Knob k) const { return (float)_knobStep[k] * 0.1f; }
bool SystemControl::hasStep(uint8_t k) const {
#ifndef USING_SUB_OUT
    if (k == KNOB_SUB) return false;
#endif
    return k == KNOB_TONE ? _knobTone : _knobTurns;
}

uint32_t SystemControl::readPowerOnMs() {
    loadPower();
    return _powerOnMs;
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
    loadPower();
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

static inline float IRAM_ATTR peakOf(const float* samples, size_t total) {
    float peak = 0.0f;
    for (size_t i = 0; i < total; i++) {
        const float a = fabsf(samples[i]);
        if (a > peak) peak = a;
    }
    return peak;
}

uint8_t SystemControl::heardInputs() const {
    const uint8_t graph = _pipeline ? _pipeline->heardInputs() : GRAPH_INPUT_MAIN;
    const uint8_t picked = graph & (_source + 1);
    return picked ? picked : graph;                 // the graph does not have the one that was picked
}

bool SystemControl::bluetoothHeard() const { return heardInputs() == GRAPH_INPUT_MAIN; }

void IRAM_ATTR SystemControl::pickSource(float* in, float* aux, size_t frames) {
    const uint8_t graph = _pipeline ? _pipeline->heardInputs() : GRAPH_INPUT_MAIN;
    if (!(graph & GRAPH_INPUT_AUX)) { _sourceGain[0] = 1.0f; return; }
    const uint8_t heard = heardInputs();
    float* const  buf[2] = { in, aux };
    for (int k = 0; k < 2; k++) {
        const float to = heard & (1 << k) ? 1.0f : 0.0f;
        float g = _sourceGain[k];
        _sourceGain[k] = to;
        if (g == to && g == 1.0f) continue;
        const float step = (to - g) / (float)frames;
        float* b = buf[k];
        for (size_t i = 0; i < frames; i++, b += 2) { g += step; b[0] *= g; b[1] *= g; }
    }
}

void IRAM_ATTR SystemControl::gateBluetooth(float* in, size_t frames) {
    const bool held = _btHeld;
    float g = _btGain;
    if (!held && g == 1.0f) return;
    const float step = held ? -g / (float)frames : 1.0f / 8192.0f;      // out within the block, back in 85 to 186 ms
    for (size_t i = 0; i < frames; i++, in += 2) {
        g += step;
        if (g > 1.0f) g = 1.0f;
        in[0] *= g;
        in[1] *= g;
    }
    _btGain = held ? 0.0f : g;
}

void IRAM_ATTR SystemControl::soundPlaying() {
    _own.loudMs = millis();
    _own.signal = true;
}

bool IRAM_ATTR SystemControl::levelDue(InputLevel& in, bool seldom) {
    if (effectiveSource() == SRC_LEVEL || _metering || _levelShown) return true;
    if (!seldom || ++in.skipped < IDLE_BLOCKS) return false;
    in.skipped = 0;
    return true;
}

void IRAM_ATTR SystemControl::measure(InputLevel& in, const float* samples, size_t total) {
    const float peak = peakOf(samples, total);
    const uint32_t now = millis();
    const float threshold = _mutedByLevel ? _thresholdLin * UNMUTE_HYSTERESIS : _thresholdLin;
    if (peak >= threshold) { in.loudMs = now; in.signal = true; }
    if (peak >= in.hold || now - in.holdMs > 300) { in.hold = peak; in.holdMs = now; }
}

// Audio task, once per block. One pass over the input, only while somebody needs the level.
// The automatic off and musicPlaying() need only one now and then.
void IRAM_ATTR SystemControl::feedLevel(const float* samples, size_t total) {
    if (levelDue(_main, _levelNeeded || (HAS_LATCH && _autoOffMin))) measure(_main, samples, total);
}

void IRAM_ATTR SystemControl::feedAux(const float* samples, size_t total) {
    if (!_metering && !(heardInputs() & GRAPH_INPUT_AUX)) return;
    if (levelDue(_aux, HAS_LATCH && _autoOffMin)) measure(_aux, samples, total);
}

float SystemControl::heardPeak() const {
    const uint8_t heard = heardInputs();
    const float a = heard & GRAPH_INPUT_MAIN ? _main.hold : 0.0f, b = heard & GRAPH_INPUT_AUX ? _aux.hold : 0.0f;
    return a > b ? a : b;
}

bool SystemControl::lastLoud(uint32_t& atMs) const {
    const uint8_t heard = heardInputs();
    bool any = false;
    if ((heard & GRAPH_INPUT_MAIN) && _main.signal) { atMs = _main.loudMs; any = true; }
    if ((heard & GRAPH_INPUT_AUX) && _aux.signal) {
        const uint32_t t = _aux.loudMs;
        if (!any || (int32_t)(t - atMs) > 0) atMs = t;
        any = true;
    }
    if (_own.signal) {
        const uint32_t t = _own.loudMs;
        if (!any || (int32_t)(t - atMs) > 0) atMs = t;
        any = true;
    }
    return any;
}

void SystemControl::setClock(bool present) {
    _clock = present;
    if (!present) return;
    _started = true;
    if (_firstClockMs < 0) _firstClockMs = (int32_t)millis();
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
    return _installing || (_hold && effectiveSource() != SRC_OFF);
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

void SystemControl::prepareInstall() {
    _installAtMs = millis();
    _installHeld = false;
    _installing  = true;
}

void SystemControl::serviceInstall(bool drained, UartProtocol& uart) {
    if (!_installing) return;
    if (millis() - _installAtMs >= INSTALL_MS) {
        QuietPins::hold(false);
        _installHeld = _installing = false;
        LOG_WARN(TAG, "Firmware update: the chip was not restarted, sound on again");
        return;
    }
    if (_installHeld || !drained) return;
    _installHeld = true;
    updateMute();
    QuietPins::hold(true);                          // the data lines are low: only zeros are being sent
    uint8_t pins[sizeof(QuietPins::LIST) / sizeof(QuietPins::LIST[0])], n = 0;
    for (const int pin : QuietPins::LIST) if (pin >= 0) pins[n++] = (uint8_t)pin;
    uart.sendFrame(CMD_INSTALL_READY, MODULE_ID_SYSTEM, pins, n);
}

void SystemControl::updateMute() {
    portENTER_CRITICAL(&s_muteLock);
    const uint8_t src = effectiveSource();
    bool quiet = false;
    if (src == SRC_LEVEL) {
        uint32_t       last = 0;
        const bool     have = lastLoud(last);    // read before millis(), or a newer value makes the difference wrap
        const uint32_t now  = millis();
        quiet = !have || (uint32_t)(now - last) >= _muteMs;
    }
    _mutedByLevel = quiet;
    if (_metering && (int32_t)(millis() - _meterUntilMs) >= 0) _metering = false;

    if (_hold && (int32_t)(millis() - _holdUntilMs) >= 0) _hold = false;

    const bool muted = _shutdown || _installHeld || !_started || (src != SRC_OFF && (!_clock || _hold)) || quiet;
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
        case SYS_KEY_POWER_ON_MS:
            if (!HAS_LATCH || v < 0.0f || v > 10000.0f) return false;
            _powerOnMs = (uint16_t)v; _powerSet |= F_POWER_ON; savePower(); return true;
        case SYS_KEY_POWER_OFF_MS:
            if (!HAS_LATCH || v < 1000.0f || v > 20000.0f) return false;
            _powerOffMs = (uint16_t)v; _powerSet |= F_POWER_OFF; savePower(); return true;
        case SYS_KEY_AUTO_OFF_MIN:
            if (!HAS_LATCH || v < 0.0f || v > 1440.0f) return false;
            _idleSinceMs = millis();                // counts from now
            _autoOffMin = (uint16_t)v; _powerSet |= F_AUTO_OFF; savePower(); return true;
        case SYS_KEY_STARTUP_DB:
        case SYS_KEY_SHUTDOWN_DB:
        case SYS_KEY_CONNECT_DB:
        case SYS_KEY_DISCONNECT_DB: {
            if (!_sounds || v < -60.0f || v > 0.0f) return false;
            const uint8_t slot = key - SYS_KEY_STARTUP_DB;
            _soundDb[slot] = (int8_t)lroundf(v);
            _powerSet |= F_SOUND << slot; savePower(); return true;
        }
        case SYS_KEY_SOURCE_DB:
            if (!_sourceSounds || v < -60.0f || v > 0.0f) return false;
            _sourceDb = (int8_t)lroundf(v); _powerSet |= F_SOURCE_DB; savePower(); return true;
        case SYS_KEY_PAIRING_DB:
            if (!_sounds || v < -60.0f || v > 0.0f) return false;
            _pairingDb = (int8_t)lroundf(v); _powerSet |= F_PAIRING_DB; savePower(); return true;
        case SYS_KEY_PAIRING_S:
            if (!_sounds || v < 0.0f || v > 300.0f) return false;
            _pairingS = (uint16_t)v; _powerSet |= F_PAIRING_S; savePower(); return true;
        case SYS_KEY_BASS_MIN: case SYS_KEY_BASS_MAX: case SYS_KEY_MID_MIN: case SYS_KEY_MID_MAX: case SYS_KEY_TREBLE_MIN: case SYS_KEY_TREBLE_MAX: {
            const uint8_t i = key - SYS_KEY_BASS_MIN, upper = i & 1;
            if (!_hasTone || (upper ? v < 0.0f || v > TONE_LIMIT_DB : v < -TONE_LIMIT_DB || v > 0.0f)) return false;
            _toneRange[i / 2][upper] = (int8_t)lroundf(v); _powerSet |= F_TONE; savePower(); return true;
        }
        case SYS_KEY_STEP_VOLUME: case SYS_KEY_STEP_TONE: case SYS_KEY_STEP_SUB: {
            const uint8_t k = key - SYS_KEY_STEP_VOLUME;
            if (!hasStep(k) || v < 0.1f || v > 6.0f) return false;
            _knobStep[k] = (uint8_t)lroundf(v * 10.0f); _powerSet |= F_STEP; savePower(); return true;
        }
        case SYS_KEY_SOURCE:
#ifdef USING_AUX_IN
            if (v != 0.0f && v != 1.0f && v != 2.0f) return false;
            _source = (uint8_t)v; _powerSet |= F_SOURCE; savePower(); return true;
#else
            return false;
#endif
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
            {   nvs_handle_t h;
                if (nvs_open("sys", NVS_READWRITE, &h) == ESP_OK) { nvs_erase_key(h, "power"); nvs_commit(h); nvs_close(h); }
                _idleSinceMs = millis();
                loadPower(); }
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
    auto dB = [](float peak) { return peak > 1.0e-7f ? 20.0f * log10f(peak) : -140.0f; };
    send(SYS_KEY_LEVEL_DB, dB(_main.hold));
#ifdef USING_AUX_IN
    send(SYS_KEY_AUX_DB, dB(_aux.hold));
    send(SYS_KEY_SOURCE, (float)_source);
#endif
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
    send(SYS_KEY_WIFI_AVAIL, _wifiNoRoom ? 2.0f : 1.0f);
#endif
    if (HAS_LATCH) {
        send(SYS_KEY_POWER_ON_MS, (float)_powerOnMs);
        send(SYS_KEY_POWER_OFF_MS, (float)_powerOffMs);
        send(SYS_KEY_AUTO_OFF_MIN, (float)_autoOffMin);
    }
    for (uint8_t i = 0; _sounds && i < 4; i++) send(SYS_KEY_STARTUP_DB + i, (float)_soundDb[i]);
    if (_sourceSounds) send(SYS_KEY_SOURCE_DB, (float)_sourceDb);
    if (_sounds) {
        send(SYS_KEY_PAIRING_DB, (float)_pairingDb);
        send(SYS_KEY_PAIRING_S, (float)_pairingS);
    }
    for (uint8_t i = 0; _hasTone && i < 6; i++) send(SYS_KEY_BASS_MIN + i, (float)_toneRange[i / 2][i & 1]);
    for (uint8_t k = 0; k < 3; k++) if (hasStep(k)) send(SYS_KEY_STEP_VOLUME + k, knobStep((Knob)k));
    send(SYS_KEY_RESET_REASON, (float)_resetReason);
    send(SYS_KEY_LAST_OFF, (float)_lastOff);
    send(SYS_KEY_FIRST_CLOCK, (float)_firstClockMs);
}

// Control task. Music is what is louder than mute_db
uint8_t SystemControl::autoOff() {
    uint32_t       loud = 0;
    const bool     any  = lastLoud(loud);           // read before millis(), as in updateMute()
    const uint32_t now  = millis();
    const bool clock = _clock;
    if (clock && !_idleClock) _idleSinceMs = now;
    _idleClock = clock;
    if (any && (int32_t)(loud - _idleSinceMs) > 0) _idleSinceMs = loud;
    if (!HAS_LATCH || !_autoOffMin || now - _idleSinceMs < _autoOffMin * 60000UL) return SoftLatch::OFF_NONE;
    return clock ? SoftLatch::OFF_NO_MUSIC : SoftLatch::OFF_NO_CLOCK;
}

bool SystemControl::musicPlaying() const {
    const uint32_t loud = _main.loudMs;             // read before millis(), as in updateMute()
    return _clock && _main.signal && millis() - loud < MUSIC_GAP_MS;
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

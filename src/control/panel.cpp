/** @file panel.cpp — see panel.h */
#include "panel.h"

// ── Gestures ────────────────────────────────────────────────────────────────

KnobGestures::Event KnobGestures::update(bool pressed, int steps, uint32_t now) {
    if (!_down || pushTurn) _steps += steps;
    if (pressed != _down && now - _edgeMs >= BOUNCE_MS) {
        _down   = pressed;
        _edgeMs = now;
        if (pressed) {
            _used = false;
        } else if (!_used) {
            if (now - _downMs >= holdMs) { _count = 0; return { HOLD, 0 }; }
            _count++;
        }
        if (pressed) _downMs = now;
    }
    if (_down) {
        if (_steps) {
            _used  = true;
            _count = 0;
        } else if (!_used && now - _downMs >= (longHold ? LONG_MS : holdMs)) {
            _used  = true;
            _count = 0;
            return { longHold ? LONG : HOLD, 0 };
        }
    } else if (_count && (_count >= clicks || _steps || now - _edgeMs >= CLICKS_MS)) {
        const Gesture g = (Gesture)(CLICK1 + (_count < 3 ? _count : 3) - 1);
        _count = 0;
        return { g, 0 };
    }
    if (!_steps) return { NONE, 0 };
    const int n = _steps;
    _steps = 0;
    return { _down ? PUSH_TURN : TURN, n };
}

#ifdef HAS_PANEL

#include <Arduino.h>
#include <math.h>
#include <nvs.h>
#include <string.h>

#include "bt_at.h"
#include "sys_cmd.h"
#include "system_control.h"
#include "uart_protocol.h"
#include "display/encoder.h"
#include "param/param_controller.h"
#include "../audio/sound_player.h"
#include "../effects/dsp_pipeline.h"
#include "../utils/audio_cmd_queue.h"
#include "../utils/debug_log.h"

#define TAG "PANEL"

#ifndef AT_CMD_PAUSE
#define AT_CMD_PAUSE ""
#endif
#ifndef AT_CMD_BT_KICK
#define AT_CMD_BT_KICK ""
#endif
#ifndef AT_CMD_VOL_UP
#define AT_CMD_VOL_UP ""
#endif
#ifndef AT_CMD_VOL_DOWN
#define AT_CMD_VOL_DOWN ""
#endif

extern volatile bool g_usingWifi;

Panel g_panel;

namespace {
constexpr uint32_t STORE_MS = 3000;             // after the last change: turning does not write the flash at every step
constexpr uint32_t TELL_MS  = 300;
constexpr uint32_t BACK_MS  = 8000;             // from the tone back to what the knob changes otherwise
constexpr uint32_t BLINK_MS = 150;
constexpr uint32_t POT_MS   = 5;                // one potentiometer each time
constexpr uint32_t BT_STEP_MS = 50;             // from one volume command to the next, the module has to follow
constexpr int      BT_STEPS = 16;               // that many may wait: about the range of a phone
constexpr float    SUB_MIN_DB = -40.0f, SUB_MAX_DB = 12.0f;
constexpr int8_t   TONE_DB = SOUND_LEVEL_DB, TONE_OFF_DB = -60;

constexpr uint32_t RED = 0xA00000, WHITE = 0x606060, PURPLE = 0x600080;
constexpr uint32_t TURN_RGB[Panel::TURNS]  = { 0, WHITE, 0xA04000, 0x008000, 0x0000C0, PURPLE, WHITE, WHITE };
constexpr uint32_t SOURCE_RGB[2] = { 0x0000C0, 0xA05000 };

#ifdef USING_ENCODER
constexpr bool HAS_ENCODER = true;
Encoder s_encoder;
#else
constexpr bool HAS_ENCODER = false;
#endif

// What this build can do. An action that was stored by another one counts as none
bool canTurn(uint8_t what) {
    switch (what) {
        case Panel::TURN_NONE: case Panel::TURN_VOLUME: return true;
        case Panel::TURN_BASS: case Panel::TURN_MID: case Panel::TURN_TREBLE:
#ifndef USING_TONE_POTS
            return true;
#else
            return false;
#endif
        case Panel::TURN_SUB:
#ifdef USING_SUB_OUT
            return true;
#else
            return false;
#endif
        case Panel::TURN_BT_VOLUME: case Panel::TURN_VOLUME_BOTH:
#ifdef USING_AT_COMMAND_FOR_BT
            return true;
#endif
        default: return false;
    }
}
bool isTone(uint8_t what) { return what >= Panel::TURN_BASS && what <= Panel::TURN_TREBLE; }
bool canAct(uint8_t action) {
    switch (action) {
        case Panel::ACT_NONE: case Panel::ACT_PRESET: case Panel::ACT_MUTE: return true;
        case Panel::ACT_TONE: return canTurn(Panel::TURN_BASS);
        case Panel::ACT_SOURCE:
#ifdef USING_AUX_IN
            return true;
#else
            return false;
#endif
        case Panel::ACT_WIFI:
#ifndef ONLY_SERIAL
            return true;
#else
            return false;
#endif
        case Panel::ACT_AT1: case Panel::ACT_AT2: case Panel::ACT_AT3:
#ifdef USING_AT_COMMAND_FOR_BT
            return true;
#endif
        default: return false;
    }
}

constexpr uint16_t MAGIC = 0x504E;
// New fields at the end: a shorter record still loads
struct Blob {
    uint16_t magic;
    uint8_t  set;                               // bit n: gesture n was set by the user, bit 7: the sub level
    uint8_t  atSet;                             // bit n: AT command n, bit 3: the level of the tones, bits 4 and 5: volume of the Bluetooth module
    uint8_t  action[7];
    int8_t   subDb;
    char     at[3][Panel::MAX_TEXT + 1];
    int8_t   toneDb;
    char     volume[2][Panel::MAX_TEXT + 1];
    int16_t  subDbX10;                          // counts if atSet has SUB_X10; subDb is for older firmware
};
constexpr uint8_t SUB_X10 = 64;
constexpr uint8_t TONE_DIRECT = 128;            // toneDb is the level at the output, see F_DIRECT in system_control.cpp
constexpr uint8_t textBit(int i) { return (uint8_t)(i < 3 ? 1 << i : 2 << i); }
uint8_t s_set = 0, s_atSet = 0;

float turned(SystemControl::Knob k, float db, int steps, float low, float high) { return SystemControl::turned(db, steps, g_system.knobStep(k), low, high); }
/** Position of a potentiometer to dB: 0 in the middle, the ends are those of the band. */
float toneAt(uint8_t tone, int8_t at) {
    const float db = at < 50 ? g_system.toneMin(tone) * (float)(50 - at) : g_system.toneMax(tone) * (float)(at - 50);
    return roundf(db * 0.2f) * 0.1f;
}
}

// ── Potentiometers ──────────────────────────────────────────────────────────

int8_t TonePot::update(float mv) {
    _mv = _mv < 0.0f ? mv : _mv + 0.2f * (mv - _mv);
    constexpr float LOW_MV = 100.0f, MID_LOW = 1550.0f, MID_HIGH = 1750.0f, HIGH_MV = 3030.0f;     // the ADC ends at about 3.1 V
    float at;
    if (_mv <= LOW_MV)        at = 0.0f;
    else if (_mv < MID_LOW)   at = 50.0f * (_mv - LOW_MV) / (MID_LOW - LOW_MV);
    else if (_mv <= MID_HIGH) at = 50.0f;
    else if (_mv < HIGH_MV)   at = 50.0f + 50.0f * (_mv - MID_HIGH) / (HIGH_MV - MID_HIGH);
    else                      at = 100.0f;
    if (_at < 0 || fabsf(at - (float)_at) >= 0.8f) _at = (int8_t)lroundf(at);
    return _at;
}

// ── Settings ────────────────────────────────────────────────────────────────

void Panel::factory() {
    const bool tone = canAct(ACT_TONE);         // with potentiometers there is no tone to choose: one click mutes
    const uint8_t f[SLOTS] = { TURN_VOLUME, TURN_SUB, (uint8_t)(tone ? ACT_TONE : ACT_MUTE), ACT_SOURCE, ACT_PRESET, (uint8_t)(tone ? ACT_MUTE : ACT_NONE), ACT_WIFI };
    for (int i = 0; i < SLOTS; i++) _action[i] = f[i];
    s_set = s_atSet = 0;
    _subSet = false;
    _toneDb = TONE_DB;
    static const char* const OWN[TEXTS] = { AT_CMD_PAUSE, AT_CMD_BT_KICK, "", AT_CMD_VOL_UP, AT_CMD_VOL_DOWN };
    for (int i = 0; i < TEXTS; i++) {
        const size_t n = strcspn(OWN[i], "\r\n");
        memset(_at[i], 0, sizeof(_at[i]));
        memcpy(_at[i], OWN[i], n < MAX_TEXT ? n : MAX_TEXT);
    }
}

void Panel::assigned() {
    for (int i = 0; i < SLOTS; i++) if (!(i <= SLOT_PUSH_TURN ? canTurn(_action[i]) : canAct(_action[i]))) _action[i] = 0;
    _knob.clicks   = _action[SLOT_CLICK3] ? 3 : _action[SLOT_CLICK2] ? 2 : 1;
    _knob.longHold = _action[SLOT_LONG] != ACT_NONE;
    _knob.pushTurn = _action[SLOT_PUSH_TURN] != TURN_NONE;
    _turn          = _action[SLOT_TURN];
}

void Panel::load() {
    factory();
    Blob b = {};
    size_t len = sizeof(b);
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READONLY, &h) == ESP_OK) {
        const bool ok = nvs_get_blob(h, "panel", &b, &len) == ESP_OK && b.magic == MAGIC;
        nvs_close(h);
        if (ok) {
            s_set   = b.set;
            s_atSet = b.atSet;
            for (int i = 0; i < SLOTS; i++) if (s_set & (1 << i)) _action[i] = b.action[i];
            for (int i = 0; i < TEXTS; i++) if (s_atSet & textBit(i)) memcpy(_at[i], i < 3 ? b.at[i] : b.volume[i - 3], MAX_TEXT);
            _subSet = s_set & 0x80;
            _subDb  = b.atSet & SUB_X10 ? (float)b.subDbX10 * 0.1f : (float)b.subDb;
            if (s_atSet & 8) _toneDb = (s_atSet & TONE_DIRECT) || b.toneDb < TONE_DB ? b.toneDb : TONE_DB;
            s_atSet &= (uint8_t)~(SUB_X10 | TONE_DIRECT);
        }
    }
    assigned();
}

void Panel::save() {
    Blob b = {};
    b.magic = MAGIC;
    s_set   = (uint8_t)((s_set & 0x7F) | (_subSet ? 0x80 : 0));
    b.set   = s_set;
    b.atSet = s_atSet | SUB_X10 | TONE_DIRECT;
    b.subDb = (int8_t)lroundf(_subDb);
    b.subDbX10 = (int16_t)lroundf(_subDb * 10.0f);
    b.toneDb = _toneDb;
    for (int i = 0; i < SLOTS; i++) b.action[i] = _action[i];
    memcpy(b.at, _at, sizeof(b.at));
    memcpy(b.volume, _at[TEXT_UP], sizeof(b.volume));
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) != ESP_OK) { LOG_WARN(TAG, "settings not saved: nvs_open failed"); return; }
    nvs_set_blob(h, "panel", &b, sizeof(b));
    nvs_commit(h);
    nvs_close(h);
}

bool Panel::set(uint8_t key, float value) {
    if (key == SYS_KEY_TONE_DB) {
        if (!HAS_ENCODER || !canAct(ACT_TONE) || !(value >= TONE_OFF_DB && value <= 0.0f)) return false;
        _toneDb = (int8_t)lroundf(value);
        s_atSet |= 8;
        save();
        return true;
    }
    const int slot = key - SYS_KEY_ENC_TURN;
    if (!HAS_ENCODER || slot < 0 || slot >= SLOTS || !(value >= 0.0f && value < 255.0f) || value != floorf(value)) return false;
    const uint8_t v = (uint8_t)value;
    if (!(slot <= SLOT_PUSH_TURN ? canTurn(v) : canAct(v))) return false;
    _action[slot] = v;
    s_set |= (uint8_t)(1 << slot);
    assigned();
    save();
    return true;
}

bool Panel::setText(uint8_t key, const uint8_t* text, size_t n) {
    const int i = key - SYS_TEXT_AT1;
    if (!HAS_ENCODER || !canAct(ACT_AT1) || i < 0 || i >= TEXTS || n < 1 || n > MAX_TEXT) return false;
    for (size_t k = 0; k < n; k++) if (text[k] < 0x20 || text[k] == 0x7F) return false;
    memset(_at[i], 0, sizeof(_at[i]));
    memcpy(_at[i], text, n);
    s_atSet |= textBit(i);
    save();
    return true;
}

void Panel::defaults() {
    factory();
    assigned();
    save();
}

void Panel::report(UartProtocol& uart) const {
    if (!HAS_ENCODER) return;
    for (int i = 0; i < SLOTS + canAct(ACT_TONE); i++) {
        const float v = i < SLOTS ? (float)_action[i] : (float)_toneDb;
        uint8_t p[5] = { (uint8_t)(SYS_KEY_ENC_TURN + i) };         // SYS_KEY_TONE_DB follows them
        memcpy(&p[1], &v, 4);
        uart.sendFrame(CMD_SYS_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
    }
    if (!canAct(ACT_AT1)) return;
    for (int i = 0; i < TEXTS; i++) {
        uint8_t p[1 + MAX_TEXT] = { (uint8_t)(SYS_TEXT_AT1 + i) };
        const size_t n = strnlen(_at[i], MAX_TEXT);
        memcpy(&p[1], _at[i], n);
        uart.sendFrame(CMD_SYS_TEXT_REPORT, MODULE_ID_SYSTEM, p, (uint16_t)(1 + n));
    }
}

// ── What it changes ─────────────────────────────────────────────────────────

void Panel::lay(DspPipeline& pl, uint8_t what) const {
    if (what & LAY_VOLUME) {
        applyMenuVolume(_mm, pl);
        if (_muted) pl.getMMParamGain().setMute(true);
    }
    for (uint8_t i = 0; i < 3; i++) if (what & (LAY_BASS << i)) applyMenuTone(_mm, i, pl);
#ifdef USING_SUB_OUT
    if ((what & LAY_SUB) && _subSet) pl.getSubGain().setGainDb((int16_t)lroundf(_subDb * 256.0f));
#endif
}

void Panel::overlay(void* panel, DspPipeline& pl) { static_cast<const Panel*>(panel)->lay(pl, LAY_ALL); }

void Panel::apply(uint8_t what) {
    auto f = [&] { lay(*_pipeline, what); };
    _queue->runSync(f);
}

void Panel::changed(uint8_t tell) {
    _tell |= tell;
    _changedMs = millis();
}

void Panel::forgetSub() {
    if (!_subSet) return;
    _subSet    = false;
    _storeOwn  = true;
    _changedMs = millis();
}

void Panel::blink(uint32_t rgb, uint8_t times) {
    _rgb     = rgb;
    _blinks  = times;
    _blinkMs = millis();
}

void Panel::turn(uint8_t what, int steps) {
    if (what == TURN_BT_VOLUME || what == TURN_VOLUME_BOTH) _btSteps = constrain(_btSteps + steps, -BT_STEPS, BT_STEPS);
    switch (what) {
        case TURN_VOLUME: case TURN_VOLUME_BOTH:
            _muted  = false;
            _mm.vol = turned(SystemControl::KNOB_VOLUME, _mm.vol, steps, MENU_VOLUME_MIN_DB, 0.0f);
            apply(LAY_VOLUME);
            _storeMenu = true;
            changed(0);
            break;
        case TURN_BASS: case TURN_MID: case TURN_TREBLE: {
            const uint8_t i = what - TURN_BASS;
            _mm.tone[i] = turned(SystemControl::KNOB_TONE, _mm.tone[i], steps, g_system.toneMin(i), g_system.toneMax(i));
            apply((uint8_t)(LAY_BASS << i));
            _storeMenu = true;
            changed(TELL_TONE);
            break;
        }
#ifdef USING_SUB_OUT
        case TURN_SUB:
            _subDb  = turned(SystemControl::KNOB_SUB, _subSet ? (float)_subDb : _pipeline->getSubGain().getGainDb() / 256.0f, steps, SUB_MIN_DB, SUB_MAX_DB);
            _subSet = true;
            apply(LAY_SUB);
            _storeOwn = true;
            changed(TELL_SUB);
            break;
#endif
        default: break;
    }
}

void Panel::nextPreset() {
    const uint8_t now = _presets->getCurrentPresetIndex();
    for (int i = 1; i < MAX_PRESET_SLOTS; i++) {
        const uint8_t slot = (uint8_t)((now + i) % MAX_PRESET_SLOTS);
        if (!_presets->isStored(slot)) continue;
        if (!_presets->loadPreset(slot, *_pipeline, &overlay, this)) break;
        _presets->saveCurrentSlotIndex(slot);
        LOG_INFO(TAG, "Preset %d", slot + 1);
        blink(PURPLE, slot + 1);
        changed(TELL_ALL);
        return;
    }
    blink(RED, 2);
}

bool Panel::sendAt(int i) {
#ifdef USING_AT_COMMAND_FOR_BT
    const size_t n = strnlen(_at[i], MAX_TEXT);
    if (!n) return false;
    char line[MAX_TEXT + 2];
    memcpy(line, _at[i], n);
    memcpy(line + n, "\r\n", 2);
    BtAt::write((const uint8_t*)line, n + 2);
    return true;
#else
    return false;
#endif
}

void Panel::act(uint8_t action, bool heard) {
    switch (action) {
        case ACT_TONE: {                        // bass, mid, treble, and back to what the knob changes otherwise
            const uint8_t home = _action[SLOT_TURN] == TURN_NONE || isTone(_action[SLOT_TURN]) ? (uint8_t)TURN_VOLUME : _action[SLOT_TURN];
            _turn   = _turn == TURN_TREBLE ? home : isTone(_turn) ? _turn + 1 : TURN_BASS;
            _turnMs = millis();
            _blinks = 0;
            if (_turn == _action[SLOT_TURN]) blink(TURN_RGB[_turn], 1);
            if (heard && _toneDb > TONE_OFF_DB) {
                const uint8_t slot = (uint8_t)(isTone(_turn) ? SOUND_BASS + _turn - TURN_BASS : (int)SOUND_VOLUME);
                g_sounds.setLevel(slot, _toneDb);
                g_sounds.play(slot);
            }
            break;
        }
        case ACT_SOURCE: {                      // both together only in the CLI
            const uint8_t to = g_system.source() == 0 ? 1 : 0;
            g_system.set(SYS_KEY_SOURCE, (float)to);
            blink(SOURCE_RGB[to], to + 1);
            changed(TELL_SYSTEM);
            break;
        }
        case ACT_PRESET: nextPreset(); break;
        case ACT_MUTE:   _muted = !_muted; apply(LAY_VOLUME); break;
        case ACT_WIFI:   g_system.set(SYS_KEY_WIFI, g_usingWifi ? 0.0f : 1.0f); blink(WHITE, g_usingWifi ? 1 : 2); changed(TELL_SYSTEM); break;
        case ACT_AT1: case ACT_AT2: case ACT_AT3:
            if (sendAt(action - ACT_AT1)) blink(WHITE, 1);
            else                          blink(RED, 2);
            break;
        default: break;
    }
}

// ── Control task ────────────────────────────────────────────────────────────

void Panel::begin(DspPipeline* pipeline, PresetManager* presets, ParamController* params, AudioCmdQueue* queue) {
    _pipeline = pipeline;
    _presets  = presets;
    _params   = params;
    _queue    = queue;
    load();
    _presets->loadMainMenuParam(&_mm);
    if (!HAS_ENCODER) _mm.vol = 0.0f;           // potentiometers alone: nobody could turn it up again
    g_system.setKnobs(HAS_ENCODER, HAS_ENCODER && canAct(ACT_TONE));
    lay(*_pipeline, LAY_ALL);
#ifdef USING_ENCODER
    s_encoder.init(ENCODER_A_PIN, ENCODER_B_PIN, ENCODER_BTN_PIN);
    _position = s_encoder.position();
#endif
}

void Panel::poll(bool app, bool heard) {
    const uint32_t now = millis();
#ifdef USING_ENCODER
    const long at = s_encoder.position();
    const KnobGestures::Event e = _knob.update(s_encoder.pressed(), (int)(at - _position), now);
    _position = at;
    if (_turn != _action[SLOT_TURN] && now - _turnMs >= BACK_MS) _turn = _action[SLOT_TURN];
    if (e.what == KnobGestures::TURN) { _turnMs = now; turn(_turn, e.steps); }
    else if (e.what == KnobGestures::PUSH_TURN) turn(_action[SLOT_PUSH_TURN], e.steps);
    else if (e.what != KnobGestures::NONE) act(_action[SLOT_CLICK1 + (e.what - KnobGestures::CLICK1)], heard);
    if (_btSteps && now - _btMs >= BT_STEP_MS) {
        _btMs = now;
        sendAt(_btSteps > 0 ? TEXT_UP : TEXT_DOWN);
        _btSteps += _btSteps > 0 ? -1 : 1;
    }
#endif
#ifdef USING_TONE_POTS
    static constexpr int PINS[3] = { POT_BASS_PIN, POT_MID_PIN, POT_TREBLE_PIN };
    if (now - _potMs >= POT_MS) {
        _potMs = now;
        const uint8_t i = _nextPot;
        _nextPot = (uint8_t)((i + 1) % 3);
        const float to = PINS[i] < 0 ? _mm.tone[i] : toneAt(i, _pot[i].update((float)analogReadMilliVolts((uint8_t)PINS[i])));
        if (to != _mm.tone[i]) {                // not stored: the potentiometer knows it after the next start
            _mm.tone[i] = to;
            apply((uint8_t)(LAY_BASS << i));
            changed(TELL_TONE);
        }
    }
#endif
    for (uint8_t i = 0; i < 3; i++) {           // a smaller range counts at once
        const float to = constrain(_mm.tone[i], g_system.toneMin(i), g_system.toneMax(i));
        if (to == _mm.tone[i]) continue;
        _mm.tone[i] = to;
        apply((uint8_t)(LAY_BASS << i));
        _storeMenu = true;
        changed(TELL_TONE);
    }
    if (!app) _tell = 0;                        // it asks for everything when it connects
    if (_tell && now - _changedMs >= TELL_MS) {
        const uint8_t tell = _tell;
        _tell = 0;
        if (tell & TELL_ALL) _params->tellState();
        else {
            if (tell & TELL_TONE)   _params->tellBlock(MODULE_ID_PRE_EQ);
#ifdef USING_SUB_OUT
            if (tell & TELL_SUB)    _params->tellBlock(MODULE_ID_SUB_GAIN);
#endif
            if (tell & TELL_SYSTEM) _params->reportSystem();
        }
    }
    if ((_storeMenu || _storeOwn) && millis() - _changedMs >= STORE_MS) {
        const bool menu = _storeMenu, own = _storeOwn;
        _storeMenu = false;                     // before saving: what another task changes meanwhile is stored next time
        _storeOwn  = false;
        if (menu) _presets->saveMainMenuParam(&_mm);
        if (own)  save();
    }
}

bool Panel::light(uint8_t rgb[3]) const {
    uint32_t c;
    const uint32_t phase = (millis() - _blinkMs) / BLINK_MS;
    if (phase < 2u * _blinks)                c = phase & 1 ? 0 : _rgb;
    else if (_turn != _action[SLOT_TURN])    c = TURN_RGB[_turn];
    else if (_muted)                         c = RED;
    else return false;
    rgb[0] = (uint8_t)(c >> 16); rgb[1] = (uint8_t)(c >> 8); rgb[2] = (uint8_t)c;
    return true;
}

#endif // HAS_PANEL

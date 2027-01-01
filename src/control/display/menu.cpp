/** @file menu.cpp — see menu.h */
#include "menu.h"
#include "spectrum.h"

#ifdef HAS_DISPLAY

#include <esp_heap_caps.h>
#include <math.h>
#include <new>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "battery_monitor.h"
#include "../bt_link.h"
#include "../param/param_controller.h"
#include "../param/settings_manager.h"
#include "../soft_latch.h"
#include "../sys_cmd.h"
#include "../system_control.h"
#include "../../effects/dsp_pipeline.h"
#include "../../utils/audio_cmd_queue.h"
#include "../../utils/debug_log.h"
#include "../../utils/psram.h"
#ifndef ONLY_SERIAL
#include "../wifi/wifi_manager.h"
#endif

#define TAG "MENU"

extern AudioCmdQueue g_audioCmdQ;
extern volatile bool g_userShutdownRequest, g_shutdownButtonIsHolding;
extern volatile uint32_t g_shutdownCountdown;
extern volatile uint8_t g_offReason;                        // SoftLatch::OffReason
extern volatile uint16_t s_coreLoad[2];
extern volatile uint8_t s_heapPct;
extern volatile uint32_t s_fs;                              // 0: no clock

typedef std::lock_guard<std::recursive_mutex> Hold;

static constexpr float    LEVEL_FALL = 0.024f;              // dB per ms
static constexpr uint32_t OFF_SHOWN_MS = 500;               // the power button is not only touched
static constexpr uint8_t  LIGHT_MIN = 20, LIGHT_STEP = 5;

enum Item : uint8_t {                                       // Line::id of the pages that are not made from a table
    ITEM_SOURCE = 1, ITEM_PRESETS, ITEM_EFFECTS, ITEM_BLUETOOTH, ITEM_SETTINGS, ITEM_LIGHT, ITEM_WIFI, ITEM_BATTERY, ITEM_DEVICE,
    ITEM_SAVE, ITEM_CELLS, ITEM_CAPACITY, ITEM_SHUNT, ITEM_FULL, ITEM_TOUCH, ITEM_SPECTRUM
};

static int16_t toQ6(float db) { return (int16_t)lroundf((db < -400.0f ? -400.0f : db > 400.0f ? 400.0f : db) * 64.0f); }
static uint8_t scaleOf(float at) { return (uint8_t)lroundf(at * 200.0f); }
template <size_t N> static void copy(char (&to)[N], const char* from) { snprintf(to, N, "%s", from); }

// ── Start, and what goes on by itself ───────────────────────────────────────

/** Zeroed. PSRAM if there is some. */
static void* external(size_t n) {
    void* p = PSRAM_MALLOC(n);
    return p ? memset(p, 0, n) : p;
}

bool Menu::begin(const DisplayLinks& links, uint32_t now) {
    _l = links;
    void* curve = external(sizeof(MenuCurve));
    _v      = (MenuView*)external(sizeof(MenuView));
    _db     = (float*)external(MenuCurve::POINTS * sizeof(float));
    _thumbs = (Thumb*)external(sizeof(Thumb) * MenuView::MAX_ROWS);
    if (!curve || !_v || !_db || !_thumbs) { LOG_ERROR(TAG, "No memory for the menu"); return false; }
    _curve  = new (curve) MenuCurve;
    _l.presets->loadMainMenuParam(&_mm);
    g_system.setKnobs(true, true);
    auto f = [this] { overlay(); };
    g_audioCmdQ.runSync(f);
    _l.params->setOverlay(&Menu::overlay, this);
    _light = _l.settings->getBrightness();
    _spectrum = _l.settings->getSpectrum();
    if (!g_spectrum.begin()) LOG_WARN(TAG, "No memory for the spectrum");
    for (uint8_t i = 0; i < MAX_PRESET_SLOTS; i++) if (_l.presets->isStored(i)) _stored |= (uint8_t)(1 << i);
    _liveMs = _builtMs = now;
    return true;
}

bool Menu::update(uint32_t now, bool appConnected) {
    _app = appConnected;
    if (_active && now - _activeMs >= TONE_MS) { _active = 0; _dirty = true; }
    if (top().page == Page::TOUCH && now - _touchMs >= TOUCH_MS) { back(); _dirty = true; }      // nobody there, or a panel that says nothing
    serviceStore(now);
    const bool all = _dirty || now - _builtMs >= ALL_MS;
    if (!all && now - _liveMs < LIVE_MS) return false;
    std::unique_lock<std::recursive_mutex> lock(_l.pipeline->graphLock(), std::try_to_lock);
    if (!lock) return false;                                // the graph changes: the next pass
    if (all) build(now);
    live(now);
    return true;
}

// ── Pages ───────────────────────────────────────────────────────────────────

void Menu::enter(Page page, Place at) {
    if (_depth >= (int)(sizeof(_stack) / sizeof(_stack[0])) - 1) return;
    _stack[++_depth] = { page, at, 0 };
    _editing = _saving = false;
    build(_builtMs);
    // An effect that is off: the first thing to do there is to switch it on
    top().focus = (int8_t)(_v->hasSwitch && !_v->switchOn ? MenuView::SWITCH : 0);
    if (page == Page::PRESETS) top().focus = (int8_t)_l.presets->getCurrentPresetIndex();
}

void Menu::back() {
    _editing = false;
    if (_saving) { _saving = false; return; }
    if (_depth) _depth--;
}

// ── Knob and finger ─────────────────────────────────────────────────────────

void Menu::input(uint32_t now, bool knob) {
    _byKnob = knob;
    build(now);                                             // somebody else may have changed the page meanwhile
    _dirty = true;
}

void Menu::turn(int steps, uint32_t now) {
    if (!steps) return;
    Hold hold(_l.pipeline->graphLock());
    const uint32_t gap = (now - _turnMs) / (uint32_t)(steps < 0 ? -steps : steps);
    _turnMs = now;
    input(now, true);
    Level& t = top();
    if (t.page == Page::HOME) {
        if (_active) {
            const uint8_t i = _active - 1;
            _mm.tone[i] = SystemControl::turned(_mm.tone[i], steps, g_system.knobStep(SystemControl::KNOB_TONE), g_system.toneMin(i), g_system.toneMax(i));
            _activeMs = now;
        } else {
            _mm.vol = SystemControl::turned(_mm.vol, steps, g_system.knobStep(SystemControl::KNOB_VOLUME), MENU_VOLUME_MIN_DB, 0.0f);
        }
        menuChanged(_active, now);
        return;
    }
    if (_editing) {                                         // turned fast: further
        const MenuParam* p = t.page == Page::BLOCK ? _line[t.focus].entry.param : nullptr;
        const int range = p && p->grows == MenuParam::EVEN ? (int)((p->high - p->low) / p->step) : 200;
        const int times = gap < 35 ? (range > 300 ? range / 60 : 5) : gap < 70 ? (range > 400 ? range / 200 : 2) : 1;
        change(steps * times, now);
        return;
    }
    const int first = _v->hasSwitch ? 2 : 1, last = first + itemCount() - 1;
    int at = (t.focus >= 0 ? t.focus + first : t.focus - MenuView::BACK) + steps;
    at = at < 0 ? 0 : at > last ? last : at;
    t.focus = (int8_t)(at >= first ? at - first : at + MenuView::BACK);
}

void Menu::click(uint32_t now) {
    Hold hold(_l.pipeline->graphLock());
    input(now, true);
    if (top().page == Page::HOME) { _active = (uint8_t)((_active + 1) & 3); _activeMs = now; }
    else press(now);
}

void Menu::hold(uint32_t now) {
    Hold hold(_l.pipeline->graphLock());
    input(now, _byKnob);
    if (top().page == Page::HOME) { _active = 0; enter(Page::MENU); }
    else if (_editing) _editing = false;
    else back();
}

void Menu::tap(int item, uint32_t now) {
    Hold hold(_l.pipeline->graphLock());
    input(now, false);
    if (top().page == Page::HOME || item >= itemCount() || item < MenuView::BACK || (item == MenuView::SWITCH && !_v->hasSwitch)) return;
    const bool same = item == top().focus;
    if (_editing && same) { _editing = false; return; }
    _editing = false;
    top().focus = (int8_t)item;
    press(now);
}

void Menu::toggle(int row, uint32_t now) {
    Hold hold(_l.pipeline->graphLock());
    input(now, false);
    if (row < 0 || row >= itemCount() || !_v->row[row].toggle) return;
    _editing = false;
    top().focus = (int8_t)row;
    setSwitch(_line[row].id, !_v->row[row].on, now);
}

void Menu::nudge(int steps, uint32_t now) {
    Hold hold(_l.pipeline->graphLock());
    input(now, false);
    if (_editing) change(steps, now);
}

void Menu::setHome(uint8_t what, float db, uint32_t now) {
    _byKnob = false;
    _dirty = true;
    db = roundf(db * 2.0f) * 0.5f;
    if (what) {
        const uint8_t i = what - 1;
        _mm.tone[i] = constrain(db, g_system.toneMin(i), g_system.toneMax(i));
        _active = what; _activeMs = now;
    } else {
        _mm.vol = constrain(db, MENU_VOLUME_MIN_DB, 0.0f);
        _active = 0;
    }
    menuChanged(what, now);
}

void Menu::openTouch(uint32_t now) {
    _setup->start();
    _touchMs = now;
    enter(Page::TOUCH);
}

bool Menu::raw(bool down, int x, int y, uint32_t now) {
    if (!_setup) return false;
    if (top().page != Page::TOUCH) {
        if (!down || _setup->known()) return false;
        Hold hold(_l.pipeline->graphLock());
        input(now, false);
        openTouch(now);
        return true;
    }
    if (down) _touchMs = now;
    const int  step = _setup->step();
    const bool held = _setup->held();
    const TouchSetup::Result r = _setup->finger(down, x, y);
    if (r == TouchSetup::DONE)       { back(); note("Touch panel ready", now); }
    else if (r == TouchSetup::AGAIN) note("Not exact, once more", now);
    if (r != TouchSetup::GOES_ON || step != _setup->step() || held != _setup->held()) _dirty = true;
    return true;
}

/** Opens, switches, does or begins to edit what has the focus. */
void Menu::press(uint32_t now) {
    Level& t = top();
    if (t.focus == MenuView::BACK) { back(); return; }
    if (_editing) { _editing = false; return; }
    if (t.focus == MenuView::SWITCH) {
        if (t.page == Page::WIFI) { g_system.set(SYS_KEY_WIFI, _v->switchOn ? 0.0f : 1.0f); return; }
        if (!_switch) { setSwitch(t.at.id, !_v->switchOn, now); return; }
        const MenuParam* p = _switch;
        const Place at = t.at;
        const float to = _v->switchOn ? 0.0f : 1.0f;
        onAudio([&] { if (MenuParams::exists(*_l.pipeline, at)) p->set(*_l.pipeline, at, to); });
        touched(at.id, now);
        return;
    }
    if (t.focus >= itemCount()) return;
    const Line line = _line[t.focus];
    switch (t.page) {
        case Page::MENU:
            switch (line.id) {
                case ITEM_SOURCE:
                    g_system.set(SYS_KEY_SOURCE, g_system.source() == 1 ? 0.0f : 1.0f);      // both together: CLI
                    _tell |= TELL_SYSTEM; _tellMs = now;
                    break;
                case ITEM_PRESETS:   enter(Page::PRESETS);   break;
                case ITEM_EFFECTS:   enter(Page::EFFECTS);   break;
                case ITEM_BLUETOOTH: enter(Page::BLUETOOTH); top().focus = BT_PLAY; break;
                case ITEM_SETTINGS:  enter(Page::SETTINGS);  break;
            }
            break;
        case Page::PRESETS:
            if (line.id == ITEM_SAVE) {
                _saving = !_saving;
                if (_saving) t.focus = (int8_t)_l.presets->getCurrentPresetIndex();
            } else if (_saving) savePreset(line.id, now);
            else                loadPreset(line.id, now);
            break;
        case Page::EFFECTS:   _focusId = line.id; enter(Page::BLOCK, { line.id }); break;
        case Page::BLUETOOTH: bluetooth((Bluetooth)line.id); break;
        case Page::SETTINGS:
            switch (line.id) {
                case ITEM_LIGHT:   _editing = true;       break;
                case ITEM_SPECTRUM: _spectrum = !_spectrum; _storeLight = true; _storeMs = now; break;
                case ITEM_WIFI:    enter(Page::WIFI);     break;
                case ITEM_BATTERY: enter(Page::BATTERY);  break;
                case ITEM_DEVICE:  enter(Page::DEVICE);   break;
                case ITEM_TOUCH:   if (_setup) openTouch(now); break;
            }
            break;
        case Page::BATTERY:
            if (line.id == ITEM_FULL) { _l.battery->resetCoulombCounter(); note("Counts from full", now); }
            else if (line.id) _editing = true;
            break;
        case Page::BLOCK: {
            const MenuEntry e = line.entry;
            const uint8_t id = e.to.id;
            DspPipeline& pl = *_l.pipeline;
            switch (e.kind) {
                case MenuEntry::OPEN:   enter(Page::BLOCK, e.to); break;
                case MenuEntry::ADD:    onAudio([&] { if (MenuParams::kindOf(pl, id) == BLOCK_ISF) MenuParams::addPreset(pl, id); });    touched(id, now); break;
                case MenuEntry::REMOVE: onAudio([&] { if (MenuParams::kindOf(pl, id) == BLOCK_ISF) MenuParams::removePreset(pl, id); }); touched(id, now); break;
                case MenuEntry::PARAM:
                    if (!e.param->set) break;
                    if (e.param->names && e.param->high == 1.0f) change(e.param->get(pl, e.to) > 0.5f ? -1 : 1, now);
                    else _editing = true;
                    break;
            }
            break;
        }
        default: break;
    }
}

/** The value that has the focus. */
void Menu::change(int steps, uint32_t now) {
    const Line& line = _line[top().focus];
    auto within = [steps](uint32_t v, int step, int low, int high) { const int to = ((int)v / step + steps) * step; return (uint32_t)(to < low ? low : to > high ? high : to); };
    switch (top().page) {
        case Page::SETTINGS: _light = (uint8_t)within(_light, LIGHT_STEP, LIGHT_MIN, 255); _storeLight = true; _storeMs = now; break;
        case Page::BATTERY:
            if (line.id == ITEM_CELLS)         _cells = within(_cells, 1, 1, 6);
            else if (line.id == ITEM_CAPACITY) _mah   = within(_mah, 50, 100, 20000);
            else                               _shunt = within(_shunt, 1, 1, 1000);
            _storeBattery = true; _storeMs = now;
            break;
        case Page::BLOCK: {
            DspPipeline& pl = *_l.pipeline;
            const MenuEntry e = line.entry;
            const uint8_t kind = MenuParams::kindOf(pl, e.to.id);
            const float was = e.param->get(pl, e.to), to = e.param->turned(was, steps);
            if (to == was) break;
            onAudio([&] { if (MenuParams::kindOf(pl, e.to.id) == kind && MenuParams::exists(pl, e.to)) e.param->set(pl, e.to, to); });
            touched(e.to.id, now);
            break;
        }
        default: break;
    }
}

// ── Edits ───────────────────────────────────────────────────────────────────

template <class F> void Menu::onAudio(F f) { g_audioCmdQ.runSync(f); }

void Menu::touched(uint8_t id, uint32_t now) {
    if (id >= BLOCK_ID_PORT || ((_tell & TELL_BLOCK) && _tellId != id)) _tell |= TELL_ALL;      // a mixer is part of the graph
    _tell |= TELL_BLOCK;
    _tellId = id;
    _tellMs = now;
}

void Menu::setSwitch(uint8_t id, bool on, uint32_t now) {
    onAudio([&] { if (DspModule* m = _l.pipeline->getModuleById(id)) m->setEnabled(on); });
    touched(id, now);
}

void Menu::menuChanged(uint8_t what, uint32_t now) {
    onAudio([&] { if (what) applyMenuTone(_mm, what - 1, *_l.pipeline); else applyMenuVolume(_mm, *_l.pipeline); });
    if (what) touched(MODULE_ID_PRE_EQ, now);
    _storeMenu = true;
    _storeMs = now;
}

void Menu::loadPreset(uint8_t slot, uint32_t now) {
    char s[24];
    if (!_l.presets->loadPreset(slot, *_l.pipeline, &Menu::overlay, this)) { note("Not enough memory", now); return; }
    _l.presets->saveCurrentSlotIndex(slot);
    snprintf(s, sizeof(s), "Preset %d", slot + 1);
    note(s, now);
    _tell |= TELL_ALL;
    _tellMs = now;
}

void Menu::savePreset(uint8_t slot, uint32_t now) {
    char s[24];
    _saving = false;
    if (!_l.presets->savePreset(slot, *_l.pipeline)) { note("Not saved", now); return; }
    _stored |= (uint8_t)(1 << slot);
    snprintf(s, sizeof(s), "Saved in %d", slot + 1);
    note(s, now);
}

void Menu::note(const char* text, uint32_t now) {
    copy(_note, text);
    _noteMs = now;
}

/** Writing to the flash stops both cores for a moment: once, when nothing was turned for a while. */
void Menu::serviceStore(uint32_t now) {
    if ((_storeMenu || _storeLight || _storeBattery) && now - _storeMs >= STORE_MS) {
        if (_storeMenu)  _l.presets->saveMainMenuParam(&_mm);
        if (_storeLight) { _l.settings->setBrightness(_light); _l.settings->setSpectrum(_spectrum); }
        if (_storeBattery) {
            BatteryConfig c = _l.battery->config();
            c.cellS = (uint8_t)_cells; c.cellMah = _mah; c.shuntMOhm = _shunt;
            _l.battery->setConfig(c);
            _tell |= TELL_SYSTEM;
            _tellMs = now;
        }
        _storeMenu = _storeLight = _storeBattery = false;
    }
    if (!_app) { _tell = 0; return; }                       // it asks for everything when it connects
    if (!_tell || now - _tellMs < TELL_MS) return;
    const uint8_t tell = _tell;
    _tell = 0;
    if (tell & TELL_ALL)        _l.params->tellState();
    else if (tell & TELL_BLOCK) _l.params->tellBlock(_tellId);
    if (tell & TELL_SYSTEM)     _l.params->reportSystem();
}

// ── What is to be seen ──────────────────────────────────────────────────────

MenuRow& Menu::line(MenuRow::Look look, const char* name, uint8_t id, Symbol symbol) {
    static MenuRow none;
    if (_v->rows >= MenuView::MAX_ROWS) return none;
    _line[_v->rows] = { id, {} };
    MenuRow& r = _v->row[_v->rows++];
    r.look = look;
    r.symbol = symbol;
    r.on = true;
    copy(r.name, name);
    return r;
}

void Menu::info(const char* name, const char* unit, const char* format, ...) {
    MenuRow& r = line(MenuRow::READING, name);
    copy(r.unit, unit);
    va_list a;
    va_start(a, format);
    vsnprintf(r.value, sizeof(r.value), format, a);
    va_end(a);
}

/** Holding graphLock(). */
void Menu::build(uint32_t now) {
    _dirty = false;
    _builtMs = now;
    // Pages of an effect, a band or a preset that is gone
    while (top().page == Page::BLOCK && !MenuParams::exists(*_l.pipeline, top().at)) { _depth--; _editing = false; }
    const Level& t = top();
    memset(_v, 0, sizeof(*_v));
    _switch = nullptr;
    _v->page = t.page;
    _v->depth = (uint8_t)_depth;
    _curve->setRate((float)_l.pipeline->getSampleRate());
    char s[24];
    switch (t.page) {
        case Page::HOME: buildHome(); break;
        case Page::MENU: {
            copy(_v->title, "Menu");
            if (_l.pipeline->hasAux()) {
                MenuRow& r = line(MenuRow::OPEN, "Source", ITEM_SOURCE, g_system.source() == 1 ? Symbol::AUX : Symbol::BLUETOOTH);
                r.look = MenuRow::ACTION;
                copy(r.value, g_system.source() == 0 ? "Bluetooth" : g_system.source() == 1 ? "AUX" : "Bluetooth + AUX");
            }
            snprintf(line(MenuRow::OPEN, "Presets", ITEM_PRESETS, Symbol::PRESETS).value, sizeof(MenuRow::value), "%d", _l.presets->getCurrentPresetIndex() + 1);
            line(MenuRow::OPEN, "Effects", ITEM_EFFECTS, Symbol::EFFECTS);
            line(MenuRow::OPEN, "Bluetooth", ITEM_BLUETOOTH, Symbol::PLAY);
            line(MenuRow::OPEN, "Settings", ITEM_SETTINGS, Symbol::SETTINGS);
            break;
        }
        case Page::PRESETS:
            copy(_v->title, _saving ? "Save to" : "Presets");
            for (uint8_t i = 0; i < MAX_PRESET_SLOTS; i++) {
                snprintf(s, sizeof(s), "%d", i + 1);
                MenuRow& r = line(MenuRow::ACTION, s, i);
                r.on  = i == _l.presets->getCurrentPresetIndex();
                r.dim = !(_stored & (1 << i));
            }
            _v->tiles = MAX_PRESET_SLOTS;
            line(MenuRow::ACTION, _saving ? "Cancel" : "Save", ITEM_SAVE, Symbol::SAVE);
            break;
        case Page::EFFECTS: buildEffects(); break;
        case Page::BLOCK:   buildBlock();   break;
        case Page::BLUETOOTH: {
            copy(_v->title, "Bluetooth");
            const uint8_t device = g_btLink.shown();
            if (device == BtLink::DEVICE)         { copy(_v->status, "Connected"); _v->statusGood = true; }
            else if (device == BtLink::NO_DEVICE) copy(_v->status, "No device");
            line(MenuRow::ACTION, "Quieter", BT_QUIETER, Symbol::QUIETER);
            line(MenuRow::ACTION, "Play", BT_PLAY, Symbol::PLAY);
            line(MenuRow::ACTION, "Louder", BT_LOUDER, Symbol::LOUDER);
            line(MenuRow::ACTION, "Disconnect", BT_DISCONNECT, Symbol::DISCONNECT);
            _v->tiles = 4;
            break;
        }
        case Page::SETTINGS: {
            copy(_v->title, "Settings");
            MenuRow& r = line(MenuRow::VALUE, "Brightness", ITEM_LIGHT, Symbol::LIGHT);
            snprintf(r.value, sizeof(r.value), "%d", (int)lroundf(_light * (100.0f / 255.0f)));
            copy(r.unit, "%");
            r.scale = true;
            r.at = scaleOf((float)(_light - LIGHT_MIN) / (255 - LIGHT_MIN));
            if (g_spectrum.there()) line(MenuRow::SWITCH, "Spectrum", ITEM_SPECTRUM, Symbol::SPECTRUM).on = _spectrum;
#ifndef ONLY_SERIAL
            if (_l.wifi) copy(line(MenuRow::OPEN, "WiFi", ITEM_WIFI, Symbol::WIFI).value, _l.settings->getWifiEnabled() ? "On" : "Off");
#endif
            if (_l.battery && _l.battery->isPresent()) snprintf(line(MenuRow::OPEN, "Battery", ITEM_BATTERY, Symbol::BATTERY).value, sizeof(MenuRow::value), "%d %%", (int)lroundf(_l.battery->getStatus().soc * 100.0f));
            if (_setup) line(MenuRow::OPEN, "Touch panel", ITEM_TOUCH, Symbol::TOUCH);
            line(MenuRow::OPEN, "Device", ITEM_DEVICE, Symbol::DEVICE);
            break;
        }
        case Page::WIFI:    buildWifi();    break;
        case Page::BATTERY: buildBattery(); break;
        case Page::DEVICE: {
            copy(_v->title, "Device");
            info("Firmware", "", "%s", FIRMWARE_VERSION);
            if (s_fs) info("Sample rate", "kHz", s_fs % 1000 ? "%.1f" : "%.0f", s_fs / 1000.0);
            else      info("Sample rate", "", "No clock");
            for (int i = 0; i < 2; i++) {
                const uint16_t load = s_coreLoad[i];
                if (load != 0xFFFF) info(i ? "Load of core 1" : "Load of core 0", "%", "%.1f", load / 10.0);
            }
            info("Free memory", "%", "%d", (int)s_heapPct);
            info("App", "", "%s", _app ? "Connected" : "Not connected");
            break;
        }
        case Page::TOUCH:
            copy(_v->title, "Touch the cross");
            if (!_setup) break;
            snprintf(_v->status, sizeof(_v->status), "%d of %d", _setup->step() + 1, TouchSetup::CROSSES);
            _v->cross = (uint8_t)_setup->step();
            _v->crossHeld = _setup->held();
            break;
    }
    const int last = (int)_v->rows - 1;
    int8_t& focus = top().focus;
    if (focus > last) focus = (int8_t)(last < 0 ? MenuView::BACK : last);
    if (focus == MenuView::SWITCH && !_v->hasSwitch) focus = last < 0 ? MenuView::BACK : 0;
    // The value under the knob may have gone, with the type of a band for example
    if (_editing && (focus < 0 || _v->row[focus].look != MenuRow::VALUE)) _editing = false;
    _v->focus = focus;
    _v->editing = _editing;
    _v->byKnob = _byKnob;
    if (_note[0] && now - _noteMs >= NOTE_MS) _note[0] = 0;
    copy(_v->note, _note);
}

void Menu::live(uint32_t now) {
    const uint32_t dt = now - _liveMs;
    _liveMs = now;
    // Holding the power button is seen on every page
    MenuHome& h = _v->home;
    const uint32_t held = g_shutdownButtonIsHolding ? now - g_shutdownCountdown : 0;
    const uint32_t need = g_system.powerOffMs();
    const bool ending = g_userShutdownRequest, off = ending || (held >= OFF_SHOWN_MS && held < 0x80000000u);
    if (off && _v->page != Page::HOME) { memset(_v, 0, sizeof(*_v)); _v->page = Page::HOME; }
    g_spectrum.want(_spectrum && _v->page == Page::HOME && !_l.pipeline->getMMParamGain().isMuted());
    if (_v->page != Page::HOME) {
        if (_v->pane.kind == MenuPane::LEVELS) livePane();
        return;
    }
    if (off) buildHome();
    h.ending = ending;
    if (off) {
        h.off = ending || held >= need ? 200 : (uint8_t)(1 + held * 199 / need);
        const char* why = !ending ? "Hold to switch off" : g_offReason == SoftLatch::OFF_BATTERY ? "Battery empty"
                        : g_offReason == SoftLatch::OFF_NO_CLOCK || g_offReason == SoftLatch::OFF_NO_MUSIC ? "No music" : "Switching off";
        copy(h.offText, why);
        _dirty = true;                                      // the page under it comes back
    }
    const float peak = g_system.heardPeak(), now_db = peak > 1.6e-5f ? 20.0f * log10f(peak) : -96.0f;
    _level = fmaxf(fminf(now_db, 0.0f), _level - LEVEL_FALL * (float)dt);
    if (_level < -96.0f) _level = -96.0f;
    h.level = toQ6(s_fs ? _level : -96.0f);
    h.spectrum = _spectrum && g_spectrum.there();
    if (h.spectrum) { g_spectrum.update(dt, h.music); h.loudest = toQ6(g_spectrum.loudest()); }
}

void Menu::buildHome() {
    MenuHome& h = _v->home;
    DspPipeline& pl = *_l.pipeline;
    // The app can change them too
    const VolumeControl& vol = pl.getMMParamGain();
    const float real = vol.getGainDb() / 256.0f;
    if (fabsf(real - _mm.vol) > 0.01f) _mm.vol = constrain(real, MENU_VOLUME_MIN_DB, 24.0f);
    for (uint8_t i = 0; i < 3; i++) {
        const EQFilterParams& b = pl.getPreEq().getBandParams(i);
        if (fabsf(b.gain / 256.0f - _mm.tone[i]) > 0.01f) _mm.tone[i] = b.gain / 256.0f;
        h.tone[i] = _mm.tone[i];
        h.hz[i] = b.f0;
        h.low[i] = g_system.toneMin(i);
        h.high[i] = g_system.toneMax(i);
    }
    h.active = _active;
    h.volume = _mm.vol;
    h.silent = vol.isMuted();
    if (_curve->response(pl, { MODULE_ID_PRE_EQ }, false, _db)) for (int i = 0; i < MenuCurve::POINTS; i++) h.curve[i] = toQ6(_db[i]);
    h.source = pl.hasAux() ? g_system.source() : 0;
    const uint8_t device = g_btLink.shown();
    h.sourceSymbol = h.source == 1 ? Symbol::AUX : device == BtLink::DEVICE ? Symbol::BLUETOOTH_ON : device == BtLink::NO_DEVICE ? Symbol::BLUETOOTH_OFF : Symbol::BLUETOOTH;
    h.rate = s_fs;
    h.battery = -1;
    if (_l.battery && _l.battery->isPresent()) {
        const BatteryStatus& b = _l.battery->getStatus();
        h.battery = (int8_t)lroundf(b.soc * 100.0f);
        h.charging = b.state == BatteryState::CHARGING;
    }
}

// ── The effects ─────────────────────────────────────────────────────────────

static Symbol symbolOf(uint8_t kind) {
    switch (kind) {
        case BLOCK_VOLUME:        return Symbol::GAIN;
        case BLOCK_BASS_ENHANCER: return Symbol::BASS;
        case BLOCK_EXCITER:       return Symbol::EXCITER;
        case BLOCK_LOUDNESS:      return Symbol::LOUDNESS;
        case BLOCK_DELAY:         return Symbol::DELAY;
        case BLOCK_LEVELER:       return Symbol::LEVELER;
        case BLOCK_STEREO_WIDTH:  return Symbol::WIDTH;
        case GRAPH_KIND_MIXER:    return Symbol::MIXER;
        default:                  return Symbol::EFFECTS;
    }
}

/** What the effect does, small. */
void Menu::makeThumb(Thumb& t, uint8_t id) {
    DspPipeline& pl = *_l.pipeline;
    t.id = id;
    t.has = true;
    Place at = { id };
    if (_curve->response(pl, at, false, _db)) {
        for (int i = 0; i < MenuRow::THUMB; i++) t.curve[i] = (int8_t)constrain(lroundf(_db[i * (MenuCurve::POINTS - 1) / (MenuRow::THUMB - 1)] * 2.0f), -120, 120);
        return;
    }
    if (MenuParams::kindOf(pl, id) == BLOCK_DRC && MenuParams::exists(pl, { id, 0, 2 })) at.item = 2;
    if (MenuCurve::overLevel(pl, at, _db)) {                // -60..0 dB in and out, drawn in the same box: -30 dB in its middle
        for (int i = 0; i < MenuRow::THUMB; i++) t.curve[i] = (int8_t)constrain(lroundf(_db[i * (MenuCurve::LEVELS - 1) / (MenuRow::THUMB - 1)] * 0.8f + 24.0f), -120, 120);
        return;
    }
    t.has = false;
}

void Menu::buildEffects() {
    DspPipeline& pl = *_l.pipeline;
    copy(_v->title, "Effects");
    char name[MenuParams::MAX_NAME];
    auto add = [&](uint8_t id, const DspModule* m, bool sub) {
        MenuParams::title(pl, { id }, name, sizeof(name));
        const uint8_t row = _v->rows;
        if (row >= MenuView::MAX_ROWS) return;
        MenuRow& r = line(MenuRow::OPEN, name, id, symbolOf(MenuParams::kindOf(pl, id)));
        r.toggle = MenuParams::hasSwitch(pl, id);
        r.on = !m || m->isEnabled();
        r.dim = !r.on;
        r.sub = sub;
        Thumb& t = _thumbs[row];
        if (t.id != id || row == _thumbNext) makeThumb(t, id);     // the others stay: only the app can change them meanwhile
        r.thumb = t.has;
        if (t.has) memcpy(r.curve, t.curve, sizeof(r.curve));
    };
    DspModule* m[GRAPH_MAX_MODULES];
    for (int sub = 0; sub < 2; sub++) {
        const size_t n = pl.getLane(sub, m);
        for (size_t i = 0; i < n; i++) {
            const uint8_t id = m[i]->getModuleId();
            bool there = id == MODULE_ID_MMPARAM_GAIN || id == MODULE_ID_PRE_EQ;                  // volume and tone: home page
            for (int k = 0; k < _v->rows; k++) there |= _line[k].id == id;                        // another output of a crossover
            if (!there) add(id, pl.getModuleById(id), sub);
        }
    }
    const DspGraph* g = pl.getGraph();
    for (int i = 0; g && i < g->nNodes; i++) if (g->node[i].kind == GRAPH_KIND_MIXER) add(g->node[i].id, nullptr, false);
    if (++_thumbNext >= _v->rows) _thumbNext = 0;

    // Another graph: the focus stays on its effect
    if (_order != pl.getChainOrderVersion()) {
        _order = pl.getChainOrderVersion();
        for (int i = 0; _focusId && i < _v->rows; i++) if (_line[i].id == _focusId) top().focus = (int8_t)i;
    }
    const int f = top().focus;
    _focusId = f >= 0 && f < _v->rows ? _line[f].id : 0;
}

void Menu::buildBlock() {
    DspPipeline& pl = *_l.pipeline;
    const Place at = top().at;
    const bool whole = !at.group && !at.item;
    MenuParams::title(pl, at, _v->title, sizeof(_v->title));
    if (whole && MenuParams::hasSwitch(pl, at.id)) { _v->hasSwitch = true; _v->switchOn = pl.getModuleById(at.id)->isEnabled(); }

    MenuEntry entry[MenuParams::MAX_ENTRIES];
    const size_t n = MenuParams::entries(pl, at, entry);
    char name[MenuParams::MAX_NAME], value[32];
    for (size_t i = 0; i < n; i++) {
        const MenuEntry& e = entry[i];
        if (!i && !whole && e.kind == MenuEntry::PARAM && e.param->isSwitch()) {       // of a band or an input: at the top, like that of an effect
            _switch = e.param;
            _v->hasSwitch = true;
            _v->switchOn = e.param->get(pl, at) > 0.5f;
            continue;
        }
        const uint8_t row = _v->rows;
        if (row >= MenuView::MAX_ROWS) break;
        switch (e.kind) {
            case MenuEntry::OPEN: {
                const bool on = MenuParams::row(pl, e.to, name, sizeof(name), value, sizeof(value));
                MenuRow& r = line(MenuRow::OPEN, name);
                r.on = on;
                r.dim = !on;
                copy(r.value, value);
                break;
            }
            case MenuEntry::ADD:    line(MenuRow::ACTION, "Add preset", 0, Symbol::ADD);       break;
            case MenuEntry::REMOVE: line(MenuRow::ACTION, "Remove preset", 0, Symbol::REMOVE); break;
            case MenuEntry::PARAM: {
                const MenuParam& p = *e.param;
                const float v = p.get(pl, e.to);
                MenuRow& r = line(p.isSwitch() ? MenuRow::SWITCH : p.set ? MenuRow::VALUE : MenuRow::READING, p.name);
                r.on = !p.isSwitch() || v > 0.5f;
                if (!p.isSwitch()) p.print(v, r.value, sizeof(r.value));
                copy(r.unit, p.unit);
                if (p.set && !p.names) {
                    r.scale = true;
                    r.at = scaleOf(p.place(v));
                    r.zero = scaleOf(p.low < 0.0f && p.high > 0.0f ? p.place(0.0f) : 0.0f);
                }
                break;
            }
        }
        _line[row].entry = e;
        _line[row].id = at.id;
    }
    buildPane(at);
}

/** The graph of an effect, of one of its parts or of a band in it. */
void Menu::buildPane(Place at) {
    DspPipeline& pl = *_l.pipeline;
    MenuPane& p = _v->pane;
    const DspModule* m = pl.getModuleById(at.id);
    if (!m) return;
    const uint8_t type = m->getBlockType();
    const bool eq = type == BLOCK_EQ || ((type == BLOCK_LEFTRIGHT_EQ || type == BLOCK_DYNAMIC_EQ || type == BLOCK_ISF) && at.group);
    p.on = m->isEnabled();
    DspModule* lane[GRAPH_MAX_MODULES];
    for (int sub = 1; sub >= 0; sub--) for (size_t i = pl.getLane(sub, lane); i-- > 0;) if (lane[i]->getModuleId() == at.id) p.sub = sub;
    float top = -96.0f;
    auto keep = [&](int points) { for (int i = 0; i < points; i++) { p.db[p.curves][i] = toQ6(_db[i]); top = fmaxf(top, _db[i]); } p.curves++; };

    if (_curve->response(pl, at, pl.runs(*m), _db)) {
        p.kind = MenuPane::FREQUENCY;
        keep(MenuCurve::POINTS);
        if (type == BLOCK_DYNAMIC_EQ && !at.group)
            for (uint8_t i = 1; i <= 2; i++) if (_curve->response(pl, { at.id, i }, false, _db)) keep(MenuCurve::POINTS);
        if (type == BLOCK_LEFTRIGHT_EQ && at.group != 2 && _curve->response(pl, { at.id, 2 }, false, _db)) keep(MenuCurve::POINTS);
        for (uint8_t i = 1; eq && i <= MAX_EQ_BANDS; i++) {
            const EQFilterParams& b = MenuParams::band(pl, { at.id, at.group, i });
            if (!b.enabled && i != at.item) continue;
            const float db = eqHasGain(b.type) ? b.gain / 256.0f : 0.0f;
            p.dot[p.dots++] = { b.f0, toQ6(db), (uint8_t)(i - 1), b.enabled != 0, i == at.item };
            top = fmaxf(top, fabsf(db));
        }
        p.range = top > 14.0f || top < -14.0f ? 27 : 15;
        return;
    }
    const bool bands = type == BLOCK_DRC && !at.item && MenuParams::exists(pl, { at.id, 0, 2 });
    for (uint8_t i = 1; i <= (bands ? 3 : 1); i++) {
        const Place of = bands ? Place{ at.id, 0, i } : at;
        if (bands && !MenuParams::exists(pl, of)) break;
        if (MenuCurve::overLevel(pl, of, _db)) keep(MenuCurve::LEVELS);
    }
    if (!p.curves) return;
    p.kind = MenuPane::LEVELS;
    const float t = MenuCurve::threshold(pl, at);
    p.threshold = t == t ? toQ6(t) : MenuPane::NO_LEVEL;
    livePane();
}

/** Where the music is on the curve, and by how much the effect turns down. */
void Menu::livePane() {
    DspPipeline& pl = *_l.pipeline;
    const Place at = top().at;
    MenuPane& p = _v->pane;
    float level, down;
    p.level = MenuPane::NO_LEVEL;
    p.bars = 0;
    if (p.curves == 1) { if (MenuCurve::now(pl, at, level, down)) p.level = toQ6(level); else return; }
    const bool drc = MenuParams::kindOf(pl, at.id) == BLOCK_DRC, bands = drc && MenuParams::exists(pl, { at.id, 0, 2 });
    static const char* const TWO[] = { "Low", "High" };
    static const char* const THREE[] = { "Low", "Mid", "High" };
    const int n = bands ? MenuParams::exists(pl, { at.id, 0, 3 }) ? 3 : 2 : 1;
    for (int i = 0; i < n; i++) {
        if (!MenuCurve::now(pl, bands ? Place{ at.id, 0, (uint8_t)(i + 1) } : at, level, down)) return;
        MenuPane::Bar& b = p.bar[p.bars++];
        copy(b.name, bands ? (n == 2 ? TWO : THREE)[i] : "Gain");
        b.db10 = (uint16_t)lroundf(fminf(down, 99.0f) * 10.0f);
    }
}

// ── Settings ────────────────────────────────────────────────────────────────

void Menu::buildWifi() {
    copy(_v->title, "WiFi");
#ifndef ONLY_SERIAL
    _v->hasSwitch = true;
    _v->switchOn = _l.settings->getWifiEnabled();
    if (!_v->switchOn) return;
    if (!_l.wifi->isReady()) { copy(_v->status, g_system.wifiNoRoom() ? "Not enough memory" : "Connecting"); return; }
    char name[33], word[65];
    _l.wifi->getApCredentials(name, sizeof(name), word, sizeof(word));
    const IPAddress ip = _l.wifi->getIP();
    if (_l.wifi->isAPMode()) {
        info("Network", "", "%s", name);
        info("Password", "", "%s", word);
        char* to = _v->code;                                // WIFI:T:WPA;S:name;P:password;;  with a backslash in front of  \ ; , : "
        char* const end = to + sizeof(_v->code) - 4;
        auto put = [&](const char* s, bool plain) { for (; *s && to < end; s++) { if (!plain && strchr("\\;,:\"", *s)) *to++ = '\\'; *to++ = *s; } };
        put(word[0] ? "WIFI:T:WPA;S:" : "WIFI:T:nopass;S:", true);
        put(name, false);
        if (word[0]) { put(";P:", true); put(word, false); }
        put(";;", true);
        *to = 0;
    } else {
        info("Network", "", "%s", _l.wifi->getSSID().c_str());
        info("Signal", "dBm", "%d", (int)_l.wifi->getRSSI());
        snprintf(_v->code, sizeof(_v->code), "http://%d.%d.%d.%d/", ip[0], ip[1], ip[2], ip[3]);
    }
    info("Address", "", "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
#endif
}

void Menu::buildBattery() {
    copy(_v->title, "Battery");
    if (!_l.battery) return;
    const BatteryStatus& s = _l.battery->getStatus();
    if (!_storeBattery) { const BatteryConfig c = _l.battery->config(); _cells = c.cellS; _mah = c.cellMah; _shunt = c.shuntMOhm; }
    auto value = [&](const char* name, uint8_t id, uint32_t v, const char* unit, float low, float high) {
        MenuRow& r = line(MenuRow::VALUE, name, id);
        snprintf(r.value, sizeof(r.value), "%u", (unsigned)v);
        copy(r.unit, unit);
        r.scale = true;
        r.at = scaleOf(((float)v - low) / (high - low));
    };
    info("Charge", "%", "%d", (int)lroundf(s.soc * 100.0f));
    info("Voltage", "V", "%.2f", (double)s.busVoltage);
    char a[16];
    menuNumber(s.currentMa / 1000.0f, 2, false, a, sizeof(a));
    info("Current", "A", "%s", a);
    if (s.stateOfHealthPct > 0.0f) info("Health", "%", "%d", (int)lroundf(s.stateOfHealthPct));
    value("Cells", ITEM_CELLS, _cells, "S", 1, 6);
    value("Capacity", ITEM_CAPACITY, _mah, "mAh", 100, 20000);
    value("Shunt", ITEM_SHUNT, _shunt, "mOhm", 1, 1000);
    line(MenuRow::ACTION, "Battery is full now", ITEM_FULL, Symbol::RESET);
}

#endif // HAS_DISPLAY

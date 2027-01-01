/** @file ui.cpp — see ui.h */
#include "ui.h"

#ifdef HAS_DISPLAY

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui_draw.h"
#include "../../utils/psram.h"

using namespace ui;

static constexpr uint32_t DEEP = 0x0B0E1E;                  // behind the graphs
static constexpr uint32_t BAND_COLOR[MAX_EQ_BANDS] = { 0xFF6B6B, 0xFFA06B, 0xFFD93D, 0x6BCB77, 0x4ECDC4, 0x45B7D1, 0x96C4FF, 0xA78BFA, 0xF472B6, 0xFB923C };
static constexpr int Q6 = 64;                               // MenuView: 1/64 dB

static int xOf(float hz, int w) { return (int)lroundf(log10f((hz < 20.0f ? 20.0f : hz) / 20.0f) / 3.0f * (float)w); }
static int clampInt(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static uint16_t iconOf(Symbol s) {
    switch (s) {
        case Symbol::BLUETOOTH:     return ICON_BT;
        case Symbol::BLUETOOTH_ON:  return ICON_BT_ON;
        case Symbol::BLUETOOTH_OFF: return ICON_BT_OFF;
        case Symbol::AUX:           return ICON_AUX;
        case Symbol::PRESETS:       return ICON_PRESETS;
        case Symbol::EFFECTS:       return ICON_EFFECTS;
        case Symbol::PLAY:          return ICON_PLAY;
        case Symbol::SETTINGS:      return ICON_SETTINGS;
        case Symbol::SAVE:          return ICON_SAVE;
        case Symbol::LIGHT:         return ICON_LIGHT;
        case Symbol::WIFI:          return ICON_WIFI;
        case Symbol::BATTERY:       return ICON_BATTERY;
        case Symbol::DEVICE:        return ICON_DEVICE;
        case Symbol::QUIETER:       return ICON_QUIETER;
        case Symbol::LOUDER:        return ICON_LOUDER;
        case Symbol::DISCONNECT:    return ICON_UNLINK;
        case Symbol::ADD:           return ICON_PLUS;
        case Symbol::REMOVE:        return ICON_MINUS;
        case Symbol::RESET:         return ICON_RESET;
        case Symbol::GAIN:          return ICON_GAIN;
        case Symbol::BASS:          return ICON_BASS;
        case Symbol::EXCITER:       return ICON_EXCITER;
        case Symbol::LOUDNESS:      return ICON_LOUDNESS;
        case Symbol::DELAY:         return ICON_DELAY;
        case Symbol::MIXER:         return ICON_MIXER;
        case Symbol::TOUCH:         return ICON_TOUCH;
        case Symbol::LEVELER:       return ICON_LEVELER;
        case Symbol::WIDTH:         return ICON_WIDTH;
        case Symbol::SPECTRUM:      return ICON_SPECTRUM;
        default:                    return 0;
    }
}

// ── Objects ─────────────────────────────────────────────────────────────────

/** A rectangle that a member function draws. */
template <void (Ui::*F)(const Ink&)> lv_obj_t* Ui::part(lv_obj_t* parent) {
    lv_obj_t* o = lv_obj_create(parent);
    if (!o) return nullptr;
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_add_event_cb(o, [](lv_event_t* e) {
        lv_area_t a;
        lv_obj_get_coords(lv_event_get_target_obj(e), &a);
        const Ink k = { lv_event_get_layer(e), (int)a.x1, (int)a.y1 };
        (static_cast<Ui*>(lv_event_get_user_data(e))->*F)(k);
    }, LV_EVENT_DRAW_MAIN, this);
    return o;
}

static void place(lv_obj_t* o, int x, int y, int w, int h) { lv_obj_set_pos(o, x, y); lv_obj_set_size(o, w, h); }
static void visible(lv_obj_t* o, bool on) { if (on) lv_obj_set_hidden(o, false); else lv_obj_set_hidden(o, true); }

bool Ui::begin(Menu& menu) {
    _menu = &menu;
    _s = (MenuView*)PSRAM_MALLOC(sizeof(MenuView));
    lv_obj_t* screen = lv_screen_active();
    if (!_s || !screen) return false;
    memset(_s, 0, sizeof(*_s));
    lv_obj_set_style_bg_color(screen, lv_color_hex(NIGHT), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_set_scrollable(screen, false);

    _home = part<&Ui::drawHome>(screen);
    _page = lv_obj_create(screen);
    if (!_home || !_page) return false;
    lv_obj_remove_style_all(_page);
    lv_obj_set_scrollable(_page, false);
    _header = part<&Ui::drawHeader>(_page);
    _pane   = part<&Ui::drawPane>(_page);
    _tiles  = part<&Ui::drawTiles>(_page);
    _info   = part<&Ui::drawInfo>(_page);
    _list   = lv_obj_create(_page);
    if (!_list) return false;
    lv_obj_remove_style_all(_list);
    lv_obj_set_scroll_dir(_list, LV_DIR_VER);
    lv_obj_set_style_width(_list, 2, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(_list, lv_color_hex(RULE), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(_list, LV_OPA_COVER, LV_PART_SCROLLBAR);
    lv_obj_set_style_pad_right(_list, 1, LV_PART_SCROLLBAR);
    lv_obj_set_scrollbar_mode(_list, LV_SCROLLBAR_MODE_AUTO);
    _lines  = part<&Ui::drawLines>(_list);
    _code   = lv_qrcode_create(_page);
    _crosses = part<&Ui::drawTouch>(screen);
    _noteBox = part<&Ui::drawNote>(screen);
    if (!_header || !_pane || !_tiles || !_info || !_lines || !_code || !_crosses || !_noteBox) return false;

    place(_home, 0, 0, W, H);
    place(_page, 0, 0, W, H);
    place(_crosses, 0, 0, W, H);
    place(_header, 0, 0, W, HEADER);
    place(_pane, 0, HEADER, W, PANE);
    place(_info, 164, HEADER, W - 164, H - HEADER);
    place(_noteBox, 60, 192, 200, 36);
    lv_obj_set_clickable(_noteBox, false);
    lv_qrcode_set_size(_code, 124);
    lv_obj_set_pos(_code, 8, HEADER + 30);
    lv_qrcode_set_dark_color(_code, lv_color_black());
    lv_qrcode_set_light_color(_code, lv_color_white());
    lv_obj_set_style_border_color(_code, lv_color_white(), 0);
    lv_obj_set_style_border_width(_code, 12, 0);              // readers want some white around it

    lv_obj_add_event_cb(_home, onHome, LV_EVENT_ALL, this);
    lv_obj_add_event_cb(_header, onHeader, LV_EVENT_SHORT_CLICKED, this);
    lv_obj_add_event_cb(_tiles, onTiles, LV_EVENT_SHORT_CLICKED, this);
    lv_obj_add_event_cb(_lines, onLines, LV_EVENT_ALL, this);
    visible(_page, false);
    visible(_crosses, false);
    visible(_noteBox, false);
    return true;
}

void Ui::setTouch(bool there) {
    if (_touch == there) return;
    _touch = there;
    lv_obj_invalidate(_home);
}

/** Another page, or the same with other parts. */
void Ui::layout(const MenuView& v) {
    const bool home = v.page == Page::HOME, touch = v.page == Page::TOUCH;
    visible(_home, home);
    visible(_page, !home && !touch);
    visible(_crosses, touch);
    if (home || touch) return;
    const bool code = v.code[0], pane = v.pane.kind != MenuPane::NONE;
    const int tiles = !v.tiles ? 0 : v.rows > v.tiles ? 104 : H - HEADER, top = HEADER + (pane ? PANE : 0) + tiles;
    visible(_pane, pane);
    visible(_tiles, tiles);
    visible(_info, code);
    visible(_code, code);
    visible(_list, !code);
    if (tiles) place(_tiles, 0, HEADER, W, tiles);
    place(_list, 0, top, W, H - top);
    place(_lines, 0, 0, W, (v.rows - v.tiles) * lineHeight(v));
    if (code) lv_qrcode_update(_code, v.code, strlen(v.code));
}

void Ui::show(const MenuView& v, uint32_t) {
    const int boxWas = boxAt(*_s);
    const MenuView& was = *_s;
    const bool home = v.page == Page::HOME;
    const bool page = !_shown || v.page != was.page || v.depth != was.depth || strcmp(v.title, was.title);
    const bool parts = page || v.rows != was.rows || v.tiles != was.tiles || v.pane.kind != was.pane.kind || strcmp(v.code, was.code);
    const bool focus = v.focus != was.focus || v.editing != was.editing || v.byKnob != was.byKnob;
    if (home && (parts || memcmp(v.home.tone, was.home.tone, sizeof(was.home.tone)) || memcmp(v.home.hz, was.home.hz, sizeof(was.home.hz)))) nameTones(v.home);
    if (parts) {
        layout(v);
        lv_obj_invalidate(lv_screen_active());
    } else if (home) {
        showHome(v.home, was.home);
    } else if (v.page == Page::TOUCH) {
        if (v.cross != was.cross || v.crossHeld != was.crossHeld) lv_obj_invalidate(_crosses);
    } else {
        if (v.hasSwitch != was.hasSwitch || v.switchOn != was.switchOn || strcmp(v.status, was.status) || v.statusGood != was.statusGood || (focus && (v.focus < 0 || was.focus < 0)))
            lv_obj_invalidate(_header);
        if (memcmp(&v.pane, &was.pane, sizeof(v.pane))) lv_obj_invalidate(_pane);
        bool tiles = false;
        for (int i = 0; i < v.rows; i++) {
            if (!memcmp(&v.row[i], &was.row[i], sizeof(MenuRow)) && !(focus && (i == v.focus || i == was.focus))) continue;
            if (v.code[0]) lv_obj_invalidate(_info);
            else if (i < v.tiles) tiles = true;
            else invalidateLines((i - v.tiles) * lineHeight(v), (i - v.tiles + 1) * lineHeight(v) - 1);
        }
        if (tiles) lv_obj_invalidate(_tiles);
    }
    const bool note = strcmp(v.note, was.note);
    const bool held = _drag != DRAG_NONE && _drag != DRAG_MENU;
    if (home && (parts || held || v.home.off)) { homeCurve(v.home, _y); musicCurve(v.home, _music); }      // else tick() brings it there
    const int box = boxAt(v);
    if (!parts && box != _box && (box == NO_BOX || boxWas == NO_BOX || !v.byKnob || !was.byKnob)) {
        for (int b : { _box, box }) if (b != NO_BOX) invalidateLines(b / 16, b / 16 + lineHeight(v));
        _box = box;
    }
    if (parts) _box = box;
    const bool follow = !home && v.focus >= v.tiles && (page || (v.byKnob && focus));
    memcpy(_s, &v, sizeof(v));
    _shown = true;
    if (note) { visible(_noteBox, v.note[0]); lv_obj_invalidate(_noteBox); }
    if (parts && !home) { lv_obj_update_layout(_list); setScroll(page ? 0 : _scroll); }
    if (follow) scrollTo(v.focus);
    if (page && _scroll != NO_SCROLL) setScroll(_scroll);
    _moving = true;                                         // tick() finds out whether that is so
}

// ── What glides ─────────────────────────────────────────────────────────────

static constexpr uint32_t STEP_MS = 16;
static constexpr float    GLIDE_MS = 40.0f;                 // 95 % of the way takes three times as long

/** From `at` the given part of the way, the last piece (`near`) at once. */
static int onTheWay(int at, int to, float part, int near) { return abs(to - at) <= near ? to : at + (int)lroundf((float)(to - at) * part); }

bool Ui::tick(uint32_t now) {
    if (!_moving) { _tickMs = now; return false; }
    const uint32_t dt = now - _tickMs;
    if (dt < STEP_MS) return true;
    _tickMs = now;
    const float part = 1.0f - expf(-(float)dt / GLIDE_MS);
    const bool curve = stepCurve(part), box = stepBox(part), scroll = stepScroll(part);
    return _moving = curve || box || scroll;
}

bool Ui::stepBox(float part) {
    const int to = boxAt(*_s);
    if (_box == to) return false;
    const int was = _box;
    _box = onTheWay(_box, to, part, 8);
    invalidateLines(LV_MIN(was, _box) / 16, LV_MAX(was, _box) / 16 + lineHeight(*_s));
    return _box != to;
}

bool Ui::stepScroll(float part) {
    if (_scroll == NO_SCROLL) return false;
    lv_obj_scroll_to_y(_list, onTheWay(lv_obj_get_scroll_y(_list), _scroll, part, 1), LV_ANIM_OFF);
    if (lv_obj_get_scroll_y(_list) == _scroll) _scroll = NO_SCROLL;
    return _scroll != NO_SCROLL;
}

/** The list there at once, as far as it goes. */
void Ui::setScroll(int to) {
    _scroll = NO_SCROLL;
    if (to == NO_SCROLL) return;
    const int all = (_s->rows - _s->tiles) * lineHeight(*_s), room = lv_obj_get_height(_list);
    lv_obj_scroll_to_y(_list, clampInt(to, 0, all > room ? all - room : 0), LV_ANIM_OFF);
}

int Ui::boxAt(const MenuView& v) const {
    const bool there = v.page != Page::HOME && !v.code[0] && v.focus >= v.tiles && v.focus < v.rows && (v.byKnob || v.editing);
    return there ? (v.focus - v.tiles) * lineHeight(v) * 16 : NO_BOX;
}

void Ui::invalidateLines(int from, int to) {
    lv_area_t a;
    lv_obj_get_coords(_lines, &a);
    a.y2 = a.y1 + to;
    a.y1 += from;
    lv_obj_invalidate_area(_lines, &a);
}

/** The line of the focus into sight, with a piece of the next one if there is one. */
void Ui::scrollTo(int row) {
    const int h = lineHeight(*_s), room = lv_obj_get_height(_list), at = _scroll != NO_SCROLL ? _scroll : lv_obj_get_scroll_y(_list), top = (row - _s->tiles) * h, all = (_s->rows - _s->tiles) * h;
    int to = at;
    if (top + h > at + room) to = top + h - room;
    if (top < to) to = top;
    if (row == _s->tiles) to = 0;
    to = clampInt(to, 0, all > room ? all - room : 0);
    if (to != at) _scroll = to;
}

// ── Home ────────────────────────────────────────────────────────────────────
// The curve is that of the tone, as high as the volume is: the music fills what is below it.

static constexpr int   ZERO_Y = 118, BOTTOM_Y = 239, NUMBER_BASE = 92, CURVE_TOP = 101;       // 0 dB and MENU_VOLUME_MIN_DB
static constexpr float PX_PER_DB = (float)(BOTTOM_Y - ZERO_Y) / -MENU_VOLUME_MIN_DB;
static const char* const KNOBS[] = { "Volume", "Bass", "Mid", "Treble" };
static constexpr float DB_PER_STEP = -MENU_VOLUME_MIN_DB / 32.0f;                              // the volume is shown from 0 to 32

void Ui::homeCurve(const MenuHome& h, int16_t* y) const {
    const float sink = h.off * (140.0f * 16.0f / 200.0f);
    const float base = h.silent ? 260.0f * 16.0f : (ZERO_Y - h.volume * PX_PER_DB) * 16.0f + sink;
    for (int i = 0; i < MenuCurve::POINTS; i++) y[i] = (int16_t)clampInt((int)(base - h.curve[i] * (PX_PER_DB * 16.0f / Q6)), CURVE_TOP * 16, 260 * 16);
}
int Ui::downOf(const MenuHome& h) const { return (int)(-h.level * (PX_PER_DB * 16.0f / Q6)); }
/** What was loudest in the last seconds is at the curve and 52 dB less at the lower edge, however loud the source is and wherever the
 *  curve is: at a low volume the music is small, but all of it is there. */
void Ui::musicCurve(const MenuHome& h, int16_t* y) const {
    static constexpr int RANGE = 52 * Q6, EDGE = (H + 1) * 16;
    for (int i = 0; i < MenuCurve::POINTS; i++) y[i] = _y[i] >= EDGE ? _y[i] : (int16_t)(_y[i] + (EDGE - _y[i]) * clampInt(h.loudest - h.music[i], 0, RANGE) / RANGE);
}

static void lowHigh(const int16_t* y, int& lo, int& hi) { lo = hi = y[0]; for (int i = 1; i < MenuCurve::POINTS; i++) { if (y[i] < lo) lo = y[i]; if (y[i] > hi) hi = y[i]; } }

void Ui::showHome(const MenuHome& h, const MenuHome& was) {
    auto rows = [this](int from, int to) { lv_area_t a = { 0, from < 0 ? 0 : from, W - 1, to > H - 1 ? H - 1 : to }; if (a.y1 <= a.y2) lv_obj_invalidate_area(_home, &a); };
    if (h.source != was.source || h.sourceSymbol != was.sourceSymbol || h.rate != was.rate || h.battery != was.battery || h.charging != was.charging) rows(0, 30);
    if (h.active != was.active || h.volume != was.volume || h.silent != was.silent || memcmp(h.tone, was.tone, sizeof(h.tone)) || strcmp(h.offText, was.offText)) rows(30, 100);
    int lo, hi;
    if (h.off || h.off != was.off || _drag != DRAG_NONE || h.active != was.active || memcmp(h.tone, was.tone, sizeof(h.tone)) || memcmp(h.hz, was.hz, sizeof(h.hz)) || strcmp(h.offText, was.offText)) {
        rows(CURVE_TOP - 10, H - 1);
    } else if (h.spectrum) {                                // only where the music went up or down
        int16_t to[MenuCurve::POINTS];
        musicCurve(h, to);
        static constexpr int PART = 20;                     // points, 40 px: where the line is steep a part of its width is far fewer rows
        for (int from = 0; from < MenuCurve::POINTS - 1; from += PART) {
            lo = H * 16, hi = 0;
            for (int i = from; i <= from + PART; i++) if (to[i] != _music[i]) { lo = LV_MIN3(lo, to[i], _music[i]); hi = LV_MAX3(hi, to[i], _music[i]); }
            const lv_area_t a = { 2 * from, lo / 16 - 1, 2 * (from + PART) - 1, LV_MIN(hi / 16 + 1, H - 1) };
            if (a.y1 <= a.y2) lv_obj_invalidate_area(_home, &a);
        }
        memcpy(_music, to, sizeof(to));
    } else if (h.level != was.level) {
        const int a = downOf(h), b = downOf(was);
        lowHigh(_y, lo, hi);
        rows((lo + LV_MIN(a, b)) / 16, (hi + LV_MAX(a, b)) / 16 + 1);
    }
}

bool Ui::stepCurve(float part) {
    if (_s->page != Page::HOME) return false;
    int16_t to[MenuCurve::POINTS];
    homeCurve(_s->home, to);
    if (!memcmp(to, _y, sizeof(to))) return false;
    int lo, hi, low, high;
    lowHigh(_y, lo, hi);
    for (int i = 0; i < MenuCurve::POINTS; i++) _y[i] = (int16_t)onTheWay(_y[i], to[i], part, 8);
    lowHigh(_y, low, high);
    int top = LV_MIN(lo, low) / 16 - 10, bottom = (LV_MAX(hi, high) + (_s->home.spectrum ? 0 : LV_MAX(0, downOf(_s->home)))) / 16 + 10;          // with the handles
    if (_s->home.spectrum) {
        lowHigh(_music, lo, hi);
        musicCurve(_s->home, _music);
        lowHigh(_music, low, high);
        bottom = LV_MAX3(bottom, hi / 16 + 1, high / 16 + 1);
    }
    if (bottom > 200) { top = LV_MIN(top, 180); bottom = H - 1; }              // the names make room for the curve
    const lv_area_t a = { 0, LV_MAX(top, CURVE_TOP - 10), W - 1, bottom };
    lv_obj_invalidate_area(_home, &a);
    return memcmp(to, _y, sizeof(to));
}

static void drawBattery(const Ink& k, int right, int cy, int pct, bool charging) {
    char s[8];
    snprintf(s, sizeof(s), "%d%%", pct);
    k.frame(right - 24, cy - 6, 21, 12, MIST, 3, 1);
    k.box(right - 2, cy - 2, 2, 5, MIST);
    k.box(right - 22, cy - 4, 1 + 16 * clampInt(pct, 0, 100) / 100, 8, pct <= 15 && !charging ? ALARM : charging ? SIGNAL : PAPER, 1);
    k.text(ui_font_small, s, right - 30, cy + 5, PAPER, Ink::RIGHT);
}

/** Each name below its handle, but none over another one or over the edge. Not while it is drawn: that happens in many pieces. */
void Ui::nameTones(const MenuHome& h) {
    int end = W - 10;
    for (int i = 0; i < 3; i++) {
        char n[16];
        menuNumber(h.tone[i], fabsf(h.tone[i] - roundf(h.tone[i])) < 0.05f ? 0 : 1, true, n, sizeof(n));
        snprintf(_names[i].s, sizeof(_names[i].s), "%s %s", KNOBS[i + 1], n);
        _names[i].w = textWidth(ui_font_small, _names[i].s);
        _names[i].left = LV_MAX(xOf(h.hz[i], W) - _names[i].w / 2, i ? _names[i - 1].left + _names[i - 1].w + 10 : 10);
    }
    for (int i = 3; i-- > 0; end = _names[i].left - 10) _names[i].left = LV_MIN(_names[i].left, end - _names[i].w);
}

void Ui::drawHome(const Ink& k) {
    const MenuHome& h = _s->home;
    const lv_area_t& clip = k.layer->_clip_area;
    if (clip.y2 >= CURVE_TOP - 1) {
        int top, low;
        lowHigh(_y, top, low);
        if (h.spectrum) k.level(0, 0, H, _music, MenuCurve::POINTS, 2, 0, SIGNAL, 50, 190, top / 16);
        else            k.level(0, 0, H, _y, MenuCurve::POINTS, 2, downOf(h), SIGNAL, 90, 90, 0);
        k.curve(0, 0, H, { _y, MenuCurve::POINTS, 2, SIGNAL, 44, 40 });
        k.curve(0, 0, ZERO_Y - 1, { _y, MenuCurve::POINTS, 2, ALARM, 0, 40 });         // more than full scale is wanted there
    }
    if (clip.y1 <= 30) {
        k.icon(iconOf(h.sourceSymbol), 10, 15, PAPER);
        k.text(ui_font_small, h.source == 0 ? "Bluetooth" : h.source == 1 ? "AUX" : "Bluetooth + AUX", 36, 20, PAPER);
        char s[16];
        if (h.rate) snprintf(s, sizeof(s), h.rate % 1000 ? "%.1f kHz" : "%.0f kHz", h.rate / 1000.0);
        else        snprintf(s, sizeof(s), "No clock");
        k.text(ui_font_small, s, h.battery >= 0 ? 232 : 310, 20, MIST, Ink::RIGHT);
        if (h.battery >= 0) drawBattery(k, 310, 15, h.battery, h.charging);
    }
    if (h.offText[0]) { if (clip.y1 < 100) k.text(ui_font_title, h.offText, W / 2, 78, PAPER, Ink::MIDDLE); return; }
    if (clip.y1 <= 100 && clip.y2 >= 30) {
        const bool tone = h.active > 0;
        const uint32_t dim = tone ? KNOB : MIST;
        if (!tone && h.silent) {
            k.icon(ICON_MUTED, 14, 66, PAPER, Ink::LEFT, true);
            k.text(ui_font_title, "Silent", 68, 73, PAPER);
        } else {
            char s[16];
            const float n = tone ? h.tone[h.active - 1] : (h.volume - MENU_VOLUME_MIN_DB) / DB_PER_STEP;
            menuNumber(n, tone || fabsf(n - roundf(n)) >= 0.05f ? 1 : 0, tone, s, sizeof(s));
            const int x = 14 + k.text(ui_font_big, s, 14, NUMBER_BASE, tone ? KNOB : PAPER) + 10;
            k.text(ui_font_text, KNOBS[h.active], x, 52, dim);
            k.text(ui_font_title, tone ? "dB" : "/ 32", x, NUMBER_BASE, dim);
        }
        if (_touch) k.icon(ICON_MENU, 306, 60, PAPER, Ink::RIGHT);
    }
    if (clip.y2 < CURVE_TOP - 10) return;
    for (int i = 0; i < 3; i++) {
        const int x = clampInt(xOf(h.hz[i], W), 8, W - 9), at = (heightAt(_y, MenuCurve::POINTS, 2, x) + 8) / 16;
        const bool on = h.active == i + 1;
        if (at < H) { k.dot(x, at, on ? 8 : 5, on ? KNOB : at < ZERO_Y ? ALARM : SIGNAL); k.dot(x, at, 3, NIGHT); }
        const int base = at > 206 && at < H ? LV_MIN(at, 232) - 12 : 231;
        if (clip.y2 > base - 20 && clip.x1 < _names[i].left + _names[i].w + 4 && clip.x2 > _names[i].left - 4) k.text(ui_font_small, _names[i].s, _names[i].left, base, on ? KNOB : PAPER);
    }
}

/** A handle of the curve changes its tone, the rest the volume; both go as far as the finger does. */
void Ui::onHome(lv_event_t* e) {
    Ui& u = *static_cast<Ui*>(lv_event_get_user_data(e));
    const lv_event_code_t what = lv_event_get_code(e);
    if (what != LV_EVENT_PRESSED && what != LV_EVENT_PRESSING && what != LV_EVENT_RELEASED && what != LV_EVENT_PRESS_LOST) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    const MenuHome& h = u._s->home;
    const uint32_t now = lv_tick_get();
    if (what == LV_EVENT_PRESSED) {
        u._drag = DRAG_VOLUME;
        u._from = p;
        u._fromDb = h.volume;
        if (p.y < 95 && p.x > 240) { u._drag = DRAG_MENU; return; }
        int best = 34;
        for (int i = 0; i < 3 && p.y >= 95; i++) {
            const int x = xOf(h.hz[i], W), dx = abs(p.x - x), dy = abs(p.y - heightAt(u._y, MenuCurve::POINTS, 2, clampInt(x, 0, W - 1)) / 16);
            if (dx < best && (dy < 34 || p.y > 208)) { best = dx; u._drag = (uint8_t)(DRAG_TONE + i); u._fromDb = h.tone[i]; }
        }
        u._lastDb = u._fromDb;
        return;
    }
    if (what == LV_EVENT_PRESSING) {
        if (u._drag == DRAG_NONE || u._drag == DRAG_MENU) return;
        const bool tone = u._drag >= DRAG_TONE;
        const float step = tone ? 0.5f : DB_PER_STEP, db = roundf((u._fromDb + (float)(u._from.y - p.y) / (tone ? 4.0f : PX_PER_DB)) / step) * step;      // the tone in finer steps
        if (db == u._lastDb || (u._lastDb == u._fromDb && abs(p.y - u._from.y) < 4)) return;
        u._lastDb = db;
        u._menu->setHome(tone ? (uint8_t)(1 + u._drag - DRAG_TONE) : 0, db, now);
        return;
    }
    if (what == LV_EVENT_RELEASED && u._drag == DRAG_MENU && p.y < 100 && p.x > 220) u._menu->open(now);
    u._drag = DRAG_NONE;
}

// ── Header and tiles ────────────────────────────────────────────────────────

static void drawSwitch(const Ink& k, int right, int cy, bool on, bool focus) {
    if (focus) k.frame(right - 41, cy - 13, 44, 26, PAPER, 13, 2);
    if (on) { k.box(right - 38, cy - 10, 38, 20, SIGNAL, 10); k.dot(right - 10, cy, 7, NIGHT); }
    else    { k.frame(right - 38, cy - 10, 38, 20, MIST, 10, 2); k.dot(right - 28, cy, 5, MIST); }
}

void Ui::drawHeader(const Ink& k) {
    const MenuView& v = *_s;
    const bool back = v.byKnob && v.focus == MenuView::BACK;
    if (back) k.box(4, 4, 28, 28, SLATE, 8);
    k.icon(ICON_BACK, 7, 18, back ? PAPER : MIST);
    int right = 304;
    if (v.hasSwitch) { drawSwitch(k, right, 18, v.switchOn, v.byKnob && v.focus == MenuView::SWITCH); right -= 52; }
    if (v.status[0]) right -= k.text(ui_font_small, v.status, right, 24, v.statusGood ? SIGNAL : MIST, Ink::RIGHT) + 10;
    k.text(ui_font_title, v.title, 38, 25, PAPER, Ink::LEFT, right - 38);
}

void Ui::onHeader(lv_event_t* e) {
    Ui& u = *static_cast<Ui*>(lv_event_get_user_data(e));
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (p.x < 200) u._menu->tap(MenuView::BACK, lv_tick_get());
    else if (u._s->hasSwitch && p.x > 236) u._menu->tap(MenuView::SWITCH, lv_tick_get());
}

/** Presets are numbers, the buttons of the Bluetooth module icons with a name. */
void Ui::drawTiles(const Ink& k) {
    const MenuView& v = *_s;
    const int n = v.tiles;
    if (!n) return;
    const int step = (W - 16) / n, w = step - 5;
    for (int i = 0; i < n; i++) {
        const MenuRow& r = v.row[i];
        const int x = 10 + i * step;
        const bool focus = v.byKnob && i == v.focus;
        if (r.symbol == Symbol::NONE) {
            const uint32_t ink = r.on ? NIGHT : r.dim ? MIST : PAPER;
            if (r.on || !r.dim) k.box(x, 14, w, 78, r.on ? SIGNAL : SLATE, 10);
            else                k.frame(x, 14, w, 78, SLATE, 10, 2);       // nothing saved there
            if (focus) k.frame(x - 3, 11, w + 6, 84, PAPER, 13, 2);
            k.text(ui_font_big, r.name, x + w / 2, 81, ink, Ink::MIDDLE);
        } else {
            if (focus) k.box(x, 36, w, 104, SLATE, 10);
            k.icon(iconOf(r.symbol), x + w / 2, 80, focus || !v.byKnob ? PAPER : MIST, Ink::MIDDLE, true);
            k.text(ui_font_small, r.name, x + w / 2, 124, focus || !v.byKnob ? PAPER : MIST, Ink::MIDDLE, step);
        }
    }
}

void Ui::onTiles(lv_event_t* e) {
    Ui& u = *static_cast<Ui*>(lv_event_get_user_data(e));
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (u._s->tiles) u._menu->tap(clampInt((p.x - 8) / ((W - 16) / u._s->tiles), 0, u._s->tiles - 1), lv_tick_get());
}

// ── Lines ───────────────────────────────────────────────────────────────────

static constexpr int LINE_RIGHT = 304, MINUS_X = 142, PLUS_X = 264, BUTTON_W = 52;

/** Height of a small curve in 1/16 px: 0 dB is in the upper half, there is more to see below it. */
static int16_t thumbY(int8_t half) { return (int16_t)clampInt((int)((14.0f - half * 0.5f * 0.85f) * 16.0f), 1 * 16, 27 * 16); }

void Ui::drawLine(const Ink& k, int row) {
    const MenuView& v = *_s;
    const MenuRow& r = v.row[row];
    const int h = lineHeight(v), y = (row - v.tiles) * h, cy = y + h / 2;
    const bool focus = row == v.focus && (v.byKnob || v.editing), edit = focus && v.editing, finger = edit && !v.byKnob;
    int left = 16;
    if (r.thumb) {
        int16_t c[MenuRow::THUMB];
        for (int i = 0; i < MenuRow::THUMB; i++) c[i] = thumbY(r.curve[i]);
        k.curve(12, cy - 14, 28, { c, MenuRow::THUMB, 2, r.dim ? MIST : r.sub ? SUB : SIGNAL, (uint8_t)(r.dim ? 0 : 50), 26 });
        left = 90;
    } else if (r.symbol != Symbol::NONE) {
        const bool effect = v.page == Page::EFFECTS;
        k.icon(iconOf(r.symbol), effect ? 44 : 27, cy, effect ? (r.dim ? MIST : r.sub ? SUB : SIGNAL) : focus ? PAPER : MIST, Ink::MIDDLE);
        left = effect ? 90 : 50;
    }
    const uint32_t ink = r.dim ? MIST : PAPER;
    if (finger) {                                           // buttons at both sides of the value
        k.box(MINUS_X, y + 1, BUTTON_W, h - 2, RULE, 8);
        k.box(PLUS_X, y + 1, BUTTON_W, h - 2, RULE, 8);
        k.icon(ICON_MINUS, MINUS_X + BUTTON_W / 2, cy, PAPER, Ink::MIDDLE);
        k.icon(ICON_PLUS, PLUS_X + BUTTON_W / 2, cy, PAPER, Ink::MIDDLE);
        const bool number = r.scale;
        const lv_font_t& f = number ? ui_font_num : ui_font_small;
        const int unit = number && r.unit[0] ? textWidth(ui_font_small, r.unit) + 4 : 0, w = textWidth(f, r.value) + unit, x = (MINUS_X + BUTTON_W + PLUS_X) / 2 - w / 2;
        if (w <= PLUS_X - MINUS_X - BUTTON_W) {
            k.text(f, r.value, x, cy + (number ? 8 : 5), KNOB);
            if (unit) k.text(ui_font_small, r.unit, x + w - unit + 4, cy + 7, MIST);
        } else k.text(f, r.value, x + w / 2, cy + (number ? 8 : 5), KNOB, Ink::MIDDLE, PLUS_X - MINUS_X - BUTTON_W - 4);
        const int room = MINUS_X - left - 6;
        const bool fits = textWidth(ui_font_text, r.name) <= room;
        k.text(fits ? ui_font_text : ui_font_small, r.name, left, cy + (fits ? 6 : 5), ink, Ink::LEFT, room);
        return;
    }
    int right = LINE_RIGHT;
    if (r.look == MenuRow::SWITCH || r.toggle) { drawSwitch(k, right, cy, r.on, false); right -= 50; }
    if (r.look == MenuRow::OPEN && v.page != Page::EFFECTS) { k.icon(ICON_NEXT, right + 4, cy, focus ? PAPER : RULE, Ink::RIGHT); right -= 22; }
    if (r.value[0]) {
        const bool number = r.scale || (r.look == MenuRow::READING && (r.value[0] < 'A' || r.value[0] > 'z'));
        if (r.unit[0]) right -= k.text(ui_font_small, r.unit, right, cy + 7, MIST, Ink::RIGHT) + 4;
        const uint32_t color = edit ? KNOB : r.look == MenuRow::READING ? MIST : r.look == MenuRow::VALUE ? PAPER : MIST;
        const lv_font_t& f = number ? ui_font_num : r.look == MenuRow::VALUE ? ui_font_text : ui_font_small;
        right -= k.text(f, r.value, right, cy + (number ? 8 : r.look == MenuRow::VALUE ? 6 : 5), color, Ink::RIGHT) + 10;
    }
    k.text(ui_font_text, r.name, left, cy + 6, ink, Ink::LEFT, right - left);
    if (edit && r.scale) {
        const int a = 16 + 288 * r.at / 200, z = 16 + 288 * r.zero / 200;
        k.box(16, y + h - 6, 288, 2, RULE);
        k.box(LV_MIN(a, z), y + h - 6, abs(a - z) + 1, 2, KNOB);
        k.dot(a, y + h - 5, 4, KNOB);
    }
}

void Ui::drawLines(const Ink& k) {
    const MenuView& v = *_s;
    const int h = lineHeight(v);
    const lv_area_t& clip = k.layer->_clip_area;
    if (_box != NO_BOX) k.box(4, _box / 16 + 1, 312, h - 2, SLATE, 8);
    for (int i = LV_MAX(0, (clip.y1 - k.y) / h); i < v.rows - v.tiles && i * h <= clip.y2 - k.y; i++) drawLine(k, i + v.tiles);
}

void Ui::onLines(lv_event_t* e) {
    Ui& u = *static_cast<Ui*>(lv_event_get_user_data(e));
    const lv_event_code_t what = lv_event_get_code(e);
    if (what == LV_EVENT_PRESSED) u._scroll = NO_SCROLL;    // the finger has the list
    if (what != LV_EVENT_SHORT_CLICKED && what != LV_EVENT_LONG_PRESSED && what != LV_EVENT_LONG_PRESSED_REPEAT) return;
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(u._lines, &a);
    const MenuView& v = *u._s;
    const int row = v.tiles + (p.y - a.y1) / u.lineHeight(v);
    if (p.y < a.y1 || row >= v.rows) return;
    const uint32_t now = lv_tick_get();
    if (v.editing && !v.byKnob && row == v.focus) {
        const int dir = p.x >= PLUS_X ? 1 : p.x >= MINUS_X && p.x < MINUS_X + BUTTON_W ? -1 : 0;
        if (dir) { u._menu->nudge(dir, now); return; }
    }
    if (what != LV_EVENT_SHORT_CLICKED) return;
    if (v.row[row].toggle && p.x > 244) u._menu->toggle(row, now);
    else u._menu->tap(row, now);
}

/** Beside a QR code: the same to read. */
void Ui::drawInfo(const Ink& k) {
    const MenuView& v = *_s;
    for (int i = 0; i < v.rows; i++) {
        const int y = 48 + i * 48;
        char s[48];
        snprintf(s, sizeof(s), "%s%s%s", v.row[i].value, v.row[i].unit[0] ? " " : "", v.row[i].unit);
        k.text(ui_font_small, v.row[i].name, 0, y, MIST);
        k.text(ui_font_text, s, 0, y + 20, PAPER, Ink::LEFT, W - 164 - 10);
    }
}

void Ui::drawNote(const Ink& k) {
    k.box(0, 0, 200, 36, PAPER, 18);
    k.text(ui_font_text, _s->note, 100, 24, NIGHT, Ink::MIDDLE, 180);
}

/** What to touch so that a resistive panel knows where its finger is. */
void Ui::drawTouch(const Ink& k) {
    const TouchSetup::Point p = TouchSetup::cross(_s->cross);
    k.box(p.x - 16, p.y - 1, 33, 3, _s->crossHeld ? KNOB : SIGNAL);
    k.box(p.x - 1, p.y - 16, 3, 33, _s->crossHeld ? KNOB : SIGNAL);
    if (_s->crossHeld) k.dot(p.x, p.y, 8, KNOB);
    k.text(ui_font_title, _s->title, W / 2, 118, PAPER, Ink::MIDDLE);
    k.text(ui_font_small, _s->status, W / 2, 142, MIST, Ink::MIDDLE);
}

// ── Graphs ──────────────────────────────────────────────────────────────────

void Ui::drawPane(const Ink& k) {
    const MenuPane& p = _s->pane;
    k.box(0, 0, W, PANE, DEEP);
    if (p.kind == MenuPane::FREQUENCY) drawFrequency(k, p);
    else if (p.kind == MenuPane::LEVELS) drawLevels(k, p);
}

void Ui::drawFrequency(const Ink& k, const MenuPane& p) {
    const float px = (float)(PANE / 2) / p.range;           // per dB
    const uint32_t main = !p.on ? MIST : p.sub ? SUB : SIGNAL;
    for (int hz : { 100, 1000, 10000 }) k.box(xOf((float)hz, W), 0, 1, PANE, RULE, 0, 120);
    for (int d : { -20, -10, 0, 10, 20 }) if (d > -p.range && d < p.range) k.box(0, PANE / 2 - (int)(d * px), W, 1, RULE, 0, d ? 110 : 255);
    int16_t y[MenuCurve::POINTS];
    for (int c = p.curves; c-- > 0;) {                      // the first one on top
        for (int i = 0; i < MenuCurve::POINTS; i++) y[i] = (int16_t)clampInt((int)((PANE / 2 - p.db[c][i] * px / Q6) * 16.0f), 16, (PANE + 4) * 16);
        k.curve(0, 0, PANE, { y, MenuCurve::POINTS, 2, c ? MIST : main, (uint8_t)(c || !p.on ? 0 : 44), (uint8_t)(c ? 18 : 36) });
    }
    k.text(ui_font_small, "100", xOf(100, W) + 4, PANE - 4, MIST);
    k.text(ui_font_small, "1k", xOf(1000, W) + 4, PANE - 4, MIST);
    k.text(ui_font_small, "10k", xOf(10000, W) + 4, PANE - 4, MIST);
    for (int i = 0; i < p.dots; i++) {
        const MenuPane::Dot& d = p.dot[i];
        const int x = xOf(d.hz, W), at = clampInt(PANE / 2 - (int)(d.db * px / Q6), 6, PANE - 7);
        const uint32_t color = d.on ? BAND_COLOR[d.band] : MIST;
        if (d.chosen) { k.dot(x, at, 9, KNOB); k.dot(x, at, 6, NIGHT); }
        k.dot(x, at, 4, color);
    }
}

void Ui::drawLevels(const Ink& k, const MenuPane& p) {
    static constexpr int X = 8, WIDTH = 2 * (MenuCurve::LEVELS - 1);
    const float px = (float)PANE / -MenuCurve::MIN_LEVEL;
    auto xAt = [](int q6) { return X + clampInt((int)((q6 / (float)Q6 - MenuCurve::MIN_LEVEL) * WIDTH / -MenuCurve::MIN_LEVEL), 0, WIDTH); };
    for (int d = -50; d <= 0; d += 10) k.box(xAt(d * Q6), 0, 1, PANE, RULE, 0, d ? 90 : 160);
    for (int d = -50; d < 0; d += 10) k.box(X, (int)(-d * px), WIDTH, 1, RULE, 0, 90);
    const uint32_t main = !p.on ? MIST : p.sub ? SUB : SIGNAL;
    int16_t y[MenuCurve::LEVELS];
    for (int c = p.curves; c-- > 0;) {
        for (int i = 0; i < MenuCurve::LEVELS; i++) y[i] = (int16_t)clampInt((int)(-p.db[c][i] * px / Q6 * 16.0f), 16, (PANE + 4) * 16);
        k.curve(X, 0, PANE, { y, MenuCurve::LEVELS, 2, p.curves > 1 && c ? MIST : main, (uint8_t)(p.curves > 1 || !p.on ? 0 : 44), 36 });
    }
    if (p.threshold != MenuPane::NO_LEVEL) for (int q = 0; q < PANE; q += 6) k.box(xAt(p.threshold), q, 1, 3, KNOB);
    if (p.level != MenuPane::NO_LEVEL && p.level > MenuCurve::MIN_LEVEL * Q6) { const int x = xAt(p.level); k.dot(x, clampInt(heightAt(y, MenuCurve::LEVELS, 2, x - X) / 16, 5, PANE - 6), 5, PAPER); }
    for (int i = 0; i < p.bars; i++) {                      // full: 24 dB less
        const int at = p.bars == 1 ? PANE / 2 : 20 + i * 26, w = clampInt(p.bar[i].db10 * 52 / 240, 0, 52);
        k.text(ui_font_small, p.bar[i].name, 222, at + 5, MIST);
        k.box(260, at - 3, 52, 6, RULE, 3);
        if (w > 1) k.box(312 - w, at - 3, w, 6, KNOB, w >= 6 ? 3 : 1);
    }
}

#endif // HAS_DISPLAY

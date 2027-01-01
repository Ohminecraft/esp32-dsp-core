/**
 * @file ui_draw.h
 * @brief Drawing of the TFT menu: texts, icons, boxes with LVGL; curves straight into its picture, which is far less work than lines
 */
#ifndef UI_DRAW_H
#define UI_DRAW_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <lvgl.h>
#include <stdint.h>

LV_FONT_DECLARE(ui_font_text)
LV_FONT_DECLARE(ui_font_small)
LV_FONT_DECLARE(ui_font_title)
LV_FONT_DECLARE(ui_font_num)
LV_FONT_DECLARE(ui_font_big)
LV_FONT_DECLARE(ui_font_icons)
LV_FONT_DECLARE(ui_font_icons_big)

namespace ui {
// Green is the signal, violet that of the sub, amber what the knob changes now
constexpr uint32_t NIGHT = 0x101429, SLATE = 0x252B4A, RULE = 0x3A4168, MIST = 0x959EC4, PAPER = 0xF2F4FB,
                   SIGNAL = 0x19D19B, SUB = 0xA78BFA, KNOB = 0xFFB938, ALARM = 0xFF5D5D;

// Tabler icons. Another one has to be added to scripts/ui_fonts.sh first
enum Icon : uint16_t {
    ICON_BT = 0xEA37, ICON_BT_ON = 0xECEA, ICON_BT_OFF = 0xECEB, ICON_AUX = 0xEBD9, ICON_LOUDER = 0xEB51, ICON_QUIETER = 0xEB4F, ICON_MUTED = 0xF1C3, ICON_WIFI = 0xEB52,
    ICON_SETTINGS = 0xEB20, ICON_EFFECTS = 0xEC38, ICON_PRESETS = 0xEA3A, ICON_SAVE = 0xEB62, ICON_LIGHT = 0xEB30, ICON_UNLINK = 0xF402, ICON_PLUS = 0xEB0B, ICON_MINUS = 0xEAF2,
    ICON_BACK = 0xEA60, ICON_NEXT = 0xEA61, ICON_RESET = 0xF3AE, ICON_PLAY = 0xED46, ICON_GAIN = 0xEA03, ICON_BASS = 0xEA8B, ICON_EXCITER = 0xF6D7, ICON_LOUDNESS = 0xEBCE,
    ICON_DELAY = 0xEA70, ICON_MIXER = 0xEDAF, ICON_BATTERY = 0xEA31, ICON_DEVICE = 0xEAC5, ICON_MENU = 0xEC42, ICON_TOUCH = 0xEE94, ICON_LEVELER = 0xED56, ICON_WIDTH = 0xFADD, ICON_SPECTRUM = 0xECD4
};

/** Where to draw: a layer of LVGL and the upper left corner of the object. */
struct Ink {
    lv_layer_t* layer;
    int x, y;

    enum Align : int8_t { LEFT = -1, MIDDLE = 0, RIGHT = 1 };
    /** y is the baseline. A text wider than maxW ends with an ellipsis. Returns the width. */
    int  text(const lv_font_t& font, const char* s, int px, int base, uint32_t color, Align a = LEFT, int maxW = 0) const;
    /** cy: the middle. */
    void icon(uint16_t code, int px, int cy, uint32_t color, Align a = LEFT, bool big = false) const;
    void box(int px, int py, int w, int h, uint32_t color, int radius = 0, uint8_t opa = 255) const;
    void frame(int px, int py, int w, int h, uint32_t color, int radius, int width) const;
    void dot(int cx, int cy, int r, uint32_t color) const;
    /** A line through n points, `step` pixels apart from px on, heights in 1/16 px from py on, `width16` thick; what is below it is
     *  filled. Nothing is drawn outside the h rows from py on. */
    struct Curve { const int16_t* y; int n, step; uint32_t color; uint8_t fill, width16; };
    void curve(int px, int py, int h, const Curve& c) const;
    /** Fills what is below that line, moved down by down16. Its opacity belongs to the row on the screen, not to the line, so that only
     *  the edge changes when the line moves: `opa` at the lower end, `opaTop` at the row `top`. */
    void level(int px, int py, int h, const int16_t* y, int n, int step, int down16, uint32_t color, uint8_t opa, uint8_t opaTop, int top) const;
};
int textWidth(const lv_font_t& font, const char* s);
/** Height of a curve at a column, in 1/16 px. */
int heightAt(const int16_t* y, int n, int step, int col);
}

#endif // HAS_DISPLAY
#endif // UI_DRAW_H

/**
 * @file ui.h
 * @brief Draws what the menu shows (MenuView) with LVGL, and passes a finger on to the menu
 *
 * show() compares with the picture before and has only the changed parts drawn again. All positions are in pixels of 320 x 240.
 * The curve of the home page, the box of the focus and the list glide to their new place (tick()); texts change at once, and what
 * a finger holds follows it without a glide.
 * The LVGL display and its touch input belong to the caller (display.cpp; the test has its own).
 */
#ifndef UI_H
#define UI_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <lvgl.h>
#include "menu.h"

namespace ui { struct Ink; }

class Ui {
public:
    /** After lv_display_create(). false: no memory. */
    bool begin(Menu& menu);
    void show(const MenuView& v, uint32_t now);
    /** Every pass. Whether something is still on its way. */
    bool tick(uint32_t now);
    /** There is a touch panel: the home page has a button for the menu. */
    void setTouch(bool there);

private:
    static constexpr int W = 320, H = 240, HEADER = 36, PANE = 92;

    template <void (Ui::*F)(const ui::Ink&)> lv_obj_t* part(lv_obj_t* parent);
    static void onHome(lv_event_t* e);
    static void onHeader(lv_event_t* e);
    static void onTiles(lv_event_t* e);
    static void onLines(lv_event_t* e);

    void drawHome(const ui::Ink& k);
    void drawHeader(const ui::Ink& k);
    void drawPane(const ui::Ink& k);
    void drawTiles(const ui::Ink& k);
    void drawLines(const ui::Ink& k);
    void drawInfo(const ui::Ink& k);
    void drawNote(const ui::Ink& k);
    void drawTouch(const ui::Ink& k);
    void drawLine(const ui::Ink& k, int row);
    void drawLevels(const ui::Ink& k, const MenuPane& p);
    void drawFrequency(const ui::Ink& k, const MenuPane& p);

    void layout(const MenuView& v);
    void showHome(const MenuHome& h, const MenuHome& was);
    void nameTones(const MenuHome& h);
    void homeCurve(const MenuHome& h, int16_t* y) const;
    int  downOf(const MenuHome& h) const;                   // from the curve to the level of the music, 1/16 px
    void musicCurve(const MenuHome& h, int16_t* y) const;   // the music over the frequency, below the curve as it is on the screen
    bool stepCurve(float part);                             // each: whether it has not arrived yet
    bool stepBox(float part);
    bool stepScroll(float part);
    void setScroll(int to);
    int  boxAt(const MenuView& v) const;                    // place of the box in the list, 1/16 px, or NO_BOX
    int  lineHeight(const MenuView& v) const { return v.pane.kind == MenuPane::NONE ? 40 : 37; }
    void invalidateLines(int from, int to);                 // px in the list
    void scrollTo(int row);
    int  tileAt(int x, int y) const;

    Menu*     _menu = nullptr;
    MenuView* _s = nullptr;                                 // what is on the screen
    lv_obj_t *_home = nullptr, *_page = nullptr, *_header = nullptr, *_pane = nullptr, *_tiles = nullptr, *_list = nullptr, *_lines = nullptr,
             *_info = nullptr, *_code = nullptr, *_noteBox = nullptr, *_crosses = nullptr;
    bool      _touch = false, _shown = false;
    // what glides, as it is on the screen
    static constexpr int NO_BOX = -1, NO_SCROLL = -1;
    struct { char s[32]; int left, w; } _names[3] = {};     // below the handles of the curve
    int16_t   _y[MenuCurve::POINTS] = {}, _music[MenuCurve::POINTS] = {};      // the curve of the home page and the music below it, 1/16 px
    int       _box = NO_BOX, _scroll = NO_SCROLL;           // _scroll: where the list is going
    bool      _moving = false;
    uint32_t  _tickMs = 0;
    // a finger on the home page
    enum : uint8_t { DRAG_NONE, DRAG_VOLUME, DRAG_MENU, DRAG_TONE };      // + 0..2
    uint8_t   _drag = DRAG_NONE;
    lv_point_t _from = {};
    float     _fromDb = 0.0f, _lastDb = 0.0f;
};

#endif // HAS_DISPLAY
#endif // UI_H

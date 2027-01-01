/**
 * @file menu.h
 * @brief The pages of the TFT menu: which one is open, where the focus is, what the knob or a finger does, and what is to be seen.
 *
 * Knows no pixels, pins or clock. MenuView is a complete copy of what the screen shows; the drawing (ui.*) needs nothing else, so it
 * never waits for a lock and only draws what differs from the picture before.
 *
 * Knob: on the home page it turns the volume, a click goes on to bass, mid and treble, holding it opens the menu. In the menu it moves
 * the focus, a click opens, switches or edits, holding it goes back.
 *
 * Display task only, but overlay().
 */
#ifndef MENU_H
#define MENU_H

#include "display.h"

#ifdef HAS_DISPLAY

#include "../param/preset_manager.h"
#include "menu_curve.h"
#include "menu_params.h"
#include "touch_setup.h"

class AudioCmdQueue;
struct BatteryConfig;

enum class Symbol : uint8_t {
    NONE, BLUETOOTH, BLUETOOTH_ON, BLUETOOTH_OFF, AUX, PRESETS, EFFECTS, PLAY, SETTINGS, SAVE, LIGHT, WIFI, BATTERY, DEVICE,
    QUIETER, LOUDER, DISCONNECT, ADD, REMOVE, RESET, GAIN, BASS, EXCITER, LOUDNESS, DELAY, MIXER, TOUCH, LEVELER, WIDTH, SPECTRUM
};

/** A line of a page, or one of its tiles. */
struct MenuRow {
    static constexpr int THUMB = 33;                        // points of the small curve
    enum Look : uint8_t { VALUE, SWITCH, OPEN, ACTION, READING };

    Look    look;
    Symbol  symbol;
    bool    on;                                             // the switch; a tile: the one in use
    bool    toggle;                                         // OPEN with a switch of its own
    bool    dim;                                            // off, or empty
    bool    sub;                                            // an effect of the sub
    bool    thumb;
    bool    scale;                                          // `at` and `zero` say where the value is between its ends, 0..200
    uint8_t at, zero;
    char    name[MenuParams::MAX_NAME], value[32], unit[8];
    int8_t  curve[THUMB];                                   // dB * 2, thumb only
};

/** The graph above the lines. */
struct MenuPane {
    enum Kind : uint8_t { NONE, FREQUENCY, LEVELS };
    static constexpr int16_t NO_LEVEL = -32768;

    Kind    kind;
    bool    sub, on;
    uint8_t range;                                          // FREQUENCY: dB up and down
    uint8_t curves, dots, bars;
    int16_t db[3][MenuCurve::POINTS];                       // 1/64 dB. FREQUENCY: over the frequency. LEVELS: output at MenuCurve::levelAt()
    struct Dot { uint16_t hz; int16_t db; uint8_t band; bool on, chosen; } dot[MAX_EQ_BANDS];
    int16_t threshold, level;                               // LEVELS, 1/64 dB or NO_LEVEL
    struct Bar { char name[6]; uint16_t db10; } bar[3];     // how much each band is turned down, 0.1 dB
};

struct MenuHome {
    uint8_t active;                                         // what the knob turns: 0 volume, 1 bass, 2 mid, 3 treble
    bool    silent;                                         // volume at its lower end
    float   volume, tone[3], low[3], high[3];               // dB
    uint16_t hz[3];
    int16_t curve[MenuCurve::POINTS];                       // of the tone, 1/64 dB
    int16_t level;                                          // of the music, 1/64 dB
    bool    spectrum;                                       // the music is shown over the frequency:
    int16_t music[MenuCurve::POINTS], loudest;              // 1/64 dB. loudest: of the last seconds, what the page is made for
    uint8_t source;                                         // 0 Bluetooth, 1 AUX, 2 both
    Symbol  sourceSymbol;
    uint32_t rate;                                          // Hz, 0: no clock
    int8_t  battery;                                        // %, -1: none
    bool    charging;
    uint8_t off;                                            // 0..200: how far the power button is on its way
    bool    ending;                                         // switches off now
    char    offText[24];
};

enum class Page : uint8_t { HOME, MENU, PRESETS, EFFECTS, BLOCK, BLUETOOTH, SETTINGS, WIFI, BATTERY, DEVICE, TOUCH };

struct MenuView {
    static constexpr int BACK = -2, SWITCH = -1;            // places of the focus above the lines
    static constexpr size_t MAX_ROWS = GRAPH_MAX_MODULES + 8;

    Page    page;
    uint8_t depth;
    bool    hasSwitch, switchOn, editing, statusGood;
    bool    byKnob;                                         // the last input: the focus is shown, and kept in sight
    int8_t  focus;
    uint8_t rows, tiles;                                    // the first `tiles` rows stand side by side
    uint8_t cross;                                          // Page::TOUCH: which one (TouchSetup::cross())
    bool    crossHeld;
    char    title[MenuParams::MAX_NAME], status[24], note[32], code[112];      // code: text of the QR code
    MenuHome home;
    MenuPane pane;
    MenuRow  row[MAX_ROWS];
};

class Menu {
public:
    static constexpr uint32_t LIVE_MS = 33, ALL_MS = 100, STORE_MS = 3000, TELL_MS = 300, TONE_MS = 8000, NOTE_MS = 1600, TOUCH_MS = 20000;

    /** Lays volume and tone over the preset. false: no memory. */
    bool begin(const DisplayLinks& links, uint32_t now);
    /** While the audio task is parked: volume and tone again, a preset was loaded. */
    void overlay() { applyMainMenuParam(&_mm, *_l.pipeline); }
    static void overlay(void* menu, DspPipeline& pl) { applyMainMenuParam(&static_cast<Menu*>(menu)->_mm, pl); }

    // ── Knob ──
    void turn(int steps, uint32_t now);
    void click(uint32_t now);
    void hold(uint32_t now);

    // ── Finger ──
    void tap(int item, uint32_t now);                       // BACK, SWITCH or a row
    void toggle(int row, uint32_t now);                     // the switch at the end of a row
    void nudge(int steps, uint32_t now);                    // the value that is edited
    void setHome(uint8_t what, float db, uint32_t now);     // 0 volume, 1..3 a tone
    void open(uint32_t now) { hold(now); }                  // from the home page

    /** The panel is one that has to be set up. nullptr: it is not. */
    void setTouch(TouchSetup* setup) { _setup = setup; }
    /** Each reading of such a panel. true: it was for the crosses. The first finger opens their page if they were never touched. */
    bool raw(bool down, int x, int y, uint32_t now);

    /** Every pass of the display task. Returns whether view() was made anew. */
    bool update(uint32_t now, bool appConnected);
    const MenuView& view() const { return *_v; }
    uint8_t light() const { return _light; }                // of the backlight, 0..255

    enum Bluetooth : uint8_t { BT_QUIETER, BT_PLAY, BT_LOUDER, BT_DISCONNECT };
    static void bluetooth(Bluetooth what);                  // display.cpp

private:
    struct Level { Page page; Place at; int8_t focus; };
    struct Line { uint8_t id; MenuEntry entry; };           // what a row stands for: an ID of the menu, a block, or an entry of its page

    Level& top() { return _stack[_depth]; }
    void enter(Page page, Place at = {});
    void back();
    void input(uint32_t now, bool knob);                    // before every one of them: the lines as they are now
    void press(uint32_t now);                               // on what has the focus
    void change(int steps, uint32_t now);
    void openTouch(uint32_t now);
    int  itemCount() const { return _v->rows; }

    // lines
    void build(uint32_t now);                               // all of the page
    void live(uint32_t now);                                // what moves by itself
    MenuRow& line(MenuRow::Look look, const char* name, uint8_t id = 0, Symbol symbol = Symbol::NONE);
    void info(const char* name, const char* unit, const char* format, ...);
    void buildHome();
    void buildEffects();
    void buildBlock();
    void buildPane(Place at);
    void livePane();
    void buildWifi();
    void buildBattery();
    struct Thumb { uint8_t id; bool has; int8_t curve[MenuRow::THUMB]; };
    void makeThumb(Thumb& t, uint8_t id);

    // edits
    template <class F> void onAudio(F f);
    void touched(uint8_t id, uint32_t now);                 // the app is told about this block
    void setSwitch(uint8_t id, bool on, uint32_t now);
    void menuChanged(uint8_t what, uint32_t now);           // 0 volume, 1..3 a tone
    void loadPreset(uint8_t slot, uint32_t now);
    void savePreset(uint8_t slot, uint32_t now);
    void note(const char* text, uint32_t now);
    void serviceStore(uint32_t now);

    DisplayLinks  _l;
    MainMenuParam _mm = {};
    MenuView*  _v = nullptr;                                // these in the PSRAM
    MenuCurve* _curve = nullptr;
    float*     _db = nullptr;
    Thumb*     _thumbs = nullptr;                           // by row of the effects

    Level    _stack[8] = {};
    int      _depth = 0;
    Line     _line[MenuView::MAX_ROWS] = {};
    const MenuParam* _switch = nullptr;                     // what the switch at the top of a band sets
    bool     _editing = false, _byKnob = true, _saving = false, _app = false;
    char     _note[32] = {};
    uint8_t  _active = 0;                                   // MenuHome::active
    uint32_t _activeMs = 0, _turnMs = 0, _builtMs = 0, _liveMs = 0, _noteMs = 0;
    bool     _dirty = true;
    uint8_t  _thumbNext = 0, _focusId = 0;
    uint32_t _order = 0;                                    // getChainOrderVersion() of the list
    float    _level = -96.0f;

    bool     _storeMenu = false, _storeLight = false, _storeBattery = false;      // _storeLight: the page Settings
    uint32_t _storeMs = 0;
    bool     _spectrum = true;
    uint8_t  _light = 255, _stored = 0;                     // _stored: presets that somebody saved, bit by slot
    uint32_t _cells = 0, _mah = 0, _shunt = 0;              // battery settings as they are edited
    enum : uint8_t { TELL_BLOCK = 1, TELL_ALL = 2, TELL_SYSTEM = 4 };
    uint8_t  _tell = 0, _tellId = 0;
    uint32_t _tellMs = 0;
    TouchSetup* _setup = nullptr;
    uint32_t _touchMs = 0;                                  // the last finger on the page with the crosses
};

#endif // HAS_DISPLAY
#endif // MENU_H

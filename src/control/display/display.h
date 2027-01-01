/**
 * @file display.h
 * @brief The TFT of the device: ST7789, 320 x 240, with a knob and a touch panel if there is one. Not on the classic ESP32.
 *
 *   menu.*          pages, focus, edits. Knows no pixels and no pins, so the host tests run all of it
 *   menu_params.*   names, ranges and steps of the parameters; menu_curve.*  curves of the effects
 *   ui.*, ui_draw.* what the menu shows, drawn with LVGL; passes touches on to the menu
 *   spectrum.*      the music over the frequency, for the home page
 *   tft_frame.*     the picture on the panel, so that only what is different is sent, and all of it at once
 *   st7789.*, touch.*, encoder.*   the hardware; touch_setup.*  the crosses of a resistive panel
 *
 * Everything runs on the display task (core 0). The menu changes effects only through the queue of the audio task.
 */
#ifndef DISPLAY_H
#define DISPLAY_H

#include <stdint.h>
#include "config.h"

#if defined(USING_DISPLAY) && !defined(CONFIG_IDF_TARGET_ESP32)
#define HAS_DISPLAY 1
#endif

class DspPipeline;
class PresetManager;
class SettingsManager;
class WiFiManager;
class BatteryMonitor;
class ParamController;

/** What the menu works with. wifi and battery: nullptr if the build has none. */
struct DisplayLinks {
    DspPipeline*     pipeline = nullptr;
    PresetManager*   presets  = nullptr;
    SettingsManager* settings = nullptr;
    ParamController* params   = nullptr;
    WiFiManager*     wifi     = nullptr;
    BatteryMonitor*  battery  = nullptr;
};

#ifdef HAS_DISPLAY
class Display {
public:
    /** In setup(), once the preset is loaded: lays volume and tone of the menu over it, starts the display task. */
    void begin(const DisplayLinks& links);
    /** Any task: another preset was loaded behind its back. */
    void overlay();
    /** Is an app connected? It is then told what the menu changes. */
    void setApp(bool connected) { _app = connected; }
    /** Before the power goes: the backlight fades, returns when it is off. */
    void dark();
    uint32_t stackFree() const;                             // bytes that its task never used
    struct Pace { uint32_t perSecond, us, menuUs, sendUs, maxUs; };
    Pace takePace();                                        // since the last call: pictures, time for one, of it until it is known what to show (with the music) and for sending; longest pass

private:
    static void task(void* self);
    void run();

    DisplayLinks  _links;
    void*         _task = nullptr;
    volatile bool _app = false, _off = false, _lit = false;
    volatile uint32_t _maxUs = 0, _busyUs = 0, _menuUs = 0, _pictures = 0;
    uint32_t _paceMs = 0;
};
#endif

#endif // DISPLAY_H

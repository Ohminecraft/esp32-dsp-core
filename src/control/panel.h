/**
 * @file panel.h
 * @brief Rotary encoder with button and tone potentiometers of a device without a display. The status LED answers.
 *
 * USING_ENCODER    every gesture of the encoder has an action that can be changed (sys.enc_* in the CLI). Volume and tone are those
 *                  of the TFT menu: MM Param Gain and the three bands of Pre EQ, laid over every preset and stored apart from them.
 * USING_TONE_POTS  one potentiometer each for bass, mid and treble; then the encoder does not change the tone.
 * With a TFT (ESP32-S3) both are ignored: the encoder belongs to the menu, which shares only KnobGestures.
 *
 * Runs on the control task. set(), setText(), report() and defaults() also on the other tasks of core 0.
 */
#ifndef PANEL_H
#define PANEL_H

#include <Arduino.h>            // first: config.h and pin_config.h go by the target
#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "pin_config.h"
#include "sys_cmd.h"

#if (defined(USING_ENCODER) || defined(USING_TONE_POTS)) && (!defined(USING_DISPLAY) || defined(CONFIG_IDF_TARGET_ESP32))
#define HAS_PANEL 1
#endif

#include "param/preset_manager.h"

class DspPipeline;
class AudioCmdQueue;
class ParamController;
class UartProtocol;

/** What the user does with the knob. Knows no pins and no clock. */
class KnobGestures {
public:
    enum Gesture : uint8_t { NONE, TURN, PUSH_TURN, CLICK1, CLICK2, CLICK3, HOLD, LONG };
    struct Event { Gesture what; int steps; };
    static constexpr uint32_t BOUNCE_MS = 20, CLICKS_MS = 300, LONG_MS = 5000;

    uint8_t clicks   = 3;       // the most clicks that mean something: more are not waited for
    bool    longHold = true;    // a hold is then only known when the button comes up
    bool    pushTurn = true;    // false: turned by accident while pressed, still a click
    uint16_t holdMs  = 1000;

    /** steps: turned since the last call. */
    Event update(bool pressed, int steps, uint32_t now);

private:
    bool     _down = false, _used = false;      // _used: this press was a hold or a turn already
    uint8_t  _count = 0;
    int      _steps = 0;
    uint32_t _edgeMs = 0, _downMs = 0;
};

/** Potentiometer (linear, between 3.3 V and GND) to 0..100: its ends and its middle are easy to find, noise does not move it. */
class TonePot {
public:
    int8_t update(float mv);
private:
    float  _mv = -1.0f;
    int8_t _at = -1;
};

class Panel {
public:
    static constexpr size_t MAX_TEXT = 48;
    enum Action : uint8_t { ACT_NONE, ACT_TONE, ACT_SOURCE, ACT_PRESET, ACT_MUTE, ACT_WIFI, ACT_AT1, ACT_AT2, ACT_AT3, ACTIONS };
    enum Turn   : uint8_t { TURN_NONE, TURN_VOLUME, TURN_BASS, TURN_MID, TURN_TREBLE, TURN_SUB, TURN_BT_VOLUME, TURN_VOLUME_BOTH, TURNS };

    /** While no audio runs, with the preset loaded. */
    void begin(DspPipeline* pipeline, PresetManager* presets, ParamController* params, AudioCmdQueue* queue);
    void poll(bool app, bool heard);            // control task, each loop. app: one is connected, tell it what changed. heard: the output is running
    bool light(uint8_t rgb[3]) const;           // true: the LED belongs to the panel now

    static void overlay(void* panel, DspPipeline& pl);      // PresetPostApplyFn: volume, tone and sub level of the device
    void forgetSub();                           // the app set the sub level: from now on that of the preset counts again

    bool set(uint8_t key, float value);         // SYS_KEY_ENC_TURN .. SYS_KEY_TONE_DB
    bool setText(uint8_t key, const uint8_t* text, size_t n);       // SYS_TEXT_AT1 .. SYS_TEXT_BT_VOL_DOWN
    void defaults();
    void report(UartProtocol& uart) const;

private:
    enum { SLOT_TURN, SLOT_PUSH_TURN, SLOT_CLICK1, SLOT_CLICK2, SLOT_CLICK3, SLOT_HOLD, SLOT_LONG, SLOTS };
    enum { TEXT_UP = 3, TEXT_DOWN, TEXTS };         // of _at, behind those for the actions
    enum : uint8_t { LAY_VOLUME = 1, LAY_BASS = 2, LAY_MID = 4, LAY_TREBLE = 8, LAY_SUB = 16, LAY_ALL = 31 };
    enum : uint8_t { TELL_TONE = 1, TELL_SUB = 2, TELL_SYSTEM = 4, TELL_ALL = 8 };

    void factory();
    void load();
    void save();
    void assigned();                            // after every change of _action
    void lay(DspPipeline& pl, uint8_t what) const;
    void apply(uint8_t what);                   // through the audio task
    void turn(uint8_t what, int steps);
    void act(uint8_t action, bool heard);
    void nextPreset();
    bool sendAt(int i);                         // false: there is no such command
    void changed(uint8_t tell);
    void blink(uint32_t rgb, uint8_t times);

    DspPipeline*     _pipeline = nullptr;
    PresetManager*   _presets = nullptr;
    ParamController* _params = nullptr;
    AudioCmdQueue*   _queue = nullptr;

    volatile uint8_t _action[SLOTS] = {};
    char          _at[TEXTS][MAX_TEXT + 1] = {};
    MainMenuParam _mm = {};
    volatile float _subDb = 0.0f;
    volatile int8_t _toneDb = SOUND_LEVEL_DB;              // SYS_KEY_TONE_DB
    volatile bool _subSet = false;              // the sub level was set here: it counts for every preset
    bool     _muted = false;

    KnobGestures _knob;
    long     _position = 0;
    uint8_t  _turn = TURN_VOLUME;               // what the knob changes now; other than _action[SLOT_TURN]: chosen with ACT_TONE, for a while
    uint32_t _turnMs = 0;
    int      _btSteps = 0;                      // of the Bluetooth volume that were not sent yet, down < 0
    uint32_t _btMs = 0;
    TonePot  _pot[3];
    uint8_t  _nextPot = 0;
    uint32_t _potMs = 0;

    uint8_t  _tell = 0;
    volatile bool _storeMenu = false, _storeOwn = false;
    uint32_t _changedMs = 0;
    uint32_t _rgb = 0, _blinkMs = 0;
    uint8_t  _blinks = 0;
};

extern Panel g_panel;

#endif // PANEL_H

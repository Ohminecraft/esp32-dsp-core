/**
 * @file system_control.h
 * @brief Runtime system settings (mute, dual core, output guard, WiFi) and the mute pin.
 *
 * Defaults come from config.h; a setting changed from the CLI is stored in NVS (namespace "sys")
 * and wins over the default from then on. `sys defaults` forgets the stored values.
 * Define any of these in config.h to change a default:
 *   SYS_DEFAULT_MUTE_SOURCE (1)    0 off, 1 clock absent, 2 input level
 *   SYS_DEFAULT_MUTE_DB     (-70)  dBFS peak
 *   SYS_DEFAULT_MUTE_MS     (3000)
 *   SYS_DEFAULT_RATE_MUTE_MS (3000) after a sample-rate change, 100..60000
 *   SYS_DEFAULT_DUAL_CORE   (1)
 *   output guard: on when USING_OUTPUT_GUARD is defined; WiFi: SET_WIFI_ON_AS_DEFAULT
 * Pins: MUTE_PIN in pin_config.h (-1 or not defined = no mute pin), MUTE_PIN_LOGIC = level that mutes.
 *
 * With USE_MASTER_MODE there is no "clock absent", so source 1 works on the input level.
 *
 * Threads: feedLevel() and dualCore() are for the audio task; everything else is for control tasks.
 */
#ifndef SYSTEM_CONTROL_H
#define SYSTEM_CONTROL_H

#include <stddef.h>
#include <stdint.h>

class UartProtocol;
class SettingsManager;
class DspPipeline;

class SystemControl {
public:
    void muteEarly();                                       // first thing in setup(): pin to "muted"
    void begin(DspPipeline* pipeline, SettingsManager* settings);
    uint32_t readPowerOnMs();           // how long to hold the button to switch on; may be called before begin()
    void setStartInfo(uint8_t resetReason, uint8_t lastOff) { _resetReason = resetReason; _lastOff = lastOff; }   // for the CLI

    // ── audio task ─────────────────────────────────────────────────────────
    void feedLevel(const float* samples, size_t total);     // raw input block, before the DSP
    void feedAux(const float* samples, size_t total);       // block of the second input
    bool dualCore() const { return _dualCore; }
    bool holding() const;               // holdMute() in progress: the output stays digitally silent too, and fades in after it

    // ── mute ───────────────────────────────────────────────────────────────
    void setClock(bool present);        // false while there is no clock or the pipeline is being rebuilt
    void holdMute(uint32_t ms);         // muted for this long from now (never shortens a hold in progress)
    void rateChanged();                 // audio is about to run at a new sample rate: hold for rate_mute_ms
    void shutdownMute();                // muted for good (power off / reboot)
    void updateMute();                  // drive the pin; call often

    // ── power off by itself ────────────────────────────────────────────────
    uint8_t autoOff();                  // SoftLatch::OffReason once there was no music or no clock for auto_off_min, else 0; call often
    uint32_t powerOffMs() const { return _powerOffMs; }     // how long to hold the button to switch off

    // ── sounds ─────────────────────────────────────────────────────────────
    void  setSoundsAvailable() { _sounds = true; }
    float soundDb(uint8_t slot) const { return _soundDb[slot]; }        // SoundSlot
    void  needLevel(bool on) { _levelNeeded = on; }         // musicPlaying() is used
    bool  musicPlaying() const;         // the input was above mute_db within the last second

    // ── CLI ────────────────────────────────────────────────────────────────
    bool set(uint8_t key, float value);                     // false: unknown key or value not usable
    void report(UartProtocol& uart);
    void setDualCoreAvailable(bool available) { _dualAvail = available; }

    // ── requests for main.cpp (true once, about 300 ms after the command so its reply gets out) ──
    bool takeWifiRequest();
    bool takeRebootRequest();

private:
    void loadDefaults();
    void load();
    void save();
    void applyLevels();
    uint8_t effectiveSource() const;

    DspPipeline*     _pipeline = nullptr;
    SettingsManager* _settings = nullptr;

    uint16_t _setMask = 0;                                  // which settings the user stored
    uint8_t  _muteSource = 1;
    float    _muteDb = -70.0f;
    uint32_t _muteMs = 3000;
    uint16_t _rateMuteMs = 3000;
    volatile bool _dualCore = true;
    bool     _guard = false;
    bool     _dualAvail = false;

    // power button, automatic off and sounds, a record of their own
    void loadPower();
    void savePower();
    uint8_t  _powerSet = 0;                                 // which of them the user stored
    uint16_t _powerOnMs = 1000, _powerOffMs = 5000;
    volatile uint16_t _autoOffMin = 0;
    bool     _sounds = false;
    volatile int8_t _soundDb[4] = { -10, -10, -10, -10 };
    volatile bool   _levelNeeded = false;
    volatile uint32_t _idleSinceMs = 0;                     // music or a new clock was last seen then
    bool     _idleClock = false;
    uint8_t  _skipped = 0;                                  // audio task

    // level detector: each variable has one writer
    volatile float    _thresholdLin = 0.0f;
    volatile uint32_t _lastLoudMs = 0;                      // audio task
    volatile bool     _haveSignal = false;                  // audio task
    volatile float    _peakHold = 0.0f;                     // audio task
    uint32_t          _peakHoldMs = 0;                      // audio task
    volatile float    _auxHold = 0.0f;                      // audio task
    uint32_t          _auxHoldMs = 0;                       // audio task
    volatile bool     _mutedByLevel = true;                 // control tasks
    volatile uint32_t _meterUntilMs = 0;                    // measure for the CLI even with another source
    volatile bool     _metering = false;

    volatile bool     _hold = false;                        // holdMute() in progress until _holdUntilMs
    volatile uint32_t _holdUntilMs = 0;
    volatile bool _clock = false;
    volatile bool _started = false;                         // the audio ran at least once
    volatile bool _shutdown = false;
    uint8_t  _resetReason = 0, _lastOff = 0;
    volatile int32_t _firstClockMs = -1;
    volatile int8_t _pinMuted = -1;                         // -1 = never written

    volatile bool     _wifiPending = false, _rebootPending = false;
    volatile uint32_t _wifiAtMs = 0, _rebootAtMs = 0;
};

extern SystemControl g_system;

#endif // SYSTEM_CONTROL_H

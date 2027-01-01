/**
 * @file limiter.h
 * @brief True-peak limiter with lookahead: nothing leaves it above the ceiling
 *
 * The only effect that may sit behind Post Gain or Sub Gain (see dsp_graph.h).
 *
 * With a battery monitor it also spares a weak battery: setBattery() says how weak it is, and each Limiter lowers its ceiling by
 * that part of its own setBatteryCut().
 */

#ifndef LIMITER_H
#define LIMITER_H

#include "dsp_module.h"
#include "../utils/psram.h"

class Limiter : public DspModule {
    friend struct BlockParams;
public:
    ~Limiter() override { PSRAM_FREE(_ring); }

    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;       // numSamples: a multiple of 4
    void reset() override;

    const char* getName() const override { return "Limiter"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_LIMITER;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }
    int         latencySamples() const override { return _ring ? _delay : 0; }

    /** Largest true peak that comes out, -24 to 0 dBTP. */
    void  setCeiling(float db);
    float getCeiling() const { return _ceilingDb; }
    /** Time constant of the gain on its way back, 10 to 2000 ms. */
    void  setRelease(float ms);
    float getRelease() const { return _releaseMs; }
    /** Time the gain has to come down before a peak, 0.5 to 5 ms. Starts the delay line again. */
    void  setLookahead(float ms);
    float getLookahead() const { return _lookaheadMs; }
    /** How much lower the ceiling is with an empty battery, 0 to 24 dB. */
    void  setBatteryCut(float db);
    float getBatteryCut() const { return _batteryDb; }
    /** For all of them, from any task: 0 = the battery is good, 1 = empty (BatteryMonitor::onLimit()). */
    static void setBattery(float part);

    /** For the meter: true peak that came in with the last block, and the lowest gain in it. dB */
    float getLevelDb() const;
    float getGainDb() const;

private:
    static const int GROUP = 4;                 // the gain is calculated once for so many samples, and drawn as a line between
    static const int TAPS  = 12;                // of the interpolation, 6 samples to each side
    static const int RING  = 512;               // frames: 5 ms at 96 kHz, the interpolation, and a group
    static const int HOLD  = 128;               // groups

    uint8_t  _moduleId    = 0;
    float    _ceilingDb   = -1.0f;
    float    _releaseMs   = 100.0f;
    float    _lookaheadMs = 2.0f;

    float    _ceiling = 1.0f;                   // linear
    float    _batteryDb = 0.0f, _batteryPart = 0.0f;    // in dB, and what it takes off the ceiling as a part of it
    float    _cut     = 1.0f;                   // factor for the ceiling now: glides
    static volatile float s_battery;
    float    _back    = 0.0f;                   // part of the way back to go in one group
    int      _boxA = 1, _boxB = 1;              // groups the two averages go over
    int      _delay = 0;                        // samples

    float*   _ring = nullptr;                   // PSRAM: RING stereo frames
    int      _write = 0;
    float    _past[2][TAPS - 1] = {};           // last samples of each channel

    // Lowest gain of the last _boxA + _boxB groups: candidates in ascending order, the oldest at _first
    float    _low[HOLD];
    uint16_t _lowAt[HOLD];
    int      _first = 0, _count = 0;
    uint16_t _group = 0;                        // number of the group, runs on

    float    _env = 1.0f;                       // that gain with the release
    uint32_t _a[HOLD / 2], _b[HOLD / 2];        // what the averages go over. Whole numbers: their sums stay exact for ever
    uint32_t _sumA = 0, _sumB = 0;
    int      _atA = 0, _atB = 0;
    float    _gain = 1.0f;                      // at the end of the last group

    float    _peak = 0.0f, _lowest = 1.0f;      // meter

    float groupGain(float wanted);
};

#endif // LIMITER_H

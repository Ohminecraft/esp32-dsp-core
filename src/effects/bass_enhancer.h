/**
 * @file bass_enhancer.h
 * @brief Bass Enhancer: more and denser bass on small speakers. ESP32 Float32
 *
 * For a speaker that is weak below its cut-off frequency. The sound is split there, and the bass goes two ways:
 *
 *   in --+-- high part ------------------------------------------------------------> x wHigh ----------------+--> out
 *        +-- bass --+-- HP1(high) --[direct] HP2 ----------------------------------> x wBass ----------------+
 *                   +-- HP1(low) --+-----------------------> x (1 - c) --+                                   |
 *                                  +-- LP1² -- x n -- ( )² -- HP1(low) --+-- x c --+-- x raise -- LP1²(high) -- HP2 -- guard
 *
 *   low, high: the corners of what is raised. c: harmonic content. Every channel has its own path; only raise and the guard are
 *   common, so that the image does not move.
 *
 * - Crossover: Butterworth of 3rd order, made of two all-passes whose sum and difference are its two outputs.
 * - Raise: the bass gets up to 5 x (1 + low/high)², +16 dB around the corners. Full up to a level that the strength moves, 1.27 dB
 *   for each step; above that half a dB less for each dB more, so it stays audible at low volume and spares the speaker at high.
 * - Harmonics: the bass is brought to the same level first (n = 1/sqrt(level), quick when it gets louder, slow when quieter) and
 *   squared. The square of a sine is its 2nd harmonic and DC, and its level follows the sine again. It takes the place of the note
 *   itself, by c: the ear completes the low note from its harmonic, and the speaker does not have to play it.
 * - What the speaker cannot play is taken away: HP2 is a high-pass of 2nd order at the lower corner with a zero at 0.35 of it, and
 *   the direct way begins at the upper corner. So with strength 0 there is less bass than without the block.
 * - Nothing is raised below the gate, -90 dBFS on average: noise of a pause stays as it is, and the first note after it comes in
 *   softly. Down to there a quiet bass gets as much as a louder one.
 * - Lookahead: both parts wait in a delay line behind the crossover while the level is taken in front of it, and the raise and the
 *   levelling come down within that time instead of about 100 ms. Without it the first note after a quiet passage is as raised as
 *   the quiet one was: up to 20 dB too loud. 0 = off, sample by sample as it was before there was one.
 * - The gate, that maximum of 5 x and a few more are hidden parameters (dsp_blocks.h). The numbers here are the usual ones.
 *
 * Its own code and structure. Compare: DynamicBass raises everything below a corner in three zones and adds no harmonics.
 */

#pragma once

#include "dsp_module.h"
#include "helper/biquad.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"
#include "../utils/psram.h"

class BassEnhancer : public DspModule {
    friend struct BlockParams;

public:
    ~BassEnhancer() override { PSRAM_FREE(_ring); }

    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName()     const override { return "BassEnhancer"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_BASS_ENHANCER;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    void setStrength (int32_t percent);     // 0..100: up to which level the bass is raised in full, 100 = always
    void setLowPass  (int32_t hz);          // 40..400: upper corner of what is raised
    void setHighPass (int32_t hz);          // 20..200: lower corner
    void setHarmonics(int32_t percent);     // 0..100: 0 = the bass itself, 100 = only its 2nd harmonic
    void setCrossover(int32_t hz);          // 40..500: cut-off frequency of the speaker
    void setBalance  (int32_t percent);     // 50 = both parts as they are, 0 = only the high part, 100 = only the bass, twice as loud
    void setLookahead(float ms);            // 0 = off, up to 5
    float getLookahead() const { return _lookaheadMs; }

    int32_t getStrength()  const { return _strength; }
    int32_t getLowPass()   const { return _lowPassHz; }
    int32_t getHighPass()  const { return _highPassHz; }
    int32_t getHarmonics() const { return _harmonics; }
    int32_t getCrossover() const { return _xoverHz; }
    int32_t getBalance()   const { return _balance; }
    int     latencySamples() const override { return _late; }
    float   getLevelDb()   const;                           // peak of the bass, the louder channel
    float   getBoostDb()   const;                           // what raising adds in the middle between the corners

    bool    hasFilters() const override { return true; }

protected:
    void    useFilterForm() override;

private:
    static constexpr int   CHUNK       = 16;        // frames between two values of level and gains, straight lines between them
    static constexpr int   LATE_MAX    = 480;       // frames: 5 ms at 96 kHz
    static constexpr float HARM_GAIN   = 43.0f;     // the square as loud as the bass at the corners
    static constexpr float FALL        = 1.035f;    // of n in a second, x lower corner x (level x n² - 1)
    static constexpr float RISE        = 236.0f;    // of n in a second, / lower corner
    static constexpr float METER_MS    = 150.0f;

    void design();
    void targets();

    uint8_t _moduleId = 0;

    // Parameters
    int32_t _strength = 50, _lowPassHz = 100, _highPassHz = 100, _harmonics = 100, _xoverHz = 200, _balance = 50;
    float   _lookaheadMs = 0.0f;
    float   _gateDb = -90.0f, _startMs = 40.0f;     // average of the bass below which nothing is raised, and how fast it comes back
    float   _maxRaiseDb = 14.0f;                    // x (1 + low/high)²
    float   _harmDb = 0.0f;
    float   _risePercent = 100.0f, _fallPercent = 100.0f;   // speed of the levelling
    float   _guardMs = 40.0f, _ceilingDb = 0.0f;    // the guard: release, and the level that raising never takes the sum above
    float   _averageMs = 500.0f, _raiseMs = 21.0f, _changeMs = 10.0f;       // average for the gate, way of the raise, of the gains after a change
    float   _knee  = 1930.0f;                       // / lower corner: from this n on (-54 dBFS at 87 Hz) FALL and RISE in proportion to n
    float   _floor = 0.125f;                        // of HP2, far below its corner

    // Filters. Those of 1st order are written out in process(): coefficients here, states below
    Biquad _split, _directHp, _raisedHp;
    float  _splitCoef = 0.0f, _lowCoef = 0.0f, _halfCoef = 0.0f, _highCoef = 0.0f;      // crossover, lower corner, half of it, upper corner
    struct Channel {
        float split;                                // all-pass of 1st order
        float direct;                               // low-passes; their high-pass is input - state
        float band, even1, even2, square;
        float up1, up2;
        float n;                                    // levelling: 1 / sqrt(level)
    } _ch[2] = {};

    // Targets, and where the gains are now
    float _toBass = 1.0f, _toHigh = 1.0f, _toNote = 0.0f, _toEven = HARM_GAIN;
    float _bass = 1.0f,   _high = 1.0f,   _note = 0.0f,   _even = HARM_GAIN;    // note, even: of the bass itself and of its square
    float _ceiling = HEADROOM_CEIL, _silence = 0.0f, _maxN = 1.0f;              // _maxN: a level below _silence counts as that
    float _maxRaise = 0.0f, _reach = 0.0f, _perKnee = 0.0f, _riseStep = 0.0f, _fallStep = 0.0f;       // _perKnee: 1 / the n of _knee
    float _shareRe = 0.0f, _shareIm = 0.0f;         // raised against direct way in the middle between the corners, without the gain
    float _raise = 0.0f;
    float _awake = 0.0f, _average = 0.0f;           // 0..1, and what decides it
    float _guard = 1.0f;
    float _peak  = 0.0f;

    // Lookahead
    float* _ring = nullptr;                         // PSRAM, _late x both parts of both channels
    int   _late = 0, _at = 0;                       // frames
    float _far = 1.0f;                              // n x sqrt(level) that a steady bass never reaches: beyond it n comes down at once

    // Coefficients. All but the one of the guard are for one step per CHUNK
    float _averageCoef = 0.0f, _startCoef = 0.0f, _raiseCoef = 0.0f, _yieldCoef = 0.0f, _changeCoef = 0.0f, _guardCoef = 0.0f, _meterCoef = 0.0f;
};

/**
 * @file compander.h
 * @brief Compander (Compressor/Expander) — dynamic range processor
 *
 * The gain follows a curve over the level: up to five points (level, gain there), straight lines between them, and a ratio
 * for what is below the lowest and above the highest one. So one block can be gate, expander, compressor and limiter at
 * once. Every point can have a knee, a level range in which the curve is rounded.
 *
 *   level: peak with attack and release, or "RMS"  ->  curve  ->  attack and release of the gain (0 = off)  ->  make-up gain
 *   ->  on the signal, which waits for it with lookahead
 *
 * "RMS" is the average magnitude of both channels over the average time, as such a level is often made: a sine reads 3.9 dB
 * below its peak, 0.9 dB less than its true RMS value. The gain is calculated every 8 samples; with RMS or with an attack and
 * release of its own it goes in straight lines in between.
 *
 * All of this is the classic way to measure the level. The other one (hidden parameter `measure`) takes the peak itself (see
 * PeakHold) or the true RMS value, the mean power of both channels, calculates in dB without the usual 0.05 dB of error, and
 * the gain always goes in straight lines.
 */

#ifndef COMPANDER_H
#define COMPANDER_H

#include "dsp_module.h"
#include "../utils/fixed_math.h"
#include "../utils/psram.h"
#include "../utils/dynamics_processor.h"

static constexpr int COMP_KNEES = 5;            // points of the curve, the first one is always on

struct CompanderKnee {
    uint8_t enabled = 0;
    float   level   = -40.0f;                   // dB
    float   gain    = 0.0f;                     // of the curve at this level, dB
    float   width   = 0.0f;                     // of the knee, dB. 0 = a corner
};

class Compander : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend struct MenuTable;
    friend class MenuCurve;
    friend struct BlockParams;
public:
    ~Compander() override { PSRAM_FREE(_laDelayBuf); }
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Compander"; }
    uint8_t getModuleId() const override { return _moduleId; }
    void    setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_COMPANDER;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    // ---- Parameter API ----
    void setThreshold(float db);                // level of point 0
    /** The points can be in any order. Point 0 is always on. */
    void setKnee(int i, const CompanderKnee& k);
    void setKnee(int i, bool on, float level, float gain, float width) { setKnee(i, { (uint8_t)on, level, gain, width }); }
    const CompanderKnee& getKnee(int i) const { return _knees[i]; }
    void setRatioBelow(int32_t ratio_q88);      // below the lowest point; x100, less than 100 expands
    void setRatioAbove(int32_t ratio_q88);      // above the highest one, at least 100
    void setRms(bool on);                       // level: false = peak with attack and release, true = average magnitude over the average time
    void setAttackTime(float ms);
    void setReleaseTime(float ms);
    void setAverageTime(float ms);
    void setGainAttack(float ms);               // of the gain, 0 = off
    void setGainRelease(float ms);
    void setMakeup(float db);
    void setPregain(int32_t gain_q412);
    // Lookahead: delay signal by N ms so gain is ready before transient arrives.
    // 0.0 = disabled (no latency). Typical: 3–8 ms.
    // Changing this value calls reset() internally to flush the delay buffer.
    void setLookahead(float ms);
    int  latencySamples() const override { return _laDelayBuf ? _lookaheadSamples : 0; }
    bool  isRms() const         { return _rms; }
    float getRatioBelow() const { return (float)_ratioBelowQ88 / 100.0f; }
    float getRatioAbove() const { return (float)_ratioAboveQ88 / 100.0f; }

    /** Gain of the curve at a level, dB, without the make-up gain. */
    float gainAt(float levelDb) const { return curve(levelDb); }
    /** For a change while it plays: gainNow() before it and glideFrom() after it, then the gain glides instead of jumping. */
    float gainNow() const;
    void  glideFrom(float gainDb) { _glideDb += gainDb - gainNow(); }

    // ---- Runtime state getters (for live meter) ----
    float getEnvLinear() const { return _state.envelope; }      // 0..1 linear
    float getGainDb()    const {                                // without the make-up gain
        // gainLinear → dB: log2 approximation không dùng powf
        float g = _state.gainLinear;
        return (g > 0.0f) ? (20.0f * log10f(g)) - _makeupDb : -96.0f;
    }

private:
    uint8_t _moduleId = MODULE_ID_COMPANDER;
    // ── Raw parameter storage (written by setters) ──
    int32_t _ratioBelowQ88;
    int32_t _ratioAboveQ88;
    float   _attackMs;
    float   _releaseMs;
    int32_t _pregainQ412;
    bool    _rms;
    float   _averageMs;
    float   _gainAttackMs;
    float   _gainReleaseMs;
    float   _makeupDb;
    CompanderKnee _knees[COMP_KNEES];
    float   _maxGainDb = 36.0f, _maxCutDb = 96.0f;      // hidden (dsp_blocks.h): limits of the curve
    float   _glideMs   = 20.0f;
    float   _measure   = 0.0f;                          // 0 = classic, 1 = exact
    float   _holdMs    = 25.0f;                         // exact: PeakHold

    // ── Cached computed values (recalculated by recalcCoeffs) ──
    // The curve: points from low to high, section i is below point i and the last one above all of them
    int   _points;
    float _level[COMP_KNEES];
    float _gain[COMP_KNEES];
    float _half[COMP_KNEES];        // half the width of the knee, never beyond the middle to the next point
    float _bend[COMP_KNEES];        // what the knee adds: _bend * (_half - distance)^2
    float _slope[COMP_KNEES + 1];   // 1 - 1/ratio of the section
    float _pregain;         // linear pregain
    float _attackCoeff;     // envelope attack coefficient
    float _releaseCoeff;    // envelope release coefficient, both are the average time with RMS
    float _gainAttackCoeff, _gainReleaseCoeff;
    float _glideCoeff;
    float _fall, _averageCoeff;     // exact: what is left of the peak after a sample, and the average time in steps of 8 samples
    int   _hold;

    // ── Run-time state ──
    EnvelopeState _state;
    float _sum = 0.0f;              // exact RMS: power of the samples since the last step
    float _smoothDb = 0.0f;         // gain after its attack and release
    float _glideDb  = 0.0f;         // what is left of a change, see glideFrom()
    float _applied  = 1.0f;         // gain that the signal gets, and its change from sample to sample while it glides
    float _appliedStep = 0.0f;

    // ── Lookahead delay buffer ──────────────────────────────────────────────
    // Allocated in PSRAM via PSRAM_MALLOC to avoid DRAM overflow (~7.7 KB).
    // _lookaheadSamples = 0 → disabled, no latency, path giống cũ.
    static constexpr int COMP_LOOKAHEAD_MAX = 960; // 10ms @ 96kHz
    float   _lookaheadMs      = 0.0f;
    int     _lookaheadSamples = 0;
    int     _laWriteIdx       = 0;
    float*  _laDelayBuf       = nullptr; // PSRAM: (COMP_LOOKAHEAD_MAX+1)*2 floats

    // Block work buffer: detector peak first, then the gain to apply (member, not on the stack)
    static constexpr int BLK = 32;
    float _blk[BLK];

    void recalcCoeffs();
    bool exact() const { return _measure >= 0.5f; }
    __attribute__((always_inline)) inline float curve(float levelDb) const {
        int j = 0;                                              // section
        while (j < _points && levelDb > _level[j]) j++;
        const int p = j ? j - 1 : 0;
        float g = (_level[p] - levelDb) * _slope[j] + _gain[p];
        if (j) {
            const float in = _half[j - 1] - (levelDb - _level[j - 1]);
            if (in > 0.0f) g += _bend[j - 1] * in * in;
        }
        if (j < _points) {
            const float in = _half[j] - (_level[j] - levelDb);
            if (in > 0.0f) g += _bend[j] * in * in;
        }
        if (g >  _maxGainDb) g =  _maxGainDb;
        if (g < -_maxCutDb)  g = -_maxCutDb;
        return g;
    }
    __attribute__((always_inline)) inline float levelDb(float envelope) const {
        if (envelope < 1.58e-5f) envelope = 1.58e-5f;
        return exact() ? exact_linear_to_db(envelope) : fast_linear_to_db(envelope);
    }
};

#endif // COMPANDER_H
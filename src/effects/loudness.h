/**
 * @file loudness.h
 * @brief Loudness: a loudness meter (LUFS), and the bass and treble that the ear misses at low volume
 *
 * - Meter: ITU-R BS.1770. K-weighting, then the power of both channels: momentary over 400 ms, short-term over 3 s, integrated since
 *   the last reset with the gates at -70 LUFS and 10 LU below the average (EBU Tech 3341). The gates work on classes of 1 dB.
 * - Compensation: the ear hears low and high tones less the quieter it is. ISO 226 says how much. What is added is the difference
 *   between its curve for the level now and the one for the level the music was mixed at:
 *       out = in + a(d) LP(27.5 Hz) + b(d) LP(133 Hz) + c(d) HP2(9 kHz)
 *   d: how many phon it is quieter. The filters stay as they are and only the gains move. They were fitted to ISO 226:2003 for 5 to
 *   40 phon: within 0.7 dB up to 1 kHz and 1.2 dB up to 12.5 kHz at 30 phon. The curve hardly depends on the reference (0.3 dB).
 * - The level now is the average of the power over 2 s: up fast, down slowly. It stands still in a pause.
 *
 * Compare: ISF switches between curves drawn by hand; it is free in their form and does not know a standard.
 */

#ifndef LOUDNESS_H
#define LOUDNESS_H

#include "dsp_module.h"
#include "helper/biquad.h"

class Loudness : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Loudness"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_LOUDNESS;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    void setStrength (int32_t percent);         // 0..100, 0 = only a meter
    void setFullScale(float db);                // 70..120: how loud 0 LUFS is where one listens, dB SPL
    void setReference(float phon);              // 60..90: the level at which nothing is added
    void setMaxBoost (float db);                // 0..20: at 20 Hz, where it is the most
    int32_t getStrength()  const { return _strength; }
    float   getFullScale() const { return _fullScale; }
    float   getReference() const { return _reference; }
    float   getMaxBoost()  const { return _maxBoost; }

    float getMomentary()  const { return lufs(_momentary); }       // LUFS, -96 = nothing
    float getShortTerm()  const { return lufs(_shortTerm); }
    float getIntegrated() const { return lufs(_integrated); }
    float getBoostDb()    const { return _quieter * DB_PER_PHON; }  // at 20 Hz

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    static constexpr float DB_PER_PHON = 0.524f;        // of the curve at 20 Hz
    static constexpr float OFFSET      = -0.648f;       // -0.691 of BS.1770, and 0.043 that its high-pass has above 1
    static constexpr int   LAST = 30, BINS = 80;        // steps of 100 ms for the short-term value, classes from -70 LUFS

    static float lufs(float power);
    void design();
    void tick();

    uint8_t _moduleId  = 0;
    int32_t _strength  = 100;
    float   _fullScale = 100.0f, _reference = 80.0f, _maxBoost = 12.0f;
    float   _averageMs = 2000.0f, _gateDb = -70.0f;     // hidden (dsp_blocks.h)

    Biquad _shelf, _rumble, _treble;                    // K-weighting: the first two
    float  _lowCoef = 0.0f, _midCoef = 0.0f, _guardCoef = 0.0f;
    float  _low[2] = {}, _mid[2] = {};
    float  _gain[3] = {};
    float  _guard = 1.0f;

    float  _power   = 0.0f;                             // average, for the compensation
    float  _quieter = 0.0f;                             // phon

    // Meter
    int    _step = 4800, _filled = 0;                   // frames in 100 ms
    float  _sum  = 0.0f;
    float  _last[LAST] = {};
    int    _at = 0, _have = 0;
    float  _binPower[BINS] = {};
    uint32_t _binCount[BINS] = {};
    float  _momentary = 0.0f, _shortTerm = 0.0f, _integrated = 0.0f;
};

#endif // LOUDNESS_H

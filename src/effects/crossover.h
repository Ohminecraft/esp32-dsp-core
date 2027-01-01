/**
 * @file crossover.h
 * @brief One side of a Linkwitz-Riley crossover: the low-pass for the sub or the high-pass for the speakers
 *
 * Two blocks with the same frequency and slope, one in each path, add up to the level that went in, in phase with each other.
 * The filters are bands of an EQ: a Butterworth filter of 2nd or 4th order, twice.
 *
 * Another type or slope, or a frequency far away, would click or make the bass swell. Those are designed into a second EQ. The
 * block fades out, changes over and fades in again, one block of samples each. Small steps of the frequency go on as they are.
 * The Q of the filters are hidden parameters: with others the two sides do not add up any more.
 */

#ifndef CROSSOVER_H
#define CROSSOVER_H

#include "dsp_module.h"
#include "eq.h"

class Crossover : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Crossover"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_CROSSOVER;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    void setType(int32_t type);                 // 0 low-pass, 1 high-pass
    void setSlope(int32_t slope);               // 0: 24 dB per octave (LR4), 1: 48 (LR8)
    void setFreq(int32_t hz);                   // 20 to 20000: both sides 6 dB down
    int32_t getType()  const { return _type; }
    int32_t getSlope() const { return _slope; }
    int32_t getFreq()  const { return _freq; }

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override { for (ParametricEQ& e : _eq) e.setFilterForm(_filterForm); }

private:
    uint8_t _moduleId = 0;
    int32_t _type = 0, _slope = 0, _freq = 80;
    float   _q4 = 0.70711f, _q8a = 0.54120f, _q8b = 1.30656f;       // hidden (dsp_blocks.h): Q of the bands, LR4 and LR8
    ParametricEQ _eq[2];
    int     _used   = 0;                        // the EQ that plays
    int32_t _usedHz = 80;                       // and its frequency
    bool    _change = false;                    // the other one is ready to take over
    bool    _fadeIn = false, _plays = false;    // _plays: something went through since the last reset

    void set(int32_t& value, int32_t to);
    void design(ParametricEQ& eq);
    void changeQ();                             // after one of them was changed
    float bandQ(int i) const { return _slope ? (i & 1 ? _q8b : _q8a) : i < 2 ? _q4 : 0.0f; }        // 0: not used
    static int16_t wire(float q) { return (int16_t)(q * 1024.0f + 0.5f); }
};

#endif // CROSSOVER_H

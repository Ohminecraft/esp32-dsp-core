/**
 * @file crossover.h
 * @brief One side of a Linkwitz-Riley crossover: the low-pass for the sub or the high-pass for the speakers
 *
 * Two blocks with the same frequency and slope, one in each path, add up to the level that went in, in phase with each other.
 * The filters are bands of an EQ: a Butterworth filter of 2nd or 4th order, twice.
 *
 * Another type or slope, or a frequency far away, would click or make the bass swell. Those are designed into a second EQ. The
 * block fades out, changes over and fades in again, one block of samples each. Small steps of the frequency go on as they are.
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
    ParametricEQ _eq[2];
    int     _used   = 0;                        // the EQ that plays
    int32_t _usedHz = 80;                       // and its frequency
    bool    _change = false;                    // the other one is ready to take over
    bool    _fadeIn = false, _plays = false;    // _plays: something went through since the last reset

    void set(int32_t& value, int32_t to);
    void design(ParametricEQ& eq);
};

#endif // CROSSOVER_H

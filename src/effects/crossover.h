/**
 * @file crossover.h
 * @brief Crossover with two or three ways: one input and an output for each band, every edge of a band with a filter of its own
 *
 *   2 ways   low: low-pass at edge 0                          high: high-pass at edge 1
 *   3 ways   low: low-pass at edge 0    mid: high-pass at edge 1, low-pass at edge 2    high: high-pass at edge 3
 *
 * Edges 0 and 1 are one point, 2 and 3 the other. With `link` both edges of a point have the same frequency and filter; then
 * Linkwitz-Riley bands add up to the level that went in. With three ways that needs more than the filters above: the low band
 * gets the phase that the upper point gives the other two (all-pass), and the high band goes through the high-pass of the lower
 * point as well. The two sides of a filter with 12 dB per octave are 180 degrees apart, so one band has to be inverted.
 *
 * In the effect graph each output is a step of its own (GraphStep::pin), so each band is a DspModule: part(). The bands have
 * filters of their own and can run on different cores.
 *
 * Another filter, or a frequency far away, would click or make the bass swell. Those are designed into a second set of filters. The
 * band fades out, changes over and fades in again, one block of samples each. Small steps of a frequency go on as they are.
 */

#ifndef CROSSOVER_H
#define CROSSOVER_H

#include "dsp_module.h"
#include "helper/biquad.h"

// Outputs, as in GraphWire::out. Part of presets and of the protocol.
enum : uint8_t { XOVER_LOW = 0, XOVER_MID, XOVER_HIGH, XOVER_BANDS };
static_assert(XOVER_BANDS == GRAPH_MAX_OUTPUTS, "one output for each band");

/** What an edge can have. Stored in presets: append only. */
enum XoverFilter : uint8_t {
    XOVER_LR12 = 0, XOVER_LR24, XOVER_LR48,         // Linkwitz-Riley, 6 dB down at the frequency
    XOVER_BW12, XOVER_BW18, XOVER_BW24,             // Butterworth, 3 dB down
    XOVER_BESSEL12, XOVER_BESSEL24,                 // 3 dB down
    XOVER_FILTERS
};
static const int XOVER_EDGES = 4;

class Crossover;

/** One output of a crossover. */
class CrossoverBand : public DspModule {
public:
    struct Section { uint8_t kind; float hz, q; };
    enum : uint8_t { LOW_PASS, HIGH_PASS, LOW_PASS1, HIGH_PASS1, ALL_PASS, ALL_PASS1 };       // 1: of first order
    static const int MAX_SECTIONS = 8;

    CrossoverBand(const Crossover& owner, uint8_t band) : _owner(owner), _number(band) { enable(); }

    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;
    const char* getName() const override;
    uint8_t     getModuleId() const override;

    /** What the band is from now on. gain: 0 = silent. */
    void set(const Section* s, uint8_t n, float gain);
    void designAgain();                             // the same filters in the form of the block

private:
    struct Set { uint8_t n = 0; Section s[MAX_SECTIONS]; Biquad f[MAX_SECTIONS]; };
    const Crossover& _owner;
    const uint8_t    _number;
    Set     _set[2];
    uint8_t _used   = 0;                            // the set that plays
    bool    _change = false;                        // the other one is ready to take over
    bool    _plays  = false;                        // something went through since the last reset
    float   _gain = 0.0f, _now = 0.0f;              // wanted, and what the last block ended with

    void design(Set& to);
};

class Crossover : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict, size_t) override {}                     // the pipeline runs the bands: part()
    void reset() override { for (CrossoverBand& b : _band) b.reset(); }
    DspModule* part(uint8_t pin) override { return &_band[pin < XOVER_BANDS ? pin : 0]; }

    const char* getName() const override { return "Crossover"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_CROSSOVER;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    void setWays(int32_t ways);                     // 2 or 3
    void setLink(int32_t on);                       // on: edge 1 becomes like 0, and 3 like 2
    void setFreq(int edge, int32_t hz);             // 20 to 20000; with link of both edges of the point
    void setFilter(int edge, int32_t filter);       // XoverFilter; the same
    void setGain(int band, float dB);               // -24 to 24
    void setInvert(int band, int32_t on);
    int32_t getWays() const { return _ways; }
    int32_t getLink() const { return _link; }
    int32_t getFreq(int edge) const { return _freq[edge]; }
    int32_t getFilter(int edge) const { return _filter[edge]; }
    float   getGain(int band) const { return _gain[band]; }
    int32_t getInvert(int band) const { return _invert[band]; }

    bool hasFilters() const override { return true; }

    /** The filters that a band goes through now, one after another. `s` has room for CrossoverBand::MAX_SECTIONS. */
    uint8_t sections(int band, CrossoverBand::Section* s) const;
    /** And its gain: negative when it is inverted, 0 for the middle one with two ways. */
    float   factor(int band) const;

protected:
    void useFilterForm() override { for (CrossoverBand& b : _band) b.designAgain(); }

private:
    uint8_t _moduleId = 0;
    int32_t _ways = 2, _link = 1;
    int32_t _freq[XOVER_EDGES]   = { 80, 80, 3000, 3000 };
    int32_t _filter[XOVER_EDGES] = { XOVER_LR24, XOVER_LR24, XOVER_LR24, XOVER_LR24 };
    float   _gain[XOVER_BANDS]   = { 0.0f, 0.0f, 0.0f };
    int32_t _invert[XOVER_BANDS] = { 0, 0, 0 };
    float   _q4 = 0.70711f, _q8a = 0.54120f, _q8b = 1.30656f;              // hidden (dsp_blocks.cpp): Q of the filters, LR24 and LR48
    CrossoverBand _band[XOVER_BANDS] = { { *this, XOVER_LOW }, { *this, XOVER_MID }, { *this, XOVER_HIGH } };

    void update();                                  // after any change: tells the bands what they are
};

#endif // CROSSOVER_H

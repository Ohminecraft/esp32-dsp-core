/**
 * @file eq.h
 * @brief 10-band Parametric EQ module — used by EQ1, EQ2, and DynamicEQ
 */

#ifndef EQ_H
#define EQ_H

#include "../utils/fixed_math.h"
#include "dsp_module.h"
#include "helper/biquad.h"
#include "helper/eq_band.h"
#include "../utils/psram.h"

/** The further sections of steep bands. One object can hold them all: 44 bytes each, in the PSRAM, else a few in internal RAM. */
class EqMoreSections {
public:
    static const uint8_t NONE = 0xFF;
    EqMoreSections() = default;
    EqMoreSections(const EqMoreSections&) {}                            // a copy of an EQ (the presets of the ISF) has none
    EqMoreSections& operator=(const EqMoreSections&) { return *this; }
    ~EqMoreSections() { PSRAM_FREE(_f); }

    void    init();                                                     // gets the memory, once, and makes all of them free
    void    reset()                 { for (uint8_t i = 0; i < _n; i++) _f[i].reset(); }
    uint8_t count() const           { return _n; }
    bool    take(uint8_t band, uint8_t count);                          // gives this band so many; false: there are not enough
    inline Biquad& at(uint8_t band, uint8_t i) { return _f[_own[band][i]]; }

private:
    Biquad*  _f = nullptr;
    uint8_t  _n = 0;
    uint32_t _taken = 0;
    uint8_t  _own[MAX_EQ_BANDS][EQ_BAND_SECTIONS - 1];
};

class ParametricEQ : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend class LeftRightEQ;
    friend class IndexSelectableFilter;
    friend class DynamicEQ;
    friend struct MenuTable;
    friend struct BlockParams;
public:
    /** slopes: bands can have more than 12 dB per octave. Not those inside another effect, which run their filters themselves. */
    explicit ParametricEQ(bool slopes = true) : _slopes(slopes), _pregain(1.0f) {
        // _params used to be left uninitialised: a stack-allocated ParametricEQ (e.g. the "flat"
        // default ISF preset) then carried random enabled/f0/gain/Q into the preset table.
        for (int i = 0; i < MAX_EQ_BANDS; i++) {
            _params[i].enabled = 0;
            _params[i].slope   = 0;
            _params[i].type    = EQ_FILTER_TYPE_PEAKING;
            _params[i].f0      = 1000;
            _params[i].Q       = FLOAT_TO_Q_Q610(0.707f);
            _params[i].gain    = 0;
        }
    }

    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "ParametricEQ"; }
    uint8_t getModuleId() const override { return _moduleId; }

    void setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_EQ;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    // ---- Parameter API ----
    /** A slope there is no room for becomes the next possible one, a ripple stays within its range. */
    void setBand(uint8_t bandIndex, const EQFilterParams& params);
    bool hasRoom(uint8_t bandIndex, uint8_t slope) const { return slope <= room(bandIndex); }
    /** Before all bands are set: what the old ones had does not stand in the way of the new ones. */
    void forgetSlopes() { for (EQFilterParams& p : _params) p.slope = 0; }
    void setNumBand(uint8_t totalband);
    void setPregain(int16_t pregain_db);
    int16_t getPregain() const { return _pregainDb; };

    const EQFilterParams& getBandParams(uint8_t bandIndex) const {
        return _params[bandIndex];
    }

    void processInternal(float* __restrict samples, size_t numSamples);

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    // A peaking or shelf band at 0 dB leaves the signal unchanged.
    bool isFlat(uint8_t b) const {
        const int t = _params[b].type;
        return _params[b].gain == 0 && (t == EQ_FILTER_TYPE_PEAKING ||
               t == EQ_FILTER_TYPE_LOW_SHELF || t == EQ_FILTER_TYPE_HIGH_SHELF);
    }
    Biquad& section(uint8_t b, int i) { return i ? _more.at(b, (uint8_t)(i - 1)) : _filters[b]; }
    int  room(uint8_t b) const;         // steepest slope it can have
    bool fades(uint8_t b) const { return _was[b] != _params[b].slope; }
    void settle(uint8_t b)      { _was[b] = _params[b].slope; _more.take(b, _was[b]); }
    void runMore(uint8_t b, float* l, float* r, size_t n, float* keepL, float* keepR);     // behind _filters[b]; l or r can be nullptr
    int32_t        _flatRun = 0;    // samples the flat bands still run after an edit (see processInternal)

    uint8_t        _moduleId = MODULE_ID_EQ_DSP_1; // Default ID, can be changed for EQ2
    uint8_t        _totalavaliablebands = MAX_EQ_BANDS;
    bool           _slopes;
    float          _pregain;        // Linear gain
    int16_t        _pregainDb = 0;  // Original dB value in Q8.8

    Biquad         _filters[MAX_EQ_BANDS];      // Biquad sections
    EQFilterParams _params[MAX_EQ_BANDS];        // Stored parameters
    EqMoreSections _more;                        // behind _filters[b], as many as _params[b].slope says
    uint8_t        _was[MAX_EQ_BANDS] = {};      // as many of them were heard in the last block: from there it fades over
};

#endif // EQ_H

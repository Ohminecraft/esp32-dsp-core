/**
 * @file eq.h
 * @brief 10-band Parametric EQ module — used by EQ1, EQ2, and DynamicEQ
 */

#ifndef EQ_H
#define EQ_H

#include "../utils/fixed_math.h"
#include "dsp_module.h"
#include "helper/biquad.h"

class ParametricEQ : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend class LeftRightEQ;
    friend class IndexSelectableFilter;
    friend class DynamicEQ;
    friend struct MenuTable;
    friend struct BlockParams;
public:
    ParametricEQ() : _pregain(1.0f) {
        // _params used to be left uninitialised: a stack-allocated ParametricEQ (e.g. the "flat"
        // default ISF preset) then carried random enabled/f0/gain/Q into the preset table.
        for (int i = 0; i < MAX_EQ_BANDS; i++) {
            _params[i].enabled = 0;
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
    void setBand(uint8_t bandIndex, const EQFilterParams& params);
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
    int32_t        _flatRun = 0;    // samples the flat bands still run after an edit (see processInternal)

    uint8_t        _moduleId = MODULE_ID_EQ_DSP_1; // Default ID, can be changed for EQ2
    uint8_t        _totalavaliablebands = MAX_EQ_BANDS;
    float          _pregain;        // Linear gain
    int16_t        _pregainDb = 0;  // Original dB value in Q8.8

    Biquad         _filters[MAX_EQ_BANDS];      // Biquad sections
    EQFilterParams _params[MAX_EQ_BANDS];        // Stored parameters
};

#endif // EQ_H

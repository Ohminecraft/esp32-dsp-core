/**
 * @file drc.h
 * @brief Dynamic Range Compressor (DRC) — Multi-band with crossover filters
 *
 * Architecture (simplified):
 *   - 3 modes: Fullband (1 band), 2 Band, 3 Band
 *   - 4 crossover filter types: Butterworth-1, LR2, LR4, Q-controlled-2
 *   - Per-band: threshold, ratio, attack, release, pregain, lookahead
 *   - Fast math: fast_linear_to_db + fast_db_to_gain
 *   - Hidden parameter `measure`: another way to measure the level, by its peak (PeakHold), without the error of the fast math,
 *     and with a gain that goes in straight lines from one value to the next
 */

#ifndef DRC_H
#define DRC_H

#include "dsp_module.h"
#include "helper/biquad.h"
#include "../utils/psram.h"
#include "../utils/fixed_math.h"
#include "../utils/dynamics_processor.h"
#include "config.h"

// Max sub-band frame buffer: 3 bands × frameSize × channels
// 1 = correct 2nd-order Linkwitz-Riley crossover (Q=0.5, HP band subtracted in the sum, flat response).
// 0 = legacy behaviour (Butterworth Q=0.7071 summed in phase: notch at the crossover frequency).
#ifndef DRC_LR2_FIX
#define DRC_LR2_FIX 1
#endif

static constexpr int DRC_MAX_BANDS     = 4; // fullband, low, mid, high
static constexpr int DRC_MAX_CROSSOVERS = 2;
static constexpr int DRC_DECIM         = 8;  // decimate dB/gain every N samples

struct DRCBand {
    // ── Raw params ──────────────────────────────────────────────────
    float pregainIn;  
    int32_t ratioX100;      // 0.01 steps, e.g. 400 = 4.00:1
    int32_t attackMs;
    int32_t releaseMs;

    // ── Cached computed ──────────────────────────────────────────────
    float thresholdDb;
    float slopeAbove;       // (1 - 1/ratio) — pre-computed per SDK
    float pregain;          // linear
    float attackCoeff; 
    float releaseCoeff;
    int   hold;             // samples, see PeakHold

    // ── Run-time state ──────────────────────────────────────────────
    EnvelopeState state;
    float applied     = 1.0f;       // exact: gain that the signal gets, and its change from sample to sample
    float appliedStep = 0.0f;
    void  clear() { state.reset(); applied = 1.0f; appliedStep = 0.0f; }

    // ── Per-band lookahead delay buffer ──────────────────────────────
    static constexpr int DRC_LOOKAHEAD_MAX = 960; // 10ms @ 96kHz
    float   lookaheadMs      = 0.0f;
    int     lookaheadSamples = 0;
    int     laWriteIdx       = 0;
    float*  laDelayBuf       = nullptr; // PSRAM: (DRC_LOOKAHEAD_MAX+1)*2 floats
};

class DRC : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend struct MenuTable;
    friend class MenuCurve;
    friend struct BlockParams;
public:
    ~DRC() override { for (DRCBand& b : _bands) PSRAM_FREE(b.laDelayBuf); }
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "DRC"; }
    uint8_t getModuleId() const override { return _moduleId; }
    void    setModuleId(uint8_t id)       { _moduleId = id; }   // sub-out instance uses MODULE_ID_SUB_DRC
    static constexpr uint8_t BLOCK_TYPE = BLOCK_DRC;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }
    int     latencySamples() const override {
        const DRCBand& b = _bands[getNumBands() == 1 ? 0 : 1];   // multi-band: all bands share one delay
        return b.laDelayBuf ? b.lookaheadSamples : 0;
    }

    // ── Mode & Crossover ─────────────────────────────────────────────
    void setMode(DRCMode mode);
    void setCrossoverType(DRCCrossoverType cfType);
    void setCrossoverFreq(uint8_t idx, int32_t hz);
    void setCrossoverQ(uint8_t idx, int32_t q_q610);  // Q6.10 format

    // ── Per-band params (band: 0-2 = bands, mapping depends on mode) ────────
    void setThreshold(uint8_t band, float db);
    void setRatio(uint8_t band, int32_t ratio_x100);
    void setAttackTime(uint8_t band, int32_t ms);
    void setReleaseTime(uint8_t band, int32_t ms);
    void setPregain(uint8_t band, float gaindb);
    void setLookahead(uint8_t band, float ms);

    // ---- Runtime state getters (for live meter) ----
    float getBandGainDb(uint8_t band) const {
        if (band >= DRC_MAX_BANDS) return 0.0f;
        float g = _bands[band].state.gainLinear;
        return (g > 0.0f) ? (20.0f * log10f(g)) : -96.0f;
    }

    static constexpr int MAX_BANDS = DRC_MAX_BANDS;  // For friend class access

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    uint8_t _moduleId = MODULE_ID_DRC;
    DRCMode          _mode;
    DRCCrossoverType _cfType;
    int32_t          _fc[2];         // crossover frequencies Hz
    int32_t          _qLp;           // Q LP (Q6.10) - only for QCTRL mode
    int32_t          _qHp;           // Q HP (Q6.10) - only for QCTRL mode
    float            _measure = 0.0f;   // hidden: 0 = classic, 1 = exact
    float            _holdMs  = 25.0f;  // hidden, exact: PeakHold

    DRCBand _bands[DRC_MAX_BANDS];

    // ── Crossover filters ────────────────────────────────────────────
    // LR4/QCTRL: 2 cascaded biquads per path
    Biquad _xoverLp[DRC_MAX_CROSSOVERS][2];  // LP stages [crossover][stage]
    Biquad _xoverHp[DRC_MAX_CROSSOVERS][2];  // HP stages [crossover][stage]
    Biquad _apComp;                          // LR4 3-band: all-pass on the low band

    // ── Sub-band buffer pointers (mapped from SharedScratchpad) ────────
    float* _subBandPtr[DRC_MAX_BANDS - 1] = {nullptr, nullptr, nullptr};

    void recalcBand(uint8_t band);
    void updateLookahead();
    void flushDelay(DRCBand& b);
    void designCrossover(uint8_t idx);
    int  getNumBands() const;       // number of bands from mode (1, 2, or 3)
    bool exact() const { return _measure >= 0.5f; }
    void applyExact(DRCBand& b, float* L, float* R, int step, size_t numSamples);
    void applyBandDRC(DRCBand& b, float* buf, size_t numSamples);
    void applyBandDRCPlanar(DRCBand& b, float* L, float* R, size_t numSamples);
};

#endif // DRC_H
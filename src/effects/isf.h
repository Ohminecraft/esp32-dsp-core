/**
 * @file isf.h
 * @brief Index Selectable Filter — volume-dependent EQ switching with smooth slew
 *
 * Behavior:
 *   - Measures input RMS level continuously, the mean power of both channels (or uses user override)
 *   - Selects target preset index based on level vs threshold table; downwards only when the level is
 *     _hysteresisDb below the threshold, so that music near one does not move it to and fro
 *   - Smoothly crossfades between adjacent presets (no hard switching)
 *   - Two independent instances run in series in the DSP pipeline
 *
 * Slew model:
 *   _slewIndex (float) moves toward target at _slewStep per sample.
 *   indexA = floor(_slewIndex), indexB = indexA + 1
 *   output = (1 - blend) * filterA_out + blend * filterB_out
 */

#ifndef ISF_H
#define ISF_H

#include "dsp_module.h"
#include "helper/biquad.h"
#include "eq.h"
#include "../utils/fixed_math.h"
#include "../utils/psram.h"
#include <string.h>
#include <math.h>

// 1 = skip filter bank B while the A/B blend is exactly 0 (steady state at an integer index).
// Set -DISF_SKIP_IDLE_BANK_B=0 to restore the old always-run-both behaviour.
#ifndef ISF_SKIP_IDLE_BANK_B
#define ISF_SKIP_IDLE_BANK_B 1
#endif

#define ISF_SET_ALL 0
#define ISF_SET_BAND 1
#define ISF_SET_COMMON 2


// ── Data structures ───────────────────────────────────────────────────────────

/**
 * Parameters for one biquad band inside a preset.
 * Mirror of EQFilterParams but with guaranteed size for UART packing.
 */

/**
 * One preset = one complete EQ curve active at a given loudness range.
 * Coefficients are pre-computed on setPreset(), not at runtime.
 */
struct ISFPreset {
    int16_t      thresholdDb = -30 * 256;   // Q8.8 — RMS level to activate
    bool         valid       = false;
    ParametricEQ filters{ false };
};

// ── IndexSelectableFilter ─────────────────────────────────────────────────────

class IndexSelectableFilter : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend struct MenuTable;
    friend struct BlockParams;

public:
    ~IndexSelectableFilter() override { PSRAM_FREE(_laDelayBuf); PSRAM_FREE(_presets); }     // what is in _presets owns nothing
    bool ready() const { return _presets != nullptr; }          // false: init() found no memory, the block lets everything through
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName()     const override { return "ISF"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id)      { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_ISF;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    // ── Preset management ─────────────────────────────────────────────────────

    /**
     * Set one preset slot. Automatically recomputes biquad coefficients.
     * Can be called from any task — coefficients are copied atomically per preset.
     */
    void setPreset(uint8_t index, const ISFPreset& preset, uint8_t type = ISF_SET_ALL, uint8_t bandIdx = 0);

    const ISFPreset& getPreset(uint8_t index) const { return _presets[index]; }
    ISFPreset&       getPreset(uint8_t index)        { return _presets[index]; }

    void    setNumPresets(uint8_t n);
    uint8_t getNumPresets() const { return _numPresets; }

    // ── RMS / slew configuration ──────────────────────────────────────────────

    /** RMS averaging window. Longer = slower response to level changes. */
    void setRmsWindowMs(int32_t ms);

    /** Time in ms to slew one full index step. Longer = smoother transition. */
    void setSlewMs(int32_t ms);

    int32_t getRmsWindowMs() const { return _rmsMs; }
    int32_t getSlewMs()       const { return _slewMs; }

    /**
     * Manual level override. Pass ISF_OVERRIDE_AUTO (-9999.f) to use RMS.
     * Useful for testing or tying ISF to an external volume control.
     */
    static constexpr float ISF_OVERRIDE_AUTO = -9999.0f;
    void setOverrideDb(float db) { _overrideDb = db; }

    // Lookahead: audio bị delay N ms, RMS detector đo tín hiệu chưa delay.
    // Giúp slewIndex bắt đầu di chuyển trước khi transient thực sự đến. 0 = không latency.
    void setLookahead(float ms);
    int  latencySamples() const override { return (_numPresets > 0 && _laDelayBuf) ? _lookaheadSamples : 0; }

    // ── Runtime state (read-only, for UI / UART reporting) ───────────────────

    float getCurrentLevelDb() const { return _currentLevelDb; }
    float getSlewIndex()      const { return _slewIndex; }
    int   getActiveA()        const { return _activeA; }
    int   getActiveB()        const { return _activeB; }
    float getLookaheadMs()    const { return _lookaheadMs; }

    bool  hasFilters() const override { return true; }

protected:
    void  useFilterForm() override;

private:
    uint8_t   _moduleId    = 0x0B;
    uint8_t   _numPresets  = 0;
    ISFPreset* _presets    = nullptr;  // ISF_MAX_PRESETS of them, 6 KB: in the PSRAM, only one or two are at work

    // ── RMS detector ─────────────────────────────────────────────────────────
    float   _rmsSq         = 0.0f;
    float   _rmsCoeff      = 0.0f;     // frame-level IIR coeff
    int32_t _rmsMs         = ISF_DEFAULT_RMS_MS;
    float   _currentLevelDb = -96.0f;
    float   _overrideDb    = ISF_OVERRIDE_AUTO;

    // ── Lookahead: stereo delay line on the AUDIO path (PSRAM) ────────────
    static constexpr int ISF_LOOKAHEAD_MAX = 960; // 10ms @ 96kHz
    float   _lookaheadMs      = 0.0f;
    int     _lookaheadSamples = 0;
    int     _laWriteIdx       = 0;
    float*  _laDelayBuf       = nullptr; // PSRAM: (MAX+1) frames * 2 ch

    // ── Smooth slew ──────────────────────────────────────────────────────────
    float   _slewIndex  = 0.0f;        // fractional, 0 .. numPresets-1
    float   _slewStep   = 0.0f;        // max index change per sample
    int32_t _slewMs     = ISF_DEFAULT_SLEW_MS;
    int     _target     = 0;       // preset it moves to
    float   _hysteresisDb = 3.0f;  // hidden (dsp_blocks.h)

    // ── Crossfade state (two parallel filter banks) ───────────────────────────
    // Layout: state[band][ch*2 + delay_tap], matches Biquad._state convention
    float   _stateA[MAX_EQ_BANDS][4]; // w0L,w1L,w0R,w1R for preset A
    float   _stateB[MAX_EQ_BANDS][4]; // same for preset B
    int     _activeA = 0;
    int     _activeB = 0;
    bool    _bCold = true;                // stateB zeroed because bank B was skipped (blend==0)

    // ── Per-frame ramp state ──────────────────────────────────────────────────
    // blend và pgLin được ramp per-sample từ giá trị frame trước đến frame này.
    // Không ramp → bước nhảy biên độ tại mỗi frame boundary → click.
    float   _prevBlend  = 0.0f;   // blend cuối frame trước
    float   _prevPgLinA = 1.0f;   // pgLin preset A cuối frame trước
    float   _prevPgLinB = 1.0f;   // pgLin preset B cuối frame trước

    // ── Private helpers ───────────────────────────────────────────────────────

    //void recomputeCoeffs(uint8_t presetIdx);
    int  levelToTargetIndex(float levelDb) const;

    /**
     * Process a planar buffer through one preset's entire filter bank.
     * @param preset     which preset to use
     * @param bufL/bufR  planar stereo buffers, processed in-place
     */
    void applyPreset(
        const ISFPreset& preset,
        float (*stateBank)[4],
        float* __restrict bufL,
        float* __restrict bufR,
        size_t numSample);
};

#endif // ISF_H
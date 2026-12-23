/**
 * @file dsp_pipeline.cpp
 * @brief DSP Pipeline implementation
 */

#include "dsp_pipeline.h"
#include "../utils/fixed_math.h"
#include "../utils/psram.h"
#include <math.h>
#include <string.h>
#include <esp_cpu.h>      // esp_cpu_get_cycle_count() for the CPU profile

void DspPipeline::init(int32_t sampleRate, int32_t numChannels) {
    uint8_t keepOrder[CHAIN_LENGTH];
    const size_t keepN = _chainBuilt ? getChainOrder(keepOrder, CHAIN_LENGTH) : 0;
#ifdef USING_SUB_OUT
    uint8_t keepSub[SUB_CHAIN_LENGTH];
    const size_t keepSubN = _subChainBuilt ? getSubChainOrder(keepSub, SUB_CHAIN_LENGTH) : 0;
#endif

    _chain[0]  = &_mmparamGain;
    _chain[1]  = &_preeq;
    _chain[2]  = &_preGain;
    _chain[3]  = &_compander;
    _chain[4]  = &_exciter;
    _chain[5]  = &_dynamicBass;
    _chain[6]  = &_virtualBass;
    _chain[7]  = &_dynamicEq;
    _chain[8]  = &_isf1;
#ifdef USING_SUB_OUT
    // ISF 2 is run by the sub chain (see below); the rest of the main chain shifts up by one
    _chain[9]  = &_eqDsp_1;
    _chain[10] = &_eqDsp_2;
    _chain[11] = &_leftRightEq;
    _chain[12] = &_drc;
    _chain[13] = &_postGain;
#else
    _chain[9]  = &_isf2;
    _chain[10] = &_eqDsp_1;
    _chain[11] = &_eqDsp_2;
    _chain[12] = &_leftRightEq;
    _chain[13] = &_drc;
    _chain[14] = &_postGain;
#endif

    // Assign module IDs for instances that share a class
    _mmparamGain.setModuleId(MODULE_ID_MMPARAM_GAIN);
    _preGain.setModuleId(MODULE_ID_PRE_GAIN);
    _postGain.setModuleId(MODULE_ID_POST_GAIN);

    _preeq.setModuleId(MODULE_ID_PRE_EQ);
    _eqDsp_1.setModuleId(MODULE_ID_EQ_DSP_1);
    _eqDsp_2.setModuleId(MODULE_ID_EQ_DSP_2);

    _isf1.setModuleId(MODULE_ID_ISF_1);
    _isf2.setModuleId(MODULE_ID_ISF_2);

    memcpy(_defaultChain, _chain, sizeof(_chain));
    if (keepN) setChainOrder(keepOrder, keepN);   // re-init (sample-rate change) keeps the order set from the app
    _chainBuilt = true;

    // Initialize all modules and distribute scratchpad
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        _chain[i]->setScratchpad(&scratchpad);
        _chain[i]->init(sampleRate, numChannels);
    }

    // Default enabled: mmparam/pre/post gain + pre eq
    _mmparamGain.enable();
    _preGain.enable();
    _preeq.enable();
    _preeq.setNumBand(3);
    _postGain.enable();

    #if !defined(USING_DISPLAY) 
    _mmparamGain.setGainDb(0);
    #endif

#ifdef USING_SUB_OUT
    _subChain[0] = &_subDynBass;
    _subChain[1] = &_subVBass;
    _subChain[2] = &_subEq;
    _subChain[3] = &_subDynEq;
    _subChain[4] = &_isf2;       // ISF 2 (moved from the main chain; module ID unchanged)
    _subChain[5] = &_subDrc;
    _subChain[6] = &_subGain;

    _subDynBass.setModuleId(MODULE_ID_SUB_DYNAMIC_BASS);
    _subVBass.setModuleId(MODULE_ID_SUB_VIRTUAL_BASS);
    _subEq.setModuleId(MODULE_ID_SUB_EQ);
    _subDynEq.setModuleId(MODULE_ID_SUB_DYNAMIC_EQ);
    _subDrc.setModuleId(MODULE_ID_SUB_DRC);
    _subGain.setModuleId(MODULE_ID_SUB_GAIN);

    memcpy(_subDefaultChain, _subChain, sizeof(_subChain));
    if (keepSubN) setSubChainOrder(keepSub, keepSubN);    // re-init keeps the order set from the app
    _subChainBuilt = true;

    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) {
        _subChain[i]->setScratchpad(&scratchpad);   // shared scratchpad: the sub chain runs after the main chain, same task
        _subChain[i]->init(sampleRate, numChannels);
    }

    // Defaults (a loaded preset overrides all of this): sub output OFF, EQ ON with a 4th-order
    // Butterworth low-pass at 80 Hz (two biquads, Q = 0.541 and 1.307) so that enabling the sub
    // never sends full-range audio to the subwoofer.
    EQFilterParams lp = {};
    lp.enabled = 1;
    lp.type    = EQ_FILTER_TYPE_LOW_PASS;
    lp.f0      = 80;
    lp.gain    = 0;
    lp.Q       = FLOAT_TO_Q_Q610(0.5412f);
    _subEq.setBand(0, lp);
    lp.Q       = FLOAT_TO_Q_Q610(1.3066f);
    _subEq.setBand(1, lp);
    _subEq.enable();
    _subGain.setGainDb(0);
    _subGain.disable();
    _subWasActive = false;
    if (_subDelay == nullptr)
        _subDelay = (float*)PSRAM_MALLOC((SUB_ALIGN_MAX + 1) * sizeof(float));
#endif
}

void IRAM_ATTR DspPipeline::processFrame(
    float* __restrict samples, size_t numSamples)
{
    const bool     prof  = _profiling;
    const uint32_t profT0 = prof ? esp_cpu_get_cycle_count() : 0;
    _profFrameLen = (uint32_t)numSamples;

    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        if (_chain[i]->isEnabled()) {
            const uint32_t c0 = prof ? esp_cpu_get_cycle_count() : 0;
            _chain[i]->process(samples, numSamples);
            if (prof) _chain[i]->profAdd(esp_cpu_get_cycle_count() - c0);
        }
#ifdef USING_SUB_OUT
        // Sub-out tap: mono (L+R)/2 right after MM Param Gain [0] and Pre EQ [1], i.e. BEFORE every other
        // main module. The sub chain is therefore independent of the main EQ/dynamics/gain stages.
        if (i == SUB_TAP_AFTER_CHAIN_INDEX) {
            _subTapN = 0;
            if (_subGain.isEnabled() && numSamples <= DSP_FRAME_SIZE) {
                for (size_t k = 0; k < numSamples; k++) _subTap[k] = 0.5f * (samples[2 * k] + samples[2 * k + 1]);
                _subTapN = numSamples;
            }
        }
#endif
    }

    // ── Output guard ────────────────────────────────────────────────────────
    // One cheap pass: track the peak and catch NaN/Inf/runaway values.
    // IIR/envelope state never recovers from a NaN by itself, so on detection the
    // frame is muted and every module state is cleared (parameters are untouched)
    // May decrease performance slightly, but it is better than a runaway DAC output.
#ifdef USING_OUTPUT_GUARD
    const size_t total = numSamples * DSP_NUM_CHANNELS;
    float peak = _peak;
    bool  bad  = false;
    for (size_t i = 0; i < total; i++) {
        const float a = fabsf(samples[i]);
        if (!(a <= 1.0e6f)) { bad = true; break; }   // false for NaN, Inf and absurd values
        if (a > peak) peak = a;
    }
    if (bad) {
        memset(samples, 0, total * sizeof(float));
        for (size_t i = 0; i < CHAIN_LENGTH; i++) _chain[i]->reset();
        _nanResets = _nanResets + 1;
    } else {
        _peak = peak;
    }
#endif
    if (prof) _profMain.profAdd(esp_cpu_get_cycle_count() - profT0);
}

// Enable-mask bit of each module, keyed by module ID (NOT by chain position: the chain can be reordered).
// Same layout as before: modules that existed before Virtual Bass keep their original bit (older presets and the
// control app rely on it); Virtual Bass has bit 14. USING_SUB_OUT: ISF 2 runs in the sub chain, bit 8 is never set.
static int maskBitOf(uint8_t id) {
    switch (id) {
        case MODULE_ID_MMPARAM_GAIN: return 0;
        case MODULE_ID_PRE_EQ:       return 1;
        case MODULE_ID_PRE_GAIN:     return 2;
        case MODULE_ID_COMPANDER:    return 3;
        case MODULE_ID_EXCITER:      return 4;
        case MODULE_ID_DYNAMIC_BASS: return 5;
        case MODULE_ID_DYNAMIC_EQ:   return 6;
        case MODULE_ID_ISF_1:        return 7;
        case MODULE_ID_ISF_2:        return 8;
        case MODULE_ID_EQ_DSP_1:     return 9;
        case MODULE_ID_EQ_DSP_2:     return 10;
        case MODULE_ID_LEFTRIGHT_EQ: return 11;
        case MODULE_ID_DRC:          return 12;
        case MODULE_ID_POST_GAIN:    return 13;
        case MODULE_ID_VIRTUAL_BASS: return 14;
        default:                     return -1;
    }
}

uint16_t DspPipeline::getEnableMask() const {
    uint16_t mask = 0;
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        const int b = maskBitOf(_chain[i]->getModuleId());
        if (b >= 0 && _chain[i]->isEnabled()) mask |= (uint16_t)(1u << b);
    }
    return mask;
}

void DspPipeline::applyEnableMask(uint16_t mask) {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        const int b = maskBitOf(_chain[i]->getModuleId());
        if (b >= 0) _chain[i]->setEnabled((mask >> b) & 1);
    }
}

// ── Chain order ─────────────────────────────────────────────────────────────

size_t DspPipeline::getChainOrder(uint8_t* ids, size_t cap) const {
    size_t n = 0;
    for (size_t i = CHAIN_FIXED_HEAD; i + 1 < CHAIN_LENGTH && n < cap; i++) ids[n++] = _chain[i]->getModuleId();
    return n;
}

bool DspPipeline::setChainOrder(const uint8_t* ids, size_t n) {
    const size_t M = getMovableCount();
    if (!ids || n != M) return false;
    DspModule* next[CHAIN_LENGTH];
    bool used[CHAIN_LENGTH] = {};
    for (size_t k = 0; k < M; k++) {
        size_t found = CHAIN_LENGTH;
        for (size_t i = CHAIN_FIXED_HEAD; i + 1 < CHAIN_LENGTH; i++) {
            if (!used[i] && _chain[i]->getModuleId() == ids[k]) { found = i; break; }
        }
        if (found == CHAIN_LENGTH) return false;          // unknown, locked or duplicated ID
        used[found] = true;
        next[k] = _chain[found];
    }
    _orderVer = _orderVer + 1;                             // odd: reorder in progress
    for (size_t k = 0; k < M; k++) _chain[CHAIN_FIXED_HEAD + k] = next[k];
    _orderVer = _orderVer + 1;                             // even: stable
    return true;
}

void DspPipeline::resetChainOrder() {
    _orderVer = _orderVer + 1;
    for (size_t i = CHAIN_FIXED_HEAD; i + 1 < CHAIN_LENGTH; i++) _chain[i] = _defaultChain[i];
    _orderVer = _orderVer + 1;
}

int DspPipeline::getChainPos(uint8_t moduleId) const {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) if (_chain[i]->getModuleId() == moduleId) return (int)i;
    return -1;
}

DspModule* DspPipeline::getModuleById(uint8_t moduleId) {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        if (_chain[i]->getModuleId() == moduleId) {
            return _chain[i];
        }
    }
#ifdef USING_SUB_OUT
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) {
        if (_subChain[i] && _subChain[i]->getModuleId() == moduleId) {
            return _subChain[i];
        }
    }
#endif
    return nullptr;
}

#ifdef USING_SUB_OUT
size_t DspPipeline::getSubChainOrder(uint8_t* ids, size_t cap) const {
    size_t n = 0;
    for (size_t i = 0; i + 1 < SUB_CHAIN_LENGTH && n < cap; i++) ids[n++] = _subChain[i]->getModuleId();
    return n;
}

bool DspPipeline::setSubChainOrder(const uint8_t* ids, size_t n) {
    const size_t M = SUB_CHAIN_LENGTH - 1;
    if (!ids || n != M) return false;
    DspModule* next[SUB_CHAIN_LENGTH];
    bool used[SUB_CHAIN_LENGTH] = {};
    for (size_t k = 0; k < M; k++) {
        size_t found = SUB_CHAIN_LENGTH;
        for (size_t i = 0; i < M; i++) {
            if (!used[i] && _subChain[i]->getModuleId() == ids[k]) { found = i; break; }
        }
        if (found == SUB_CHAIN_LENGTH) return false;       // unknown, locked (SubGain) or duplicated ID
        used[found] = true;
        next[k] = _subChain[found];
    }
    for (size_t k = 0; k < M; k++) _subChain[k] = next[k];
    return true;
}

void DspPipeline::resetSubChainOrder() {
    for (size_t i = 0; i + 1 < SUB_CHAIN_LENGTH; i++) _subChain[i] = _subDefaultChain[i];
}

uint8_t DspPipeline::getSubEnableMask() const {
    uint8_t m = 0;
    if (_subGain.isEnabled())    m |= 0x01;
    if (_subDynBass.isEnabled()) m |= 0x02;
    if (_subEq.isEnabled())      m |= 0x04;
    if (_subDynEq.isEnabled())   m |= 0x08;
    if (_subDrc.isEnabled())     m |= 0x10;
    if (_subVBass.isEnabled())   m |= 0x20;
    if (_isf2.isEnabled())       m |= 0x40;
    return m;
}

void DspPipeline::applySubEnableMask(uint8_t m) {
    _subDynBass.setEnabled((m & 0x02) != 0);
    _subEq.setEnabled((m & 0x04) != 0);
    _subDynEq.setEnabled((m & 0x08) != 0);
    _subDrc.setEnabled((m & 0x10) != 0);
    _subVBass.setEnabled((m & 0x20) != 0);
    _isf2.setEnabled((m & 0x40) != 0);
    _subGain.setEnabled((m & 0x01) != 0);   // output switch last
}

// Lookahead in the main chain (after the tap) delays the mains: delay the sub by the same amount,
// minus what the sub chain's own lookaheads already add.
int IRAM_ATTR DspPipeline::subAlignDelay() const {
    int d = 0;
    for (size_t i = SUB_TAP_AFTER_CHAIN_INDEX + 1; i < CHAIN_LENGTH; i++)
        if (_chain[i]->isEnabled()) d += _chain[i]->latencySamples();
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++)
        if (_subChain[i]->isEnabled()) d -= _subChain[i]->latencySamples();
    if (d < 0) d = 0;
    if (d > SUB_ALIGN_MAX) d = SUB_ALIGN_MAX;
    return d;
}

const float* IRAM_ATTR DspPipeline::processSub(size_t numSamples) {
    if (!_subGain.isEnabled()) {
        _subWasActive = false;
        return nullptr;
    }
    if (numSamples == 0 || numSamples > DSP_FRAME_SIZE || _subTapN != numSamples) return nullptr;   // no tap captured for this frame

    // Modules are not run while the sub is off, so their state is stale: start from a clean state.
    if (!_subWasActive) {
        for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) _subChain[i]->reset();
        if (_subDelay) memset(_subDelay, 0, (SUB_ALIGN_MAX + 1) * sizeof(float));
        _subDelayW = 0;
        _subWasActive = true;
    }

    // The ring is fed even when the delay is 0, so that a new delay reads real history.
    const int delay = subAlignDelay();
    int w = _subDelayW;

    const bool     prof   = _profiling;
    const uint32_t profT0 = prof ? esp_cpu_get_cycle_count() : 0;

    for (size_t i = 0; i < numSamples; i++) {
        float m = _subTap[i];
        if (_subDelay) {
            _subDelay[w] = m;
            int r = w - delay;
            if (r < 0) r += SUB_ALIGN_MAX + 1;
            m = _subDelay[r];
            if (++w > SUB_ALIGN_MAX) w = 0;
        }
        _subBuf[2 * i]     = m;
        _subBuf[2 * i + 1] = m;
    }
    _subDelayW = w;

    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) {
        if (!_subChain[i]->isEnabled()) continue;
        const uint32_t c0 = prof ? esp_cpu_get_cycle_count() : 0;
        _subChain[i]->process(_subBuf, numSamples);
        if (prof) _subChain[i]->profAdd(esp_cpu_get_cycle_count() - c0);
    }

    // Same guard as the main chain: NaN/Inf never recover by themselves in IIR/envelope state.
#ifdef USING_OUTPUT_GUARD
    const size_t total = numSamples * 2;
    for (size_t i = 0; i < total; i++) {
        if (!(fabsf(_subBuf[i]) <= 1.0e6f)) {
            memset(_subBuf, 0, total * sizeof(float));
            for (size_t k = 0; k < SUB_CHAIN_LENGTH; k++) _subChain[k]->reset();
            _subNanResets = _subNanResets + 1;
            break;
        }
    }
#endif
    if (prof) _profSub.profAdd(esp_cpu_get_cycle_count() - profT0);
    return _subBuf;
}
#endif
/**
 * @file dsp_pipeline.cpp
 * @brief DSP Pipeline implementation
 */

#include "dsp_pipeline.h"
#include "../utils/fixed_math.h"
#include <math.h>
#include <string.h>

void DspPipeline::init(int32_t sampleRate, int32_t numChannels) {
    _chain[0]  = &_mmparamGain;
    _chain[1]  = &_preeq;
    _chain[2]  = &_preGain;
    _chain[3]  = &_compander;
    _chain[4]  = &_exciter;
    _chain[5]  = &_dynamicBass;
    _chain[6]  = &_virtualBass;
    _chain[7]  = &_dynamicEq;
    _chain[8]  = &_isf1;
    _chain[9]  = &_isf2;
    _chain[10] = &_eqDsp_1;
    _chain[11] = &_eqDsp_2;
    _chain[12] = &_leftRightEq;
    _chain[13] = &_drc;
    _chain[14] = &_postGain;

    // Assign module IDs for instances that share a class
    _mmparamGain.setModuleId(MODULE_ID_MMPARAM_GAIN);
    _preGain.setModuleId(MODULE_ID_PRE_GAIN);
    _postGain.setModuleId(MODULE_ID_POST_GAIN);

    _preeq.setModuleId(MODULE_ID_PRE_EQ);
    _eqDsp_1.setModuleId(MODULE_ID_EQ_DSP_1);
    _eqDsp_2.setModuleId(MODULE_ID_EQ_DSP_2);

    _isf1.setModuleId(MODULE_ID_ISF_1);
    _isf2.setModuleId(MODULE_ID_ISF_2);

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
    _subChain[4] = &_subDrc;
    _subChain[5] = &_subGain;

    _subDynBass.setModuleId(MODULE_ID_SUB_DYNAMIC_BASS);
    _subVBass.setModuleId(MODULE_ID_SUB_VIRTUAL_BASS);
    _subEq.setModuleId(MODULE_ID_SUB_EQ);
    _subDynEq.setModuleId(MODULE_ID_SUB_DYNAMIC_EQ);
    _subDrc.setModuleId(MODULE_ID_SUB_DRC);
    _subGain.setModuleId(MODULE_ID_SUB_GAIN);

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
#endif
}

void IRAM_ATTR DspPipeline::processFrame(
    float* __restrict samples, size_t numSamples)
{
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        if (_chain[i]->isEnabled()) {
            _chain[i]->process(samples, numSamples);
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
    // frame is muted and every module state is cleared (parameters are untouched).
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
}

// Enable-mask bit of each chain slot. Slots that existed before Virtual Bass was added keep their
// original bit (older presets and the control app rely on it); Virtual Bass takes the next free bit.
static const uint8_t kMaskBit[DSP_MODULE_COUNT] = { 0, 1, 2, 3, 4, 5, 14, 6, 7, 8, 9, 10, 11, 12, 13 };

uint16_t DspPipeline::getEnableMask() const {
    uint16_t mask = 0;
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        if (_chain[i]->isEnabled()) mask |= (uint16_t)(1u << kMaskBit[i]);
    }
    return mask;
}

void DspPipeline::applyEnableMask(uint16_t mask) {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        _chain[i]->setEnabled((mask >> kMaskBit[i]) & 1);
    }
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
uint8_t DspPipeline::getSubEnableMask() const {
    uint8_t m = 0;
    if (_subGain.isEnabled())    m |= 0x01;
    if (_subDynBass.isEnabled()) m |= 0x02;
    if (_subEq.isEnabled())      m |= 0x04;
    if (_subDynEq.isEnabled())   m |= 0x08;
    if (_subDrc.isEnabled())     m |= 0x10;
    if (_subVBass.isEnabled())   m |= 0x20;
    return m;
}

void DspPipeline::applySubEnableMask(uint8_t m) {
    _subDynBass.setEnabled((m & 0x02) != 0);
    _subEq.setEnabled((m & 0x04) != 0);
    _subDynEq.setEnabled((m & 0x08) != 0);
    _subDrc.setEnabled((m & 0x10) != 0);
    _subVBass.setEnabled((m & 0x20) != 0);
    _subGain.setEnabled((m & 0x01) != 0);   // output switch last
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
        _subWasActive = true;
    }

    for (size_t i = 0; i < numSamples; i++) {
        const float m = _subTap[i];
        _subBuf[2 * i]     = m;
        _subBuf[2 * i + 1] = m;
    }

    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) {
        if (_subChain[i]->isEnabled()) _subChain[i]->process(_subBuf, numSamples);
    }

    // Same guard as the main chain: NaN/Inf never recover by themselves in IIR/envelope state.
    const size_t total = numSamples * 2;
    for (size_t i = 0; i < total; i++) {
        if (!(fabsf(_subBuf[i]) <= 1.0e6f)) {
            memset(_subBuf, 0, total * sizeof(float));
            for (size_t k = 0; k < SUB_CHAIN_LENGTH; k++) _subChain[k]->reset();
            _subNanResets = _subNanResets + 1;
            break;
        }
    }
    return _subBuf;
}
#endif
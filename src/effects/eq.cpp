/**
 * @file eq.cpp
 * @brief Parametric EQ implementation
 */

#include "eq.h"
#include "dsp_pipeline.h"
#include <string.h>

void ParametricEQ::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _pregain = 1.0f;
    _pregainDb = 0;
    
    for (int i = 0; i < _totalavaliablebands; i++) {
        _params[i].enabled = 0;
        _params[i].type = EQ_FILTER_TYPE_PEAKING;
        _params[i].f0 = 1000;
        _params[i].Q = FLOAT_TO_Q_Q610(0.707f);
        _params[i].gain = 0;
        _filters[i].reset();
    }
}

void IRAM_ATTR ParametricEQ::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;
    processInternal(samples, numSamples);
}

void IRAM_ATTR ParametricEQ::processInternal(float* __restrict samples, size_t numSamples) {
    // 1. Apply pre-gain
    if (_pregain != 1.0f) {
        size_t total = numSamples * _numChannels;
        for (size_t i = 0; i < total; i++) {
            samples[i] *= _pregain;
        }
    }

    // Flat bands are skipped. After an edit they run for one more second, so that what is left of
    // the previous curve rings out instead of being cut off.
    if (_flatRun > 0) {
        _flatRun -= (int32_t)numSamples;
        if (_flatRun <= 0) {
            for (uint8_t b = 0; b < _totalavaliablebands; b++) if (isFlat(b)) _filters[b].reset();
        }
    }
    uint32_t run = 0;       // bit b: band b has to be filtered
    for (uint8_t b = 0; b < _totalavaliablebands; b++) {
        if (_params[b].enabled && (_flatRun > 0 || !isFlat(b))) run |= 1u << b;
    }
    if (!run) return;

    // 2. Process through cascaded biquads
    // Use planar processing if we have a scratchpad and are in stereo
    
    if (_scratchpad) {
        float* bufL = _scratchpad->buf5;                // both channels in buf5: DynamicEQ, which contains EQs, uses buf1 to buf3
        float* bufR = _scratchpad->buf5 + DSP_FRAME_SIZE;

        // De-interleave
        for (size_t i = 0; i < numSamples; i++) {
            bufL[i] = samples[i * 2];
            bufR[i] = samples[i * 2 + 1];
        }

        // Process
        for (uint8_t b = 0; b < _totalavaliablebands; b++) {
            if (run & (1u << b)) {
                _filters[b].processPlanar(bufL, bufR, numSamples);
            }
        }

        // Re-interleave
        for (size_t i = 0; i < numSamples; i++) {
            samples[i * 2]     = bufL[i];
            samples[i * 2 + 1] = bufR[i];
        }
    }
}

void ParametricEQ::reset() {
    for (int i = 0; i < _totalavaliablebands; i++) {
        _filters[i].reset();
    }
}

void ParametricEQ::setBand(uint8_t bandIndex, const EQFilterParams& params) {
    if (bandIndex >= _totalavaliablebands) return;
    _params[bandIndex] = params;
    _filters[bandIndex].designFromParams(params, _sampleRate);
    _flatRun = _sampleRate;
}

void ParametricEQ::useFilterForm() {
    for (Biquad& f : _filters) f.setForm(_filterForm);
    for (int b = 0; b < _totalavaliablebands; b++)
        if (_params[b].enabled) setBand(b, _params[b]);     // the others are designed when somebody switches them on
}

void ParametricEQ::setNumBand(uint8_t totalband) {
    if (totalband > MAX_EQ_BANDS) {
        _totalavaliablebands = MAX_EQ_BANDS;
        return;
    }
    _totalavaliablebands = totalband;
}

void ParametricEQ::setPregain(int16_t pregain_db) {
    _pregainDb = pregain_db;
    _pregain = db_q88_to_linear_gain(pregain_db);
}
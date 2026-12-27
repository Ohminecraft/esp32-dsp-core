/**
 * @file dc_blocker.cpp
 * @brief DC blocker, see dc_blocker.h
 *
 * A low-pass of 1st order (trapezoidal integrator) follows the slow part of the signal, and that is subtracted. Its state is
 * the offset itself, so float32 is exact enough at 1 Hz and 96 kHz, and a new corner changes the speed but not the state: no
 * click. It starts from 0: a block that is switched on while there is an offset lets it through at first and fades it out.
 */

#include "dc_blocker.h"

void DcBlocker::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    setFreq(_freq);
    reset();
}

void DcBlocker::setFreq(float hz) {
    _freq = fminf(fmaxf(hz, 1.0f), 20.0f);          // also stops NaN
    const float g = tanf((float)M_PI * _freq / (float)_sampleRate);
    _k = g / (1.0f + g);
}

void IRAM_ATTR DcBlocker::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;
    const int   step = _numChannels;
    const float k = _k;
    for (int ch = 0; ch < step && ch < 2; ch++) {
        float  dc = _dc[ch];
        float* x  = samples + ch;
        for (size_t i = 0; i < numSamples; i++, x += step) {
            const float v   = (*x - dc) * k;
            const float low = dc + v;
            dc  = low + v;
            *x -= low;
        }
        _dc[ch] = fabsf(dc) < 1e-20f ? 0.0f : dc;   // never sit in the denormal range
    }
}

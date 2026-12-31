/** @file delay.cpp — see delay.h */
#include "delay.h"
#include <math.h>
#include <string.h>

void Delay::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    if (!_ring) _ring = (float*)PSRAM_MALLOC(SIZE * 2 * sizeof(float));
    for (int ch = 0; ch < 2; ch++) { setDelay(ch, _ms[ch]); _now[ch] = _to[ch]; }
    _write = 0;
    reset();
}

void Delay::setDelay(int ch, float ms) {
    _ms[ch] = fminf(fmaxf(ms, 0.0f), 20.0f);            // also stops NaN
    _to[ch] = (int)lroundf(_ms[ch] * (float)_sampleRate / 1000.0f);
    if (_to[ch] > LONGEST) _to[ch] = LONGEST;
}

// Adds one channel as it was `delay` frames before the block, which begins at `from` in the ring. `had`: frames before the block
// that are there; what is older is silence.
inline void Delay::read(float* out, int ch, int from, int delay, int had, size_t n, float gain, float step) const {
    size_t i = delay > had ? (size_t)(delay - had) : 0;
    if (i >= n) return;
    int at = from - delay + (int)i;
    if (at < 0) at += SIZE;
    gain += step * (float)i;
    while (i < n) {
        const size_t left = (size_t)(SIZE - at), run = n - i < left ? n - i : left;
        const float* s = _ring + 2 * at + ch;
        float*       d = out + 2 * i + ch;
        if (step == 0.0f) for (size_t k = 0; k < run; k++) d[2 * k] = s[2 * k];
        else              for (size_t k = 0; k < run; k++) { d[2 * k] += gain * s[2 * k]; gain += step; }
        i += run;
        at = 0;
    }
}

void IRAM_ATTR Delay::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_ring || _numChannels != 2 || numSamples == 0 || numSamples > DSP_FRAME_SIZE) return;
    const int n = (int)numSamples, from = _write, had = _valid, first = n < SIZE - from ? n : SIZE - from;
    memcpy(_ring + 2 * from, samples, (size_t)first * 2 * sizeof(float));
    memcpy(_ring, samples + 2 * first, (size_t)(n - first) * 2 * sizeof(float));
    _write = from + n < SIZE ? from + n : from + n - SIZE;
    _valid = had + n < SIZE ? had + n : SIZE;

    if (!had) { _now[0] = _to[0]; _now[1] = _to[1]; }   // nothing was heard yet: nothing to fade from
    if (!(_now[0] | _now[1] | _to[0] | _to[1])) return;
    memset(samples, 0, numSamples * 2 * sizeof(float));
    const float step = 1.0f / (float)n;
    for (int ch = 0; ch < 2; ch++) {
        if (_now[ch] == _to[ch]) { read(samples, ch, from, _to[ch], had, numSamples, 1.0f, 0.0f); continue; }
        read(samples, ch, from, _now[ch], had, numSamples, 1.0f, -step);
        read(samples, ch, from, _to[ch],  had, numSamples, 0.0f, step);
        _now[ch] = _to[ch];
    }
}

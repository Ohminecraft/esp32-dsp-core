/** @file stereo_width.cpp — see stereo_width.h */
#include "stereo_width.h"
#include "dsp_pipeline.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"

void StereoWidth::setWidth(int32_t percent) { _width = percent < 0 ? 0 : percent > 200 ? 200 : percent; }

void StereoWidth::setMonoBass(int32_t hz) {
    _monoBass = hz < 0 ? 0 : hz > 500 ? 500 : hz;
    const int32_t corner = _monoBass < 20 ? 20 : _monoBass;
    if (!_monoBass || corner == _corner) return;
    if (_filtered == 0.0f) _highPass.reset();           // it has not run for a while
    _corner = corner;
    design();
}

void StereoWidth::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _guardCoef = calc_envelope_coeff_f((float)sampleRate, 40.0f);
    _glide     = calc_envelope_coeff_f((float)sampleRate, 40.0f);
    design();
    reset();
}

void StereoWidth::design() { if (_corner) _highPass.design(EQ_FILTER_TYPE_HIGH_PASS, (float)_corner, _q, 0.0f, (float)_sampleRate); }

void StereoWidth::useFilterForm() {
    _highPass.setForm(_filterForm);
    design();
}

void StereoWidth::reset() {
    _highPass.reset();
    const float w = (float)_width * 0.01f;
    _side     = _monoBass ? 0.0f : w;
    _filtered = _monoBass ? w : 0.0f;
    _guard    = 1.0f;
}

void IRAM_ATTR StereoWidth::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_scratchpad || _numChannels != 2 || numSamples == 0 || numSamples > DSP_FRAME_SIZE) return;
    const int   n = (int)numSamples;
    const float w = (float)_width * 0.01f, toSide = _monoBass ? 0.0f : w, toFiltered = _monoBass ? w : 0.0f;
    float side = _side, filtered = _filtered;
    if (side == 1.0f && toSide == 1.0f && filtered == 0.0f) return;
    float* const s = _scratchpad->buf1; float* const h = s + n;
    for (int i = 0; i < n; i++) s[i] = 0.5f * (samples[2 * i] - samples[2 * i + 1]);
    const bool filter = filtered != 0.0f || toFiltered != 0.0f;
    if (filter) { memcpy(h, s, (size_t)n * sizeof(float)); _highPass.processPlanarChannel(h, n, 0); }
    else memset(h, 0, (size_t)n * sizeof(float));

    const float glide = _glide;
    float guard = _guard;
    for (int i = 0; i < n; i++) {
        side += glide * (toSide - side); filtered += glide * (toFiltered - filtered);
        const float add = side * s[i] + filtered * h[i] - s[i], l = samples[2 * i], r = samples[2 * i + 1];
        const float needL = boost_headroom_scale(l, add, HEADROOM_CEIL), needR = boost_headroom_scale(r, -add, HEADROOM_CEIL);
        guard = headroom_guard_step(guard, needL < needR ? needL : needR, _guardCoef);
        samples[2 * i]     = l + guard * add;
        samples[2 * i + 1] = r - guard * add;
    }
    _guard    = guard;
    _side     = fabsf(toSide - side) < 1e-5f ? toSide : side;
    _filtered = fabsf(toFiltered - filtered) < 1e-5f ? toFiltered : filtered;
}

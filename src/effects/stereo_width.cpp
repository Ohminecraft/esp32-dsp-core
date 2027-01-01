/** @file stereo_width.cpp — see stereo_width.h */
#include "stereo_width.h"
#include "dsp_pipeline.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"

static int32_t within(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void StereoWidth::setWidth(int32_t percent) { _width = within(percent, 0, 200); }

void StereoWidth::setMonoBass(int32_t hz) {
    _monoBass = within(hz, 0, 500);
    const int32_t corner = _monoBass < 20 ? 20 : _monoBass;
    if (!_monoBass || corner == _corner) return;
    if (_filtered == 0.0f) _highPass.reset();           // it has not run for a while
    _corner = corner;
    design();
}

void StereoWidth::setStrength(int32_t percent) { _strength = within(percent, 0, 100); }
void StereoWidth::setSpacing (int32_t cm)      { _spacing  = within(cm, 5, 100);  aim(); }
void StereoWidth::setDistance(int32_t cm)      { _distance = within(cm, 30, 500); aim(); }

void StereoWidth::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _guardCoef = calc_envelope_coeff_f((float)sampleRate, 40.0f);
    _glide     = calc_envelope_coeff_f((float)sampleRate, 40.0f);
    design();
    reset();
}

void StereoWidth::design() {
    if (_corner) _highPass.design(EQ_FILTER_TYPE_HIGH_PASS, (float)_corner, _q, 0.0f, (float)_sampleRate);
    _lowCoef = 1.0f - expf(-6.2831853f * _lowHz / (float)_sampleRate);
    aim();
}

/** From the place of the listener to the delay and the low-pass of the loop. */
void StereoWidth::aim() {
    const float angle = atanf(0.5f * (float)_spacing / (float)_distance);
    const float itd   = _headCm * 0.01f / 343.0f * (sinf(angle) + angle) * (float)_sampleRate;      // samples
    _toDelay = fminf(fmaxf(0.8f * itd, 1.0f), (float)(LINE - 2));
    const float slow = 1.51f * itd - _toDelay;          // what the low-pass has to add at low tones
    _toDamp = slow > 0.0f ? 1.0f / (1.0f + slow) : 1.0f;
}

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
    _cross    = (float)_strength * _most * 1e-4f;
    _delay    = _toDelay;
    _damp     = _toDamp;
    _low = _damped = 0.0f;
    memset(_line, 0, sizeof(_line));
}

template <bool LOOP> __attribute__((always_inline)) inline void StereoWidth::run(float* __restrict samples, const float* __restrict s, const float* __restrict h, int n) {
    const float w = (float)_width * 0.01f, toSide = _monoBass ? 0.0f : w, toFiltered = _monoBass ? w : 0.0f, glide = _glide, release = _guardCoef;
    const float toCross = (float)_strength * _most * 1e-4f, delayStep = (_toDelay - _delay) / (float)n, dampStep = (_toDamp - _damp) / (float)n, lowCoef = _lowCoef;
    float side = _side, filtered = _filtered, guard = _guard, cross = _cross, delay = _delay, damp = _damp, low = _low, damped = _damped;
    float* const line = _line;
    int at = _at;
    for (int i = 0; i < n; i++) {
        side += glide * (toSide - side); filtered += glide * (toFiltered - filtered);
        float out = side * s[i] + filtered * h[i];
        if (LOOP) {
            cross += glide * (toCross - cross); delay += delayStep; damp += dampStep;
            low   += lowCoef * (out - low);
            const int   whole = (int)delay;
            const float a = line[(at - whole) & (LINE - 1)], b = line[(at - whole - 1) & (LINE - 1)];
            damped += damp * (a + (delay - (float)whole) * (b - a) - damped);
            const float back = cross * damped;
            line[at] = out - low + back;
            at  = (at + 1) & (LINE - 1);
            out += 2.0f * back;
        }
        const float add = out - s[i], l = samples[2 * i], r = samples[2 * i + 1];
        const float needL = boost_headroom_scale(l, add, HEADROOM_CEIL), needR = boost_headroom_scale(r, -add, HEADROOM_CEIL);
        guard = headroom_guard_step(guard, needL < needR ? needL : needR, release);
        samples[2 * i]     = l + guard * add;
        samples[2 * i + 1] = r - guard * add;
    }
    _guard    = guard;
    _side     = fabsf(toSide - side) < 1e-5f ? toSide : side;
    _filtered = fabsf(toFiltered - filtered) < 1e-5f ? toFiltered : filtered;
    if (!LOOP) return;
    _cross = fabsf(toCross - cross) < 1e-5f ? toCross : cross;
    _delay = _toDelay; _damp = _toDamp; _low = low; _damped = damped; _at = at;
}

void IRAM_ATTR StereoWidth::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_scratchpad || _numChannels != 2 || numSamples == 0 || numSamples > DSP_FRAME_SIZE) return;
    const int n = (int)numSamples;
    const bool loop = _cross != 0.0f || _strength != 0;
    if (!loop && _side == 1.0f && _width == 100 && !_monoBass && _filtered == 0.0f) return;
    float* const s = _scratchpad->buf1; float* const h = s + n;
    for (int i = 0; i < n; i++) s[i] = 0.5f * (samples[2 * i] - samples[2 * i + 1]);
    if (_filtered != 0.0f || _monoBass) { memcpy(h, s, (size_t)n * sizeof(float)); _highPass.processPlanarChannel(h, n, 0); }
    else memset(h, 0, (size_t)n * sizeof(float));
    if (!loop) { run<false>(samples, s, h, n); return; }
    if (_cross == 0.0f) { memset(_line, 0, sizeof(_line)); _low = _damped = 0.0f; _delay = _toDelay; _damp = _toDamp; }        // it has not run for a while
    run<true>(samples, s, h, n);
}

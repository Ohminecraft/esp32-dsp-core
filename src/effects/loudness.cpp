/** @file loudness.cpp — see loudness.h */
#include "loudness.h"
#include "dsp_pipeline.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"
#include <math.h>
#include <string.h>

// Gains of the three filters for a level 0, 5, 10 ... 40 phon below the reference
static constexpr int   PHON_STEP = 5, STEPS = 8;
static constexpr float LOW_HZ = 27.5f, MID_HZ = 133.5f, TREBLE_HZ = 8988.0f, TREBLE_Q = 0.745f;
static const float GAINS[STEPS + 1][3] = {
    { 0.0f,    0.0f,    0.0f    }, { 0.0796f, 0.2939f, 0.1397f }, { 0.3290f, 0.5920f, 0.2866f }, { 0.8332f,  0.8688f, 0.4362f },
    { 1.6976f, 1.0911f, 0.5850f }, { 3.0479f, 1.2184f, 0.7302f }, { 5.0255f, 1.2048f, 0.8695f }, { 7.7742f,  1.0022f, 1.0005f },
    { 11.4169f, 0.5669f, 1.1199f } };

static float within(float v, float lo, float hi) { return fminf(fmaxf(v, lo), hi); }      // also stops NaN

void Loudness::setStrength (int32_t percent) { _strength  = percent < 0 ? 0 : percent > 100 ? 100 : percent; }
void Loudness::setFullScale(float db)        { _fullScale = within(db, 70.0f, 120.0f); }
void Loudness::setReference(float phon)      { _reference = within(phon, 60.0f, 90.0f); }
void Loudness::setMaxBoost (float db)        { _maxBoost  = within(db, 0.0f, 20.0f); }

float Loudness::lufs(float power) { return power > 3e-10f ? OFFSET + 10.0f * log10f(power) : -96.0f; }

void Loudness::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    design();
    reset();
}

void Loudness::design() {
    const float fs = (float)_sampleRate, pi = (float)M_PI;
    // BS.1770 gives coefficients for 48 kHz. As analog filters they are a shelf of 4 dB whose poles are at 1682 Hz and a high-pass at
    // 38.1 Hz (Q 0.5). The shelf here is named by its middle.
    const float middle = tanf(pi * 1681.974f / fs) / powf(10.0f, 3.99984f / 80.0f);
    _shelf.design(EQ_FILTER_TYPE_HIGH_SHELF, atanf(middle) * fs / pi, 1.0002f, 3.99984f, fs);
    _rumble.design(EQ_FILTER_TYPE_HIGH_PASS, 38.13547f, 0.500327f, 0.0f, fs);
    _treble.design(EQ_FILTER_TYPE_HIGH_PASS, TREBLE_HZ, TREBLE_Q, 0.0f, fs);
    _lowCoef   = 1.0f - expf(-2.0f * pi * LOW_HZ / fs);
    _midCoef   = 1.0f - expf(-2.0f * pi * MID_HZ / fs);
    _guardCoef = calc_envelope_coeff_f(fs, 40.0f);
    _step      = _sampleRate / 10;
}

void Loudness::useFilterForm() {
    for (Biquad* f : { &_shelf, &_rumble, &_treble }) f->setForm(_filterForm);
    design();
}

void Loudness::reset() {
    for (Biquad* f : { &_shelf, &_rumble, &_treble }) f->reset();
    memset(_low, 0, sizeof(_low)); memset(_mid, 0, sizeof(_mid)); memset(_gain, 0, sizeof(_gain));
    _guard   = 1.0f;
    _power   = 0.0f;                                    // process() begins at the reference: what is added comes in slowly
    _quieter = 0.0f;
    _filled  = _at = _have = 0;
    _sum     = _momentary = _shortTerm = _integrated = 0.0f;
    memset(_last, 0, sizeof(_last)); memset(_binPower, 0, sizeof(_binPower)); memset(_binCount, 0, sizeof(_binCount));
}

// Every 100 ms
void IRAM_ATTR Loudness::tick() {
    const float power = _sum / (float)_step;
    _sum    = 0.0f;
    _filled = 0;
    _last[_at] = power < 1e6f ? power : 0.0f;           // also NaN
    _at = _at + 1 < LAST ? _at + 1 : 0;
    if (_have < LAST) _have++;

    float sum = 0.0f, last4 = 0.0f;
    for (int k = 1; k <= _have; k++) {
        sum += _last[_at >= k ? _at - k : _at - k + LAST];
        if (k == 4) last4 = sum;
    }
    _shortTerm = sum / (float)_have;
    _momentary = _have < 4 ? _shortTerm : 0.25f * last4;
    if (_have < 4) return;

    const float db = OFFSET + fast_energy_sq_to_db(_momentary);
    if (db >= -70.0f) {
        const int bin = (int)(db + 70.0f);
        _binPower[bin < BINS ? bin : BINS - 1] += _momentary;
        _binCount[bin < BINS ? bin : BINS - 1]++;
    }
    float all = 0.0f, counts = 0.0f;
    for (int b = 0; b < BINS; b++) { all += _binPower[b]; counts += (float)_binCount[b]; }
    if (counts == 0.0f) return;
    const float gate = 0.1f * all / counts;
    all = counts = 0.0f;
    for (int b = 0; b < BINS; b++) {
        const float n = (float)_binCount[b];
        if (_binPower[b] >= gate * n) { all += _binPower[b]; counts += n; }
    }
    _integrated = all / counts;
}

void IRAM_ATTR Loudness::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_scratchpad || _numChannels != 2 || numSamples == 0 || numSamples > DSP_FRAME_SIZE) return;
    const int n = (int)numSamples;
    float* const l  = _scratchpad->buf1;  float* const r  = l + n;
    float* const wl = _scratchpad->buf2;  float* const wr = wl + n;
    for (int i = 0; i < n; i++) { l[i] = samples[2 * i]; r[i] = samples[2 * i + 1]; }

    // How loud it is
    _shelf.processPlanarTo(l, r, wl, wr, n);
    _rumble.processPlanar(wl, wr, n);
    float power = 0.0f;
    for (int i = 0; i < n; ) {
        const int to = n - i < _step - _filled ? n : i + _step - _filled;
        float sum = 0.0f;
        _filled += to - i;
        for (; i < to; i++) sum += wl[i] * wl[i] + wr[i] * wr[i];
        _sum  += sum;
        power += sum;
        if (_filled == _step) tick();
    }
    power /= (float)n;
    if (!(_power > 0.0f)) {
        const float start = fast_db_to_gain(_reference - _fullScale - OFFSET);
        _power = start * start;
    }
    if (power < 1e6f && OFFSET + fast_energy_sq_to_db(power) > _gateDb)
        _power += (power - _power) * (float)(n * 1000) / ((float)_sampleRate * _averageMs);

    // How much quieter that is than the reference, and the gains that belong to it
    float quieter = (_reference - _fullScale - OFFSET - fast_energy_sq_to_db(_power)) * (float)_strength * 0.01f;
    const float most = fminf(_maxBoost * (1.0f / DB_PER_PHON), (float)(PHON_STEP * STEPS));
    quieter  = quieter > 0.0f ? (quieter < most ? quieter : most) : 0.0f;
    _quieter = quieter;
    const float place = quieter * (1.0f / (float)PHON_STEP);
    const int   k     = place < (float)(STEPS - 1) ? (int)place : STEPS - 1;
    float gain[3], step[3];
    for (int j = 0; j < 3; j++) {
        gain[j]  = _gain[j];
        _gain[j] = GAINS[k][j] + (place - (float)k) * (GAINS[k + 1][j] - GAINS[k][j]);
        step[j]  = (_gain[j] - gain[j]) / (float)n;
    }

    // What is added. It never takes the sum above full scale
    _treble.processPlanar(l, r, n);
    const float low = _lowCoef, mid = _midCoef;
    float al = _low[0], ar = _low[1], bl = _mid[0], br = _mid[1], guard = _guard;
    for (int i = 0; i < n; i++) {
        const float xl = samples[2 * i], xr = samples[2 * i + 1];
        al += low * (xl - al);  ar += low * (xr - ar);
        bl += mid * (xl - bl);  br += mid * (xr - br);
        gain[0] += step[0]; gain[1] += step[1]; gain[2] += step[2];
        const float addL = gain[0] * al + gain[1] * bl + gain[2] * l[i], addR = gain[0] * ar + gain[1] * br + gain[2] * r[i];
        const float needL = boost_headroom_scale(xl, addL, HEADROOM_CEIL), needR = boost_headroom_scale(xr, addR, HEADROOM_CEIL);
        guard = headroom_guard_step(guard, needL < needR ? needL : needR, _guardCoef);
        samples[2 * i]     = xl + guard * addL;
        samples[2 * i + 1] = xr + guard * addR;
    }
    _low[0] = al; _low[1] = ar; _mid[0] = bl; _mid[1] = br;
    _guard = guard;
}

/** @file leveler.cpp — see leveler.h */
#include "leveler.h"
#include "dsp_pipeline.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"

static constexpr int PAUSE_MAX = 1000000;

static float within(float v, float lo, float hi) { return fminf(fmaxf(v, lo), hi); }      // also stops NaN

void Leveler::setTarget  (float lufs)    { _target   = within(lufs, -40.0f, -8.0f); }
void Leveler::setMaxBoost(float db)      { _maxBoost = within(db, 0.0f, 20.0f); }
void Leveler::setMaxCut  (float db)      { _maxCut   = within(db, 0.0f, 24.0f); }
void Leveler::setTime    (float seconds) { _time     = within(seconds, 1.0f, 60.0f); }

void Leveler::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _meter.design(sampleRate);
    _meter.reset();
    _quiet = PAUSE_MAX;                                 // a new sample rate is most likely another piece: the gain stays until it is measured
}

void Leveler::useFilterForm() {
    _meter.setForm(_filterForm);
    _meter.design(_sampleRate);
}

void Leveler::reset() {
    _meter.reset();
    _loudest = _before = _power = _peak = _gainDb = 0.0f;
    _gain  = 1.0f;
    _count = _quiet = 0;
    _known = false;
}

// Every 100 ms
void IRAM_ATTR Leveler::step(float power) {
    if (KMeter::OFFSET + 0.5f * exact_linear_to_db(power) < _gateDb) {
        if (_quiet < PAUSE_MAX) _quiet++;
        return;
    }
    if ((float)_quiet >= _gap * 10.0f) _count = 0;
    _quiet = 0;
    const int most = (int)(_time * 10.0f);
    _count = _count < most ? _count + 1 : most;
    _known = _count >= (most < KMeter::LAST ? most : KMeter::LAST);
    _power += (power - _power) / (float)_count;
    const float loud = _meter.shortTerm * exact_db_to_gain(-2.0f * _jump);
    if (_power < loud) _power = loud;
}

void IRAM_ATTR Leveler::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_scratchpad || _numChannels != 2 || numSamples == 0 || numSamples > DSP_FRAME_SIZE) return;
    const int n = (int)numSamples;
    float* const l  = _scratchpad->buf1;  float* const r  = l + n;
    float* const wl = _scratchpad->buf2;  float* const wr = wl + n;
    float top = 0.0f;
    for (int i = 0; i < n; i++) {
        const float a = fabsf(l[i] = samples[2 * i]), b = fabsf(r[i] = samples[2 * i + 1]);
        if (a > top) top = a;
        if (b > top) top = b;
    }

    // The volume may be some blocks ahead of the music, by the lookahead in between. Its largest gain within the last steps makes the
    // music quieter than it is for a moment, never louder
    const float volume = _volume ? _volume->gain() : 1.0f;
    if (volume > _loudest) _loudest = volume;
    const float most = _loudest > _before ? _loudest : _before;
    _meter.block(l, r, wl, wr, n, most > 1e-6f ? 1.0f / (most * most) : 0.0f, [&](float power) __attribute__((always_inline)) {
        step(power);
        _before  = _loudest;
        _loudest = volume;
    });

    const float seconds = (float)n / (float)_sampleRate;
    float want = 0.0f;
    if (_count) {
        want = _target - KMeter::OFFSET - 0.5f * exact_linear_to_db(_power);
        want = want > _maxBoost ? _maxBoost : want < -_maxCut ? -_maxCut : want;
    }
    _peak *= exact_db_to_gain(-_peakFall * seconds);
    if (top > _peak) _peak = top < 1e6f ? top : 0.0f;
    const float room = _peak < HEADROOM_CEIL ? exact_linear_to_db(HEADROOM_CEIL) - exact_linear_to_db(_peak) : 0.0f;
    if (want > room) want = room;
    float db = _gainDb;
    if (want > db) { if (_known) { db += _rise * seconds; if (db > want) db = want; } }
    else           { db -= _fall * seconds; if (db < want) db = want; }
    if (db > room) db = room;                           // a higher peak than before: at once

    float g = _gain;
    const float to = db == 0.0f ? 1.0f : exact_db_to_gain(db), highest = g > to ? g : to;
    _gainDb = db;
    _gain   = to;
    if (g == 1.0f && to == 1.0f) return;
    float by = (to - g) / (float)n;
    if (highest <= 1.0f || highest * top <= HEADROOM_CEIL) {
        for (int i = 0; i < n; i++) { g += by; samples[2 * i] = l[i] * g; samples[2 * i + 1] = r[i] * g; }
        return;
    }
    for (int i = 0; i < n; i++) {
        g += by;
        const float a = fabsf(l[i]), b = fabsf(r[i]), x = a > b ? a : b;
        if (g > 1.0f && x * g > HEADROOM_CEIL) {        // down with the wave as far as it needs, then on to where the gain goes
            g  = x < HEADROOM_CEIL ? HEADROOM_CEIL / x : 1.0f;
            by = i + 1 < n && to < g ? (to - g) / (float)(n - 1 - i) : 0.0f;
        }
        samples[2 * i]     = l[i] * g;
        samples[2 * i + 1] = r[i] * g;
    }
}

/** @file crossover.cpp — see crossover.h */
#include "crossover.h"
#include <math.h>
#include <string.h>
#include "dsp_pipeline.h"

// ── A band ──────────────────────────────────────────────────────────────────

static const float NEAR = 1.25f;                    // a frequency that moves by less goes on without a pause

const char* CrossoverBand::getName() const {
    return _number == XOVER_LOW ? "Crossover low" : _number == XOVER_MID ? "Crossover mid" : "Crossover high";
}
uint8_t CrossoverBand::getModuleId() const { return _owner.getModuleId(); }

void CrossoverBand::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    reset();
    design(_set[_used]);
}

void CrossoverBand::reset() {
    if (_change) _used ^= 1;
    _change = _plays = false;
    for (Biquad& f : _set[_used].f) f.reset();
}

void CrossoverBand::design(Set& to) {
    const float fs = (float)_sampleRate;
    for (uint8_t i = 0; i < to.n; i++) {
        const Section& s = to.s[i];
        Biquad& f = to.f[i];
        f.setForm(_owner.filterForm());
        switch (s.kind) {
            case ALL_PASS:  f.designAllPass(s.hz, s.q, fs); break;
            case ALL_PASS1: f.designAllPass1(s.hz, fs); break;
            default:
                f.design(s.kind == LOW_PASS ? EQ_FILTER_TYPE_LOW_PASS : s.kind == HIGH_PASS ? EQ_FILTER_TYPE_HIGH_PASS :
                         s.kind == LOW_PASS1 ? EQ_FILTER_TYPE_LOW_PASS_ORDER1 : EQ_FILTER_TYPE_HIGH_PASS_ORDER1, s.hz, s.q, 0.0f, fs);
        }
    }
}

void CrossoverBand::designAgain() {
    design(_set[_used]);
    if (_change) design(_set[_used ^ 1]);
}

void CrossoverBand::set(const Section* s, uint8_t n, float gain) {
    _gain = gain;
    const auto like = [&](const Set& is, float near) {
        bool same = is.n == n;
        for (uint8_t i = 0; same && i < n; i++)
            same = is.s[i].kind == s[i].kind && is.s[i].q == s[i].q && is.s[i].hz <= s[i].hz * near && s[i].hz <= is.s[i].hz * near;
        return same;
    };
    if (like(_set[_change ? _used ^ 1 : _used], 1.0f)) return;
    const bool pause = _plays && (_change || !like(_set[_used], NEAR));
    Set& to = _set[pause ? _used ^ 1 : _used];
    to.n = n;
    memcpy(to.s, s, n * sizeof(Section));
    design(to);
    _change = pause;
}

void IRAM_ATTR CrossoverBand::process(float* __restrict samples, size_t numSamples) {
    if (!_owner.isEnabled() || !_scratchpad || numSamples == 0) return;
    const float to = _change ? 0.0f : _gain;
    float g = _plays ? _now : to;
    Set& set = _set[_used];
    if (g == 0.0f && to == 0.0f) {
        memset(samples, 0, numSamples * 2 * sizeof(float));
    } else {
        float *l = _scratchpad->buf5, *r = _scratchpad->buf5 + DSP_FRAME_SIZE;
        for (size_t i = 0; i < numSamples; i++) { l[i] = samples[2 * i]; r[i] = samples[2 * i + 1]; }
        for (uint8_t i = 0; i < set.n; i++) set.f[i].processPlanar(l, r, numSamples);
        const float step = (to - g) / (float)numSamples;
        for (size_t i = 0; i < numSamples; i++) {
            g += step;
            samples[2 * i]     = g * l[i];
            samples[2 * i + 1] = g * r[i];
        }
    }
    _now   = to;
    _plays = true;
    if (!_change) return;
    _change = false;
    _used  ^= 1;
    for (Biquad& f : _set[_used].f) f.reset();
}

// ── The block ───────────────────────────────────────────────────────────────

static int32_t within(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void Crossover::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    for (CrossoverBand& b : _band) b.init(sampleRate, numChannels);
    update();
}

void Crossover::setWays(int32_t ways) { _ways = within(ways, 2, 3); update(); }

void Crossover::setLink(int32_t on) {
    _link = on != 0;
    if (_link) for (int e : { 0, 2 }) { _freq[e + 1] = _freq[e]; _filter[e + 1] = _filter[e]; }
    update();
}

void Crossover::setFreq(int edge, int32_t hz) {
    if (edge < 0 || edge >= XOVER_EDGES) return;
    _freq[edge] = within(hz, 20, 20000);
    if (_link) _freq[edge ^ 1] = _freq[edge];
    update();
}

void Crossover::setFilter(int edge, int32_t filter) {
    if (edge < 0 || edge >= XOVER_EDGES) return;
    _filter[edge] = within(filter, 0, XOVER_FILTERS - 1);
    if (_link) _filter[edge ^ 1] = _filter[edge];
    update();
}

void Crossover::setGain(int band, float dB) {
    if (band < 0 || band >= XOVER_BANDS || isnan(dB)) return;
    _gain[band] = dB < -24.0f ? -24.0f : dB > 24.0f ? 24.0f : dB;
    update();
}

void Crossover::setInvert(int band, int32_t on) {
    if (band < 0 || band >= XOVER_BANDS) return;
    _invert[band] = on != 0;
    update();
}

float Crossover::factor(int band) const {
    if (band == XOVER_MID && _ways < 3) return 0.0f;
    const float g = _gain[band] == 0.0f ? 1.0f : powf(10.0f, _gain[band] / 20.0f);
    return _invert[band] ? -g : g;
}

uint8_t Crossover::sections(int band, CrossoverBand::Section* s) const {
    uint8_t n = 0;
    // Bessel: each section has a frequency of its own, above that of a low-pass and as far below that of a high-pass, measured on the
    // analog scale. Calculated from the poles of the polynomial, 3 dB down at 1.
    const auto add = [&](int edge, bool high, float q, float scale = 1.0f) {
        const float hz = (float)_freq[edge], fs = (float)_sampleRate;
        s[n++] = { (uint8_t)(q > 0.0f ? (high ? CrossoverBand::HIGH_PASS : CrossoverBand::LOW_PASS) : (high ? CrossoverBand::HIGH_PASS1 : CrossoverBand::LOW_PASS1)),
                   scale == 1.0f ? hz : fs / (float)M_PI * atanf((high ? 1.0f / scale : scale) * tanf((float)M_PI * hz / fs)), q };
    };
    const auto filter = [&](int edge, bool high) {
        switch (_filter[edge]) {
            case XOVER_LR12:     add(edge, high, 0.5f); break;
            case XOVER_LR24:     for (int i = 0; i < 2; i++) add(edge, high, _q4); break;
            case XOVER_LR48:     for (int i = 0; i < 2; i++) { add(edge, high, _q8a); add(edge, high, _q8b); } break;
            case XOVER_BW12:     add(edge, high, 0.70711f); break;
            case XOVER_BW18:     add(edge, high, 0.0f); add(edge, high, 1.0f); break;
            case XOVER_BW24:     add(edge, high, 0.54120f); add(edge, high, 1.30656f); break;
            case XOVER_BESSEL12: add(edge, high, 0.57735f, 1.27202f); break;
            default:             add(edge, high, 0.52194f, 1.43017f); add(edge, high, 0.80554f, 1.60336f); break;
        }
    };
    // What the two sides of a Linkwitz-Riley filter add up to
    const auto both = [&](int edge) {
        const float hz = (float)_freq[edge];
        switch (_filter[edge]) {
            case XOVER_LR12: s[n++] = { CrossoverBand::ALL_PASS1, hz, 0.0f }; break;
            case XOVER_LR24: s[n++] = { CrossoverBand::ALL_PASS, hz, _q4 }; break;
            default:         s[n++] = { CrossoverBand::ALL_PASS, hz, _q8a }; s[n++] = { CrossoverBand::ALL_PASS, hz, _q8b }; break;
        }
    };
    const bool three = _ways == 3, flat = three && _link && _filter[2] <= XOVER_LR48;
    if (band == XOVER_LOW) {
        filter(0, false);
        if (flat) both(2);
    } else if (band == XOVER_MID) {
        if (three) { filter(1, true); filter(2, false); }
    } else {
        if (!three || flat) filter(1, true);
        if (three) filter(3, true);
    }
    return n;
}

void Crossover::update() {
    CrossoverBand::Section s[CrossoverBand::MAX_SECTIONS];
    for (int b = 0; b < XOVER_BANDS; b++) {
        const uint8_t n = sections(b, s);
        _band[b].set(s, n, factor(b));
    }
}

/** @file crossover.cpp — see crossover.h */
#include "crossover.h"

static int32_t within(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void Crossover::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    for (ParametricEQ& e : _eq) {
        e.setNumBand(4);
        e.init(sampleRate, numChannels);
        e.enable();
    }
    reset();
    design(_eq[_used]);
    _usedHz = _freq;
}

void Crossover::reset() {
    if (_change) { _used ^= 1; _usedHz = _freq; }
    _change = _fadeIn = _plays = false;
    for (ParametricEQ& e : _eq) e.reset();
}

void Crossover::setType(int32_t type)   { set(_type,  within(type, 0, 1)); }
void Crossover::setSlope(int32_t slope) { set(_slope, within(slope, 0, 1)); }
void Crossover::setFreq(int32_t hz)     { set(_freq,  within(hz, 20, 20000)); }

void Crossover::set(int32_t& value, int32_t to) {
    if (value == to) return;
    value = to;
    const bool near = &value == &_freq && _freq * 4 <= _usedHz * 5 && _usedHz * 4 <= _freq * 5;
    if (_plays && (_change || !near)) {
        design(_eq[_used ^ 1]);
        _change = true;
    } else {
        design(_eq[_used]);
        _usedHz = _freq;
    }
}

void Crossover::changeQ() {
    const ParametricEQ& eq = _eq[_change ? _used ^ 1 : _used];
    bool same = true;
    for (int i = 0; i < 4; i++) same = same && (bandQ(i) == 0.0f || eq.getBandParams(i).Q == wire(bandQ(i)));
    if (same) return;
    design(_eq[_plays ? _used ^ 1 : _used]);
    _change = _plays;
}

void Crossover::design(ParametricEQ& eq) {
    for (uint8_t i = 0; i < 4; i++) {
        EQFilterParams b = eq.getBandParams(i);
        const bool on = bandQ(i) > 0.0f;
        if (!on && !b.enabled) continue;
        b.enabled = on;
        b.type    = _type ? EQ_FILTER_TYPE_HIGH_PASS : EQ_FILTER_TYPE_LOW_PASS;
        b.f0      = (uint16_t)_freq;
        b.gain    = 0;
        if (on) b.Q = wire(bandQ(i));
        eq.setBand(i, b);
    }
}

void IRAM_ATTR Crossover::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;
    ParametricEQ& eq = _eq[_used];
    eq.setScratchpad(_scratchpad);
    eq.process(samples, numSamples);
    _plays = true;
    if (!_change && !_fadeIn) return;

    // In and out in the same block if a change follows at once: a quarter of the level in the middle, silence at both ends
    const float step = 1.0f / (float)numSamples;
    const int   chs  = _numChannels;
    for (size_t i = 0; i < numSamples; i++) {
        const float up = _fadeIn ? step * (float)i : 1.0f, down = _change ? 1.0f - step * (float)(i + 1) : 1.0f;
        for (int ch = 0; ch < chs; ch++) *samples++ *= up * down;
    }
    _fadeIn = _change;
    if (!_change) return;
    _change = false;
    _used  ^= 1;
    _usedHz = _freq;
    _eq[_used].reset();
}

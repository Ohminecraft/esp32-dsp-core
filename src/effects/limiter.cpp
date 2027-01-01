/**
 * @file limiter.cpp
 * @brief True-peak limiter, see limiter.h
 *
 * Side chain, once for a group of 4 samples and for both channels together:
 *
 *   largest true peak -> ceiling / peak -> lowest of the last groups -> release -> two moving averages -> gain
 *
 * The averages are as long as the lowest value is held, less one group. So all that they average is already at or below what a
 * peak needs when it leaves the delay line, and the gain has come down in a curve without corners. That holds for any signal:
 * there is no attack time that can be too long.
 *
 * True peak: at 44.1 and 48 kHz three points between two samples, at 96 kHz one. They read a tone up to 15 kHz at most 0.4 dB
 * too low and 0.1 dB too high; the samples themselves are always read exactly.
 */

#include "limiter.h"
#include "dsp_pipeline.h"
#include <float.h>
#include <math.h>
#include <string.h>

static const uint32_t ONE = 1u << 24;           // gain 1.0 in the averages

// Interpolation: least largest error up to 0.4 (12 taps) and 0.25 (8 taps) of the sample rate. s: sum of the two samples that are
// equally far from the middle, d: their difference, from the outside to the inside. The points at 1/4 and 3/4 are q(s) + r(d) and
// q(s) - r(d), so the larger one of them is |q| + |r|.
static const float HALF[6]  = { -0.014435f, 0.027249f, -0.052608f, 0.097220f, -0.192958f, 0.629997f };
static const float QUART[6] = { -0.010250f, 0.0193755f, -0.037486f, 0.069619f, -0.140706f, 0.595520f };
static const float SKEW[6]  = { -0.000407f, 0.0010115f, -0.002587f, 0.006848f, -0.023320f, 0.297619f };
static const float HALF96[4] = { -0.007477f, 0.041144f, -0.144649f, 0.610743f };

static float within(float v, float lo, float hi) { return fminf(fmaxf(v, lo), hi); }        // NaN: lo

void Limiter::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    if (!_ring) _ring = (float*)PSRAM_MALLOC(RING * 2 * sizeof(float));
    setCeiling(_ceilingDb);
    setRelease(_releaseMs);
    _delay = 0;
    setLookahead(_lookaheadMs);
}

void Limiter::setCeiling(float db) {
    _ceilingDb = within(db, -24.0f, 0.0f);
    _ceiling   = powf(10.0f, _ceilingDb / 20.0f);
}

volatile float Limiter::s_battery = 0.0f;
void Limiter::setBattery(float part) { s_battery = within(part, 0.0f, 1.0f); }

void Limiter::setBatteryCut(float db) {
    _batteryDb   = within(db, 0.0f, 24.0f);
    _batteryPart = 1.0f - powf(10.0f, -_batteryDb / 20.0f);
}

void Limiter::setRelease(float ms) {
    _releaseMs = within(ms, 10.0f, 2000.0f);
    _back      = 1.0f - expf(-1000.0f * GROUP / (_releaseMs * (float)_sampleRate));
}

void Limiter::setLookahead(float ms) {
    _lookaheadMs = within(ms, 0.5f, 5.0f);
    const int groups = (int)ceilf(_lookaheadMs * (float)_sampleRate / (1000.0f * GROUP) - 0.001f);
    const int delay  = GROUP * groups + TAPS / 2;
    if (delay == _delay) return;
    _delay = delay;
    _boxA  = (groups + 2) / 2;
    _boxB  = groups + 1 - _boxA;
    reset();
}

void Limiter::reset() {
    if (_ring) memset(_ring, 0, RING * 2 * sizeof(float));
    memset(_past, 0, sizeof(_past));
    _write = _first = _count = _atA = _atB = 0;
    _group = 0;
    _env = _gain = _lowest = 1.0f;
    _peak = 0.0f;
    for (int i = 0; i < HOLD / 2; i++) _a[i] = _b[i] = ONE;
    _sumA = (uint32_t)_boxA * ONE;
    _sumB = (uint32_t)_boxB * ONE;
}

float Limiter::getLevelDb() const { return 20.0f * log10f(fmaxf(_peak, 1e-6f)); }
float Limiter::getGainDb() const  { return 20.0f * log10f(fmaxf(_lowest, 1e-6f)); }

// Gain that the group which left the averages' reach ends with, from what the newest group needs
inline float Limiter::groupGain(float wanted) {
    while (_count && _low[(_first + _count - 1) & (HOLD - 1)] >= wanted) _count--;
    const int at = (_first + _count++) & (HOLD - 1);
    _low[at]   = wanted;
    _lowAt[at] = _group;
    if ((uint16_t)(_group - _lowAt[_first]) >= _boxA + _boxB) { _first = (_first + 1) & (HOLD - 1); _count--; }
    _group++;

    const float low = _low[_first];
    _env += (low - _env) * _back + 2e-7f;           // the small step takes it all the way to 1
    if (_env > low) _env = low;

    const uint32_t now = (uint32_t)(_env * (float)ONE);
    _sumA += now - _a[_atA];
    _a[_atA] = now;
    if (++_atA == _boxA) _atA = 0;
    const uint32_t mean = _sumA / (uint32_t)_boxA;
    _sumB += mean - _b[_atB];
    _b[_atB] = mean;
    if (++_atB == _boxB) _atB = 0;
    return (float)(_sumB / (uint32_t)_boxB) * (1.0f / (float)ONE);
}

void IRAM_ATTR Limiter::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_ring) return;
    const int    step   = _numChannels;
    const int    groups = (int)numSamples / GROUP;
    const bool   fine   = _sampleRate < 80000;
    float* const line   = _scratchpad->buf1;        // one channel: the samples before the block, and those of the block
    float* const peak   = _scratchpad->buf2;        // of each group

    memset(peak, 0, groups * sizeof(float));
    for (int ch = 0; ch < step && ch < 2; ch++) {
        memcpy(line, _past[ch], sizeof(_past[ch]));
        const float* x = samples + ch;
        for (size_t i = 0; i < numSamples; i++, x += step) line[TAPS - 1 + i] = *x;
        memcpy(_past[ch], line + numSamples, sizeof(_past[ch]));

        const float* s = line;                      // s[5] is the sample, the points lie between it and s[6]
        for (int g = 0; g < groups; g++) {
            float p = peak[g];
            for (int i = 0; i < GROUP; i++, s++) {
                float v = fabsf(s[5]);
                if (v > p) p = v;
                if (fine) {
                    const float s0 = s[0] + s[11], s1 = s[1] + s[10], s2 = s[2] + s[9], s3 = s[3] + s[8], s4 = s[4] + s[7], s5 = s[5] + s[6];
                    const float d0 = s[0] - s[11], d1 = s[1] - s[10], d2 = s[2] - s[9], d3 = s[3] - s[8], d4 = s[4] - s[7], d5 = s[5] - s[6];
                    v = fabsf(HALF[0] * s0 + HALF[1] * s1 + HALF[2] * s2 + HALF[3] * s3 + HALF[4] * s4 + HALF[5] * s5);
                    if (v > p) p = v;
                    v = fabsf(QUART[0] * s0 + QUART[1] * s1 + QUART[2] * s2 + QUART[3] * s3 + QUART[4] * s4 + QUART[5] * s5)
                      + fabsf(SKEW[0] * d0 + SKEW[1] * d1 + SKEW[2] * d2 + SKEW[3] * d3 + SKEW[4] * d4 + SKEW[5] * d5);
                } else {
                    v = fabsf(HALF96[0] * (s[2] + s[9]) + HALF96[1] * (s[3] + s[8]) + HALF96[2] * (s[4] + s[7]) + HALF96[3] * (s[5] + s[6]));
                }
                if (v > p) p = v;                   // not for NaN
            }
            peak[g] = p;
        }
    }

    const float cut = 1.0f - s_battery * _batteryPart;
    _cut += (cut - _cut) * 0.01f;                   // within a second or two
    if (fabsf(cut - _cut) < 1e-4f) _cut = cut;
    const float ceiling = _ceiling * _cut;
    float  most = 0.0f, lowest = 1.0f, gain = _gain;
    int    write = _write, read = (_write - _delay) & (RING - 1);
    float* io = samples;
    for (int g = 0; g < groups; g++) {
        float p = peak[g];
        if (p > FLT_MAX) p = 0.0f;                  // Inf: nothing a gain could do
        if (p > most) most = p;
        const float next = groupGain(p > ceiling ? ceiling / p : 1.0f), bend = (next - gain) * (1.0f / GROUP);
        for (int i = 0; i < GROUP; i++, io += step) {
            float* const in  = _ring + 2 * write;
            float* const out = _ring + 2 * read;
            const float  now = gain + bend * (float)i;
            for (int ch = 0; ch < step && ch < 2; ch++) { in[ch] = io[ch]; io[ch] = out[ch] * now; }
            write = (write + 1) & (RING - 1);
            read  = (read + 1) & (RING - 1);
        }
        gain = next;
        if (gain < lowest) lowest = gain;
    }
    _write  = write;
    _gain   = gain;
    _peak   = most;
    _lowest = lowest;
}

/**
 * @file exciter.cpp
 * @brief Harmonic Exciter — mid-cut + treble sparkle
 *
 * Architecture (3-band):
 *   Signal is split into 3 bands via 2 crossover points:
 *     bass   = LP(_bassFreq=250Hz)           → always passes through at 100%
 *     mid    = LP(fCut) - LP(_bassFreq)      → controlled by dry slider
 *     treble = HP(fCut)                      → wet path (harmonic generation)
 *
 *   output = in  +  mid * (dryGain - 1.0)  +  harmonic(treble) * wetGain
 *
 * Behaviour:
 *   dry=100%, wet=  0% → flat pass-through (exciter OFF)
 *   dry= 50%, wet=  0% → mid reduced ~6 dB, bass & treble untouched
 *   dry=100%, wet=100% → flat + treble harmonics added
 *   dry= 50%, wet=100% → mid cut + treble sparkle (typical use)
 */

#include "exciter.h"
#include <string.h>

// Half-band low-pass, 23 taps, Kaiser window (5.0). At 48 kHz: within 0.15 dB up to 18 kHz, -20 dB at 28 kHz, -35 dB from 30 kHz on
static constexpr float HB0 = -0.00106201f, HB1 = 0.00572776f, HB2 = -0.01667637f,
                       HB3 = 0.03921042f, HB4 = -0.08958784f, HB5 = 0.31238803f;

void Exciter::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _fCut    = 3000;
    _dry     = 100;   // % — no mid cut by default
    _wet     = 50;    // % — half treble sparkle by default
    _dryGain = 1.0f;
    _wetGain = 0.5f;
    _over    = false;
    recalcCoeffs();
    reset();
}

// What the soft clipper takes away from a straight line. Only this part makes harmonics.
__attribute__((always_inline)) static inline float IRAM_ATTR bent(float x) { return soft_clip_cubic(x) - 1.5f * x; }

// The taps beside the middle one (0.5) from the outside in, both sides alike: at[0] is the oldest of 12 samples
__attribute__((always_inline)) static inline float IRAM_ATTR halfBand(const float* at) {
    return HB0 * (at[0] + at[11]) + HB1 * (at[1] + at[10]) + HB2 * (at[2] + at[9])
         + HB3 * (at[3] + at[8])  + HB4 * (at[4] + at[7])  + HB5 * (at[5] + at[6]);
}

// _inL/_inR: the direct sound, _trbL/_trbR: what goes into the clipper
void IRAM_ATTR Exciter::addDoubled(float* __restrict io, int step, int n, float wetGain) {
    const float drive = _drive;
    for (int ch = 0; ch < (step > 1 ? 2 : 1); ch++) {
        const float* in = ch ? _inR : _inL;
        const float* treble = ch ? _trbR : _trbL;
        Late& s = _late[ch];
        for (int i = 0; i < n; i++) { s.in[LATE + i] = in[i]; s.drive[LATE + i] = treble[i] * drive; }
        for (int i = 0; i < n; i++) {
            const float x = s.drive[i];                                 // the sample in the middle of both filters
            s.rest[LATE + i] = bent(2.0f * halfBand(&s.drive[i]));      // the one between two samples
            io[i * step + ch] = s.in[i] + wetGain * (1.5f * x + 0.5f * bent(x) + halfBand(&s.rest[i]));
        }
        for (int i = 0; i < LATE; i++) { s.in[i] = s.in[n + i]; s.drive[i] = s.drive[n + i]; s.rest[i] = s.rest[n + i]; }
    }
}

void IRAM_ATTR Exciter::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;

    const int   step    = _numChannels;
    const int   ofsR    = (_numChannels > 1) ? 1 : 0;
    float       midGain = _dryGain - 1.0f;      // < 0 when dry<1.0 → attenuates mid
    const float wetGain = _wetGain, drive = _drive;

    // dry = 100%: the mid band is not touched, so its two filters are skipped. When they are needed
    // again they first run for 10 ms unused, otherwise their start-up would be heard as a thump.
    const bool    midOn = (midGain != 0.0f);
    const int32_t warm  = _sampleRate / 100;
    if (!midOn) {
        _midWarm = warm;
    } else if (_midWarm > 0) {
        if (_midWarm == warm) { _midLpf.reset(); _bassLpf.reset(); }
        _midWarm -= (int32_t)numSamples;
        midGain = 0.0f;
    }

    if (wanted() != _doubled && !_plays) _doubled = !_doubled;
    const bool change = wanted() != _doubled, fadeIn = _fadeIn;
    _plays = true;

    // Block processing: each crossover filter runs over a whole block, then one pass recombines.
    for (size_t off = 0; off < numSamples; off += BLK) {
        const size_t left = numSamples - off;
        const int    n    = (left < (size_t)BLK) ? (int)left : BLK;
        float* io = samples + off * (size_t)step;

        for (int i = 0; i < n; i++) {
            _inL[i] = io[i * step];
            _inR[i] = io[i * step + ofsR];
        }

        _trebleHpf.processPlanarTo(_inL, _inR, _trbL, _trbR, n);        // HP at fCut  → treble

        // Recombine: bass stays at 100%, mid is cut when dry < 100%, wet adds treble harmonics.
        if (midOn) {
            _midLpf.processPlanarTo(_inL, _inR, _midL, _midR, n);       // LP at fCut  → bass + mid
            _bassLpf.processPlanarTo(_inL, _inR, _bassL, _bassR, n);    // LP at 250Hz → bass only
            for (int i = 0; i < n; i++) {
                _inL[i] += (_midL[i] - _bassL[i]) * midGain;
                _inR[i] += (_midR[i] - _bassR[i]) * midGain;
            }
        }
        if (_doubled) { addDoubled(io, step, n, wetGain); continue; }
        for (int i = 0; i < n; i++) {
            io[i * step] = _inL[i] + soft_clip_cubic(_trbL[i] * drive) * wetGain;
            if (ofsR) io[i * step + 1] = _inR[i] + soft_clip_cubic(_trbR[i] * drive) * wetGain;
        }
    }

    // The other way is earlier or later: out, change over, and in again
    if (!change && !fadeIn) return;
    const float part = 1.0f / (float)numSamples;
    for (size_t i = 0; i < numSamples; i++) {
        const float gain = (fadeIn ? part * (float)i : 1.0f) * (change ? 1.0f - part * (float)(i + 1) : 1.0f);
        for (int ch = 0; ch <= ofsR; ch++) samples[i * step + ch] *= gain;
    }
    _fadeIn = change;
    if (change) { _doubled = !_doubled; memset(_late, 0, sizeof(_late)); }
}

void Exciter::reset() {
    _bassLpf.reset();
    _midLpf.reset();
    _trebleHpf.reset();
    memset(_late, 0, sizeof(_late));
    _doubled = wanted();
    _fadeIn  = _plays = false;
}

void Exciter::recalcCoeffs() {
    float fCutF = (float)_fCut;
    float fs    = (float)_sampleRate;

    // Bass/mid crossover
    _bassLpf.design(EQ_FILTER_TYPE_LOW_PASS,  _bassFreq, 0.707f, 0, fs);
    // Mid/treble crossover: user-controlled fCut
    _midLpf.design(EQ_FILTER_TYPE_LOW_PASS,   fCutF,    0.707f, 0, fs);
    _trebleHpf.design(EQ_FILTER_TYPE_HIGH_PASS, fCutF,  0.707f, 0, fs);
    _drive = _drivePercent / 100.0f;
}

void Exciter::useFilterForm() {
    for (Biquad* f : { &_bassLpf, &_midLpf, &_trebleHpf }) f->setForm(_filterForm);
    recalcCoeffs();
}

void Exciter::setCutoffFreq(int32_t freq) {
    _fCut = freq;
    recalcCoeffs();
}

void Exciter::setDry(int32_t dry_percent) {
    _dry     = dry_percent;
    _dryGain = (float)dry_percent / 100.0f;
}

void Exciter::setWet(int32_t wet_percent) {
    _wet     = wet_percent;
    _wetGain = (float)wet_percent / 100.0f;
}

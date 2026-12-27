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

void Exciter::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _fCut    = 3000;
    _dry     = 100;   // % — no mid cut by default
    _wet     = 50;    // % — half treble sparkle by default
    _dryGain = 1.0f;
    _wetGain = 0.5f;
    recalcCoeffs();
    reset();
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
        for (int i = 0; i < n; i++) {
            io[i * step] = _inL[i] + soft_clip_cubic(_trbL[i] * drive) * wetGain;
            if (ofsR) io[i * step + 1] = _inR[i] + soft_clip_cubic(_trbR[i] * drive) * wetGain;
        }
    }
}

void Exciter::reset() {
    _bassLpf.reset();
    _midLpf.reset();
    _trebleHpf.reset();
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

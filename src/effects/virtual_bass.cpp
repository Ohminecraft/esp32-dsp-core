/**
 * @file virtual_bass.cpp
 * @brief Virtual Bass — psychoacoustic bass extension, ESP32 Float32
 *
 * Cost per frame (stereo): 5 biquads on the mono bus + 2 optional dry-HPF biquads + ~25 flops.
 * No division, sqrtf or allocation in process(): 1/env comes from a bit-trick rsqrt (refreshed
 * every DECIM samples), and the cubic soft clip is a polynomial.
 */

#include "virtual_bass.h"
#include <math.h>
#include <string.h>

// ============================================================================
void VirtualBass::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    setDefaults();
    reset();
}

void VirtualBass::setDefaults() {
    _xoverHz   = 90;
    _intensity = 60;
    _evenMix   = 50;
    _gainDb100 = 0;
    _fundCutHz = 0;
    recalcFilters();
    recalcDerived();
}

void VirtualBass::reset() {
    _lpA.reset(); _lpB.reset(); _hpA.reset(); _hpB.reset();
    _hCeil.reset(); _dryHpf.reset();
    _ms = 0.0f; _invEnv = 1.0f / sqrtf(2.0f * kFloorSq); _env = sqrtf(2.0f * kFloorSq);
    _levelDb = -96.0f;
    _gainSm = _gainTgt;
    _guardGain = 1.0f;
}

// ============================================================================
bool VirtualBass::setCrossoverFreq(int32_t hz) {
    if (hz < VBASS_MIN_XOVER_HZ || hz > VBASS_MAX_XOVER_HZ) return false;
    _xoverHz = hz;
    recalcFilters();
    return true;
}

void VirtualBass::setIntensity(int32_t pct) {
    _intensity = (pct < 0) ? 0 : (pct > 100) ? 100 : pct;
    recalcDerived();
}

void VirtualBass::setEvenMix(int32_t pct) {
    _evenMix = (pct < 0) ? 0 : (pct > 100) ? 100 : pct;
    recalcDerived();
}

void VirtualBass::setHarmonicGain(int32_t g) {
    _gainDb100 = (g < -1200) ? -1200 : (g > 1200) ? 1200 : g;
    recalcDerived();
}

void VirtualBass::setFundamentalCut(int32_t hz) {
    if (hz <= 0)                      hz = 0;
    else if (hz < 20)                 hz = 20;
    else if (hz > VBASS_MAX_FUNDCUT_HZ) hz = VBASS_MAX_FUNDCUT_HZ;
    if (hz > 0 && _fundCutHz == 0) _dryHpf.reset();   // filter was idle: start from a clean state
    _fundCutHz = hz;
    recalcFilters();
    recalcDerived();
}

// ============================================================================
void VirtualBass::recalcFilters() {
    const float fs = (float)_sampleRate;
    const float fx = (float)_xoverHz;

    _lpA.design(EQ_FILTER_TYPE_LOW_PASS,  fx, 0.5412f, 0.0f, fs);
    _lpB.design(EQ_FILTER_TYPE_LOW_PASS,  fx, 1.3066f, 0.0f, fs);
    _hpA.design(EQ_FILTER_TYPE_HIGH_PASS, fx, 0.5412f, 0.0f, fs);
    _hpB.design(EQ_FILTER_TYPE_HIGH_PASS, fx, 1.3066f, 0.0f, fs);

    float fc = fx * kCeilMult;
    if (fc > 0.45f * fs) fc = 0.45f * fs;
    _hCeil.design(EQ_FILTER_TYPE_LOW_PASS, fc, 0.707f, 0.0f, fs);

    if (_fundCutHz > 0) {
        _dryHpf.design(EQ_FILTER_TYPE_HIGH_PASS, (float)_fundCutHz, 0.707f, 0.0f, fs);
    }
}

void VirtualBass::recalcDerived() {
    _drive    = 1.0f + 3.0f * (float)_intensity * 0.01f;
    _mixEven  = (float)_evenMix * 0.01f;
    _gainTgt  = kHarmCal * db_to_linear_gain((float)_gainDb100 * 0.01f);
    _fundOn   = (_fundCutHz > 0);
    _msCoef   = calc_envelope_coeff(_sampleRate, kRmsTimeMs);
    _gainCoef = calc_envelope_coeff(_sampleRate, kGainSmoothMs);
    _guardRel = calc_envelope_coeff(_sampleRate, kGuardRelMs);
}

// ============================================================================
void IRAM_ATTR VirtualBass::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;

    const int   nch     = (_numChannels > 2) ? 2 : _numChannels;
    const float monoMul = (nch == 2) ? 0.5f : 1.0f;
    const float drive   = _drive;
    const float mixE    = _mixEven;
    const float mixO    = 1.0f - _mixEven;
    const float gTgt    = _gainTgt;
    const float gCoef   = _gainCoef;
    const float msCoef  = _msCoef;
    const float guardRel = _guardRel;
    const bool  fundOn  = _fundOn;

    float ms   = _ms;
    float inv  = _invEnv;
    float env  = _env;
    float gSm  = _gainSm;
    float guard = _guardGain;
    int   dec  = 0;

    const int step = _numChannels;          // interleave stride
    const int ofsR = nch - 1;               // offset of the right sample (0 in mono)

    // Block processing: the filters run over a whole block; the level detector, non-linearity and
    // headroom guard stay sample by sample. Same result as doing everything per sample.
    for (size_t off = 0; off < numSamples; off += BLK) {
        const size_t left = numSamples - off;
        const int    n    = (left < (size_t)BLK) ? (int)left : BLK;
        float* io = samples + off * (size_t)step;

        // ── Sub-bass bus (mono) ──────────────────────────────────────────────
        for (int i = 0; i < n; i++) {
            const float x0 = io[i * step];
            const float x1 = io[i * step + ofsR];
            _inL[i]  = x0;
            _inR[i]  = x1;
            _hBuf[i] = (x0 + ((nch == 2) ? x1 : 0.0f)) * monoMul;
        }
        Biquad::processCascade2(_lpA, _lpB, _hBuf, n, 0);

        for (int i = 0; i < n; i++) {
            const float lo = _hBuf[i];

            // ── AGC: env = sqrt(2*ms) (peak of an equivalent sine) ───────────
            ms += msCoef * (lo * lo - ms);
            if (ms < 1e-20f) ms = 0.0f;
            if (++dec >= DECIM) {
                dec = 0;
                float a = 2.0f * ms;
                if (a < kFloorSq) a = kFloorSq;
                inv = fast_rsqrt(a);
                env = a * inv;
            }

            // ── Non-linear device on the leveled signal ──────────────────────
            const float u = drive * lo * inv;
            const float o = soft_clip_cubic(u);                       // odd  : 3f, 5f
            const float e = soft_clip_cubic(u < 0.0f ? -u : u);       // even : 2f, 4f (+DC, removed by HP)
            _hBuf[i]   = mixO * o + mixE * e;
            _envBuf[i] = env;
        }

        // ── Keep harmonics only, then restore level ──────────────────────────
        Biquad::processCascade2(_hpA, _hpB, _hBuf, n, 0);
        _hCeil.processPlanarChannel(_hBuf, n, 0);
        for (int i = 0; i < n; i++) {
            gSm += gCoef * (gTgt - gSm);
            _hBuf[i] *= _envBuf[i] * gSm;
        }

        // ── Optional fundamental cut on the dry path ─────────────────────────
        const float* dryL = _inL;
        const float* dryR = _inR;
        if (fundOn) {
            _dryHpf.processPlanarTo(_inL, _inR, _dryL, _dryR, n);
            dryL = _dryL;
            dryR = _dryR;
        }

        // ── Mix into each channel, guarded against overshoot ─────────────────
        for (int i = 0; i < n; i++) {
            const float h  = _hBuf[i];
            const float dl = dryL[i];
            const float dr = dryR[i];
            float need = 1.0f;
            float s = boost_headroom_scale(dl, h, HEADROOM_CEIL);
            if (s < need) need = s;
            if (nch == 2) {
                s = boost_headroom_scale(dr, h, HEADROOM_CEIL);
                if (s < need) need = s;
            }
            guard = headroom_guard_step(guard, need, guardRel);
            // The guard scales only the added harmonics: the fundamental cut always stays in.
            io[i * step] = dl + guard * h;
            if (nch == 2) io[i * step + 1] = dr + guard * h;
        }
    }

    _ms = ms; _invEnv = inv; _env = env; _gainSm = gSm; _guardGain = guard;
    _levelDb = fast_energy_sq_to_db(ms);
}

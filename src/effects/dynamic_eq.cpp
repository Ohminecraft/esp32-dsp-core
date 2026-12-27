/**
 * @file dynamic_eq.cpp
 * @brief Dynamic EQ implementation
 *
 * Key differences from the previous version:
 *
 *  1. Static processing buffers  — _dryBuf / _wetLow / _wetHigh live in DRAM,
 *     not on the stack. Stack VLAs inside process() caused ~3 kB stack pressure
 *     on the audio task (bad for IRAM-limited real-time tasks).
 *
 *  2. Correct multichannel energy normalisation — previous code divided by
 *     totalSamples which double-counted stereo pairs for the RMS, giving
 *     readings ~3 dB low for stereo signals. Now divides by numSamples
 *     (frames) and averages channels inside.
 *
 *  3. Separate watch buffer support — matches original binary API where
 *     pcm_watch can differ from pcm_in. Useful when side-chaining
 *     (e.g. watch the sub-bass channel while processing the full band).
 *
 *  4. Correct alpha clamp — alphaFlat = clamp(1 - αL - αH, 0, 1) prevents
 *     negative contributions when both alphas are > 0 simultaneously.
 *
 *  5. Frame-rate coefficient calculation — envelope is updated once per
 *     frame, so the correct formula is:
 *       α_frame = 1 − exp(−frameSize / (Fs · T_ms / 1000))
 *     as used by the original binary (identified via expf relocations in
 *     dynamic_eq_init and the constant 1000.0f in rodata.cst4).
 *
 *  6. RMS window is a one-pole IIR (20 ms) updated once per sample frame with the mean
 *     of the channels' squares; the transition smoothing (attack / release) is applied
 *     once per DSP frame.
 */

#include "dynamic_eq.h"
#include "../utils/psram.h"
#include "dsp_pipeline.h"
#include "helper/stereo_delay.h"
#include <string.h>

// ---------------------------------------------------------------------------
// Static buffer definitions removed — now using SharedScratchpad.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// init
// ---------------------------------------------------------------------------
void DynamicEQ::init(int32_t sampleRate, int32_t numChannels) {
    const float savedMs = _lookaheadMs;
    DspModule::init(sampleRate, numChannels);
    _lookaheadMs = savedMs;

    _eqLow .init(sampleRate, numChannels);
    _eqHigh.init(sampleRate, numChannels);
    _eqLow .enable();
    _eqHigh.enable();

    // Defaults matching the header documentation example
    _lowThreshDb    = -4000;   // -40.00 dBFS
    _normalThreshDb = -2000;   // -20.00 dBFS
    _highThreshDb   =  -600;   //  -6.00 dBFS
    _attackMs  = 50;
    _releaseMs = 200;

    if (_laDelayBuf == nullptr)
        _laDelayBuf = (float*)PSRAM_MALLOC((DYNEQ_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    if (_lookaheadMs <= 0.0f) {
        _lookaheadSamples = 0;
    } else {
        int s = (int)(_lookaheadMs * 0.001f * (float)sampleRate + 0.5f);
        _lookaheadSamples = (s > DYNEQ_LOOKAHEAD_MAX) ? DYNEQ_LOOKAHEAD_MAX : s;
    }
    recalcCoeffs();
    reset();
}

// ---------------------------------------------------------------------------
// reset
// ---------------------------------------------------------------------------
void DynamicEQ::reset() {
    if (_laDelayBuf) memset(_laDelayBuf, 0, (DYNEQ_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    _laWriteIdx  = 0;
    _rmsEnergySq = 0.0f;
    _energyDb    = -96.0f;
    _alphaLow    = 0.0f;
    _alphaHigh   = 0.0f;
    _prevAL = _prevAH = 0.0f;
    _eqLow .reset();
    _eqHigh.reset();
    _lowActive  = false;
    _highActive = false;
}

// ---------------------------------------------------------------------------
// recalcCoeffs
// ---------------------------------------------------------------------------
void DynamicEQ::recalcCoeffs() {
    if (_sampleRate <= 0) return;   // guard: called before init() on some paths

    // Per-frame transition smoothing (one update per DSP_FRAME_SIZE samples)
    _attackCoeff  = calc_envelope_coeff_frame(_sampleRate, DSP_FRAME_SIZE, _attackMs);
    _releaseCoeff = calc_envelope_coeff_frame(_sampleRate, DSP_FRAME_SIZE, _releaseMs);

    // Per-sample RMS IIR (20 ms window, as in the original binary, unless it was changed)
    _rmsCoeff = calc_envelope_coeff_f((float)_sampleRate, _rmsMs);
}

// ---------------------------------------------------------------------------
// computeFrameRms
//   Returns dBFS of the frame's RMS level.
//   Runs a per-sample IIR update over all scalar samples, returns the
//   current smoothed value at the end of the frame.
//   The IIR state _rmsEnergySq persists between frames (continuous tracking).
// ---------------------------------------------------------------------------
float DynamicEQ::computeFrameRms(const float* buf, size_t total) const {
    // const_cast: we update internal IIR state — logically non-mutating to
    // the audio data, but we need to write _rmsEnergySq.
    float& state = const_cast<DynamicEQ*>(this)->_rmsEnergySq;
    float  s     = state;
    const float  coeff = _rmsCoeff;
    const size_t nch   = (size_t)_numChannels;
    const float  inv   = 1.0f / (float)nch;

    // One update per sample frame, so the window really is 20 ms.
    for (size_t i = 0; i + nch <= total; i += nch) {
        float sq = 0.0f;
        for (size_t ch = 0; ch < nch; ch++) sq += buf[i + ch] * buf[i + ch];
        s += coeff * (sq * inv - s);
    }
    state = s;

    float rms = (state > 0.0f) ? sqrtf(state) : 0.0f;
    return linear_to_db(rms);   // floors at -96 dBFS
}

// ---------------------------------------------------------------------------
// computeTargetAlphas
//   Three-zone state machine — mirrors the original binary's logic.
//
//   L = low_th,  N = normal_th,  H = high_th  (all in dBFS, float)
//
//   Case 1:  L < N < H
//     v <= L          → αLow = 1,  αHigh = 0
//     L < v < N       → αLow ramps 1→0,  αHigh = 0
//     N <= v <= N      → αLow = 0,  αHigh = 0   (no processing zone)
//     N < v < H       → αLow = 0,  αHigh ramps 0→1
//     v >= H          → αLow = 0,  αHigh = 1
//
//   Case 2:  N == H  (no "no-processing" gap at top → direct LOW↔HIGH)
//   Case 3:  L == N  (no "no-processing" gap at bottom → direct LOW↔HIGH)
//     In both degenerate cases the blend is linear across [L, H].
// ---------------------------------------------------------------------------
void DynamicEQ::computeTargetAlphas(float v,
                                     float& outTargetLow,
                                     float& outTargetHigh) const
{
    float L = (float)_lowThreshDb    / 100.0f;
    float N = (float)_normalThreshDb / 100.0f;
    float H = (float)_highThreshDb   / 100.0f;

    outTargetLow  = 0.0f;
    outTargetHigh = 0.0f;

    bool degenerate = (N >= H) || (L >= N);

    if (degenerate) {
        // Case 2 or 3: direct low↔high blend across [L, H]
        if (v <= L) {
            outTargetLow  = 1.0f;
        } else if (v >= H) {
            outTargetHigh = 1.0f;
        } else {
            float span = H - L;
            if (span > 1e-6f) {
                outTargetHigh = (v - L) / span;
                outTargetLow  = 1.0f - outTargetHigh;
            }
        }
    } else {
        // Case 1: three zones
        if (v <= L) {
            outTargetLow = 1.0f;
        } else if (v < N) {
            // ramp from 1 → 0 over [L, N]
            outTargetLow = (N - v) / (N - L);
        }
        // else: v in [N, H] or above → outTargetLow = 0 (no-processing or high zone)

        if (v >= H) {
            outTargetHigh = 1.0f;
        } else if (v > N) {
            // ramp from 0 → 1 over [N, H]
            outTargetHigh = (v - N) / (H - N);
        }
        // else: v <= N → outTargetHigh = 0
    }
}

// ---------------------------------------------------------------------------
// process
// ---------------------------------------------------------------------------
void IRAM_ATTR DynamicEQ::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;

    const size_t totalSamples = numSamples * (size_t)_numChannels;

    // ------------------------------------------------------------------
    // 1. Energy of the current (undelayed) signal, then delay the audio by the
    //    lookahead: the detector is ahead of what we output, so the EQ blend
    //    starts moving before the transient arrives.
    // ------------------------------------------------------------------
    const float* watchSrc = (_watchBuf != nullptr) ? _watchBuf : samples;
    _energyDb = computeFrameRms(watchSrc, totalSamples);
    if (_lookaheadSamples > 0 && _laDelayBuf != nullptr) {
        stereoDelayInPlace(samples, numSamples, _numChannels, _laDelayBuf,
                           DYNEQ_LOOKAHEAD_MAX + 1, _lookaheadSamples, _laWriteIdx);
    }

    // ------------------------------------------------------------------
    // 2. Compute instantaneous target alphas from state machine
    // ------------------------------------------------------------------
    float targetLow  = 0.0f;
    float targetHigh = 0.0f;
    computeTargetAlphas(_energyDb, targetLow, targetHigh);

    // ------------------------------------------------------------------
    // 3. Smooth alphas with per-frame attack / release envelope
    // ------------------------------------------------------------------
    float coeffLow  = (targetLow  > _alphaLow)  ? _attackCoeff : _releaseCoeff;
    float coeffHigh = (targetHigh > _alphaHigh) ? _attackCoeff : _releaseCoeff;

    _alphaLow  = envelope_follow(_alphaLow,  targetLow,  coeffLow);
    _alphaHigh = envelope_follow(_alphaHigh, targetHigh, coeffHigh);

    // ------------------------------------------------------------------
    // 4. Which EQ paths run this frame
    //
    //    The old code froze a path's biquad state while its alpha was ~0 and
    //    resumed it later with whatever history it had when it was frozen.
    //    That stale state rings into the output (and into the DAC) each time
    //    the signal level re-enters a zone. Policy (DYNEQ_WARM_MODE):
    //      0  frozen (legacy behaviour, kept for A/B only)
    //      1  run only when needed, but cold-start (reset) the path when it
    //         re-engages: costs nothing while idle, transient is weighted by
    //         a tiny alpha
    //      2  always run both paths: state is always consistent, costs the
    //         CPU of both paths every frame
    // ------------------------------------------------------------------
    // A path also runs while its blend is still ramping down from the previous frame.
    const bool needLow  = (_alphaLow  > 1e-4f) || (_prevAL > 1e-4f);
    const bool needHigh = (_alphaHigh > 1e-4f) || (_prevAH > 1e-4f);
#if DYNEQ_WARM_MODE == 2
    const bool runLow = true, runHigh = true;
#else
    const bool runLow = needLow, runHigh = needHigh;
#endif
#if DYNEQ_WARM_MODE == 1
    if (runLow  && !_lowActive)  _eqLow .reset();
    if (runHigh && !_highActive) _eqHigh.reset();
#endif
    _lowActive  = runLow;
    _highActive = runHigh;
    if (!runLow && !runHigh) {           // nothing to add, input passes through
        _prevAL = _prevAH = 0.0f;
        return;
    }

    // ------------------------------------------------------------------
    // 6. De-interleave ONCE into planar buffers (each scratch buffer holds
    //    DSP_FRAME_SAMPLES floats, i.e. a full L|R planar pair).
    // ------------------------------------------------------------------
    const size_t N = numSamples;
    float* dryL  = _scratchpad->buf1;  float* dryR  = _scratchpad->buf1 + N;
    float* lowL  = _scratchpad->buf2;  float* lowR  = _scratchpad->buf2 + N;
    float* highL = _scratchpad->buf3;  float* highR = _scratchpad->buf3 + N;

    for (size_t i = 0; i < N; i++) {
        dryL[i] = samples[2 * i];
        dryR[i] = samples[2 * i + 1];
    }

    // ------------------------------------------------------------------
    // 7. Wet paths: copy (with pregain) then cascaded planar biquads
    // ------------------------------------------------------------------
    if (runLow) {
        const float g = _eqLow._pregain;
        for (size_t i = 0; i < N; i++) { lowL[i] = dryL[i] * g; lowR[i] = dryR[i] * g; }
        for (int b = 0; b < MAX_EQ_BANDS; b++)
            if (_eqLow._params[b].enabled) _eqLow._filters[b].processPlanar(lowL, lowR, N);
    }
    if (runHigh) {
        const float g = _eqHigh._pregain;
        for (size_t i = 0; i < N; i++) { highL[i] = dryL[i] * g; highR[i] = dryR[i] * g; }
        for (int b = 0; b < MAX_EQ_BANDS; b++)
            if (_eqHigh._params[b].enabled) _eqHigh._filters[b].processPlanar(highL, highR, N);
    }

    // ------------------------------------------------------------------
    // 8. Mix + re-interleave in one pass
    //    out = dry·flat + eqLow·aL + eqHigh·aH, with flat = max(1 − aL − aH, 0).
    //    The alphas ramp per sample from last frame's value to this frame's, so
    //    there is no gain step (zipper noise) at frame boundaries.
    // ------------------------------------------------------------------
    float aL = runLow  ? _prevAL : 0.0f;
    float aH = runHigh ? _prevAH : 0.0f;
    const float endH  = runHigh ? _alphaHigh : 0.0f;
    // Attack and release differ, so the two blends can add up to more than 1 while the level
    // moves between zones, which made the mix louder than the input. The loud-zone EQ wins.
    const float endL  = runLow  ? fminf(_alphaLow, 1.0f - endH) : 0.0f;
    const float stepL = (endL - aL) / (float)N;
    const float stepH = (endH - aH) / (float)N;
    for (size_t i = 0; i < N; i++) {
        aL += stepL;
        aH += stepH;
        float flat = 1.0f - aL - aH;
        if (flat < 0.0f) flat = 0.0f;
        float outL = dryL[i] * flat;
        float outR = dryR[i] * flat;
        if (runLow)  { outL += lowL[i]  * aL; outR += lowR[i]  * aL; }
        if (runHigh) { outL += highL[i] * aH; outR += highR[i] * aH; }
        samples[2 * i]     = outL;
        samples[2 * i + 1] = outR;
    }
    _prevAL = endL;
    _prevAH = endH;
}

// ---------------------------------------------------------------------------
// Threshold & timing setters
// ---------------------------------------------------------------------------
void DynamicEQ::setLowEnergyThreshold(int32_t db_001) {
    _lowThreshDb = db_001;
}

void DynamicEQ::setNormalEnergyThreshold(int32_t db_001) {
    _normalThreshDb = db_001;
}

void DynamicEQ::setHighEnergyThreshold(int32_t db_001) {
    _highThreshDb = db_001;
}

void DynamicEQ::setAttackTime(int32_t ms) {
    _attackMs = ms;
    recalcCoeffs();
}

void DynamicEQ::setReleaseTime(int32_t ms) {
    _releaseMs = ms;
    recalcCoeffs();
}

void DynamicEQ::setLookahead(float ms) {
    _lookaheadMs = (ms < 0.0f) ? 0.0f : ms;
    if (_lookaheadMs <= 0.0f) {
        _lookaheadSamples = 0;
    } else {
        int s = (int)(_lookaheadMs * 0.001f * (float)_sampleRate + 0.5f);
        _lookaheadSamples = (s > DYNEQ_LOOKAHEAD_MAX) ? DYNEQ_LOOKAHEAD_MAX : s;
        if (_laDelayBuf == nullptr)
            _laDelayBuf = (float*)PSRAM_MALLOC((DYNEQ_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    }
    reset();
}
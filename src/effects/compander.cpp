/**
 * @file compander.cpp
 * @brief Compander implementation — optimized per MVSilicon SDK patterns
 *
 * Key optimizations over previous version:
 *   - Pre-computed slopes (1 - 1/R) in recalcCoeffs(), not per-sample
 *   - Pregain applied BEFORE peak detection (matching SDK behavior)
 *   - fast_linear_to_db() instead of log10f() — ~200 cycles → ~5 cycles/sample
 *   - fast_db_to_gain() instead of powf(10,..) — ~100 cycles → ~8 cycles/sample
 *   - Decimated dB computation every 8 samples (same pattern as Dynamic Bass)
 */

#include "compander.h"
#include <math.h>
#include <string.h>

// Decimate expensive dB+gain computation every N samples
static constexpr int COMP_DECIM = 8;

void Compander::init(int32_t sampleRate, int32_t numChannels) {
    // Lưu lại _lookaheadMs trước khi init để không bị reset về 0
    // khi SR thay đổi (44.1k ↔ 48k ↔ 96k). recalcCoeffs() sẽ tính lại
    // _lookaheadSamples = _lookaheadMs * newSampleRate tự động.
    const float savedLookaheadMs = _lookaheadMs;

    DspModule::init(sampleRate, numChannels);
    _thresholdDb = -20.0f;  // dB
    _ratioBelowQ88 = 100;  // 1.00:1, SDK/UI 0.01 steps
    _ratioAboveQ88 = 400;  // 4.00:1
    _attackMs = 10;
    _releaseMs = 100;
    _pregainQ412 = 4096;   // 1.0 (0 dB)
    _lookaheadMs  = savedLookaheadMs; // khôi phục — recalcCoeffs() tính lại samples

    // Alloc PSRAM buffer một lần (hoặc realloc nếu chưa có)
    if (_laDelayBuf == nullptr) {
        size_t sz = (COMP_LOOKAHEAD_MAX + 1) * 2 * sizeof(float);
        _laDelayBuf = (float*)PSRAM_MALLOC(sz);
    }

    recalcCoeffs();
    reset(); // flush delay buffer — SR đổi là context mới
}

void IRAM_ATTR Compander::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;

    float envelope   = _state.envelope;
    float gainLinear = _state.gainLinear;
    int   decimCount = _state.decimCount;

    const float pregain      = _pregain;
    const float thresholdDb  = _thresholdDb;
    const float slopeAbove   = _slopeAbove;
    const float slopeBelow   = _slopeBelow;
    const float attackCoeff  = _attackCoeff;
    const float releaseCoeff = _releaseCoeff;
    const int   numCh        = _numChannels;

    // The block is handled in three passes: peak of the CURRENT input, envelope + gain, then apply.
    // With lookahead the gain goes on the DELAYED signal from the circular buffer.
    const int  lookahead = _lookaheadSamples;
    const int  bufSize   = COMP_LOOKAHEAD_MAX + 1;
    const bool delayed   = (lookahead > 0 && _laDelayBuf != nullptr);
    int writeIdx = _laWriteIdx;

    for (size_t off = 0; off < numSamples; off += BLK) {
        const size_t left = numSamples - off;
        const int    n    = (left < (size_t)BLK) ? (int)left : BLK;
        float* io = samples + off * (size_t)numCh;

        // 1. Pregain + peak detection (stereo written out: no inner channel loop)
        if (numCh == 2) {
            for (int i = 0; i < n; i++) {
                const float al = fast_abs(io[2 * i])     * pregain;
                const float ar = fast_abs(io[2 * i + 1]) * pregain;
                float peak = 0.0f;
                if (al > peak) peak = al;
                if (ar > peak) peak = ar;
                _blk[i] = peak;
            }
        } else {
            for (int i = 0; i < n; i++) {
                float peak = 0.0f;
                for (int ch = 0; ch < numCh; ch++) {
                    float a = fast_abs(io[i * numCh + ch]) * pregain;
                    if (a > peak) peak = a;
                }
                _blk[i] = peak;
            }
        }

        // 2. Envelope follower + decimated gain computation
        for (int i = 0; i < n; i++) {
            const float peak  = _blk[i];
            const float coeff = (peak > envelope) ? attackCoeff : releaseCoeff;
            envelope = envelope_follow(envelope, peak, coeff);

            if (++decimCount >= COMP_DECIM) {
                decimCount = 0;
                const float envClamped = (envelope < 1.58e-5f) ? 1.58e-5f : envelope;
                const float envDb = fast_linear_to_db(envClamped);
                float gainDb = (envDb > thresholdDb)
                    ? (thresholdDb - envDb) * slopeAbove
                    : (thresholdDb - envDb) * slopeBelow;
                if (gainDb >  36.0f) gainDb =  36.0f;
                if (gainDb < -96.0f) gainDb = -96.0f;
                gainLinear = fast_db_to_gain(gainDb);
            }
            _blk[i] = pregain * gainLinear;
        }

        // 3. Apply gain
        if (delayed) {
            for (int i = 0; i < n; i++) {
                const int base = i * numCh;
                _laDelayBuf[writeIdx * 2]     = io[base];
                _laDelayBuf[writeIdx * 2 + 1] = (numCh > 1) ? io[base + 1] : io[base];

                int readIdx = writeIdx - lookahead;
                if (readIdx < 0) readIdx += bufSize;
                io[base] = _laDelayBuf[readIdx * 2] * _blk[i];
                if (numCh > 1) io[base + 1] = _laDelayBuf[readIdx * 2 + 1] * _blk[i];

                if (++writeIdx >= bufSize) writeIdx = 0;
            }
        } else if (numCh == 2) {
            for (int i = 0; i < n; i++) {
                const float g = _blk[i];
                io[2 * i]     *= g;
                io[2 * i + 1] *= g;
            }
        } else {
            for (int i = 0; i < n; i++) {
                for (int ch = 0; ch < numCh; ch++) io[i * numCh + ch] *= _blk[i];
            }
        }
    }
    _laWriteIdx = writeIdx;

    // ── Persist state ──
    _state.envelope   = envelope;
    _state.gainLinear = gainLinear;
    _state.decimCount = decimCount;
}

void Compander::reset() {
    _state.reset();
    // Flush lookahead buffer và reset write pointer
    if (_laDelayBuf) {
        memset(_laDelayBuf, 0, (COMP_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    }
    _laWriteIdx = 0;
}

void Compander::recalcCoeffs() {

    // Ratio format matches the control UI and SDK-style storage:
    // 100 = 1.00:1, 400 = 4.00:1.
    _slopeAbove = DynamicsProcessor::ratioToSlope(_ratioAboveQ88);
    _slopeBelow = DynamicsProcessor::ratioToSlope(_ratioBelowQ88);

    _pregain = (float)_pregainQ412 / 4096.0f;
    _attackCoeff  = calc_envelope_coeff(_sampleRate, _attackMs);
    _releaseCoeff = calc_envelope_coeff(_sampleRate, _releaseMs);

    // Lookahead: ms → samples, clamp vào [0, COMP_LOOKAHEAD_MAX]
    if (_lookaheadMs <= 0.0f) {
        _lookaheadSamples = 0;
    } else {
        int s = (int)(_lookaheadMs * 0.001f * (float)_sampleRate + 0.5f);
        _lookaheadSamples = (s > COMP_LOOKAHEAD_MAX) ? COMP_LOOKAHEAD_MAX : s;
    }
}

void Compander::setThreshold(float db)     { _thresholdDb = db; recalcCoeffs(); }
void Compander::setRatioBelow(int32_t ratio_q88) { _ratioBelowQ88 = (ratio_q88 < 10) ? 10 : ratio_q88; recalcCoeffs(); }
void Compander::setRatioAbove(int32_t ratio_q88) { _ratioAboveQ88 = (ratio_q88 < 100) ? 100 : ratio_q88; recalcCoeffs(); }
void Compander::setAttackTime(int32_t ms)        { _attackMs = (ms < 1) ? 1 : ms; recalcCoeffs(); }
void Compander::setReleaseTime(int32_t ms)       { _releaseMs = (ms < 1) ? 1 : ms; recalcCoeffs(); }
void Compander::setPregain(int32_t gain_q412)    { _pregainQ412 = (gain_q412 < 1) ? 4096 : gain_q412; recalcCoeffs(); }

void Compander::setLookahead(float ms) {
    _lookaheadMs = (ms < 0.0f) ? 0.0f : ms;
    recalcCoeffs();
    reset(); // flush buffer — tránh stale data khi thay đổi lookahead
}
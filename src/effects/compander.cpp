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
    for (CompanderKnee& k : _knees) k = CompanderKnee();
    _knees[0] = { 1, -20.0f, 0.0f, 0.0f };
    _ratioBelowQ88 = 100;  // 1.00:1, SDK/UI 0.01 steps
    _ratioAboveQ88 = 400;  // 4.00:1
    _attackMs = 10.0f;
    _releaseMs = 100.0f;
    _rms = false;
    _averageMs = 100.0f;
    _gainAttackMs = _gainReleaseMs = 0.0f;
    _makeupDb = 0.0f;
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
    float smoothDb   = _smoothDb;
    float glideDb    = _glideDb;

    const float pregain      = _pregain;
    const float attackCoeff  = _attackCoeff;
    const float releaseCoeff = _releaseCoeff;
    const bool  smooth       = _gainAttackMs > 0.0f || _gainReleaseMs > 0.0f;
    const bool  exact        = this->exact();
    const bool  even         = smooth || _rms || exact;     // in straight lines between two values, not in steps
    float       applied      = _applied;
    float       appliedStep  = _appliedStep;
    const int   numCh        = _numChannels;

    // The gain for a level, every COMP_DECIM samples
    const auto newGain = [&](float level) __attribute__((always_inline)) {
        float gainDb = curve(level);
        if (smooth) gainDb = smoothDb + (gainDb < smoothDb ? _gainAttackCoeff : _gainReleaseCoeff) * (gainDb - smoothDb);
        smoothDb = gainDb;
        gainDb += _makeupDb;
        if (gainDb > 36.0f) gainDb = 36.0f;
        gainLinear = exact ? exact_db_to_gain(gainDb) : fast_db_to_gain(gainDb);
        if (glideDb == 0.0f && !even) {
            applied     = gainLinear;
            appliedStep = 0.0f;
        } else {                                    // in a straight line to where it is at the next step
            if (glideDb != 0.0f) {
                glideDb -= _glideCoeff * glideDb;
                if (fast_abs(glideDb) < 0.01f) glideDb = 0.0f;
            }
            appliedStep = (gainLinear * fast_db_to_gain(glideDb) - applied) * (1.0f / COMP_DECIM);
        }
    };
    float     power = envelope * envelope;                  // exact RMS works with the power, so that no root is needed
    float     sum   = _sum;
    PeakHold  top   = _state.top;
    if (top.peak < envelope) top.peak = envelope;           // it was measured in another way until now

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

        // 1. Pregain + peak detection, or the mean magnitude of both channels (stereo written out: no inner channel loop)
        if (_rms && exact) {
            const float k = pregain * pregain / (float)numCh;
            for (int i = 0; i < n; i++) {
                float p = 0.0f;
                for (int ch = 0; ch < numCh; ch++) p += io[i * numCh + ch] * io[i * numCh + ch];
                _blk[i] = p * k;
            }
        } else if (_rms) {
            const float k = pregain / (float)numCh;
            for (int i = 0; i < n; i++) {
                float sum = 0.0f;
                for (int ch = 0; ch < numCh; ch++) sum += fast_abs(io[i * numCh + ch]);
                _blk[i] = sum * k;
            }
        } else if (numCh == 2) {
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
        if (!exact) {
            for (int i = 0; i < n; i++) {
                const float peak  = _blk[i];
                const float coeff = (peak > envelope) ? attackCoeff : releaseCoeff;
                envelope = envelope_follow(envelope, peak, coeff);
                if (++decimCount >= COMP_DECIM) { decimCount = 0; newGain(levelDb(envelope)); }
                _blk[i] = pregain * applied;
                applied += appliedStep;
            }
        } else if (_rms) {
            for (int i = 0; i < n; i++) {
                sum += _blk[i];
                if (++decimCount >= COMP_DECIM) {
                    decimCount = 0;
                    power += _averageCoeff * (sum * (1.0f / COMP_DECIM) - power);
                    sum = 0.0f;
                    newGain(0.5f * exact_linear_to_db(power < 2.5e-10f ? 2.5e-10f : power));
                }
                _blk[i] = pregain * applied;
                applied += appliedStep;
            }
        } else {
            for (int i = 0; i < n; i++) {
                envelope = top.step(_blk[i], envelope, _hold, attackCoeff, _fall);
                if (++decimCount >= COMP_DECIM) { decimCount = 0; newGain(levelDb(envelope)); }
                _blk[i] = pregain * applied;
                applied += appliedStep;
            }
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
    if (exact) {
        if (_rms) { envelope = sqrtf(power); _sum = sum; }
        else      _state.top = top;
    }
    _state.envelope   = envelope;
    _state.gainLinear = gainLinear;
    _state.decimCount = decimCount;
    _smoothDb = smoothDb;
    _glideDb  = glideDb;
    _applied  = applied;
    _appliedStep = appliedStep;
}

void Compander::reset() {
    _state.reset();
    _smoothDb = 0.0f;
    _glideDb  = 0.0f;
    _sum      = 0.0f;
    _applied  = 1.0f;
    _appliedStep = 0.0f;
    // Flush lookahead buffer và reset write pointer
    if (_laDelayBuf) {
        memset(_laDelayBuf, 0, (COMP_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    }
    _laWriteIdx = 0;
}

void Compander::recalcCoeffs() {

    _points = 0;
    for (const CompanderKnee& k : _knees) {
        if (!k.enabled) continue;
        int at = _points++;
        for (; at > 0 && _level[at - 1] > k.level; at--) { _level[at] = _level[at - 1]; _gain[at] = _gain[at - 1]; _half[at] = _half[at - 1]; }
        _level[at] = k.level;
        _gain[at]  = k.gain;
        _half[at]  = 0.5f * k.width;
    }
    // Ratio format matches the control UI and SDK-style storage:
    // 100 = 1.00:1, 400 = 4.00:1.
    _slope[0]       = DynamicsProcessor::ratioToSlope(_ratioBelowQ88);
    _slope[_points] = DynamicsProcessor::ratioToSlope(_ratioAboveQ88);
    for (int i = 1; i < _points; i++) {
        const float apart = _level[i] - _level[i - 1];
        _slope[i] = (_gain[i - 1] - _gain[i]) / (apart > 0.01f ? apart : 0.01f);
        if (_half[i - 1] > 0.5f * apart) _half[i - 1] = 0.5f * apart;
        if (_half[i]     > 0.5f * apart) _half[i]     = 0.5f * apart;
    }
    for (int i = 0; i < _points; i++) _bend[i] = _half[i] > 0.0f ? (_slope[i] - _slope[i + 1]) / (4.0f * _half[i]) : 0.0f;

    const float rate = (float)_sampleRate;
    _pregain = (float)_pregainQ412 / 4096.0f;
    _attackCoeff  = calc_envelope_coeff_f(rate, _rms ? _averageMs : _attackMs);
    _releaseCoeff = calc_envelope_coeff_f(rate, _rms ? _averageMs : _releaseMs);
    _gainAttackCoeff  = calc_envelope_coeff_f(rate / COMP_DECIM, _gainAttackMs);
    _gainReleaseCoeff = calc_envelope_coeff_f(rate / COMP_DECIM, _gainReleaseMs);
    _glideCoeff       = calc_envelope_coeff_f(rate / COMP_DECIM, _glideMs);
    _averageCoeff     = calc_envelope_coeff_f(rate / COMP_DECIM, _averageMs);
    _fall = 1.0f - _releaseCoeff;
    _hold = PeakHold::samples(_sampleRate, _releaseMs, _holdMs);
    if (!exact() || _rms) _state.top.reset();
    if (!exact() || !_rms) _sum = 0.0f;

    // Lookahead: ms → samples, clamp vào [0, COMP_LOOKAHEAD_MAX]
    if (_lookaheadMs <= 0.0f) {
        _lookaheadSamples = 0;
    } else {
        int s = (int)(_lookaheadMs * 0.001f * (float)_sampleRate + 0.5f);
        _lookaheadSamples = (s > COMP_LOOKAHEAD_MAX) ? COMP_LOOKAHEAD_MAX : s;
    }
}

static float within(float v, float lo, float hi) { return !(v >= lo) ? lo : v > hi ? hi : v; }         // NaN: lo

void Compander::setThreshold(float db)     { _knees[0].level = db; recalcCoeffs(); }

void Compander::setKnee(int i, const CompanderKnee& k) {
    if (i < 0 || i >= COMP_KNEES) return;
    // Point 0 takes any level, like setThreshold()
    _knees[i] = { (uint8_t)(k.enabled || i == 0), i ? within(k.level, -96.0f, 36.0f) : k.level, within(k.gain, -96.0f, 36.0f), within(k.width, 0.0f, 48.0f) };
    recalcCoeffs();
}

void Compander::setRms(bool on) {
    if (on == _rms) return;
    _rms = on;
    recalcCoeffs();
}
void Compander::setRatioBelow(int32_t ratio_q88) { _ratioBelowQ88 = (ratio_q88 < 10) ? 10 : ratio_q88; recalcCoeffs(); }
void Compander::setRatioAbove(int32_t ratio_q88) { _ratioAboveQ88 = (ratio_q88 < 100) ? 100 : ratio_q88; recalcCoeffs(); }
void Compander::setAttackTime(float ms)          { _attackMs = within(ms, 0.01f, 1e6f); recalcCoeffs(); }
void Compander::setReleaseTime(float ms)         { _releaseMs = within(ms, 0.01f, 1e6f); recalcCoeffs(); }
void Compander::setAverageTime(float ms)         { _averageMs = within(ms, 0.01f, 1e6f); recalcCoeffs(); }
void Compander::setGainAttack(float ms)          { _gainAttackMs = within(ms, 0.0f, 1e6f); recalcCoeffs(); }
void Compander::setGainRelease(float ms)         { _gainReleaseMs = within(ms, 0.0f, 1e6f); recalcCoeffs(); }
void Compander::setMakeup(float db)              { _makeupDb = within(db, -36.0f, 36.0f); recalcCoeffs(); }
void Compander::setPregain(int32_t gain_q412)    { _pregainQ412 = (gain_q412 < 1) ? 4096 : gain_q412; recalcCoeffs(); }

float Compander::gainNow() const {
    const bool  smooth = _gainAttackMs > 0.0f || _gainReleaseMs > 0.0f;         // then it does not jump by itself
    const float db = (smooth ? _smoothDb : curve(levelDb(_state.envelope))) + _makeupDb;
    return (db > 36.0f ? 36.0f : db) + _glideDb;
}

void Compander::setLookahead(float ms) {
    _lookaheadMs = (ms < 0.0f) ? 0.0f : ms;
    recalcCoeffs();
    reset(); // flush buffer — tránh stale data khi thay đổi lookahead
}
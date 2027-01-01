/**
 * @file drc.cpp
 * @brief DRC — Multi-band Dynamic Range Compressor
 *
 * Simplified architecture:
 *   - 3 modes: Fullband (1 band), 2 Band, 3 Band
 *   - 4 crossover filter types: Butterworth-1, LR2, LR4, Q-controlled-2
 *   - Per-band: threshold, ratio, attack, release, pregain, lookahead
 *   - Fast math: fast_linear_to_db + fast_db_to_gain
 */

#include "drc.h"
#include "dsp_pipeline.h"
#include <math.h>
#include <string.h>

// ============================================================================
// init
// ============================================================================
void DRC::init(int32_t sampleRate, int32_t numChannels) {
    // Save lookahead before init - SR may change
    float savedLookaheadMs[MAX_BANDS];
    for (int i = 0; i < MAX_BANDS; i++)
        savedLookaheadMs[i] = _bands[i].lookaheadMs;

    DspModule::init(sampleRate, numChannels);

    _mode        = DRC_MODE_FULLBAND;
    _cfType      = DRC_CF_LR2;
    _fc[0]       = 300;
    _fc[1]       = 2000;
    _qLp         = 717;   // 0.70 in Q6.10
    _qHp         = 717;

    // Default band params
    for (int i = 0; i < MAX_BANDS; i++) {
        _bands[i].thresholdDb = -15;   // -15 dB
        _bands[i].ratioX100      = 400;     // 4.00:1
        _bands[i].attackMs       = 10;
        _bands[i].releaseMs      = 100;
        _bands[i].pregain        = 0;    // 0 dB
        _bands[i].clear();
        _bands[i].lookaheadMs = savedLookaheadMs[i];
        // Alloc PSRAM buffer once per band
        if (_bands[i].laDelayBuf == nullptr) {
            size_t sz = (DRCBand::DRC_LOOKAHEAD_MAX + 1) * 2 * sizeof(float);
            _bands[i].laDelayBuf = (float*)PSRAM_MALLOC(sz);
        }
        recalcBand(i);
    }

    // Redesign crossovers
    for (int i = 0; i < DRC_MAX_CROSSOVERS; i++) {
        designCrossover(i);
    }

    reset();
}

// ============================================================================
// reset
// ============================================================================
void DRC::reset() {
    for (int i = 0; i < MAX_BANDS; i++) {
        _bands[i].clear();
        if (_bands[i].laDelayBuf) {
            memset(_bands[i].laDelayBuf, 0, (DRCBand::DRC_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
        }
        _bands[i].laWriteIdx = 0;
    }
    for (int c = 0; c < DRC_MAX_CROSSOVERS; c++) {
        for (int s = 0; s < 2; s++) {
            _xoverLp[c][s].reset();
            _xoverHp[c][s].reset();
        }
    }
    _apComp.reset();
    // NOTE: the sub-band buffers live in the shared scratchpad and are fully rewritten every frame,
    // so they are deliberately NOT cleared here (clearing them could wipe another module's data).
}

// ============================================================================
// recalcBand — pre-compute cached values
// ============================================================================
void DRC::recalcBand(uint8_t band) {
    if (band >= MAX_BANDS) return;
    DRCBand& b = _bands[band];

    b.pregain = db_to_linear_gain(b.pregainIn);

    b.slopeAbove  = DynamicsProcessor::ratioToSlope(b.ratioX100);
    b.attackCoeff  = DynamicsProcessor::calcCoeff(_sampleRate, b.attackMs);
    b.releaseCoeff = DynamicsProcessor::calcCoeff(_sampleRate, b.releaseMs);
    b.hold = PeakHold::samples(_sampleRate, (float)b.releaseMs, _holdMs);
    if (!exact()) b.state.top.reset();

    updateLookahead();
}

// ============================================================================
// updateLookahead — ms → samples
//
// In multi-band mode the bands run in parallel and are summed again, so they must all have the
// same delay (otherwise they cancel around the crossovers). The longest setting wins.
// ============================================================================
void DRC::updateLookahead() {
    const int n = getNumBands();
    auto toSamples = [this](float ms) -> int {
        if (ms <= 0.0f) return 0;
        const int s = (int)(ms * 0.001f * (float)_sampleRate + 0.5f);
        return (s > DRCBand::DRC_LOOKAHEAD_MAX) ? DRCBand::DRC_LOOKAHEAD_MAX : s;
    };

    int common = 0;
    if (n > 1) {
        for (int i = 1; i <= n; i++) {
            const int s = toSamples(_bands[i].lookaheadMs);
            if (s > common) common = s;
        }
    }

    for (int i = 0; i < MAX_BANDS; i++) {
        DRCBand& b = _bands[i];
        const int s = (n > 1 && i >= 1 && i <= n) ? common : toSamples(b.lookaheadMs);
        if (s == b.lookaheadSamples) continue;
        b.lookaheadSamples = s;
        flushDelay(b);
    }
}

void DRC::flushDelay(DRCBand& b) {
    if (b.laDelayBuf) {
        memset(b.laDelayBuf, 0, (DRCBand::DRC_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    }
    b.laWriteIdx = 0;
}

// ============================================================================
// designCrossover — crossover LP/HP filter pair
//
//   DRC_CF_BUTTERWORTH_1 : 1st-order Butterworth (ORDER1 biquad)
//   DRC_CF_LR2          : 2nd-order Linkwitz-Riley = 1 Butterworth Q=0.7071
//   DRC_CF_LR4          : 4th-order Linkwitz-Riley = 2 cascaded Butterworth
//   DRC_CF_QCTRL_2      : 2nd-order Q-controlled = 1 biquad with custom Q
//
// ============================================================================
void DRC::designCrossover(uint8_t idx) {
    if (idx >= DRC_MAX_CROSSOVERS) return;

    const float fc  = (float)_fc[idx];
    const float fs  = (float)_sampleRate;
    const float qLp = (float)_qLp / 1024.0f;
    const float qHp = (float)_qHp / 1024.0f;

    // All-pass matching crossover 2's LR4 (LP + HP): keeps the low band in phase in 3-band mode.
    if (idx == 1) _apComp.designAllPass(fc, 0.7071f, fs);

    switch (_cfType) {

        case DRC_CF_BUTTERWORTH_1:
            // 1st-order: single ORDER1 biquad, stage[1] bypass
            _xoverLp[idx][0].design(EQ_FILTER_TYPE_LOW_PASS_ORDER1,  fc, 0.7071f, 0.0f, fs);
            _xoverHp[idx][0].design(EQ_FILTER_TYPE_HIGH_PASS_ORDER1, fc, 0.7071f, 0.0f, fs);
            _xoverLp[idx][1].design(EQ_FILTER_TYPE_LOW_PASS,  20000.0f, 0.7071f, 0.0f, fs);
            _xoverHp[idx][1].design(EQ_FILTER_TYPE_HIGH_PASS,     1.0f, 0.7071f, 0.0f, fs);
            break;

        case DRC_CF_LR2:
#if DRC_LR2_FIX
            // Correct 2nd-order Linkwitz-Riley: Q = 0.5 (two cascaded 1st-order poles).
            // LP and HP are 180 deg out of phase at fc, so the HP-derived band is SUBTRACTED
            // in the sum (see process()): LP - HP is an all-pass, i.e. flat.
            // The old Q = 0.7071 pair summed with the same sign has a notch at fc
            // (-91 dB at fc, -8 dB at fc*0.75, measured).
            // stage[1] is a second copy of the same pair; it is only used by crossover 1
            // to build the all-pass compensation of the low band in 3-band mode.
            _xoverLp[idx][0].design(EQ_FILTER_TYPE_LOW_PASS,  fc, 0.5f, 0.0f, fs);
            _xoverHp[idx][0].design(EQ_FILTER_TYPE_HIGH_PASS, fc, 0.5f, 0.0f, fs);
            _xoverLp[idx][1].design(EQ_FILTER_TYPE_LOW_PASS,  fc, 0.5f, 0.0f, fs);
            _xoverHp[idx][1].design(EQ_FILTER_TYPE_HIGH_PASS, fc, 0.5f, 0.0f, fs);
#else
            // legacy: 1 Butterworth biquad Q=0.7071 (notch at fc when summed), stage[1] bypass
            _xoverLp[idx][0].design(EQ_FILTER_TYPE_LOW_PASS,  fc, 0.7071f, 0.0f, fs);
            _xoverHp[idx][0].design(EQ_FILTER_TYPE_HIGH_PASS, fc, 0.7071f, 0.0f, fs);
            _xoverLp[idx][1].design(EQ_FILTER_TYPE_LOW_PASS,  20000.0f, 0.7071f, 0.0f, fs);
            _xoverHp[idx][1].design(EQ_FILTER_TYPE_HIGH_PASS,     1.0f, 0.7071f, 0.0f, fs);
#endif
            break;

        case DRC_CF_LR4:
            // 4th-order LR: 2 cascaded Butterworth biquads Q=0.7071
            _xoverLp[idx][0].design(EQ_FILTER_TYPE_LOW_PASS,  fc, 0.7071f, 0.0f, fs);
            _xoverHp[idx][0].design(EQ_FILTER_TYPE_HIGH_PASS, fc, 0.7071f, 0.0f, fs);
            _xoverLp[idx][1].design(EQ_FILTER_TYPE_LOW_PASS,  fc, 0.7071f, 0.0f, fs);
            _xoverHp[idx][1].design(EQ_FILTER_TYPE_HIGH_PASS, fc, 0.7071f, 0.0f, fs);
            break;

        case DRC_CF_QCTRL_2:
            // 2nd-order Q-controlled: 1 biquad with custom Q, stage[1] bypass
            _xoverLp[idx][0].design(EQ_FILTER_TYPE_LOW_PASS,  fc, qLp, 0.0f, fs);
            _xoverHp[idx][0].design(EQ_FILTER_TYPE_HIGH_PASS, fc, qHp, 0.0f, fs);
            _xoverLp[idx][1].design(EQ_FILTER_TYPE_LOW_PASS,  20000.0f, 0.7071f, 0.0f, fs);
            _xoverHp[idx][1].design(EQ_FILTER_TYPE_HIGH_PASS,     1.0f, 0.7071f, 0.0f, fs);
            break;

        default:
            // Bypass
            _xoverLp[idx][0].design(EQ_FILTER_TYPE_LOW_PASS,  20000.0f, 0.7071f, 0.0f, fs);
            _xoverHp[idx][0].design(EQ_FILTER_TYPE_HIGH_PASS,     1.0f, 0.7071f, 0.0f, fs);
            _xoverLp[idx][1].design(EQ_FILTER_TYPE_LOW_PASS,  20000.0f, 0.7071f, 0.0f, fs);
            _xoverHp[idx][1].design(EQ_FILTER_TYPE_HIGH_PASS,     1.0f, 0.7071f, 0.0f, fs);
            break;
    }
}

void DRC::useFilterForm() {
    _apComp.setForm(_filterForm);
    for (int i = 0; i < DRC_MAX_CROSSOVERS; i++) {
        for (int s = 0; s < 2; s++) { _xoverLp[i][s].setForm(_filterForm); _xoverHp[i][s].setForm(_filterForm); }
        designCrossover(i);
    }
}

// ============================================================================
// getNumBands — number of bands from mode
// ============================================================================
int DRC::getNumBands() const {
    switch (_mode) {
        case DRC_MODE_FULLBAND: return 1;
        case DRC_MODE_2BAND:    return 2;
        case DRC_MODE_3BAND:    return 3;
        default:                return 1;
    }
}

// ============================================================================
// applyExact — a band with the exact level. `step` is the way from one sample of a channel to the next: 2 interleaved, 1 planar
// ============================================================================
void IRAM_ATTR DRC::applyExact(DRCBand& b, float* L, float* R, int step, size_t numSamples) {
    const float pregain = b.pregain, thresholdDb = b.thresholdDb, slope = b.slopeAbove;
    const float attack  = b.attackCoeff, fall = 1.0f - b.releaseCoeff;
    const int   hold    = b.hold, lookahead = b.lookaheadSamples, bufSize = DRCBand::DRC_LOOKAHEAD_MAX + 1;
    float* const line   = lookahead > 0 ? b.laDelayBuf : nullptr;

    float    envelope = b.state.envelope, gainLinear = b.state.gainLinear, applied = b.applied, appliedStep = b.appliedStep;
    int      count = b.state.decimCount, writeIdx = b.laWriteIdx;
    PeakHold top = b.state.top;
    if (top.peak < envelope) top.peak = envelope;               // it was measured in another way until now

    for (size_t i = 0; i < numSamples; i++, L += step, R += step) {
        float xl = *L, xr = *R;
        const float al = fast_abs(xl), ar = fast_abs(xr);
        envelope = top.step((al > ar ? al : ar) * pregain, envelope, hold, attack, fall);
        if (++count >= DRC_DECIM) {
            count = 0;
            const float over = exact_linear_to_db(envelope) - thresholdDb;
            gainLinear  = over > 0.0f ? exact_db_to_gain(-over * slope) : 1.0f;
            appliedStep = (gainLinear - applied) * (1.0f / DRC_DECIM);
        }
        if (line) {
            int readIdx = writeIdx - lookahead;
            if (readIdx < 0) readIdx += bufSize;
            line[writeIdx * 2] = xl;       line[writeIdx * 2 + 1] = xr;
            xl = line[readIdx * 2];        xr = line[readIdx * 2 + 1];
            if (++writeIdx >= bufSize) writeIdx = 0;
        }
        const float g = pregain * applied;
        *L = xl * g;
        *R = xr * g;
        applied += appliedStep;
    }
    b.laWriteIdx = writeIdx;
    b.applied = applied; b.appliedStep = appliedStep;
    b.state.envelope = envelope; b.state.gainLinear = gainLinear; b.state.decimCount = count; b.state.top = top;
}

// ============================================================================
// applyBandDRC — compression for a single band buffer, in-place
// ============================================================================
void IRAM_ATTR DRC::applyBandDRC(DRCBand& b, float* buf, size_t numSamples) {
    if (exact() && _numChannels == 2) { applyExact(b, buf, buf + 1, 2, numSamples); return; }
    float envelope   = b.state.envelope;
    float gainLinear = b.state.gainLinear;

    const float pregain      = b.pregain;
    const float thresholdDb  = b.thresholdDb;
    const float slopeAbove   = b.slopeAbove;
    const float attackCoeff  = b.attackCoeff;
    const float releaseCoeff = b.releaseCoeff;
    const int   numCh        = _numChannels;
    const int   lookahead    = b.lookaheadSamples;
    const int   bufSize      = DRCBand::DRC_LOOKAHEAD_MAX + 1;

    if (lookahead > 0 && b.laDelayBuf != nullptr) {
        int writeIdx = b.laWriteIdx;

        for (size_t i = 0; i < numSamples; i++) {
            const int base = (int)(i * numCh);

            // 1. Write current sample to delay buffer
            b.laDelayBuf[writeIdx * 2]     = buf[base];
            b.laDelayBuf[writeIdx * 2 + 1] = (numCh > 1) ? buf[base + 1] : buf[base];

            // 2. Read delayed sample
            int readIdx = writeIdx - lookahead;
            if (readIdx < 0) readIdx += bufSize;
            const float dL = b.laDelayBuf[readIdx * 2];
            const float dR = b.laDelayBuf[readIdx * 2 + 1];

            // 3. Peak detection + pregain on current sample
            float peak = 0.0f;
            for (int ch = 0; ch < numCh; ch++) {
                float a = fast_abs(buf[base + ch] * pregain);
                if (a > peak) peak = a;
            }

            // 4. Envelope follower
            const float coeff = (peak > envelope) ? attackCoeff : releaseCoeff;
            envelope = envelope_follow(envelope, peak, coeff);

            // 5. Decimated gain computation
            if (++b.state.decimCount >= DRC_DECIM) {
                b.state.decimCount = 0;
                const float envDb = fast_linear_to_db(envelope);
                float gainDb = 0.0f;
                if (envDb > thresholdDb)
                    gainDb = (thresholdDb - envDb) * slopeAbove;
                gainLinear = fast_db_to_gain(gainDb);
            }

            // 6. Apply gain to delayed sample
            const float totalGain = pregain * gainLinear;
            buf[base]     = dL * totalGain;
            if (numCh > 1) buf[base + 1] = dR * totalGain;

            if (++writeIdx >= bufSize) writeIdx = 0;
        }

        b.laWriteIdx = writeIdx;

    } else {
        // No-lookahead path
        for (size_t i = 0; i < numSamples; i++) {
            const int base = (int)(i * numCh);

            float peak = 0.0f;
            for (int ch = 0; ch < numCh; ch++) {
                float s = buf[base + ch] * pregain;
                float a = fast_abs(s);
                if (a > peak) peak = a;
            }

            const float coeff = (peak > envelope) ? attackCoeff : releaseCoeff;
            envelope = envelope_follow(envelope, peak, coeff);

            if (++b.state.decimCount >= DRC_DECIM) {
                b.state.decimCount = 0;
                const float envDb = fast_linear_to_db(envelope);
                float gainDb = 0.0f;
                if (envDb > thresholdDb)
                    gainDb = (thresholdDb - envDb) * slopeAbove;
                gainLinear = fast_db_to_gain(gainDb);
            }

            const float totalGain = pregain * gainLinear;
            for (int ch = 0; ch < numCh; ch++) {
                buf[base + ch] *= totalGain;
            }
        }
    }

    b.state.envelope   = envelope;
    b.state.gainLinear = gainLinear;
    b.applied          = gainLinear;            // where applyExact() goes on
    b.appliedStep      = 0.0f;
}

// ============================================================================
// applyBandDRCPlanar — same algorithm as applyBandDRC, on planar L/R buffers.
// (Used by the multi-band path so crossovers and compressors share one de-interleave.)
// ============================================================================
void IRAM_ATTR DRC::applyBandDRCPlanar(DRCBand& b, float* __restrict L, float* __restrict R, size_t numSamples) {
    if (exact()) { applyExact(b, L, R, 1, numSamples); return; }
    float envelope   = b.state.envelope;
    float gainLinear = b.state.gainLinear;

    const float pregain      = b.pregain;
    const float thresholdDb  = b.thresholdDb;
    const float slopeAbove   = b.slopeAbove;
    const float attackCoeff  = b.attackCoeff;
    const float releaseCoeff = b.releaseCoeff;
    const int   lookahead    = b.lookaheadSamples;
    const int   bufSize      = DRCBand::DRC_LOOKAHEAD_MAX + 1;

    if (lookahead > 0 && b.laDelayBuf != nullptr) {
        int writeIdx = b.laWriteIdx;
        for (size_t i = 0; i < numSamples; i++) {
            b.laDelayBuf[writeIdx * 2]     = L[i];
            b.laDelayBuf[writeIdx * 2 + 1] = R[i];

            int readIdx = writeIdx - lookahead;
            if (readIdx < 0) readIdx += bufSize;
            const float dL = b.laDelayBuf[readIdx * 2];
            const float dR = b.laDelayBuf[readIdx * 2 + 1];

            float peak = fast_abs(L[i] * pregain);
            const float aR = fast_abs(R[i] * pregain);
            if (aR > peak) peak = aR;

            const float coeff = (peak > envelope) ? attackCoeff : releaseCoeff;
            envelope = envelope_follow(envelope, peak, coeff);

            if (++b.state.decimCount >= DRC_DECIM) {
                b.state.decimCount = 0;
                const float envDb = fast_linear_to_db(envelope);
                float gainDb = 0.0f;
                if (envDb > thresholdDb) gainDb = (thresholdDb - envDb) * slopeAbove;
                gainLinear = fast_db_to_gain(gainDb);
            }

            const float totalGain = pregain * gainLinear;
            L[i] = dL * totalGain;
            R[i] = dR * totalGain;

            if (++writeIdx >= bufSize) writeIdx = 0;
        }
        b.laWriteIdx = writeIdx;
    } else {
        for (size_t i = 0; i < numSamples; i++) {
            float peak = fast_abs(L[i] * pregain);
            const float aR = fast_abs(R[i] * pregain);
            if (aR > peak) peak = aR;

            const float coeff = (peak > envelope) ? attackCoeff : releaseCoeff;
            envelope = envelope_follow(envelope, peak, coeff);

            if (++b.state.decimCount >= DRC_DECIM) {
                b.state.decimCount = 0;
                const float envDb = fast_linear_to_db(envelope);
                float gainDb = 0.0f;
                if (envDb > thresholdDb) gainDb = (thresholdDb - envDb) * slopeAbove;
                gainLinear = fast_db_to_gain(gainDb);
            }

            const float totalGain = pregain * gainLinear;
            L[i] *= totalGain;
            R[i] *= totalGain;
        }
    }

    b.state.envelope   = envelope;
    b.state.gainLinear = gainLinear;
    b.applied          = gainLinear;
    b.appliedStep      = 0.0f;
}

// ============================================================================
// process — main DSP entry point
// ============================================================================
void IRAM_ATTR DRC::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;

    const int numBands = getNumBands();

    // ── Fullband mode — simplest path ─────────────────────────────────
    if (numBands == 1) {
        applyBandDRC(_bands[0], samples, numSamples);
        return;
    }

    // ── Multi-band: everything planar, one de-interleave, one interleave ──
    // Each scratch buffer holds DSP_FRAME_SAMPLES floats = a full L|R planar pair.
    const size_t N = numSamples;
    _subBandPtr[0] = _scratchpad->buf1;
    _subBandPtr[1] = _scratchpad->buf2;
    _subBandPtr[2] = _scratchpad->buf3;
    float* xL = _scratchpad->buf4;  float* xR = _scratchpad->buf4 + N;   // input
    float* b0L = _subBandPtr[0];    float* b0R = _subBandPtr[0] + N;
    float* b1L = _subBandPtr[1];    float* b1R = _subBandPtr[1] + N;
    float* b2L = _subBandPtr[2];    float* b2R = _subBandPtr[2] + N;

    for (size_t i = 0; i < N; i++) { xL[i] = samples[2 * i]; xR[i] = samples[2 * i + 1]; }

    const bool needsTwoStages = (_cfType == DRC_CF_LR4);
#if DRC_LR2_FIX
    const bool lr2 = (_cfType == DRC_CF_LR2);
#else
    const bool lr2 = false;
#endif

    // 1st crossover: LP -> band0, HP -> band1
    _xoverLp[0][0].processPlanarTo(xL, xR, b0L, b0R, N);
    if (needsTwoStages) _xoverLp[0][1].processPlanar(b0L, b0R, N);

    _xoverHp[0][0].processPlanarTo(xL, xR, b1L, b1R, N);
    if (needsTwoStages) _xoverHp[0][1].processPlanar(b1L, b1R, N);

    // 2nd crossover (3-band): band2 = HP(band1), band1 = LP(band1)
    if (numBands == 3) {
        _xoverHp[1][0].processPlanarTo(b1L, b1R, b2L, b2R, N);
        if (needsTwoStages) _xoverHp[1][1].processPlanar(b2L, b2R, N);
        _xoverLp[1][0].processPlanar(b1L, b1R, N);
        if (needsTwoStages) _xoverLp[1][1].processPlanar(b1L, b1R, N);

        if (lr2) {
            // All-pass compensation of the low band with crossover 2's (LP - HP), so that
            //   b0' - b1 + b2 = AP2*LP1 - AP2*HP1 = AP2*AP1  (flat magnitude).
            float* tL = _scratchpad->buf5;  float* tR = _scratchpad->buf5 + N;
            _xoverLp[1][1].processPlanarTo(b0L, b0R, tL, tR, N);   // LP2(b0)
            _xoverHp[1][1].processPlanar(b0L, b0R, N);        // HP2(b0)
            for (size_t i = 0; i < N; i++) { b0L[i] = tL[i] - b0L[i]; b0R[i] = tR[i] - b0R[i]; }
        }
        // LR4 needs the same compensation; there it is a single all-pass biquad.
        if (needsTwoStages) _apComp.processPlanar(b0L, b0R, N);
    }

    // Per-band compression
    applyBandDRCPlanar(_bands[1], b0L, b0R, N);
    applyBandDRCPlanar(_bands[2], b1L, b1R, N);
    if (numBands == 3) applyBandDRCPlanar(_bands[3], b2L, b2R, N);

    // Sum + interleave in one pass (LR2: the HP-derived band is subtracted)
    if (numBands == 2) {
        if (lr2) for (size_t i = 0; i < N; i++) { samples[2*i] = b0L[i] - b1L[i]; samples[2*i+1] = b0R[i] - b1R[i]; }
        else     for (size_t i = 0; i < N; i++) { samples[2*i] = b0L[i] + b1L[i]; samples[2*i+1] = b0R[i] + b1R[i]; }
    } else {
        if (lr2) for (size_t i = 0; i < N; i++) { samples[2*i] = b0L[i] - b1L[i] + b2L[i]; samples[2*i+1] = b0R[i] - b1R[i] + b2R[i]; }
        else     for (size_t i = 0; i < N; i++) { samples[2*i] = b0L[i] + b1L[i] + b2L[i]; samples[2*i+1] = b0R[i] + b1R[i] + b2R[i]; }
    }
}

// ============================================================================
// Setters — Mode & Crossover
// ============================================================================
void DRC::setMode(DRCMode mode) {
    if (mode < DRC_MODE_FULLBAND || mode > DRC_MODE_3BAND) {
        mode = DRC_MODE_FULLBAND;
    }
    if (mode == _mode) return;
    _mode = mode;
    updateLookahead();
    for (int i = 0; i < MAX_BANDS; i++) flushDelay(_bands[i]);   // drop audio left from the old mode
}

void DRC::setCrossoverType(DRCCrossoverType cfType) {
    if (cfType < DRC_CF_BUTTERWORTH_1 || cfType > DRC_CF_QCTRL_2) {
        cfType = DRC_CF_LR2;
    }
    _cfType = cfType;
    for (int i = 0; i < DRC_MAX_CROSSOVERS; i++) designCrossover(i);
}

void DRC::setCrossoverFreq(uint8_t idx, int32_t hz) {
    if (idx >= DRC_MAX_CROSSOVERS) return;
    if (hz < 20) hz = 20;
    const int32_t maxHz = (_sampleRate > 0) ? (_sampleRate / 2 - 100) : 20000;
    if (hz > maxHz) hz = maxHz;
    _fc[idx] = hz;
    designCrossover(idx);
}

void DRC::setCrossoverQ(uint8_t idx, int32_t q_q610) {
    if (idx == 0) _qLp = q_q610;
    else          _qHp = q_q610;
    for (int i = 0; i < DRC_MAX_CROSSOVERS; i++) designCrossover(i);
}

// ============================================================================
// Setters — Per-band params
// ============================================================================
void DRC::setThreshold(uint8_t band, float db) {
    if (band >= MAX_BANDS) return;
    if (_mode == DRC_MODE_FULLBAND) band = 0;
    _bands[band].thresholdDb = db;
    recalcBand(band);
}

void DRC::setRatio(uint8_t band, int32_t ratio_x100) {
    if (band >= MAX_BANDS) return;
    if (_mode == DRC_MODE_FULLBAND) band = 0;
    if (ratio_x100 < 100) ratio_x100 = 100;
    _bands[band].ratioX100 = ratio_x100;
    recalcBand(band);
}

void DRC::setAttackTime(uint8_t band, int32_t ms) {
    if (band >= MAX_BANDS) return;
    if (_mode == DRC_MODE_FULLBAND) band = 0;
    if (ms < 1) ms = 1;
    _bands[band].attackMs = ms;
    recalcBand(band);
}

void DRC::setReleaseTime(uint8_t band, int32_t ms) {
    if (band >= MAX_BANDS) return;
    if (_mode == DRC_MODE_FULLBAND) band = 0;
    if (ms < 1) ms = 1;
    _bands[band].releaseMs = ms;
    recalcBand(band);
}

void DRC::setPregain(uint8_t band, float gain_db) {
    if (band >= MAX_BANDS) return;
    if (_mode == DRC_MODE_FULLBAND) band = 0;
    _bands[band].pregainIn = gain_db;
    recalcBand(band);
}

void DRC::setLookahead(uint8_t band, float ms) {
    if (band >= MAX_BANDS) return;
    if (_mode == DRC_MODE_FULLBAND) band = 0;
    DRCBand& b = _bands[band];
    b.lookaheadMs = (ms < 0.0f) ? 0.0f : ms;
    recalcBand(band);     // updateLookahead() flushes every band whose delay changes
    b.clear();
}
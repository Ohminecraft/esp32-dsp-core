/**
 * @file dynamic_bass.cpp
 * @brief Dynamic Bass — level-dependent bass boost (3-zone), ESP32 Float32
 *
 * Cost per sample per channel: 4 biquads (detector LP, shelf, extra, sub; +1 if Enhanced), run block
 * by block, plus a handful of multiply-adds. The expensive parts (energy -> dB -> zone -> alpha target) run once
 * every DECIM_FACTOR samples; only the cheap alpha smoothing runs per sample.
 * No sqrtf, no log10f, no division and no allocation in process() (the division inside the
 * headroom guard only runs on the rare overshoot path).
 */

#include "dynamic_bass.h"
#include "../utils/psram.h"
#include <math.h>
#include <string.h>

// ============================================================================
// init
// ============================================================================
void DynamicBass::init(int32_t sampleRate, int32_t numChannels) {
    const float savedMs = _lookaheadMs;
    DspModule::init(sampleRate, numChannels);
    _lookaheadMs = savedMs;

    _fCut          = 80;
    _gainBoostDb   = 600;       // +6.00 dB default
    _gainBoostDbF  = 6.0f;
    _enhanced      = false;
    _clipattack    = 5;
    _cliprelease   = 200;

    _boostFullDb = -2400;
    _neutralDb   = -1600;
    _clipFullDb  =  -800;
    updateThresholds();

    allocLookahead();
    updateLookaheadSamples();   // lookahead ms * NEW sample rate
    recalcFilters();
    reset();
}

// ============================================================================
// reset
// ============================================================================
void DynamicBass::reset() {
    flushLookahead();
    _flp1.reset();
    _fshelf.reset();
    _fenh.reset();
    _fextra.reset();
    _fsub.reset();

    _rmsEnergySq = 0.0f;
    _energyDb    = -96.0f;
    _alpha       = 0.0f;
    _guardGain   = 1.0f;
}

// ============================================================================
// Setters
// ============================================================================
bool DynamicBass::setCutoffFreq(int32_t fCut) {
    if (fCut < VB_MIN_CUTOFF_FREQ || fCut > VB_MAX_CUTOFF_FREQ) return false;
    _fCut = fCut;
    recalcFilters();
    return true;
}

void DynamicBass::setGainBoost(int32_t gainDb_x100) {
    if (gainDb_x100 < 0)           gainDb_x100 = 0;
    if (gainDb_x100 > kMaxGainX100) gainDb_x100 = kMaxGainX100;
    _gainBoostDb  = gainDb_x100;
    _gainBoostDbF = (float)gainDb_x100 * 0.01f;
    recalcFilters();
}

void DynamicBass::setEnhanced(bool enhanced) {
    // The enhanced filter is skipped while disabled, so its state is stale: clear it on enable.
    if (enhanced && !_enhanced) _fenh.reset();
    _enhanced = enhanced;
    recalcFilters();
}

void DynamicBass::useFilterForm() {
    for (Biquad* f : { &_flp1, &_fshelf, &_fenh, &_fextra, &_fsub }) f->setForm(_filterForm);
    recalcFilters();
}

// Threshold setters
void DynamicBass::setBoostFullThreshold(int32_t db_001) { _boostFullDb = db_001; updateThresholds(); }
void DynamicBass::setNeutralThreshold  (int32_t db_001) { _neutralDb   = db_001; updateThresholds(); }
void DynamicBass::setClipFullThreshold (int32_t db_001) { _clipFullDb  = db_001; updateThresholds(); }

void DynamicBass::setClipAttack(int32_t ms) {
    if (ms <= 0) ms = 1;
    _clipattack = ms;
    recalcFilters();
}

void DynamicBass::setClipRelease(int32_t ms) {
    if (ms <= 0) ms = 1;
    _cliprelease = ms;
    recalcFilters();
}

void DynamicBass::setLookahead(float ms) {
    _lookaheadMs = (ms < 0.0f) ? 0.0f : ms;
    if (_lookaheadMs > 0.0f) allocLookahead();
    updateLookaheadSamples();
    // Only the delay line is flushed. The filters and the detector keep running, so changing the
    // lookahead does not also restart the envelope (the old code called the full reset()).
    flushLookahead();
}

// ============================================================================
// Helpers
// ============================================================================
void DynamicBass::allocLookahead() {
    if (_laDelayBuf == nullptr) {
        _laDelayBuf = (float*)PSRAM_MALLOC((DYNBASS_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
        // On failure the pointer stays null and process() runs without lookahead.
    }
}

void DynamicBass::flushLookahead() {
    if (_laDelayBuf) memset(_laDelayBuf, 0, (DYNBASS_LOOKAHEAD_MAX + 1) * 2 * sizeof(float));
    _laWriteIdx = 0;
}

void DynamicBass::updateLookaheadSamples() {
    if (_lookaheadMs <= 0.0f || _laDelayBuf == nullptr) {
        _lookaheadSamples = 0;
        return;
    }
    int s = (int)(_lookaheadMs * 0.001f * (float)_sampleRate + 0.5f);
    _lookaheadSamples = (s > DYNBASS_LOOKAHEAD_MAX) ? DYNBASS_LOOKAHEAD_MAX : s;
}

// Order the thresholds and keep a minimum gap, so the zone maths never divides by ~0 and the
// result is well-defined even while a UI slider is being dragged past its neighbour.
void DynamicBass::updateThresholds() {
    const float b = (float)_boostFullDb * 0.01f;
    float       n = (float)_neutralDb   * 0.01f;
    float       c = (float)_clipFullDb  * 0.01f;
    if (n < b + kMinThreshGapDb) n = b + kMinThreshGapDb;
    if (c < n + kMinThreshGapDb) c = n + kMinThreshGapDb;
    _thrB = b;
    _thrN = n;
    _thrC = c;
}

// ============================================================================
// recalcFilters
// ============================================================================
void DynamicBass::recalcFilters() {
    const float fc = (float)_fCut;
    const float fs = (float)_sampleRate;
    const float G  = _gainBoostDbF;     // dB, 0..24

    // Detector: bass band only (same corner as before so existing thresholds keep their meaning).
    _flp1.design(EQ_FILTER_TYPE_LOW_PASS, fc + 10.0f, 0.707f, 0.0f, fs);

    // Neutral target: low shelf, +G dB below fc, flat above ~2*fc. In SERIES on the audio path,
    // so the response is exactly the shelf: no phase cancellation against the dry signal.
    _fshelf.design(EQ_FILTER_TYPE_LOW_SHELF, fc, _shelfSlope, G, fs);

    // Optional extra punch around fc (applied in every zone, like before).
    if (_enhanced) {
        _fenh.design(EQ_FILTER_TYPE_PEAKING, fc, 0.5f, G * (_punchPercent / 100.0f), fs);
    }

    // Quiet-zone target: additional bump below fc (equal-loudness style), capped.
    float extraDb = G * (_extraPercent / 100.0f);
    if (extraDb > _extraMaxDb) extraDb = _extraMaxDb;
    _fextra.design(EQ_FILTER_TYPE_PEAKING, fc * 0.6f, 0.5f, extraDb, fs);

    // Protect-zone target: cancel the shelf boost in the sub-bass region (cone excursion).
    _fsub.design(EQ_FILTER_TYPE_PEAKING, _protectFreq, 0.6f, -G, fs);

    _envAttack  = calc_envelope_coeff(_sampleRate, _clipattack);
    _envRelease = calc_envelope_coeff(_sampleRate, _cliprelease);
    _rmsCoeff   = calc_envelope_coeff_f(fs, _rmsMs);
    _guardRel   = calc_envelope_coeff_f(fs, _guardMs);
    _ceiling    = HEADROOM_CEIL * powf(10.0f, _ceilingDb / 20.0f);
}

// ============================================================================
// computeTargetAlpha — 3-zone state machine (dBFS)
//   +1 at/below boostFull, 0 at neutral, -1 at/above clipFull, linear in dB in between.
// ============================================================================
float IRAM_ATTR DynamicBass::computeTargetAlpha(float energyDb) const {
    if (energyDb <= _thrB) return 1.0f;
    if (energyDb <  _thrN) return (_thrN - energyDb) / (_thrN - _thrB);
    if (energyDb <  _thrC) return -(energyDb - _thrN) / (_thrC - _thrN);
    return -1.0f;
}

// ============================================================================
// process
// ============================================================================
void IRAM_ATTR DynamicBass::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;

    const int   nch      = (_numChannels > 2) ? 2 : _numChannels;   // state arrays hold 2 channels
    const float invCh    = 1.0f / (float)nch;
    const float rmsCoeff = _rmsCoeff;
    const float envAtk   = _envAttack;
    const float envRel   = _envRelease;
    const float guardRel = _guardRel;
    const float ceiling  = _ceiling;
    const bool  enhanced = _enhanced;
    const int   la       = (_laDelayBuf != nullptr) ? _lookaheadSamples : 0;
    const int   laSize   = DYNBASS_LOOKAHEAD_MAX + 1;

    float rmsEnergySq = _rmsEnergySq;
    float alpha       = _alpha;
    float guard       = _guardGain;
    int   laW         = _laWriteIdx;

    float targetAlpha = computeTargetAlpha(_energyDb);
    int   decimCount  = 0;

    // The signal is handled in blocks: every filter runs over a whole block at once, then one
    // scalar pass blends the curves. All filters are fed whatever the zone is, so their state is
    // never stale, and the result is the same as running them sample by sample.
    const int step = _numChannels;          // interleave stride
    const int ofsR = nch - 1;               // offset of the right sample (0 in mono)

    for (size_t off = 0; off < numSamples; off += BLK) {
        const size_t left = numSamples - off;
        const int    n    = (left < (size_t)BLK) ? (int)left : BLK;
        float* io = samples + off * (size_t)step;

        for (int i = 0; i < n; i++) {
            _inL[i] = io[i * step];
            _inR[i] = io[i * step + ofsR];
        }

        // ── 1. Detector on the CURRENT input (bass band RMS) ─────────────────
        _flp1.processPlanarTo(_inL, _inR, _t0L, _t0R, n);
        for (int i = 0; i < n; i++) {
            const float bL = _t0L[i], bR = _t0R[i];
            const float sqSum = (nch > 1) ? bL * bL + bR * bR : bL * bL;
            rmsEnergySq += rmsCoeff * (sqSum * invCh - rmsEnergySq);
            if (rmsEnergySq < 1e-20f) rmsEnergySq = 0.0f;   // never sit in the denormal range

            // ── 2. Decimated: energy -> dB -> zone -> target alpha ───────────
            if (++decimCount >= DECIM_FACTOR) {
                decimCount  = 0;
                targetAlpha = computeTargetAlpha(fast_energy_sq_to_db(rmsEnergySq));
            }

            // ── 3. Per-sample alpha smoothing ────────────────────────────────
            //   alpha falling  = bass level rising  -> protect must engage    -> ATTACK
            //   alpha rising   = bass level falling -> boost may come back    -> RELEASE
            const float coeff = (targetAlpha < alpha) ? envAtk : envRel;
            alpha += coeff * (targetAlpha - alpha);

            _wQ[i] = (alpha > 0.0f) ?  alpha : 0.0f;
            _wP[i] = (alpha < 0.0f) ? -alpha : 0.0f;
        }

        // ── 4. Audio path source: current input, or delayed by the lookahead ─
        if (la > 0) {
            for (int i = 0; i < n; i++) {
                _laDelayBuf[laW * 2]     = _inL[i];
                _laDelayBuf[laW * 2 + 1] = _inR[i];
                int r = laW - la;
                if (r < 0) r += laSize;
                _inL[i] = _laDelayBuf[r * 2];
                _inR[i] = _laDelayBuf[r * 2 + 1];
                if (++laW >= laSize) laW = 0;
            }
        }

        // ── 5. Target curves ─────────────────────────────────────────────────
        _fshelf.processPlanarTo(_inL, _inR, _t0L, _t0R, n);                 // neutral
        if (enhanced) _fenh.processPlanarTo(_t0L, _t0R, _t0L, _t0R, n);
        _fextra.processPlanarTo(_t0L, _t0R, _t1L, _t1R, n);                 // quiet
        _fsub.processPlanarTo(_t0L, _t0R, _t2L, _t2R, n);                   // protect

        // ── 6. Blend by alpha + headroom guard (linked across channels) ──────
        for (int i = 0; i < n; i++) {
            const float wQuiet = _wQ[i], wProtect = _wP[i];

            const float xl   = _inL[i];
            const float yl   = _t0L[i] + wQuiet * (_t1L[i] - _t0L[i]) + wProtect * (_t2L[i] - _t0L[i]);
            const float incL = yl - xl;
            float scaleNeeded = 1.0f;
            float s = boost_headroom_scale(xl, incL, ceiling);
            if (s < scaleNeeded) scaleNeeded = s;

            float xr = 0.0f, incR = 0.0f;
            if (nch > 1) {
                xr = _inR[i];
                const float yr = _t0R[i] + wQuiet * (_t1R[i] - _t0R[i]) + wProtect * (_t2R[i] - _t0R[i]);
                incR = yr - xr;
                s = boost_headroom_scale(xr, incR, ceiling);
                if (s < scaleNeeded) scaleNeeded = s;
            }

            guard = headroom_guard_step(guard, scaleNeeded, guardRel);
            io[i * step] = xl + guard * incL;
            if (nch > 1) io[i * step + 1] = xr + guard * incR;
        }
    }

    // Write back state
    _rmsEnergySq = rmsEnergySq;
    _alpha       = alpha;
    _guardGain   = guard;
    _laWriteIdx  = laW;
    _energyDb    = fast_energy_sq_to_db(rmsEnergySq);
}

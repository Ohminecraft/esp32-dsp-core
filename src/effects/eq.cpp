/**
 * @file eq.cpp
 * @brief Parametric EQ implementation
 */

#include "eq.h"
#include "dsp_pipeline.h"
#include <string.h>
#include <new>

// ── Further sections ────────────────────────────────────────────────────────

#if defined(CONFIG_SPIRAM)
static const uint8_t MANY = MAX_EQ_BANDS * (EQ_BAND_SECTIONS - 1);      // enough for every band
#else
static const uint8_t MANY = 0;
#endif
static const uint8_t FEW  = 2 * (EQ_BAND_SECTIONS - 1);                 // a low-pass and a high-pass with 48 dB, or more with less

void EqMoreSections::init() {
    static_assert(MAX_EQ_BANDS * (EQ_BAND_SECTIONS - 1) <= 32, "a bit for each in _taken");
    if (!_f) {
        void* mem = MANY ? PSRAM_MALLOC(MANY * sizeof(Biquad)) : nullptr;
        _n = mem ? MANY : FEW;
        if (!mem) mem = psramOrInternal(FEW * sizeof(Biquad));
        if (!mem) _n = 0;
        _f = static_cast<Biquad*>(mem);
        for (uint8_t i = 0; i < _n; i++) new (&_f[i]) Biquad();
    }
    _taken = 0;
    memset(_own, NONE, sizeof(_own));
    reset();
}

bool EqMoreSections::take(uint8_t band, uint8_t count) {
    bool all = true;
    for (uint8_t i = 0; _n && i < EQ_BAND_SECTIONS - 1; i++) {
        uint8_t& own = _own[band][i];
        if (i >= count && own != NONE) { _taken &= ~(1u << own); own = NONE; }
        if (i < count && own == NONE)
            for (uint8_t k = 0; k < _n; k++) if (!(_taken & (1u << k))) { _taken |= 1u << k; own = k; break; }
        if (i < count && own == NONE) all = false;
    }
    return all;
}

// ── The EQ ──────────────────────────────────────────────────────────────────

void ParametricEQ::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    _pregain = 1.0f;
    _pregainDb = 0;
    if (_slopes) _more.init();
    memset(_was, 0, sizeof(_was));

    for (int i = 0; i < _totalavaliablebands; i++) {
        _params[i].enabled = 0;
        _params[i].slope = 0;
        _params[i].type = EQ_FILTER_TYPE_PEAKING;
        _params[i].f0 = 1000;
        _params[i].Q = FLOAT_TO_Q_Q610(0.707f);
        _params[i].gain = 0;
        _filters[i].reset();
    }
}

void IRAM_ATTR ParametricEQ::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled) return;
    processInternal(samples, numSamples);
}

void IRAM_ATTR ParametricEQ::processInternal(float* __restrict samples, size_t numSamples) {
    // 1. Apply pre-gain
    if (_pregain != 1.0f) {
        size_t total = numSamples * _numChannels;
        for (size_t i = 0; i < total; i++) {
            samples[i] *= _pregain;
        }
    }

    // Flat bands are skipped. After an edit they run for one more second, so that what is left of
    // the previous curve rings out instead of being cut off.
    if (_flatRun > 0) {
        _flatRun -= (int32_t)numSamples;
        if (_flatRun <= 0) {
            for (uint8_t b = 0; b < _totalavaliablebands; b++) if (isFlat(b)) _filters[b].reset();
        }
    }
    uint32_t run = 0;       // bit b: band b has to be filtered
    for (uint8_t b = 0; b < _totalavaliablebands; b++) {
        if (_params[b].enabled && (_flatRun > 0 || !isFlat(b))) run |= 1u << b;
    }
    if (!run) return;

    // 2. Process through cascaded biquads
    // Use planar processing if we have a scratchpad and are in stereo
    
    if (_scratchpad) {
        float* bufL = _scratchpad->buf5;                // both channels in buf5: DynamicEQ, which contains EQs, uses buf1 to buf3
        float* bufR = _scratchpad->buf5 + DSP_FRAME_SIZE;

        // De-interleave
        for (size_t i = 0; i < numSamples; i++) {
            bufL[i] = samples[i * 2];
            bufR[i] = samples[i * 2 + 1];
        }

        // Process
        for (uint8_t b = 0; b < _totalavaliablebands; b++) {
            if (run & (1u << b)) {
                _filters[b].processPlanar(bufL, bufR, numSamples);
                if (_params[b].slope || _was[b]) runMore(b, bufL, bufR, numSamples, _scratchpad->buf1, _scratchpad->buf2);    // not inside DynamicEQ
            }
        }

        // Re-interleave
        for (size_t i = 0; i < numSamples; i++) {
            samples[i * 2]     = bufL[i];
            samples[i * 2 + 1] = bufR[i];
        }
    }
}

void ParametricEQ::reset() {
    for (int i = 0; i < _totalavaliablebands; i++) {
        _filters[i].reset();
    }
    for (uint8_t b = 0; b < MAX_EQ_BANDS; b++) settle(b);
    _more.reset();
}

int ParametricEQ::room(uint8_t b) const {
    int n = _more.count();
    for (uint8_t i = 0; i < MAX_EQ_BANDS; i++) if (i != b) n -= _params[i].slope;
    return n < EQ_BAND_SECTIONS - 1 ? n : EQ_BAND_SECTIONS - 1;
}

/** Another number of sections is another delay, and a step in the sound: from one block to the next it goes over from what came out
 *  behind the sections of before to what comes out now. Those that go run along until then. */
void IRAM_ATTR ParametricEQ::runMore(uint8_t b, float* l, float* r, size_t n, float* keepL, float* keepR) {
    const auto run = [&](uint8_t i) {
        Biquad& f = _more.at(b, i);
        if (l && r) f.processPlanar(l, r, n);
        else if (l) f.processPlanarChannel(l, n, 0);
        else        f.processPlanarChannel(r, n, 1);
    };
    const uint8_t from = _was[b], to = _params[b].slope, less = from < to ? from : to, most = from < to ? to : from;
    for (uint8_t i = 0; i < less; i++) run(i);
    if (from == to) return;
    if (l) memcpy(keepL, l, n * sizeof(float));
    if (r) memcpy(keepR, r, n * sizeof(float));
    for (uint8_t i = less; i < most; i++) run(i);
    const float step = (to > from ? 1.0f : -1.0f) / (float)n;
    float share = to > from ? 0.0f : 1.0f;                              // of the longer chain
    for (size_t i = 0; i < n; i++) {
        share += step;
        if (l) l[i] = keepL[i] + (l[i] - keepL[i]) * share;
        if (r) r[i] = keepR[i] + (r[i] - keepR[i]) * share;
    }
    settle(b);
}

void ParametricEQ::setBand(uint8_t bandIndex, const EQFilterParams& params) {
    if (bandIndex >= _totalavaliablebands) return;
    EQFilterParams& p = _params[bandIndex];
    const int  has  = p.slope > _was[bandIndex] ? p.slope : _was[bandIndex];        // further sections that run
    const bool runs = p.enabled && params.enabled;
    p = params;
    const int most = room(bandIndex);
    p.slope = !eqHasSlope(p.type) ? 0 : p.slope < most ? p.slope : (uint8_t)most;
    if (!runs) _was[bandIndex] = p.slope;
    if (!_more.take(bandIndex, p.slope > _was[bandIndex] ? p.slope : _was[bandIndex])) for (uint8_t b = 0; b < MAX_EQ_BANDS; b++) settle(b);    // no room to fade
    _more.take(bandIndex, p.slope > _was[bandIndex] ? p.slope : _was[bandIndex]);
    if (eqIsChebyshev(p.type)) {
        const int16_t lo = FLOAT_TO_Q_Q610(EQ_RIPPLE_MIN), hi = FLOAT_TO_Q_Q610(EQ_RIPPLE_MAX);
        p.Q = p.Q < lo ? lo : p.Q > hi ? hi : p.Q;
    }
    EqSection s[EQ_BAND_SECTIONS];
    const int n = eqSections(p, (float)_sampleRate, s);
    for (int i = 0; i < n; i++) {
        Biquad& f = section(bandIndex, i);
        f.setForm(s[i].svf ? (uint8_t)FILTER_SVF : _filterForm);
        f.design(s[i].type, s[i].hz, s[i].q, s[i].db, (float)_sampleRate);
        if (i <= has) continue;
        if (s[i].type == EQ_FILTER_TYPE_LOW_PASS) f.follow(section(bandIndex, i - 1)); else f.reset();
    }
    _flatRun = _sampleRate;
}

void ParametricEQ::useFilterForm() {
    for (int b = 0; b < _totalavaliablebands; b++)
        if (_params[b].enabled) setBand(b, _params[b]);     // the others are designed when somebody switches them on
}

void ParametricEQ::setNumBand(uint8_t totalband) {
    if (totalband > MAX_EQ_BANDS) {
        _totalavaliablebands = MAX_EQ_BANDS;
        return;
    }
    _totalavaliablebands = totalband;
}

void ParametricEQ::setPregain(int16_t pregain_db) {
    _pregainDb = pregain_db;
    _pregain = db_q88_to_linear_gain(pregain_db);
}
/** @file menu_curve.cpp — see menu_curve.h */
#include "display.h"

#ifdef HAS_DISPLAY

#include "menu_curve.h"

#include <math.h>

#include "../../effects/dsp_pipeline.h"

float MenuCurve::freqAt(int i) { return 20.0f * powf(1000.0f, (float)i / (POINTS - 1)); }

void MenuCurve::setRate(float sampleRate) {
    if (sampleRate == _rate) return;
    _rate = sampleRate;
    for (int i = 0; i < POINTS; i++) _tan[i] = tanf((float)M_PI * fminf(freqAt(i) / sampleRate, 0.4999f));
}

void MenuCurve::one(Response& r) const { for (int i = 0; i < POINTS; i++) { r.re[i] = 1.0f; r.im[i] = 0.0f; } }

void MenuCurve::filter(Response& r, EQFilterType type, float f0, float q, float db) const {
    Biquad b;
    b.setForm(FILTER_SVF);
    b.design(type, f0, q, db, _rate);
    // Back from the coefficients (see Biquad) to  m0 + (m1 s + m2) / (s² + k s + 1),  s = j tan(pi f / fs) / g
    const float* c = b.getCoeffs();
    const bool first = c[0] == 0.0f;                        // only the second integrator: m0 + m2 / (s + 1)
    const float m0 = c[3], m1 = 2.0f * c[4], m2 = 2.0f * c[5];
    const float g = first ? c[1] / (2.0f - c[1]) : c[1] / c[0], k = first ? 0.0f : c[2] / c[0] - g;
    if (!(g > 0.0f)) return;                                // no such filter: everything goes through
    for (int i = 0; i < POINTS; i++) {
        const float x = _tan[i] / g;
        const float dr = first ? 1.0f : 1.0f - x * x, di = first ? x : k * x;
        const float nr = m2, ni = first ? 0.0f : m1 * x, n = 1.0f / (dr * dr + di * di);
        const float hr = m0 + (nr * dr + ni * di) * n, hi = (ni * dr - nr * di) * n;
        const float re = r.re[i] * hr - r.im[i] * hi;
        r.im[i] = r.re[i] * hi + r.im[i] * hr;
        r.re[i] = re;
    }
}

/** at: an EQ, or one of those in a block, whatever its item. */
void MenuCurve::eq(Response& r, DspPipeline& pl, Place at) const {
    one(r);
    const float gain = powf(10.0f, MenuParams::pregain(pl, at) / 20.0f);
    for (int i = 0; i < POINTS; i++) r.re[i] = gain;
    for (at.item = 1; at.item <= MAX_EQ_BANDS; at.item++) {
        const EQFilterParams& b = MenuParams::band(pl, at);
        if (!b.enabled) continue;
        EqSection s[EQ_BAND_SECTIONS];
        for (int i = 0, n = eqSections(b, _rate, s); i < n; i++) filter(r, s[i].type, s[i].hz, s[i].q, s[i].db);
    }
}

void MenuCurve::toDb(const Response& r, float* db) {
    for (int i = 0; i < POINTS; i++) db[i] = 10.0f * log10f(r.re[i] * r.re[i] + r.im[i] * r.im[i] + 1e-12f);
}

/** r = r + (to - r) * share, for a blend of filters. */
static void blend(float* r, const float* to, float share, int n) { for (int i = 0; i < n; i++) r[i] += (to[i] - r[i]) * share; }

bool MenuCurve::response(DspPipeline& pl, Place at, bool live, float* db) {
    DspModule* m = pl.getModuleById(at.id);
    if (!m || !(_rate > 0.0f)) return false;
    Response& r = _r[0];
    switch (m->getBlockType()) {
        case BLOCK_EQ:
            eq(r, pl, at);
            break;
        case BLOCK_LEFTRIGHT_EQ:
            if (!at.group) at.group = 1;
            eq(r, pl, at);
            break;
        case BLOCK_DYNAMIC_EQ: {
            if (at.group) { eq(r, pl, at); break; }
            one(r);
            if (!live) break;
            const DynamicEQ& e = static_cast<const DynamicEQ&>(*m);
            const float high = fminf(e.getAlphaHigh(), 1.0f), low = fminf(e.getAlphaLow(), 1.0f - high);
            const float share[2] = { low, high };
            for (uint8_t i = 0; i < 2; i++) {
                eq(_r[1], pl, { at.id, (uint8_t)(i + 1), 0 });
                for (int k = 0; k < POINTS; k++) { r.re[k] += (_r[1].re[k] - 1.0f) * share[i]; r.im[k] += _r[1].im[k] * share[i]; }
            }
            break;
        }
        case BLOCK_ISF: {
            if (at.group) { eq(r, pl, at); break; }
            const IndexSelectableFilter& f = static_cast<const IndexSelectableFilter&>(*m);
            const int n = f.getNumPresets();
            if (!n) { one(r); break; }
            const float index = live ? fminf(f.getSlewIndex(), (float)(n - 1)) : 0.0f, part = index - floorf(index);
            eq(r, pl, { at.id, (uint8_t)((int)index + 1), 0 });
            if (part > 0.0f) {
                eq(_r[1], pl, { at.id, (uint8_t)((int)index + 2), 0 });
                blend(r.re, _r[1].re, part, POINTS);
                blend(r.im, _r[1].im, part, POINTS);
            }
            break;
        }
        case BLOCK_DYNAMIC_BASS: {
            const DynamicBass& b = static_cast<const DynamicBass&>(*m);
            const float fc = (float)b.getCutoffFreq(), G = b.getGainBoost() * 0.01f, alpha = live ? b.getAlpha() : 0.0f;
            one(r);
            filter(r, EQ_FILTER_TYPE_LOW_SHELF, fc, b._shelfSlope, G);
            if (b.getEnhanced()) filter(r, EQ_FILTER_TYPE_PEAKING, fc, 0.5f, G * b._punchPercent * 0.01f);
            if (alpha == 0.0f) break;
            Response& to = _r[1];
            to = r;
            if (alpha > 0.0f) filter(to, EQ_FILTER_TYPE_PEAKING, fc * 0.6f, 0.5f, fminf(G * b._extraPercent * 0.01f, b._extraMaxDb));
            else              filter(to, EQ_FILTER_TYPE_PEAKING, b._protectFreq, 0.6f, -G);
            blend(r.re, to.re, fabsf(alpha), POINTS);
            blend(r.im, to.im, fabsf(alpha), POINTS);
            break;
        }
        case BLOCK_CROSSOVER: {
            // At each frequency the band that is the loudest there
            const Crossover& x = static_cast<const Crossover&>(*m);
            static const EQFilterType TYPES[] = { EQ_FILTER_TYPE_LOW_PASS, EQ_FILTER_TYPE_HIGH_PASS, EQ_FILTER_TYPE_LOW_PASS_ORDER1, EQ_FILTER_TYPE_HIGH_PASS_ORDER1 };
            for (int i = 0; i < POINTS; i++) db[i] = -120.0f;
            for (int b = 0; b < XOVER_BANDS; b++) {
                CrossoverBand::Section s[CrossoverBand::MAX_SECTIONS];
                const float   gain = fabsf(x.factor(b));
                const uint8_t n    = gain > 0.0f ? x.sections(b, s) : 0;
                one(r);
                for (uint8_t i = 0; i < n; i++) if (s[i].kind <= CrossoverBand::HIGH_PASS1) filter(r, TYPES[s[i].kind], s[i].hz, s[i].q, 0.0f);      // not the all-passes
                for (int i = 0; n && i < POINTS; i++) db[i] = fmaxf(db[i], 10.0f * log10f(gain * gain * (r.re[i] * r.re[i] + r.im[i] * r.im[i]) + 1e-12f));
            }
            return true;
        }
        case BLOCK_DC_BLOCKER:
            one(r);
            filter(r, EQ_FILTER_TYPE_HIGH_PASS_ORDER1, static_cast<const DcBlocker&>(*m).getFreq(), 1.0f, 0.0f);
            break;
        default:
            return false;
    }
    toDb(r, db);
    return true;
}

// ── Output over input ───────────────────────────────────────────────────────

bool MenuCurve::overLevel(DspPipeline& pl, Place at, float* db) {
    DspModule* m = pl.getModuleById(at.id);
    if (!m) return false;
    switch (m->getBlockType()) {
        case BLOCK_COMPANDER: {
            const Compander& c = static_cast<const Compander&>(*m);
            const float pregain = 20.0f * log10f((float)c._pregainQ412 / 4096.0f);
            for (int i = 0; i < LEVELS; i++) { const float in = levelAt(i) + pregain; db[i] = in + fminf(c.gainAt(in) + c._makeupDb, 36.0f); }
            return true;
        }
        case BLOCK_DRC: {
            DRC& d = static_cast<DRC&>(*m);
            if (d._mode != DRC_MODE_FULLBAND && !at.item) return false;
            const DRCBand& b = d._bands[d._mode == DRC_MODE_FULLBAND ? 0 : at.item];
            for (int i = 0; i < LEVELS; i++) { const float in = levelAt(i) + b.pregainIn; db[i] = in > b.thresholdDb ? in + (b.thresholdDb - in) * b.slopeAbove : in; }
            return true;
        }
        case BLOCK_LIMITER: {
            const float top = static_cast<const Limiter&>(*m).getCeiling();
            for (int i = 0; i < LEVELS; i++) db[i] = fminf(levelAt(i), top);
            return true;
        }
        default: return false;
    }
}

float MenuCurve::threshold(DspPipeline& pl, Place at) {
    DspModule* m = pl.getModuleById(at.id);
    if (!m) return NAN;
    switch (m->getBlockType()) {
        case BLOCK_COMPANDER: {
            const Compander& c = static_cast<const Compander&>(*m);
            return c.getKnee(at.item ? at.item - 1 : 0).level - 20.0f * log10f((float)c._pregainQ412 / 4096.0f);
        }
        case BLOCK_DRC: {
            DRC& d = static_cast<DRC&>(*m);
            if (d._mode != DRC_MODE_FULLBAND && !at.item) return NAN;
            const DRCBand& b = d._bands[d._mode == DRC_MODE_FULLBAND ? 0 : at.item];
            return b.thresholdDb - b.pregainIn;
        }
        case BLOCK_LIMITER: return static_cast<const Limiter&>(*m).getCeiling();
        default:            return NAN;
    }
}

bool MenuCurve::now(DspPipeline& pl, Place at, float& level, float& reduction) {
    DspModule* m = pl.getModuleById(at.id);
    if (!m || !pl.runs(*m)) return false;
    float gain;
    switch (m->getBlockType()) {
        case BLOCK_COMPANDER: {
            const Compander& c = static_cast<const Compander&>(*m);
            level = c.levelDb(c.getEnvLinear()) - 20.0f * log10f((float)c._pregainQ412 / 4096.0f);
            gain = c.getGainDb();
            break;
        }
        case BLOCK_DRC: {
            const DRC& d = static_cast<const DRC&>(*m);
            const uint8_t band = d._mode == DRC_MODE_FULLBAND ? 0 : at.item;
            level = 20.0f * log10f(fmaxf(d._bands[band].state.envelope, 1e-6f)) - d._bands[band].pregainIn;
            gain = d.getBandGainDb(band);
            break;
        }
        case BLOCK_LIMITER: {
            const Limiter& l = static_cast<const Limiter&>(*m);
            level = l.getLevelDb();
            gain = l.getGainDb();
            break;
        }
        default: return false;
    }
    reduction = gain < 0.0f ? -gain : 0.0f;
    return true;
}

#endif // HAS_DISPLAY

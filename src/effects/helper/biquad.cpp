/**
 * @file biquad.cpp
 * @brief Biquad filter implementation — optimized for esp-dsp
 */

#include "biquad.h"
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846f
#endif

// ── State-variable form ─────────────────────────────────────────────────────────────────────────────────────────────────

__attribute__((always_inline)) static inline float IRAM_ATTR svfStep(const float* __restrict c, float x, float& s1, float& s2) {
    const float p  = c[4] * x, q = c[5] * x;
    const float h1 = s1 + p, h2 = s2 + q;
    const float w  = c[0] * h1 + c[1] * h2;
    s1 = h1 + p - c[2] * h1 + c[0] * h2;
    s2 = h2 + q - w;
    return c[3] * x + w;
}

void IRAM_ATTR Biquad::svfStereo(const float* c, float* state, const float* inL, const float* inR, float* outL, float* outR, size_t numFrames) {
    const float k[6] = { c[0], c[1], c[2], c[3], c[4], c[5] };
    float l1 = state[0], l2 = state[1], r1 = state[2], r2 = state[3];
    for (size_t i = 0; i < numFrames; i++) {
        const float xl = inL[i], xr = inR[i];
        outL[i] = svfStep(k, xl, l1, l2);
        outR[i] = svfStep(k, xr, r1, r2);
    }
    state[0] = l1; state[1] = l2;
    state[2] = r1; state[3] = r2;
}

void IRAM_ATTR Biquad::svfMono(const float* c, float* state, float* inOut, size_t numFrames) {
    const float k[6] = { c[0], c[1], c[2], c[3], c[4], c[5] };
    float s1 = state[0], s2 = state[1];
    for (size_t i = 0; i < numFrames; i++) inOut[i] = svfStep(k, inOut[i], s1, s2);
    state[0] = s1; state[1] = s2;
}

void Biquad::setSvf(float g, float k, float m0, float m1, float m2) {
    const float ga = 2.0f * g / (1.0f + g * (g + k));
    _coeffs[0] = ga;
    _coeffs[1] = g * ga;
    _coeffs[2] = (g + k) * ga;
    _coeffs[3] = m0;
    _coeffs[4] = 0.5f * m1;
    _coeffs[5] = 0.5f * m2;
    _svf = true;
}

void Biquad::designSvf(EQFilterType type, float f0, float Q, float gain_dB, float fs) {
    if (Q <= 0.001f) Q = 0.001f;
    const float A = sqrtf(powf(10.0f, gain_dB / 20.0f));
    float g = tanf((float)M_PI * f0 / fs), k = 1.0f / Q;
    float m0 = 1.0f, m1 = 0.0f, m2 = 0.0f;
    bool  first = false;
    switch (type) {
        case EQ_FILTER_TYPE_PEAKING:
            k  = 1.0f / (Q * A);
            m1 = k * (A * A - 1.0f);
            break;
        case EQ_FILTER_TYPE_LOW_SHELF:
        case EQ_FILTER_TYPE_HIGH_SHELF: {
            const float slope = (A + 1.0f / A) * (1.0f / Q - 1.0f) + 2.0f;      // Q is the slope, as in the biquad
            k = slope > 0.0f ? sqrtf(slope) : 0.0f;
            if (type == EQ_FILTER_TYPE_LOW_SHELF) { g /= sqrtf(A); m1 = k * (A - 1.0f); m2 = A * A - 1.0f; }
            else                                  { g *= sqrtf(A); m0 = A * A; m1 = k * (1.0f - A) * A; m2 = 1.0f - A * A; }
            break;
        }
        case EQ_FILTER_TYPE_LOW_PASS:         m0 = 0.0f; m2 = 1.0f; break;
        case EQ_FILTER_TYPE_HIGH_PASS:        m1 = -k; m2 = -1.0f;  break;
        case EQ_FILTER_TYPE_BAND_PASS:        m0 = 0.0f; m1 = k;    break;
        case EQ_FILTER_TYPE_NOTCH:            m1 = -k;              break;
        case EQ_FILTER_TYPE_LOW_PASS_ORDER1:  m0 = 0.0f; m2 = 1.0f; first = true; break;
        case EQ_FILTER_TYPE_HIGH_PASS_ORDER1: m2 = -1.0f;           first = true; break;
        case EQ_FILTER_TYPE_ALL_PASS:         m1 = -2.0f * k;       break;
        default:                              k = 0.0f;             break;
    }
    // Where the biquad would not be stable it lets everything through: no frequency below fs/2, or no such shelf
    if (!(f0 > 0.0f && f0 < 0.5f * fs) || !(k > 0.0f)) { setSvf(0.0f, 1.0f, 1.0f, 0.0f, 0.0f); return; }
    setSvf(g, k, m0, m1, m2);
    if (first) {                                    // only the second integrator, with half its input
        _coeffs[0] = 0.0f;
        _coeffs[1] = 2.0f * g / (1.0f + g);
        _coeffs[2] = 1.0f;
    }
}

// ── Changing a filter that runs ─────────────────────────────────────────────────────────────────────────────────────────
// The two states of the biquad are what comes out next without any input (s0) and what is added one sample later (s1). They
// stay as they are when its coefficients change, that is why it does not click. The same is done for the other form, whose
// states mean something else for every frequency.

void Biquad::takeRing(Ring& r) const {
#if BQ_USE_TDF2
    const float* c = _coeffs;
    for (int ch = 0; ch < 2; ch++) {
        const float a = _state[2 * ch], b = _state[2 * ch + 1];
        r.next[ch] = _svf ? c[0] * a + c[1] * b : a;
        r.sum[ch]  = _svf ? (c[0] * c[0] + c[2] * c[1]) * b : a + b;
    }
#else
    memset(&r, 0, sizeof(r));                       // the states of direct form II mean something else
#endif
}

void Biquad::giveRing(const Ring& r) {
    const float* c = _coeffs;
    for (int ch = 0; ch < 2; ch++) {
        float &a = _state[2 * ch], &b = _state[2 * ch + 1];
        if (!_svf) { a = r.next[ch]; b = r.sum[ch] - a; }
        else if (c[0] > 0.0f) { b = r.sum[ch] / (c[0] * c[0] + c[2] * c[1]); a = (r.next[ch] - c[1] * b) / c[0]; }
        else { a = 0.0f; b = c[1] > 0.0f ? r.next[ch] / c[1] : 0.0f; }
    }
}

void Biquad::design(EQFilterType type, float f0, float Q, float gain_dB, float fs) {
    const bool carry = _svf || _form == FILTER_SVF;
    Ring ring;
    if (carry) takeRing(ring);
    if (_form == FILTER_SVF) designSvf(type, f0, Q, gain_dB, fs);
    else if (!designBiquad(type, f0, Q, gain_dB, fs)) return;
    if (carry) giveRing(ring);
}

/** false: there is no such filter, everything goes through. */
bool Biquad::designBiquad(EQFilterType type, float f0, float Q, float gain_dB, float fs) {
    float A = sqrtf(powf(10.0f, gain_dB / 20.0f));  // sqrt(10^(dB/20))
    float inv_A = 1.0f / A;
    // Use accurate division for w0 — fast_div error amplifies nonlinearly
    // through sin/cos, especially when f0 approaches fs/2.
    float w0 = (2.0f * M_PI * f0) / fs;
    float cos_w0 = cosf(w0);
    float sin_w0 = sinf(w0);
    float alpha;

    float b0f = 1.0f, b1f = 0.0f, b2f = 0.0f;
    float a0f = 1.0f, a1f = 0.0f, a2f = 0.0f;
    bool  possible = true;

    if (Q <= 0.001f) Q = 0.001f;

    switch (type) {
        case EQ_FILTER_TYPE_PEAKING:
            alpha = sin_w0 / (2.0f * Q);
            b0f =  1.0f + alpha * A;
            b1f = -2.0f * cos_w0;
            b2f =  1.0f - alpha * A;
            a0f =  1.0f + alpha * inv_A;
            a1f = -2.0f * cos_w0;
            a2f =  1.0f - alpha * inv_A;
            break;

        case EQ_FILTER_TYPE_LOW_SHELF: {
            float shelf_term = (A + 1.0f / A) * (1.0f / Q - 1.0f) + 2.0f;
            if (!(shelf_term > 0.0f)) { shelf_term = 0.0f; possible = false; }    // no such shelf: Q > 1 with much gain
            alpha = sin_w0 / 2.0f * sqrtf(shelf_term);
            float sqrtA = sqrtf(A);
            float twoSqrtAAlpha = 2.0f * sqrtA * alpha;
            b0f =  A * ((A + 1.0f) - (A - 1.0f) * cos_w0 + twoSqrtAAlpha);
            b1f =  2.0f * A * ((A - 1.0f) - (A + 1.0f) * cos_w0);
            b2f =  A * ((A + 1.0f) - (A - 1.0f) * cos_w0 - twoSqrtAAlpha);
            a0f =  (A + 1.0f) + (A - 1.0f) * cos_w0 + twoSqrtAAlpha;
            a1f = -2.0f * ((A - 1.0f) + (A + 1.0f) * cos_w0);
            a2f =  (A + 1.0f) + (A - 1.0f) * cos_w0 - twoSqrtAAlpha;
            break;
        }

        case EQ_FILTER_TYPE_HIGH_SHELF: {
            float shelf_term = (A + 1.0f / A) * (1.0f / Q - 1.0f) + 2.0f;
            if (!(shelf_term > 0.0f)) { shelf_term = 0.0f; possible = false; }    // no such shelf: Q > 1 with much gain
            alpha = sin_w0 / 2.0f * sqrtf(shelf_term);
            float sqrtA = sqrtf(A);
            float twoSqrtAAlpha = 2.0f * sqrtA * alpha;
            b0f =  A * ((A + 1.0f) + (A - 1.0f) * cos_w0 + twoSqrtAAlpha);
            b1f = -2.0f * A * ((A - 1.0f) + (A + 1.0f) * cos_w0);
            b2f =  A * ((A + 1.0f) + (A - 1.0f) * cos_w0 - twoSqrtAAlpha);
            a0f =  (A + 1.0f) - (A - 1.0f) * cos_w0 + twoSqrtAAlpha;
            a1f =  2.0f * ((A - 1.0f) - (A + 1.0f) * cos_w0);
            a2f =  (A + 1.0f) - (A - 1.0f) * cos_w0 - twoSqrtAAlpha;
            break;
        }

        case EQ_FILTER_TYPE_LOW_PASS:
            alpha = sin_w0 / (2.0f * Q);
            b0f = (1.0f - cos_w0) / 2.0f;
            b1f =  1.0f - cos_w0;
            b2f = (1.0f - cos_w0) / 2.0f;
            a0f =  1.0f + alpha;
            a1f = -2.0f * cos_w0;
            a2f =  1.0f - alpha;
            break;

        case EQ_FILTER_TYPE_HIGH_PASS:
            alpha = sin_w0 / (2.0f * Q);
            b0f =  (1.0f + cos_w0) / 2.0f;
            b1f = -(1.0f + cos_w0);
            b2f =  (1.0f + cos_w0) / 2.0f;
            a0f =  1.0f + alpha;
            a1f = -2.0f * cos_w0;
            a2f =  1.0f - alpha;
            break;

        case EQ_FILTER_TYPE_BAND_PASS:
            alpha = sin_w0 / (2.0f * Q);
            b0f =  alpha;
            b1f =  0.0f;
            b2f = -alpha;
            a0f =  1.0f + alpha;
            a1f = -2.0f * cos_w0;
            a2f =  1.0f - alpha;
            break;

        case EQ_FILTER_TYPE_NOTCH:
            alpha = sin_w0 / (2.0f * Q);
            b0f =  1.0f;
            b1f = -2.0f * cos_w0;
            b2f =  1.0f;
            a0f =  1.0f + alpha;
            a1f = -2.0f * cos_w0;
            a2f =  1.0f - alpha;
            break;

        case EQ_FILTER_TYPE_LOW_PASS_ORDER1:
            {
                float K = tanf(M_PI * f0 / fs);
                b0f = K / (K + 1.0f);
                b1f = K / (K + 1.0f);
                b2f = 0.0f;
                a0f = 1.0f;
                a1f = (K - 1.0f) / (K + 1.0f);
                a2f = 0.0f;
            }
            break;

        case EQ_FILTER_TYPE_HIGH_PASS_ORDER1:
            {
                float K = tanf(M_PI * f0 / fs);
                b0f =  1.0f / (K + 1.0f);
                b1f = -1.0f / (K + 1.0f);
                b2f = 0.0f;
                a0f = 1.0f;
                a1f = (K - 1.0f) / (K + 1.0f);
                a2f = 0.0f;
            }
            break;

        case EQ_FILTER_TYPE_ALL_PASS:
            alpha = sin_w0 / (2.0f * Q);
            b0f =  1.0f - alpha;
            b1f = -2.0f * cos_w0;
            b2f =  1.0f + alpha;
            a0f =  1.0f + alpha;
            a1f = -2.0f * cos_w0;
            a2f =  1.0f - alpha;
            break;

        default:
            b0f = 1.0f; b1f = 0.0f; b2f = 0.0f;
            a0f = 1.0f; a1f = 0.0f; a2f = 0.0f;
            break;
    }

    _svf = false;

    // Use accurate division here — design() is not a hot path,
    // and fast_recipsf2 (~12-bit precision) can push poles outside
    // the unit circle at high gain, causing state blow-up.
    float inv_a0 = 1.0f / a0f;
    _coeffs[0] = b0f * inv_a0;
    _coeffs[1] = b1f * inv_a0;
    _coeffs[2] = b2f * inv_a0;
    _coeffs[3] = a1f * inv_a0;
    _coeffs[4] = a2f * inv_a0;

    // Stability check: poles must lie inside the unit circle.
    // Conditions: |a2| < 1  AND  |a1| < 1 + a2
    bool stable = possible && (fabsf(_coeffs[4]) < 1.0f) &&
                  (fabsf(_coeffs[3]) < 1.0f + _coeffs[4]);
    if (!stable) {
        // Fall back to passthrough and reset state to prevent blow-up.
        _coeffs[0] = 1.0f;
        _coeffs[1] = _coeffs[2] = _coeffs[3] = _coeffs[4] = 0.0f;
        reset();
    }
    return stable;
}

void Biquad::follow(const Biquad& before) {
    // What the one before gives at the moment: its next output is b0 x + next, and x is about the same for something slow
    Ring of, r;
    before.takeRing(of);
    const float *b = before._coeffs, *c = _coeffs;
    const float in0 = before._svf ? b[3] + b[0] * b[4] + b[1] * b[5] : b[0];
    for (int ch = 0; ch < 2; ch++) {
        const float x = of.next[ch] / (1.0f - in0);
        // Steady with x going in and out
        if (_svf) { _state[2 * ch + 1] = x * (c[2] / (c[0] * c[0] + c[1] * c[2]) - 0.5f); _state[2 * ch] = c[0] / c[2] * (_state[2 * ch + 1] + 0.5f * x); continue; }
        r.next[ch] = (1.0f - c[0]) * x;
        r.sum[ch]  = r.next[ch] + (c[2] - c[4]) * x;
    }
    if (!_svf) giveRing(r);
}

void Biquad::designAllPass(float f0, float Q, float fs) {
    const bool carry = _svf || _form == FILTER_SVF;
    Ring ring;
    if (carry) takeRing(ring);
    if (_form == FILTER_SVF) {
        setSvf(tanf((float)M_PI * f0 / fs), 1.0f / Q, 1.0f, -2.0f / Q, 0.0f);
        giveRing(ring);
        return;
    }
    _svf = false;
    const float w0    = 2.0f * (float)M_PI * f0 / fs;
    const float cs    = cosf(w0);
    const float alpha = sinf(w0) / (2.0f * Q);
    const float inv   = 1.0f / (1.0f + alpha);
    _coeffs[0] = (1.0f - alpha) * inv;
    _coeffs[1] = -2.0f * cs * inv;
    _coeffs[2] = 1.0f;
    _coeffs[3] = _coeffs[1];
    _coeffs[4] = _coeffs[0];
    if (carry) giveRing(ring);
}

void Biquad::designAllPass1(float f0, float fs) {
    const bool carry = _svf || _form == FILTER_SVF;
    Ring ring;
    if (carry) takeRing(ring);
    const float g = tanf((float)M_PI * f0 / fs);
    if (_form == FILTER_SVF) {
        setSvf(g, 1.0f, -1.0f, 0.0f, 2.0f);         // twice the low-pass of 1st order minus the input, see designSvf()
        _coeffs[0] = 0.0f;
        _coeffs[1] = 2.0f * g / (1.0f + g);
        _coeffs[2] = 1.0f;
    } else {
        _svf = false;
        _coeffs[0] = _coeffs[3] = (g - 1.0f) / (g + 1.0f);
        _coeffs[1] = 1.0f;
        _coeffs[2] = _coeffs[4] = 0.0f;
    }
    if (carry) giveRing(ring);
}

void Biquad::designHighPassFloor(float f0, float Q, float floor, float fs) {
    const bool carry = _svf || _form == FILTER_SVF;
    Ring ring;
    if (carry) takeRing(ring);
    if (_form == FILTER_SVF) {
        setSvf(tanf((float)M_PI * f0 / fs), 1.0f / Q, 1.0f, -1.0f / Q, floor - 1.0f);
        giveRing(ring);
        return;
    }
    _svf = false;
    const float half  = (float)M_PI * f0 / fs;
    const float s     = sinf(half), low = s * s, high = 1.0f - low;             // (1 - cos w0) / 2 and (1 + cos w0) / 2
    const float alpha = s * cosf(half) / Q;
    const float inv   = 1.0f / (1.0f + alpha);
    _coeffs[0] = _coeffs[2] = (high + floor * low) * inv;
    _coeffs[1] = 2.0f * (floor * low - high) * inv;
    _coeffs[3] = 2.0f * (low - high) * inv;
    _coeffs[4] = (1.0f - alpha) * inv;
    if (carry) giveRing(ring);
}

void Biquad::setState(float* state) {
    memcpy(_state, state, sizeof(_state));
}

void Biquad::reset() {
    memset(_state, 0, sizeof(_state));
}
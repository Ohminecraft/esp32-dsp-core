/** @file eq_band.cpp — see eq_band.h */
#include "eq_band.h"
#include <math.h>

// Bessel, from the roots of the polynomials: Q of each section, and its frequency on the analog scale when the whole is 3 dB down at 1
static const float BESSEL[EQ_BAND_SECTIONS][EQ_BAND_SECTIONS][2] = {
    { { 0.57735f, 1.27202f } },
    { { 0.52193f, 1.43017f }, { 0.80554f, 1.60336f } },
    { { 0.51032f, 1.60392f }, { 0.61119f, 1.68917f }, { 1.02331f, 1.90471f } },
    { { 0.50599f, 1.77847f }, { 0.55961f, 1.83209f }, { 0.71085f, 1.95320f }, { 1.22567f, 2.18873f } },
};

int eqSections(const EQFilterParams& p, float fs, EqSection s[EQ_BAND_SECTIONS]) {
    const float hz = (float)p.f0, pi = (float)M_PI;
    if (!eqHasSlope(p.type)) {
        s[0] = { (EQFilterType)p.type, hz, Q_Q610_TO_FLOAT(p.Q), DB_Q8_TO_FLOAT(p.gain), false };
        return 1;
    }
    const int  kind = (p.type - EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH) / 2, n = p.slope + 1;
    const bool high = (p.type - EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH) & 1;
    // Chebyshev: |H|^2 = (1 + e^2) / (1 + e^2 T^2), which is one half at `edge`. Its poles are on an ellipse, sh wide and ch high
    float sh = 0.0f, ch = 0.0f, edge = 1.0f;
    if (kind == 2) {
        const float ripple = Q_Q610_TO_FLOAT(p.Q), order = 2.0f * (float)n;
        const float e2 = powf(10.0f, (ripple < EQ_RIPPLE_MIN ? EQ_RIPPLE_MIN : ripple > EQ_RIPPLE_MAX ? EQ_RIPPLE_MAX : ripple) / 10.0f) - 1.0f;
        const float a = asinhf(1.0f / sqrtf(e2)) / order;
        sh = sinhf(a); ch = coshf(a);
        edge = coshf(acoshf(sqrtf((1.0f + 2.0f * e2) / e2)) / order);
    }
    for (int i = 0; i < n; i++) {                                       // the lowest Q first: what rings most comes after the others
        const float t = pi * (float)(2 * (n - 1 - i) + 1) / (float)(4 * n), sn = sinf(t), cs = cosf(t);
        float q = 0.5f / sn, scale = 1.0f;
        if (kind == 1)      { q = BESSEL[n - 1][i][0]; scale = BESSEL[n - 1][i][1]; }
        else if (kind == 2) { const float re = sh * sn, im = ch * cs, w = sqrtf(re * re + im * im); q = 0.5f * w / re; scale = w / edge; }
        const float at = scale == 1.0f ? hz : fs / pi * atanf((high ? 1.0f / scale : scale) * tanf(pi * hz / fs));
        s[i] = { high ? EQ_FILTER_TYPE_HIGH_PASS : EQ_FILTER_TYPE_LOW_PASS, at, q, 0.0f, at < fs * 0.0005f };
    }
    return n;
}

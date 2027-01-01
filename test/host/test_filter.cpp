// The two forms of a second-order filter (helper/biquad.*): the state-variable form has to be the same filter as the biquad
// with less rounding noise, and changing a filter that runs must not click in either form, nor going from one to the other.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>
#include "effects/helper/biquad.h"
#include "effects/helper/eq_band.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  filter: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

struct Kind { EQFilterType type; float f0, q, db; };
static const EQFilterType ALL_PASS = EQ_FILTER_TYPE_ALL_PASS, FLOOR = (EQFilterType)(EQ_FILTER_TYPE_COUNT + 1);       // have a function of their own; FLOOR: db is the floor
static const int N = 64;

static Biquad make(const Kind& k, float fs, uint8_t form) { Biquad b; b.setForm(form); b.design(k.type, k.f0, k.q, k.db, fs); return b; }
static void run(Biquad& b, float* x, int n) { for (int i = 0; i < n; i += N) b.processPlanarChannel(x + i, std::min(N, n - i), 0); }

// The formulas of Biquad::design() in double precision: what the filter should be
struct Exact {
    double b0, b1, b2, a1, a2, s0 = 0, s1 = 0;
    Exact(const Kind& k, double fs) {
        const double A = std::pow(10, (double)k.db / 40), w = 2 * M_PI * k.f0 / fs, c = cos(w), s = sin(w), K = tan(w / 2);
        const bool shelf = k.type == EQ_FILTER_TYPE_LOW_SHELF || k.type == EQ_FILTER_TYPE_HIGH_SHELF;
        const double al = shelf ? s / 2 * sqrt((A + 1 / A) * (1 / (double)k.q - 1) + 2) : s / (2 * (double)k.q), r = 2 * sqrt(A) * al;
        double a0 = 1 + al; a1 = -2 * c; a2 = 1 - al;
        switch (k.type) {
            case EQ_FILTER_TYPE_PEAKING:    b0 = 1 + al * A; b1 = a1; b2 = 1 - al * A; a0 = 1 + al / A; a2 = 1 - al / A; break;
            case EQ_FILTER_TYPE_LOW_SHELF:  b0 = A * (A + 1 - (A - 1) * c + r); b1 = 2 * A * (A - 1 - (A + 1) * c); b2 = A * (A + 1 - (A - 1) * c - r);
                                            a0 = A + 1 + (A - 1) * c + r; a1 = -2 * (A - 1 + (A + 1) * c); a2 = A + 1 + (A - 1) * c - r; break;
            case EQ_FILTER_TYPE_HIGH_SHELF: b0 = A * (A + 1 + (A - 1) * c + r); b1 = -2 * A * (A - 1 + (A + 1) * c); b2 = A * (A + 1 + (A - 1) * c - r);
                                            a0 = A + 1 - (A - 1) * c + r; a1 = 2 * (A - 1 - (A + 1) * c); a2 = A + 1 - (A - 1) * c - r; break;
            case EQ_FILTER_TYPE_LOW_PASS:   b0 = b2 = (1 - c) / 2; b1 = 1 - c; break;
            case EQ_FILTER_TYPE_HIGH_PASS:  b0 = b2 = (1 + c) / 2; b1 = -(1 + c); break;
            case EQ_FILTER_TYPE_BAND_PASS:  b0 = al; b1 = 0; b2 = -al; break;
            case EQ_FILTER_TYPE_NOTCH:      b0 = b2 = 1; b1 = a1; break;
            case EQ_FILTER_TYPE_LOW_PASS_ORDER1:  b0 = b1 = K; b2 = 0; a0 = K + 1; a1 = K - 1; a2 = 0; break;
            case EQ_FILTER_TYPE_HIGH_PASS_ORDER1: b0 = 1; b1 = -1; b2 = 0; a0 = K + 1; a1 = K - 1; a2 = 0; break;
            case FLOOR:                     b0 = b2 = (1 + c + k.db * (1 - c)) / 2; b1 = k.db * (1 - c) - (1 + c); break;
            default:                        b0 = 1 - al; b1 = a1; b2 = 1 + al; break;       // all-pass
        }
        b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    }
    double run(double x) { const double y = b0 * x + s0; s0 = b1 * x - a1 * y + s1; s1 = b2 * x - a2 * y; return y; }
};

static std::vector<float> music(int n, uint32_t s = 1) {          // more in the lows, like music
    std::vector<float> x(n);
    double p = 0, q = 0;
    for (float& v : x) { s = s * 1664525u + 1013904223u; const double w = (double)(s >> 8) / (1 << 24) - 0.5; p += 0.002 * (w - p); q += 0.05 * (w - q); v = (float)(8 * p + 0.8 * q + 0.1 * w); }
    return x;
}

static const float RATES[] = { 44100, 48000, 96000 };
static std::vector<Kind> kinds() {
    std::vector<Kind> all;
    for (int t = 0; t < EQ_FILTER_TYPE_COUNT; t++) for (float f : { 20.0f, 35.0f, 80.0f, 250.0f, 1000.0f, 6000.0f, 16000.0f }) for (float q : { 0.5f, 0.7071f, 1.3f, 5.0f }) for (float g : { -12.0f, 0.0f, 9.0f }) {
        const bool gain = t == EQ_FILTER_TYPE_PEAKING || t == EQ_FILTER_TYPE_LOW_SHELF || t == EQ_FILTER_TYPE_HIGH_SHELF, shelf = gain && t != EQ_FILTER_TYPE_PEAKING;
        if (eqHasSlope(t)) continue;                                    // made of low-passes and high-passes: test_eq.cpp
        if ((!gain && g) || (shelf && q > 1)) continue;                 // a slope above 1 can have no solution, see below
        all.push_back({ (EQFilterType)t, f, q, g });
    }
    return all;
}

// Difference to the exact filter with music: the error of the coefficients and the rounding noise together, in dB re the output
static double error(const Kind& k, float fs, uint8_t form) {
    std::vector<float> x = music((int)fs), y = x;
    Biquad b;
    b.setForm(form);
    if (k.type == ALL_PASS) b.designAllPass(k.f0, k.q, fs); else if (k.type == FLOOR) b.designHighPassFloor(k.f0, k.q, k.db, fs); else b.design(k.type, k.f0, k.q, k.db, fs);
    run(b, y.data(), (int)y.size());
    Exact e(k, fs);
    double err = 0, sum = 1e-20;
    for (size_t i = 0; i < x.size(); i++) { const double r = e.run(x[i]); err += (y[i] - r) * (y[i] - r); sum += r * r; }
    return 10 * log10(err / sum + 1e-20);
}

static void sameFilter() {
    double worst = -300, lows = 300;
    Kind at{};
    for (float fs : RATES) for (const Kind& k : kinds()) {
        const double s = error(k, fs, FILTER_SVF);
        if (s > worst) { worst = s; at = k; }
        if (k.f0 <= 80 && k.db == 0 && (k.type == EQ_FILTER_TYPE_LOW_PASS || k.type == EQ_FILTER_TYPE_HIGH_PASS)) lows = std::min(lows, error(k, fs, FILTER_BIQUAD) - s);
    }
    check(worst < -90, "state-variable form: the exact filter, for every type; largest difference in dB", worst);
    if (worst >= -90) printf("      type %d, %.0f Hz, Q %.2f, %.0f dB\n", at.type, at.f0, at.q, at.db);
    check(lows > 20, "low-pass and high-pass up to 80 Hz: at least so many dB closer to it than the biquad", lows);
    worst = -300;
    for (float fs : RATES) for (float f : { 100.0f, 2000.0f, 9000.0f }) worst = std::max(worst, error({ ALL_PASS, f, 0.7071f, 0 }, fs, FILTER_SVF));
    check(worst < -90, "all-pass", worst);
    double biquad = -300;
    worst = -300;
    for (float fs : RATES) for (float f : { 24.0f, 86.0f, 160.0f }) for (float floor : { 0.0f, 0.125f, 1.0f }) { worst = std::max(worst, error({ FLOOR, f, 1, floor }, fs, FILTER_SVF)); biquad = std::max(biquad, error({ FLOOR, f, 1, floor }, fs, FILTER_BIQUAD)); }
    check(worst < -90, "high-pass with a floor", worst);
    check(biquad < -30, "high-pass with a floor as a biquad: 24 Hz at 96 kHz is off by 2 %, float coefficients have no more to give", biquad);
}

static void impossible() {
    int bad = 0;
    for (uint8_t form : { FILTER_BIQUAD, FILTER_SVF }) for (float fs : RATES)
        for (const Kind& k : { Kind{ EQ_FILTER_TYPE_LOW_SHELF, 100, 2.0f, 24 }, { EQ_FILTER_TYPE_LOW_SHELF, 25, 5.0f, -15 }, { EQ_FILTER_TYPE_HIGH_SHELF, 5000, 4.0f, -24 }, { EQ_FILTER_TYPE_PEAKING, 0, 1, 6 },
                               { EQ_FILTER_TYPE_LOW_PASS, fs / 2 + 10, 0.7f, 0 }, { EQ_FILTER_TYPE_LOW_PASS_ORDER1, fs * 0.6f, 0.7f, 0 } }) {
            Biquad b = make({ EQ_FILTER_TYPE_HIGH_PASS, 30, 5, 0 }, fs, form);
            std::vector<float> x = music(4096), y = x;
            run(b, y.data(), 1000);
            b.design(k.type, k.f0, k.q, k.db, fs);                      // while it still rings
            y = x;
            run(b, y.data(), 4096);
            if (memcmp(x.data(), y.data(), 4096 * sizeof(float))) { bad++; printf("      form %d, type %d, %.0f Hz at %.0f\n", form, k.type, k.f0, fs); }
        }
    check(!bad, "a filter that cannot exist lets the signal through unchanged", bad);
    for (float fs : RATES) for (const Kind& k : { Kind{ EQ_FILTER_TYPE_LOW_PASS, fs / 2 - 20, 0.1f, 0 }, { EQ_FILTER_TYPE_PEAKING, 20, 20, 24 }, { EQ_FILTER_TYPE_PEAKING, 20000, 20, -24 }, { EQ_FILTER_TYPE_HIGH_SHELF, 20000, 0.1f, 24 } }) {
        Biquad b = make(k, fs, FILTER_SVF);
        Exact  e(k, fs);
        std::vector<float> x = music((int)fs * 3);
        std::fill(x.begin() + (int)fs, x.end(), 0.0f);
        double err = 0, sum = 0;
        for (float v : x) { const double r = e.run(v); b.processPlanarChannel(&v, 1, 0); err += (v - r) * (v - r); sum += r * r; }
        if (!(10 * log10(err / sum) < -80)) { bad++; printf("      type %d, %.0f Hz, Q %.2f, %.0f dB at %.0f: %.0f dB\n", k.type, k.f0, k.q, k.db, fs, 10 * log10(err / sum)); }
    }
    check(!bad, "extreme ones are exact too, and ring out", bad);
}

// All ways to run a filter have to give the same samples
static void kernels() {
    int bad = 0;
    const Kind ka = { EQ_FILTER_TYPE_LOW_SHELF, 90, 0.8f, 5 }, kb = { EQ_FILTER_TYPE_HIGH_PASS, 300, 1.2f, 0 };
    for (uint8_t form : { FILTER_BIQUAD, FILTER_SVF }) {
        const std::vector<float> l = music(960, 5), r = music(960, 9);
        std::vector<float> wl = l, wr = r, zl, zr;                      // one channel, one filter at a time
        { Biquad a = make(ka, 48000, form), b = make(kb, 48000, form); a.processPlanarChannel(wl.data(), 960, 0); zl = wl; b.processPlanarChannel(zl.data(), 960, 0); a.processPlanarChannel(wr.data(), 960, 1); zr = r; b.processPlanarChannel(zr.data(), 960, 1); }
        auto same = [&](const std::vector<float>& a, const std::vector<float>& b, const char* what) { if (memcmp(a.data(), b.data(), a.size() * sizeof(float))) { bad++; printf("      form %d: %s\n", form, what); } };
        { Biquad a = make(ka, 48000, form); std::vector<float> x = l, y = r; for (int i = 0; i < 960; i += 96) a.processPlanar(&x[i], &y[i], 96); same(x, wl, "stereo, left"); same(y, wr, "stereo, right"); }
        { Biquad a = make(ka, 48000, form); std::vector<float> x(960), y(960); a.processPlanarTo(l.data(), r.data(), x.data(), y.data(), 960); same(x, wl, "to another place, left"); same(y, wr, "to another place, right"); }
        { Biquad a = make(ka, 48000, form), b = make(kb, 48000, form); std::vector<float> x = l; Biquad::processCascade2(a, b, x.data(), 960, 0); same(x, zl, "two in a row"); }
        { Biquad a = make(ka, 48000, form), b = make(kb, 48000, form); std::vector<float> x = l, y = r; Biquad::processPlanarPair(a, x.data(), b, y.data(), 960); same(x, wl, "a pair, left"); same(y, zr, "a pair, right"); }
        { Biquad a = make(ka, 48000, form); std::vector<float> x = l, y = r; for (int i = 0; i < 960; i++) { x[i] = a.processSample(x[i], 0); y[i] = a.processSample(y[i], 1); } same(x, wl, "sample by sample, left"); same(y, wr, "sample by sample, right"); }
    }
    check(!bad, "every way to run a filter gives the same samples", bad);
}

// A filter is changed again and again while a tone plays. The step in the wave (2nd difference) re the steady tone
static double click(const Kind& a, const Kind& b, uint8_t from, uint8_t to, float tone) {
    const float fs = 96000;
    Biquad f = make(a, fs, from);
    const int n = 96000 * 2, first = 96000;
    std::vector<float> x(n);
    for (int i = 0; i < n; i++) x[i] = 0.5f * sinf(2 * (float)M_PI * (float)fmod(tone * i / (double)fs, 1.0));
    double steady = 0, moved = 0;
    for (int i = 0; i < n; i += N) {
        if (i >= first && i / N % 40 == 0) { const bool odd = i / N % 80 == 0; f.setForm(odd ? to : from); const Kind& k = odd ? b : a; f.design(k.type, k.f0, k.q, k.db, fs); }
        f.processPlanarChannel(&x[i], N, 0);
    }
    for (int i = 48000; i < n; i++) { const double d = fabs((double)x[i] - 2.0 * x[i - 1] + x[i - 2]); double& m = i < first ? steady : moved; m = std::max(m, d); }
    return moved / steady;
}
static void changes() {
    const Kind moves[][2] = { { { EQ_FILTER_TYPE_PEAKING, 60, 1, 3 }, { EQ_FILTER_TYPE_PEAKING, 60, 1, 4 } },         { { EQ_FILTER_TYPE_LOW_SHELF, 80, 0.8f, 3 }, { EQ_FILTER_TYPE_LOW_SHELF, 80, 0.8f, 4 } },
                              { { EQ_FILTER_TYPE_HIGH_PASS, 40, 0.7f, 0 }, { EQ_FILTER_TYPE_HIGH_PASS, 45, 0.7f, 0 } }, { { EQ_FILTER_TYPE_LOW_PASS, 80, 0.7f, 0 }, { EQ_FILTER_TYPE_LOW_PASS, 90, 0.7f, 0 } },
                              { { EQ_FILTER_TYPE_PEAKING, 60, 1, 0 }, { EQ_FILTER_TYPE_PEAKING, 60, 1, 1 } },         { { EQ_FILTER_TYPE_LOW_PASS, 80, 0.7f, 0 }, { EQ_FILTER_TYPE_LOW_PASS_ORDER1, 80, 0.7f, 0 } } };
    double worst = 0, across = 0;
    for (const auto& m : moves) for (float tone : { 50.0f, 130.0f }) {
        const double b = click(m[0], m[1], FILTER_BIQUAD, FILTER_BIQUAD, tone), s = click(m[0], m[1], FILTER_SVF, FILTER_SVF, tone);
        worst = std::max(worst, s / b);
        for (const Kind& k : m) across = std::max(across, click(k, k, FILTER_BIQUAD, FILTER_SVF, tone));
    }
    check(worst < 1.1, "a filter that is changed while it runs: the step is no larger than with the biquad, as a ratio", worst);
    check(across < 3, "from one form to the other while a tone plays: no step, re the tone itself", across);
}

int main() {
    sameFilter();
    impossible();
    kernels();
    changes();
    return fails ? 1 : 0;
}

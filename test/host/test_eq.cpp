// EQ: bands with a slope (Butterworth, Bessel, Chebyshev) against their formulas at every sample rate and in both forms of the
// filters, the all-pass, the left and the right EQ with different slopes, what happens without memory for the further sections,
// and that nothing clicks when a slope is changed.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>
#include "effects/dsp_blocks.h"
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  eq: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

typedef std::complex<double> cd;
static const int N = 256;
static const int32_t RATES[] = { 44100, 48000, 96000 };
static SharedScratchpad pad;
template <class T> static T* make(int32_t rate, int form = FILTER_BIQUAD) { T* e = new T; e->setScratchpad(&pad); e->init(rate, 2); e->setFilterForm(form); e->enable(); return e; }
static EQFilterParams band(int type, int f0, int slope, float q = 0.7071f) { EQFilterParams p{}; p.enabled = 1; p.type = (int16_t)type; p.f0 = (uint16_t)f0; p.slope = (uint8_t)slope; p.Q = FLOAT_TO_Q_Q610(q); return p; }

// ── The formulas, as a low-pass that is 3 dB down at w = 1 ──────────────────────────────────────────────────
static double besselPower(int n, double w) {
    cd s(0, w), sum = 0, p = 1;
    double a0 = 0;
    for (int k = 0; k <= n; k++, p *= s) { const double a = tgamma(2 * n - k + 1) / (pow(2, n - k) * tgamma(k + 1) * tgamma(n - k + 1)); if (!k) a0 = a; sum += a * p; }
    return a0 * a0 / std::norm(sum);
}
static double besselAt(int n) { double lo = 0.1, hi = 10; for (int i = 0; i < 100; i++) { const double m = (lo + hi) / 2; (besselPower(n, m) > 0.5 ? lo : hi) = m; } return lo; }
static double chebyshev(int n, double w) { return w <= 1 ? cos(n * acos(w)) : cosh(n * acosh(w)); }
static double wantDb(const EQFilterParams& p, double hz, double rate) {
    const int kind = (p.type - EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH) / 2, n = 2 * (p.slope + 1);
    double w = tan(M_PI * hz / rate) / tan(M_PI * p.f0 / rate), power;
    if ((p.type - EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH) & 1) w = 1 / w;
    if (kind == 0) power = 1 / (1 + pow(w, 2 * n));
    else if (kind == 1) { static double at[9]; if (at[n] == 0) at[n] = besselAt(n); power = besselPower(n, w * at[n]); }
    else {
        const double e2 = pow(10, p.Q / 10240.0) - 1;
        double lo = 1, hi = 100;                                        // where it is 3 dB down
        for (int i = 0; i < 100; i++) { const double m = (lo + hi) / 2, t = chebyshev(n, m); ((1 + e2) / (1 + e2 * t * t) > 0.5 ? lo : hi) = m; }
        const double t = chebyshev(n, w * lo);
        power = (1 + e2) / (1 + e2 * t * t);
    }
    return 10 * log10(power);
}

/** Level of a tone that comes out, left and right, as complex numbers re the one that goes in. */
template <class T> static void tone(T& e, double hz, int32_t rate, cd out[2]) {        // from 1 kHz on: a multiple of 10 Hz
    const long settle = hz < 1000 ? rate * 2 : rate / 4, n = hz < 1000 ? rate : rate / 10;
    e.reset();
    out[0] = out[1] = 0;
    float x[2 * N];
    for (long t = 0; t < settle + n; t += N) {
        for (int i = 0; i < N; i++) { x[2 * i] = (float)(0.5 * sin(2 * M_PI * fmod(hz * (t + i), rate) / rate)); x[2 * i + 1] = 0.5f * x[2 * i]; }
        e.process(x, N);
        for (int i = 0; i < N; i++) if (t + i >= settle && t + i < settle + n) { const cd r = std::polar(1.0, -2 * M_PI * fmod(hz * (t + i), rate) / rate); out[0] += (double)x[2 * i] * r; out[1] += (double)x[2 * i + 1] * r; }
    }
    out[0] *= cd(0, 4.0 / n); out[1] *= cd(0, 8.0 / n);
}
static double dB(cd v) { return 20 * log10(std::max(abs(v), 1e-9)); }

static void curves() {
    static const char* const NAME[] = { "Butterworth", "Bessel", "Chebyshev" };
    for (int kind = 0; kind < 3; kind++) {
        double worst = 0, sides = 0;
        EQFilterParams at{}; double atHz = 0, rateAt = 0;
        for (int32_t rate : RATES) for (int form : { FILTER_BIQUAD, FILTER_SVF }) for (int slope = 0; slope < 4; slope++) for (int high = 0; high < 2; high++) for (int f0 : { 20, 80, 4000, 16000 }) {
            if (rate != 96000 && f0 == 80) continue;
            ParametricEQ* e = make<ParametricEQ>(rate, form);
            const EQFilterParams p = band(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH + 2 * kind + high, f0, slope, kind == 2 ? (slope & 1 ? 0.1f : 3.0f) : 5.0f);
            e->setBand(4, p);
            for (double f : { 0.25, 0.7, 0.9, 1.0, 1.3, 2.0 }) {
                const double hz = f0 < 1000 ? std::max(1.0, round(f * f0)) : 10 * round(f * f0 / 10);
                const double want = wantDb(e->getBandParams(4), hz, rate);
                if (hz > rate * 0.45 || want < -60) continue;
                cd out[2];
                tone(*e, hz, rate, out);
                const double err = fabs(dB(out[0]) - want);
                sides = std::max(sides, abs(out[0] - out[1]));
                if (err > worst) { worst = err; at = p; atHz = hz; rateAt = rate + form; }
            }
            delete e;
        }
        char name[80]; snprintf(name, sizeof(name), "%s, 12 to 48 dB per octave: the curve of the formula; largest difference in dB", NAME[kind]);
        check(worst < 0.2, name, worst);
        if (worst >= 0.2) printf("      type %d, %d Hz, slope %d at %.0f Hz, rate + form %.0f\n", at.type, at.f0, at.slope, atHz, rateAt);
        check(sides < 1e-4, "the same on both sides", sides);
    }
    double level = 0, phase = 0;
    for (int32_t rate : RATES) for (int form : { FILTER_BIQUAD, FILTER_SVF }) for (float q : { 0.5f, 0.7071f, 3.0f }) {
        ParametricEQ* e = make<ParametricEQ>(rate, form);
        e->setBand(0, band(EQ_FILTER_TYPE_ALL_PASS, 100, 0, q));
        for (double hz : { 30.0, 100.0, 300.0 }) {
            cd out[2];
            tone(*e, hz, rate, out);
            const double w = tan(M_PI * hz / rate) / tan(M_PI * 100 / rate), Q = e->getBandParams(0).Q / 1024.0;
            const cd s(0, w), want = (s * s - s / Q + 1.0) / (s * s + s / Q + 1.0);
            level = std::max(level, fabs(dB(out[0])));
            phase = std::max(phase, abs(out[0] - want));
        }
        delete e;
    }
    check(level < 0.01, "all-pass: the level stays, in dB", level);
    check(phase < 0.02, "all-pass: the phase of the formula", phase);
}

static std::vector<float> music(int n, uint32_t s) { std::vector<float> x(n); double p = 0; for (float& v : x) { s = s * 1664525u + 1013904223u; const double w = (double)(s >> 8) / (1 << 24) - 0.5; p += 0.02 * (w - p); v = (float)(2 * p + 0.1 * w); } return x; }

static void leftRight() {
    int bad = 0;
    for (int form : { FILTER_BIQUAD, FILTER_SVF }) {
        LeftRightEQ* both = make<LeftRightEQ>(96000, form);
        ParametricEQ *l = make<ParametricEQ>(96000, form), *r = make<ParametricEQ>(96000, form);
        const EQFilterParams a = band(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, 2000, 3), b = band(EQ_FILTER_TYPE_LOW_PASS_CHEBYSHEV, 900, 1, 1.0f), c = band(EQ_FILTER_TYPE_HIGH_PASS_BESSEL, 60, 2);
        both->setEqLeft(0, a); l->setBand(0, a); both->setEqRight(0, b); r->setBand(0, b); both->setEqRight(3, c); r->setBand(3, c);
        std::vector<float> x = music(2 * 4096, 7), y = x, z = x;
        for (int i = 0; i < 4096; i += N) { both->process(&x[2 * i], N); l->process(&y[2 * i], N); r->process(&z[2 * i], N); }
        for (int i = 0; i < 4096; i++) bad += x[2 * i] != y[2 * i] || x[2 * i + 1] != z[2 * i + 1];
        delete both; delete l; delete r;
    }
    check(!bad, "left and right with different slopes: each side as in an EQ of its own", bad);
}

static void memory() {
    ParametricEQ* e = make<ParametricEQ>(48000);
    int bad = 0;
    for (int b = 0; b < MAX_EQ_BANDS; b++) { bad += !e->hasRoom(b, 3); e->setBand(b, band(EQ_FILTER_TYPE_HIGH_PASS_BUTTERWORTH, 30, 3)); bad += e->getBandParams(b).slope != 3; }
    check(!bad, "with PSRAM every band can have 48 dB", bad);
    EQFilterParams p = band(EQ_FILTER_TYPE_PEAKING, 30, 3);
    e->setBand(2, p);
    check(e->getBandParams(2).slope == 0, "a type without a slope has none");
    e->setBand(2, band(EQ_FILTER_TYPE_LOW_PASS_CHEBYSHEV, 30, 0, 20.0f));
    check(e->getBandParams(2).Q == 3072, "a ripple out of range is limited", e->getBandParams(2).Q / 1024.0);
    e->init(96000, 2);
    for (int b = 0; b < MAX_EQ_BANDS; b++) bad += !e->hasRoom(b, 3) || e->getBandParams(b).slope;
    check(!bad, "after init() all sections are free again", bad);
    delete e;

    g_heap.noPsram = true;
    e = make<ParametricEQ>(48000);
    e->setBand(0, band(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, 80, 3));
    e->setBand(1, band(EQ_FILTER_TYPE_HIGH_PASS_BUTTERWORTH, 20, 2));
    check(e->hasRoom(1, 3) && !e->hasRoom(2, 2) && e->hasRoom(2, 1), "without PSRAM there are six further sections");
    e->setBand(2, band(EQ_FILTER_TYPE_HIGH_PASS_BUTTERWORTH, 20, 3));
    check(e->getBandParams(2).slope == 1, "a slope there is no room for becomes the next possible one", e->getBandParams(2).slope);
    e->setBand(0, band(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, 80, 0));
    check(e->hasRoom(2, 3) && e->hasRoom(9, 2), "a band gives back what it no longer needs");
    std::vector<float> x = music(2 * N, 3);
    e->process(x.data(), N);
    // A preset with its steep bands in other places
    uint8_t rec[BLOCK_RECORD_MAX];
    auto two = [&](int a, int b, int others) { for (int i = 0; i < MAX_EQ_BANDS; i++) e->setBand(i, band(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, 9000, 0)); for (int i : { a, b }) e->setBand(i, band(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, 9000, others)); };
    two(0, 1, 3);
    const size_t size = packBlock(*e, rec, sizeof(rec));
    two(2, 3, 3);
    e->process(x.data(), N);
    applyBlock(*e, rec, size);
    check(e->getBandParams(0).slope == 3 && e->getBandParams(1).slope == 3 && e->getBandParams(2).slope == 0, "without PSRAM: a preset whose steep bands are in other places has room");
    e->process(x.data(), N);
    for (float v : x) bad += !isfinite(v) || fabsf(v) > 2;
    check(!bad, "and plays", bad);
    delete e;
    g_heap.noPsram = false;

    DynamicEQ* d = make<DynamicEQ>(48000);
    d->getEqLow().setBand(0, band(EQ_FILTER_TYPE_LOW_PASS_BESSEL, 80, 2));
    check(!d->getEqLow().hasRoom(0, 1) && d->getEqLow().getBandParams(0).slope == 0 && d->getEqLow().getBandParams(0).type == EQ_FILTER_TYPE_LOW_PASS_BESSEL, "inside another effect: the type, with 12 dB");
    delete d;
}

// The step in the wave (2nd difference) when a band is changed while a tone plays. 0.5 is full scale to nothing at once
static double click(const EQFilterParams& a, const EQFilterParams& b, double hz, int form) {
    ParametricEQ* e = make<ParametricEQ>(96000, form);
    e->setBand(0, a);
    double moved = 0, x1 = 0, x2 = 0;
    float x[2 * N];
    for (int k = 0; k < 900; k++) {
        if (k >= 400 && k % 50 == 0) e->setBand(0, k % 100 ? a : b);
        for (int i = 0; i < N; i++) x[2 * i] = x[2 * i + 1] = (float)(0.5 * sin(2 * M_PI * fmod(hz * (k * N + i), 96000) / 96000));
        e->process(x, N);
        for (int i = 0; i < N; i++) { const double v = x[2 * i], d = fabs(v - 2 * x1 + x2); x2 = x1; x1 = v; if (k >= 400) moved = std::max(moved, d); }
    }
    delete e;
    return moved;
}
static void changes() {
    const int LP = EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, HP = EQ_FILTER_TYPE_HIGH_PASS_BUTTERWORTH;
    double low = 0, high = 0, plain = 0;
    for (int form : { FILTER_BIQUAD, FILTER_SVF }) for (double hz : { 40.0, 70.0 }) {
        plain = std::max(plain, click(band(EQ_FILTER_TYPE_LOW_PASS, 80, 0), band(EQ_FILTER_TYPE_LOW_PASS, 120, 0), hz, form));
        for (int s = 1; s < 4; s++) low = std::max(low, click(band(LP, 80, s - 1), band(LP, 80, s), hz, form));
        low = std::max(low, click(band(EQ_FILTER_TYPE_LOW_PASS, 80, 0), band(LP, 80, 3), hz, form));
        for (int s = 1; s < 4; s++) high = std::max(high, click(band(HP, 30, s - 1), band(HP, 30, s), hz, form));
    }
    printf("      a plain low-pass that goes from 80 to 120 Hz makes a step of %.2g\n", plain);
    check(low < 0.006, "another slope of a low-pass while a tone plays: no step", low);
    check(high < 0.006, "another slope of a high-pass while a tone plays: no step", high);
}

int main() {
    curves();
    leftRight();
    memory();
    changes();
    return fails ? 1 : 0;
}

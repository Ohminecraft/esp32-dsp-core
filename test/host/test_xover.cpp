// Crossover: every filter against its formula, that the bands add up to the level that went in, with two ways and with three, at
// every sample rate and in both forms of the filters, and that nothing clicks while it is set.
#include <Arduino.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <functional>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  xover: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }
static double dB(double x) { return 20 * log10(std::max(fabs(x), 1e-12)); }

typedef std::complex<double> cd;
enum { LO = XOVER_LOW, MI = XOVER_MID, HI = XOVER_HIGH };
static const int N = 256;
static const char* const NAME[XOVER_FILTERS] = { "lr12", "lr24", "lr48", "bw12", "bw18", "bw24", "bessel12", "bessel24" };
static SharedScratchpad pad;
static Crossover* make(int32_t rate, int ways, int form = FILTER_BIQUAD) {
    Crossover* m = new (calloc(1, sizeof(Crossover))) Crossover;
    m->init(rate, 2); m->setWays(ways); m->setFilterForm(form); m->reset(); m->enable();
    for (uint8_t b = 0; b < 3; b++) m->part(b)->setScratchpad(&pad);              // the pipeline does it in front of each step
    return m;
}
static void drop(Crossover* m) { m->~Crossover(); free(m); }

// ── The formulas: low-pass filters of the analog world, 1 = their frequency; a high-pass has 1/s ────────────
static cd butter(int order, cd s) {
    if (order == 2) return 1.0 / (s * s + sqrt(2.0) * s + 1.0);
    if (order == 3) return 1.0 / ((s + 1.0) * (s * s + s + 1.0));
    return 1.0 / ((s * s + 2 * sin(M_PI / 8) * s + 1.0) * (s * s + 2 * sin(3 * M_PI / 8) * s + 1.0));
}
static cd bessel(int order, cd s) { return order == 2 ? 3.0 / (s * s + 3.0 * s + 3.0) : 105.0 / (s * s * s * s + 10.0 * s * s * s + 45.0 * s * s + 105.0 * s + 105.0); }
/** The frequency where it is 3 dB down: the formula has 1 where the delay is 1. */
static double besselAt(int order) { double lo = 0.1, hi = 10; for (int i = 0; i < 100; i++) { const double m = (lo + hi) / 2; (abs(bessel(order, cd(0, m))) > sqrt(0.5) ? lo : hi) = m; } return lo; }
static cd lowPass(int filter, cd s) {
    switch (filter) {
        case XOVER_LR12: return 1.0 / ((s + 1.0) * (s + 1.0));
        case XOVER_LR24: return butter(2, s) * butter(2, s);
        case XOVER_LR48: return butter(4, s) * butter(4, s);
        case XOVER_BW12: return butter(2, s);
        case XOVER_BW18: return butter(3, s);
        case XOVER_BW24: return butter(4, s);
        case XOVER_BESSEL12: { static const double k = besselAt(2); return bessel(2, k * s); }
        default:             { static const double k = besselAt(4); return bessel(4, k * s); }
    }
}
static cd analog(double hz, double fc, int32_t rate) { return cd(0, tan(M_PI * hz / rate) / tan(M_PI * fc / rate)); }
static cd lowWant(int filter, double hz, double fc, int32_t rate)  { return lowPass(filter, analog(hz, fc, rate)); }
static cd highWant(int filter, double hz, double fc, int32_t rate) { return lowPass(filter, 1.0 / analog(hz, fc, rate)); }

/** What comes out of each band for a tone, as complex numbers; left channel, the right one has half of it. hz: a multiple of 10. */
static std::array<cd, 3> tone(Crossover& m, double hz, int32_t rate) {
    std::array<cd, 3> sum{};
    const long settle = rate / 4, n = rate / 10;                // whole periods
    m.reset();
    for (int b = 0; b < 3; b++) {
        float x[2 * N];
        for (long t = 0; t < settle + n; t += N) {
            for (int i = 0; i < N; i++) { x[2 * i] = (float)(0.5 * sin(2 * M_PI * hz * (t + i) / rate)); x[2 * i + 1] = 0.5f * x[2 * i]; }
            m.part((uint8_t)b)->process(x, N);
            for (int i = 0; i < N; i++) if (t + i >= settle && t + i < settle + n) sum[b] += (double)x[2 * i] * std::polar(1.0, -2 * M_PI * hz * (t + i) / rate);
        }
        sum[b] *= 4.0 / (double)n * cd(0, 1);
    }
    return sum;
}
static const double AT[] = { 0.25, 0.5, 0.8, 1.0, 1.25, 2.0, 4.0 };
static double ten(double hz) { return std::max(10.0, round(hz / 10) * 10); }

static void testFilters(int32_t rate, int form) {
    const char* f = form == FILTER_SVF ? "svf" : "biquad"; char name[140];
    double curve = 0, edge = 0;
    for (int kind = 0; kind < XOVER_FILTERS; kind++) for (int fc : { 80, 2500 }) {
        Crossover* m = make(rate, 2, form); m->setFilter(0, kind); m->setFreq(0, fc);
        double worst = 0;
        for (double r : AT) {
            const double hz = ten(fc * r); const auto out = tone(*m, hz, rate);
            const cd want[3] = { lowWant(kind, hz, fc, rate), 0, highWant(kind, hz, fc, rate) };
            for (int b : { LO, HI }) if (dB(abs(want[b])) > -60) worst = std::max(worst, abs(out[b] - want[b]) / abs(want[b]));       // level and phase
            if (r == 1.0) for (int b : { LO, HI }) edge = std::max(edge, fabs(dB(abs(out[b])) + (kind <= XOVER_LR48 ? 6.0206 : 3.0103)));
        }
        if (worst > 0.015) printf("      %s at %d Hz: %.4f\n", NAME[kind], fc, worst);
        curve = std::max(curve, worst); drop(m);
    }
    snprintf(name, sizeof(name), "%d Hz, %s: eight filters, level and phase of both sides, largest difference from the formula", (int)rate, f); check(curve < 0.015, name, curve);
    snprintf(name, sizeof(name), "%d Hz, %s: Linkwitz-Riley is 6 dB down at the frequency, the others 3, dB off", (int)rate, f);                check(edge < 0.05, name, edge);

    // Four edges with four filters and frequencies of their own
    const int kinds[4] = { XOVER_BW12, XOVER_LR24, XOVER_BESSEL24, XOVER_BW18 }, fc[4] = { 200, 260, 2400, 3100 };
    Crossover* m = make(rate, 3, form); m->setLink(0);
    for (int e = 0; e < 4; e++) { m->setFilter(e, kinds[e]); m->setFreq(e, fc[e]); }
    double worst = 0;
    for (double hz : { 100.0, 200.0, 260.0, 700.0, 2400.0, 3100.0, 6000.0 }) {
        const auto out = tone(*m, hz, rate);
        const cd want[3] = { lowWant(kinds[0], hz, fc[0], rate), highWant(kinds[1], hz, fc[1], rate) * lowWant(kinds[2], hz, fc[2], rate), highWant(kinds[3], hz, fc[3], rate) };
        for (int b = 0; b < 3; b++) if (dB(abs(want[b])) > -60) worst = std::max(worst, abs(out[b] - want[b]) / abs(want[b]));
    }
    drop(m);
    snprintf(name, sizeof(name), "%d Hz, %s: three ways, each edge with a filter and a frequency of its own", (int)rate, f); check(worst < 0.015, name, worst);
}

static void testSum(int32_t rate, int form) {
    const char* f = form == FILTER_SVF ? "svf" : "biquad"; char name[140];
    for (int ways : { 2, 3 }) {
        double worst = 0;
        for (int kind : { XOVER_LR12, XOVER_LR24, XOVER_LR48 }) for (const auto& fc : std::vector<std::array<int, 2>>{ { 80, 3000 }, { 250, 700 } }) {
            Crossover* m = make(rate, ways, form); m->setFilter(0, kind); m->setFilter(2, kind); m->setFreq(0, fc[0]); m->setFreq(2, fc[1]);
            if (kind == XOVER_LR12) m->setInvert(ways == 3 ? MI : HI, 1);          // 180 degrees between the two sides of a filter of 2nd order
            for (int at : fc) for (double r : AT) { const auto out = tone(*m, ten(at * r), rate); worst = std::max(worst, fabs(dB(abs(out[0] + out[1] + out[2])))); }
            drop(m);
        }
        // Another type at the lower point than at the upper one changes nothing
        { Crossover* m = make(rate, ways, form); m->setFilter(0, XOVER_LR48); m->setFreq(2, 1000); for (double r : AT) { const auto out = tone(*m, ten(1000 * r), rate); worst = std::max(worst, fabs(dB(abs(out[0] + out[1] + out[2])))); } drop(m); }
        snprintf(name, sizeof(name), "%d Hz, %s: %d ways with Linkwitz-Riley add up to the level that went in, dB off", (int)rate, f, ways); check(worst < (form == FILTER_SVF ? 0.02 : 0.08), name, worst);
    }
}

// ── While a tone plays ──────────────────────────────────────────────────────
struct Heard { double most = 0, step = 0, least = 9; };
static Heard listen(int band, int ways, double hz, std::function<void(Crossover&, int)> f, int from = 40) {
    float x[2 * N]; Crossover* m = make(48000, ways); Heard h; float last = 0; long t = 0;
    for (int k = 0; k < 400; k++) {
        if (k > 50) f(*m, k);
        for (int i = 0; i < N; i++, t++) x[2 * i] = x[2 * i + 1] = (float)(0.5 * sin(2 * M_PI * hz * t / 48000));
        m->part((uint8_t)band)->process(x, N);
        double peak = 0;
        for (int i = 0; i < N; i++) { peak = std::max(peak, (double)fabsf(x[2 * i])); if (k > from) h.step = std::max(h.step, (double)fabsf(x[2 * i] - last)); last = x[2 * i]; }
        if (k > from) { h.most = std::max(h.most, peak); h.least = std::min(h.least, peak); }
    }
    drop(m); return h;
}
static void testChanges() {
    typedef std::function<void(Crossover&, int)> Edit;
    const std::vector<Edit> edits = {
        [](Crossover& m, int k) { if (k % 25 == 0) { m.setFilter(0, k % 50 ? XOVER_LR48 : XOVER_BW12); m.setFilter(2, k % 50 ? XOVER_BESSEL24 : XOVER_LR12); } },
        [](Crossover& m, int k) { if (k % 25 == 0) m.setWays(k % 50 ? 3 : 2); },
        [](Crossover& m, int k) { if (k % 25 == 0) { m.setFreq(0, k % 50 ? 200 : 60); m.setFreq(2, k % 50 ? 900 : 4000); } },
        [](Crossover& m, int k) { if (k % 25 == 0) for (int b = 0; b < 3; b++) m.setInvert(b, k % 50 != 0); },
        [](Crossover& m, int k) { if (k % 25 == 0) for (int b = 0; b < 3; b++) m.setGain(b, k % 50 ? 0.0f : -24.0f); },
        [](Crossover& m, int k) { if (k % 25 == 0) { m.setLink(k % 50 != 0); m.setFreq(1, 500); m.setFreq(3, 700); } },
        [](Crossover& m, int k) { m.setFreq(0, k % 2 ? 300 : 40); m.setFilter(0, k % 3); m.setWays(k % 5 ? 3 : 2); m.setFilter(2, k % 7); },
    };
    Heard low, high;
    for (int band = 0; band < 3; band++) for (int ways : { 2, 3 }) for (const Edit& f : edits) {
        const Heard a = listen(band, ways, 50, f), b = listen(band, ways, 1000, f);
        low.step = std::max(low.step, a.step); low.most = std::max({ low.most, a.most, b.most }); high.step = std::max(high.step, b.step);
    }
    check(low.step < 0.009, "filters, ways, frequencies, polarity, gain and link while 50 Hz plays: largest step (0.0033 is the tone)", low.step);
    check(high.step < 0.073, "the same with 1 kHz (0.0654)", high.step);
    check(low.most < 0.60, "nothing swells: loudest sample of a tone of 0.5", low.most);
    Heard slide;
    for (int band : { LO, HI }) {
        const Heard h = listen(band, 2, 1000, [&](Crossover& m, int k) { m.setFreq(0, (int)((band == LO ? 4000 : 80) * pow(1.03, abs(k % 80 - 40)))); }, 60);
        slide.least = std::min(slide.least, h.least); slide.most = std::max(slide.most, h.most);
    }
    check(slide.least > 0.45 && slide.most < 0.55, "a point that is dragged does not interrupt the sound: lowest peak of a block", slide.least);
}

static void testSettings() {
    const auto level = [](Crossover& m, int band, double hz) { return dB(abs(tone(m, hz, 48000)[band])); };
    Crossover* m = make(48000, 3);
    check(m->getLink() == 1 && m->getFreq(0) == 80 && m->getFreq(2) == 3000 && m->getFilter(0) == XOVER_LR24 && m->getFilter(3) == XOVER_LR24, "factory: linked, 80 and 3000 Hz, LR 24 dB");
    m->setFreq(0, 200); m->setFreq(3, 2000); m->setFilter(1, XOVER_LR48); m->setFilter(2, XOVER_BW18);
    check(m->getFreq(0) == 200 && m->getFreq(1) == 200 && m->getFreq(2) == 2000 && m->getFreq(3) == 2000, "linked: both edges of a point have one frequency, whichever is set");
    check(m->getFilter(0) == XOVER_LR48 && m->getFilter(1) == XOVER_LR48 && m->getFilter(2) == XOVER_BW18 && m->getFilter(3) == XOVER_BW18, "linked: and one filter");
    m->setLink(0); m->setFreq(1, 300); m->setFilter(3, XOVER_LR12);
    check(m->getFreq(0) == 200 && m->getFreq(1) == 300 && m->getFilter(2) == XOVER_BW18 && m->getFilter(3) == XOVER_LR12, "not linked: each edge has its own");
    m->setLink(1);
    check(m->getFreq(1) == 200 && m->getFilter(3) == XOVER_BW18, "linked again: the lower band counts");
    drop(m);

    m = make(48000, 2);
    { const auto out = tone(*m, 1000, 48000); check(out[MI] == cd(0), "two ways: nothing at the middle output", abs(out[MI])); }
    m->setGain(LO, -6); m->setGain(HI, 12); m->setInvert(HI, 1);
    { const auto a = tone(*m, 20, 48000), b = tone(*m, 8000, 48000);
      check(fabs(dB(abs(a[LO])) + 6) < 0.1 && fabs(dB(abs(b[HI])) - 12) < 0.02, "gain of each band", dB(abs(b[HI]))); check(b[HI].real() < -3.5, "a band that is inverted", b[HI].real()); }
    drop(m);

    m = make(48000, 3);
    m->setFreq(0, 3); const int lo = m->getFreq(0); m->setFreq(2, 99999); const int hi = m->getFreq(3); m->setWays(7); m->setLink(5); m->setFilter(0, 99); m->setGain(0, 90); m->setGain(1, -90); m->setInvert(2, 9);
    check(lo == 20 && hi == 20000 && m->getWays() == 3 && m->getLink() == 1 && m->getFilter(0) == XOVER_FILTERS - 1 && m->getGain(0) == 24 && m->getGain(1) == -24 && m->getInvert(2) == 1, "values outside are limited", hi);
    m->setGain(0, NAN); m->setWays(0); m->setFreq(4, 50); m->setFilter(-1, 1); m->setGain(3, 1); m->setInvert(3, 1);
    check(m->getGain(0) == 24 && m->getWays() == 2, "no number, and edges and bands that do not exist, change nothing");
    drop(m);

    m = make(48000, 3); m->setFreq(0, 120); m->init(96000, 2);
    { const auto out = tone(*m, 120, 96000); check(m->getFreq(0) == 120 && fabs(dB(abs(out[LO])) + 6.02) < 0.05, "another sample rate: the same frequency", dB(abs(out[LO]))); }
    m->disable();
    bool all = true; for (int b = 0; b < 3; b++) { float x[2 * N]; for (float& v : x) v = 0.25f; m->part((uint8_t)b)->process(x, N); all = all && std::all_of(x, x + 2 * N, [](float v) { return v == 0.25f; }); }
    check(all, "switched off: every output passes everything");
    m->enable();
    check(m->part(3) != nullptr && level(*m, LO, 20) > -0.5, "on again");
    drop(m);

    // What was set before anything played is there from the first sample, and a reset leaves nothing behind
    m = make(48000, 3); m->setWays(2); m->setGain(HI, -12); m->setFreq(0, 2000);
    float x[2 * N], y[2 * N]; const auto run = [&](float* d) { for (int i = 0; i < 2 * N; i++) d[i] = (float)(0.3 * sin(i * 0.9)); m->part(HI)->process(d, N); };
    run(x); m->setFilter(0, XOVER_LR48); run(y); m->setFilter(0, XOVER_LR24); m->reset(); run(y);
    check(!memcmp(x, y, sizeof(x)), "after a reset the same as from the start");
    drop(m);
}

int main() {
    for (int32_t rate : { 44100, 48000, 96000 }) for (int form : { FILTER_BIQUAD, FILTER_SVF }) { testFilters(rate, form); testSum(rate, form); }
    testChanges();
    testSettings();
    printf("      %d bytes per block\n", (int)sizeof(Crossover));
    return fails ? 1 : 0;
}

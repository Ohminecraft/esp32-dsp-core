// Crossover: response against the formula of Linkwitz-Riley, and that a low-pass and a high-pass with the same frequency add up to
// the level that went in, at every sample rate and in both forms of the filters.
#include <Arduino.h>
#include <algorithm>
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

static const int N = 256;
static SharedScratchpad pad;
static Crossover* make(int32_t rate, int type, int slope, int hz, int form = FILTER_BIQUAD) {
    Crossover* m = new (calloc(1, sizeof(Crossover))) Crossover;
    m->init(rate, 2); m->setType(type); m->setSlope(slope); m->setFreq(hz); m->setFilterForm(form);
    m->setScratchpad(&pad); m->reset(); m->enable();
    return m;
}
static void drop(Crossover* m) { m->~Crossover(); free(m); }
/** What comes out for a tone, as a complex number; left channel, the right one has half of it. */
static std::complex<double> tone(Crossover& m, double hz, int32_t rate) {
    m.reset();
    const long settle = rate, n = rate;                         // whole periods of whole Hz
    std::complex<double> sum = 0; float x[2 * N];
    for (long t = 0; t < settle + n; t += N) {
        for (int i = 0; i < N; i++) { x[2 * i] = (float)(0.5 * sin(2 * M_PI * hz * (t + i) / rate)); x[2 * i + 1] = 0.5f * x[2 * i]; }
        m.process(x, N);
        for (int i = 0; i < N; i++) if (t + i >= settle && t + i < settle + n) sum += (double)x[2 * i] * std::polar(1.0, -2 * M_PI * hz * (t + i) / rate);
    }
    return sum * 4.0 / (double)n * std::complex<double>(0, 1);
}

int main() {
    for (int32_t rate : { 44100, 48000, 96000 }) for (int form : { FILTER_BIQUAD, FILTER_SVF }) {
        double curve = 0, sum = 0, at = 0;
        for (int slope : { 0, 1 }) for (int fc : { 80, 2500 }) {
            Crossover *lp = make(rate, 0, slope, fc, form), *hp = make(rate, 1, slope, fc, form);
            for (double r : { 0.25, 0.5, 0.8, 1.0, 1.25, 2.0, 4.0 }) {
                const double hz = std::max(1.0, round(fc * r)), w = tan(M_PI * hz / rate) / tan(M_PI * fc / rate), p = pow(w, slope ? 8 : 4);
                const auto l = tone(*lp, hz, rate), h = tone(*hp, hz, rate);
                const double wantL = dB(1 / (1 + p)), wantH = dB(p / (1 + p));
                if (wantL > -60) curve = std::max(curve, fabs(dB(abs(l)) - wantL));
                if (wantH > -60) curve = std::max(curve, fabs(dB(abs(h)) - wantH));
                sum = std::max(sum, fabs(dB(abs(l + h))));
                if (r == 1.0) at = std::max(at, fabs(dB(abs(l)) + 6.02));
            }
            drop(lp); drop(hp);
        }
        char name[120]; const char* f = form == FILTER_SVF ? "svf" : "biquad";
        snprintf(name, sizeof(name), "%d Hz, %s: 24 and 48 dB per octave, largest difference from the formula, dB", (int)rate, f); check(curve < 0.12, name, curve);
        snprintf(name, sizeof(name), "%d Hz, %s: low and high add up to the level that went in, dB", (int)rate, f);                check(sum < (form == FILTER_SVF ? 0.01 : 0.06), name, sum);      // rounding of the biquad at 80 Hz
        snprintf(name, sizeof(name), "%d Hz, %s: both 6 dB lower at the frequency, dB off", (int)rate, f);                          check(at < 0.02, name, at);
    }
    // While a tone plays: a new frequency, slope and type
    float x[2 * N];
    struct Heard { double most = 0, step = 0, least = 9; };
    const auto listen = [&](int type, double hz, std::function<void(Crossover&, int)> f) {
        Crossover* m = make(48000, type, 0, 80); Heard h; float last = 0; long t = 0;
        for (int k = 0; k < 400; k++) {
            if (k > 50) f(*m, k);
            for (int i = 0; i < N; i++, t++) x[2 * i] = x[2 * i + 1] = (float)(0.5 * sin(2 * M_PI * hz * t / 48000));
            m->process(x, N);
            double peak = 0;
            for (int i = 0; i < N; i++) { peak = std::max(peak, (double)fabsf(x[2 * i])); if (k > 40) h.step = std::max(h.step, (double)fabsf(x[2 * i] - last)); last = x[2 * i]; }
            if (k > 40) { h.most = std::max(h.most, peak); h.least = std::min(h.least, peak); }
        }
        drop(m); return h;
    };
    const auto slope = [](Crossover& m, int k) { if (k % 25 == 0) m.setSlope(k % 50 != 0); };
    const auto kind  = [](Crossover& m, int k) { if (k % 25 == 0) m.setType(k % 50 != 0); };
    const auto far   = [](Crossover& m, int k) { if (k % 25 == 0) m.setFreq(k % 50 ? 200 : 60); };
    const auto often = [](Crossover& m, int k) { m.setFreq(k % 2 ? 300 : 40); m.setSlope(k % 3 == 0); m.setType(k % 5 == 0); };
    Heard low, high;
    for (int type : { 0, 1 }) for (const auto& f : std::vector<std::function<void(Crossover&, int)>>{ slope, kind, far, often }) {
        const Heard a = listen(type, 50, f), b = listen(type, 1000, f);
        low.step = std::max(low.step, a.step); low.most = std::max({ low.most, a.most, b.most }); high.step = std::max(high.step, b.step);
    }
    check(low.step < 0.008, "slope, type or a far frequency while 50 Hz plays: largest step (0.0033 is the tone)", low.step);
    check(high.step < 0.072, "the same with 1 kHz (0.0654)", high.step);
    check(low.most < 0.56, "nothing swells: loudest sample of a tone of 0.5", low.most);
    const Heard slide = listen(1, 1000, [](Crossover& m, int k) { m.setFreq((int)(80 * pow(1.03, abs(k % 80 - 40)))); });
    check(slide.least > 0.45 && slide.most < 0.55, "a slider that is dragged does not interrupt the sound: lowest peak of a block", slide.least);
    Crossover* m = make(48000, 0, 0, 80);
    m->setFreq(3); const int lo = m->getFreq(); m->setFreq(99999); const int hi = m->getFreq(); m->setType(7); m->setSlope(-2);
    check(lo == 20 && hi == 20000 && m->getType() == 1 && m->getSlope() == 0, "values outside are limited", hi);
    m->setFreq(120); m->init(96000, 2); m->enable();
    check(m->getFreq() == 120 && fabs(dB(abs(tone(*m, 120, 96000))) + 6.02) < 0.02, "another sample rate: the same frequency", dB(abs(tone(*m, 120, 96000))));
    m->disable(); for (float& v : x) v = 0.25f; m->process(x, N);
    check(std::all_of(x, x + 2 * N, [](float v) { return v == 0.25f; }), "switched off: passes everything");
    drop(m);
    return fails ? 1 : 0;
}

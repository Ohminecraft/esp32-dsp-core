// Exciter: what its harmonics fold back to with and without oversampling, that nothing else changes, and switching it while it plays.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  exciter: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
typedef std::vector<float> Sound;

static Exciter* make(int32_t rate, bool over, int wet = 100) {
    Exciter* m = new (calloc(1, sizeof(Exciter))) Exciter;
    m->init(rate, 2); m->setWet(wet); m->setOversampling(over); m->reset(); m->enable();
    return m;
}
static void drop(Exciter* m) { m->~Exciter(); free(m); }
static float any(long i, int c) { return (float)(((i * 7919 + c * 104729) % 20011) / 20011.0 - 0.5); }
static Sound play(Exciter& m, long blocks, std::function<float(long, int)> f, std::function<void(long)> each = nullptr) {
    Sound y((size_t)blocks * 2 * N);
    for (size_t i = 0; i < y.size(); i++) y[i] = f((long)(i / 2), (int)(i & 1));
    for (long k = 0; k < blocks; k++) { if (each) each(k); m.process(&y[(size_t)k * 2 * N], N); }
    return y;
}
/** Level of a frequency (whole Hz) in the second second, dBFS */
static double level(const Sound& y, double hz, int32_t rate) {
    double re = 0, im = 0;
    for (long i = rate; i < 2 * rate; i++) { const double w = 2 * M_PI * fmod(hz * i, rate) / rate; re += y[(size_t)(2 * i)] * cos(w); im += y[(size_t)(2 * i)] * sin(w); }
    return 20 * log10(2 * hypot(re, im) / rate + 1e-12);
}
static Sound tone(Exciter& m, double hz, double db, int32_t rate) {
    const double a = pow(10, db / 20);
    return play(m, 2 * rate / N + 1, [=](long i, int) { return (float)(a * sin(2 * M_PI * fmod(hz * i, rate) / rate)); });
}

int main() {
    for (int32_t rate : { 44100, 48000 }) {
        double before = -200, after = -200, tones = 0;
        for (int hz : { 9000, 10000, 11000, 13000, 15000, 17000 }) {
            Exciter *off = make(rate, false), *on = make(rate, true);
            const Sound a = tone(*off, hz, -6, rate), b = tone(*on, hz, -6, rate);
            const int third = 3 * hz % rate, folded = third > rate / 2 ? rate - third : third;
            if (3 * hz > rate / 2 && folded <= 20000) { before = std::max(before, level(a, folded, rate)); after = std::max(after, level(b, folded, rate)); }
            tones = std::max(tones, fabs(level(a, hz, rate) - level(b, hz, rate)));
            drop(off); drop(on);
        }
        char name[120]; snprintf(name, sizeof(name), "%d Hz: a tone at -6 dBFS folds back to, dBFS", (int)rate);
        check(before > -45, name, before);
        snprintf(name, sizeof(name), "%d Hz: with oversampling at least 20 dB less", (int)rate);
        check(after < before - 20, name, after);
        snprintf(name, sizeof(name), "%d Hz: the tone itself stays as loud, dB", (int)rate);
        check(tones < 0.05, name, tones);

        Exciter *off = make(rate, false), *on = make(rate, true);
        const Sound a = tone(*off, 5000, -6, rate), b = tone(*on, 5000, -6, rate);
        snprintf(name, sizeof(name), "%d Hz: a harmonic below half the rate stays as loud, dB", (int)rate);
        check(level(a, 15000, rate) > -45 && fabs(level(a, 15000, rate) - level(b, 15000, rate)) < 0.1, name, level(b, 15000, rate) - level(a, 15000, rate));
        drop(off); drop(on);
    }
    {
        Exciter* m = make(48000, true, 0);
        const int late = m->latencySamples();
        const Sound y = play(*m, 20, any);
        int wrong = 0; for (size_t i = 0; i < y.size(); i++) { const long t = (long)(i / 2) - late; wrong += y[i] != (t < 0 ? 0.0f : any(t, (int)(i & 1))); }
        check(late == 11 && !wrong, "wet 0: the input, as late as it tells the graph", late);
        m->disable(); m->enable();
        const Sound z = play(*m, 1, [](long, int) { return 0.0f; });
        check(*std::max_element(z.begin(), z.end()) == 0.0f, "switched off and on: nothing old comes out");
        drop(m);
    }
    {
        Exciter *off = make(96000, false), *on = make(96000, true);
        const auto cut = [](Exciter* e) { e->setDry(60); };
        cut(off); cut(on);
        const Sound a = play(*off, 40, any), b = play(*on, 40, any);
        check(a == b && on->latencySamples() == 0 && on->getOversampling(), "96 kHz: it is not needed there, and changes nothing");
        on->init(48000, 2); on->enable();
        drop(off); drop(on);
    }
    // Switched to and fro while it plays: no step
    const auto bend = [](bool change) {
        Exciter* m = make(48000, false); double most = 0;
        const Sound y = play(*m, 200, [](long i, int) { return 0.5f * sinf((float)(2 * M_PI * 500 * (i % 48000) / 48000.0)); },
                             [&](long k) { if (change && k > 10 && k % 5 == 0) m->setOversampling(k % 10 == 0); });
        for (size_t i = 12 * 2 * N; i + 2 < y.size(); i++) most = std::max(most, (double)fabsf(y[i + 2] - y[i]));
        drop(m); return most;
    };
    const double still = bend(false), moved = bend(true);
    check(moved < 1.2 * still, "switched while it plays: largest step, against that of the tone", moved / still);
    {
        Exciter *a = make(48000, true), *b = make(48000, false);
        play(*b, 5, any); b->setOversampling(true); play(*b, 5, [](long, int) { return 0.0f; });
        a->reset(); b->reset();
        check(b->latencySamples() == 11 && play(*a, 10, any) == play(*b, 10, any), "after a change it is like one that always had it");
        drop(a); drop(b);
    }
    return fails ? 1 : 0;
}

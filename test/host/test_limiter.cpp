// Limiter: no sample above the ceiling whatever comes in, the peaks between the samples (measured with a much longer
// interpolation than its own), untouched sound below the ceiling, its delay, its release, both channels alike, changes while it
// plays, and that it recovers from bad samples.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  limiter: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }
static double dB(double x) { return 20 * log10(std::max(fabs(x), 1e-12)); }
static double lin(double db) { return pow(10, db / 20); }

static const int N = 256;
static SharedScratchpad pad;
typedef std::function<double(long, int)> Signal;
typedef std::vector<float> Sound;                       // stereo frames

static Limiter* make(int32_t rate, float ceiling = -1, float release = 100, float lookahead = 2) {
    Limiter* m = new (calloc(1, sizeof(Limiter))) Limiter;
    m->init(rate, 2);
    m->setCeiling(ceiling); m->setRelease(release); m->setLookahead(lookahead);
    m->setScratchpad(&pad);
    m->reset();
    m->enable();
    return m;
}
static void drop(Limiter* m) { m->~Limiter(); free(m); }
static Sound record(double seconds, int32_t rate, Signal s) {
    Sound x((size_t)(seconds * rate) / N * N * 2);
    for (size_t i = 0; i < x.size(); i++) x[i] = (float)s((long)(i / 2), (int)(i & 1));
    return x;
}
/** each(block) is called before every block. */
static Sound play(Limiter& m, Sound x, std::function<void(int)> each = nullptr) {
    for (size_t k = 0; k < x.size() / (2 * N); k++) {
        if (each) each((int)k);
        for (float* b : { pad.buf1, pad.buf2, pad.buf3 }) std::fill(b, b + DSP_FRAME_SAMPLES, 7.0f);          // of another effect
        m.process(&x[k * 2 * N], N);
    }
    return x;
}
static double loudest(const Sound& x, size_t from = 0) { double p = 0; for (size_t i = from; i < x.size(); i++) p = std::max(p, (double)fabsf(x[i])); return p; }
/** Peak between the samples: 16 points for each, 48 samples to both sides. */
static double truePeak(const Sound& x) {
    static std::vector<double> h[16];
    if (h[1].empty()) for (int p = 1; p < 16; p++) for (int k = -47; k <= 48; k++) {
        const double t = k - p / 16.0, w = cos(M_PI * t / 98);
        h[p].push_back(sin(M_PI * t) / (M_PI * t) * w * w);
    }
    double most = loudest(x);
    const long n = (long)x.size() / 2;
    for (int c = 0; c < 2; c++) for (long i = 47; i + 48 < n; i++) {
        double near = 0; for (int k = -2; k <= 3; k++) near = std::max(near, (double)fabsf(x[2 * (i + k) + c]));
        if (near < 0.5 * most) continue;                // nowhere near the peak
        for (int p = 1; p < 16; p++) { double y = 0; for (int k = -47; k <= 48; k++) y += x[2 * (i + k) + c] * h[p][k + 47]; most = std::max(most, fabs(y)); }
    }
    return most;
}

/** Music of a kind: tones up to `top` Hz that come and go, `db` above full scale. */
static Sound music(double seconds, int32_t rate, double top, double db, unsigned seed) {
    std::mt19937 g(seed); std::uniform_real_distribution<double> u(0, 1);
    struct Tone { double hz, phase, pan, start, fall; };
    std::vector<Tone> tones;
    for (int i = 0; i < 60; i++) tones.push_back({ 40 * pow(top / 40, u(g)), 2 * M_PI * u(g), u(g), u(g) * seconds, 5 + 60 * u(g) });
    Sound x = record(seconds, rate, [&](long i, int c) {
        const double t = (double)i / rate; double y = 0;
        for (const Tone& a : tones) if (t >= a.start) y += (c ? a.pan : 1 - a.pan) * exp(-a.fall * (t - a.start)) * std::min(1.0, (t - a.start) * 2000) * sin(2 * M_PI * a.hz * t + a.phase);
        return y;
    });
    const float f = (float)(lin(db) / loudest(x));
    for (float& v : x) v *= f;
    return x;
}

static void ceiling() {
    for (int32_t rate : { 44100, 48000, 96000 }) {
        double over = -99; int n = 0;
        for (float look : { 0.5f, 2.0f, 5.0f }) for (float c : { 0.0f, -1.0f, -12.0f }) for (float release : { 10.0f, 300.0f }) {
            std::mt19937 g(n + 1); std::normal_distribution<double> noise(0, 1); std::uniform_real_distribution<double> u(0, 1);
            const std::vector<Sound> all = {
                record(0.3, rate, [&](long i, int) { return i < 0.1 * rate ? 0.001 * noise(g) : 4 * noise(g); }),                              // a jump by 70 dB
                record(0.3, rate, [&](long, int) { return u(g) < 0.002 ? 8 * noise(g) : 0.05 * noise(g); }),                                 // clicks
                record(0.3, rate, [&](long i, int) { return (i / 37) % 2 ? 1.5 : -1.5; }),                                                   // a square
                record(0.3, rate, [&](long i, int ch) { return ch ? 0 : 3 * sin(2 * M_PI * 50 * i / rate) * (i % 5000 < 2500); }),            // bursts of bass, left only
                record(0.3, rate, [&](long i, int) { return i % 977 == 0 ? 100.0 : 0.0; }) };                                                // single samples, 40 dB over
            for (const Sound& x : all) { Limiter* m = make(rate, c, release, look); over = std::max(over, dB(loudest(play(*m, x))) - c); drop(m); n++; }
        }
        char name[100]; snprintf(name, sizeof(name), "%d Hz: %d sounds, no sample above the ceiling, dB", (int)rate, n);
        check(over < 1e-5 && over > -0.05, name, over);
    }
}

static void between() {
    // A quarter of the sample rate, sampled beside its peaks: every sample 3 dB below them
    for (int32_t rate : { 44100, 48000, 96000 }) {
        const Sound x = record(0.3, rate, [&](long i, int) { return 1.4 * sin(M_PI / 2 * i + M_PI / 4) * std::min(1.0, i / 500.0); });
        Limiter* m = make(rate);
        const Sound y = play(*m, x);
        char name[100]; snprintf(name, sizeof(name), "%d Hz: a tone whose samples miss the peaks by 3 dB: true peak, dB", (int)rate);
        const double t = dB(truePeak(y));
        check(t > -1.3 && t < -0.9, name, t);
        drop(m);
        double over = -99; int n = 0;
        for (unsigned seed = 1; seed <= 4; seed++) for (float look : { 0.5f, 2.0f }) {
            Limiter* l = make(rate, -1, 100, look);
            over = std::max(over, dB(truePeak(play(*l, music(0.4, rate, 16000, 9, seed)))) + 1); drop(l); n++;
        }
        snprintf(name, sizeof(name), "%d Hz: music up to 16 kHz, 9 dB too loud: true peak above the ceiling, dB", (int)rate);
        check(over < 0.4, name, over);
    }
}

static void quiet() {
    for (int32_t rate : { 44100, 48000, 96000 }) for (float look : { 0.5f, 2.0f, 5.0f }) {
        const Sound x = music(0.3, rate, 16000, -2.5, 9);
        Limiter* m = make(rate, -1, 100, look);
        const Sound y = play(*m, x);
        const int late = m->latencySamples(); int wrong = 0;
        for (size_t i = 0; i < x.size(); i++) wrong += y[i] != (i < 2u * late ? 0.0f : x[i - 2 * late]);
        char name[100]; snprintf(name, sizeof(name), "%d Hz, %g ms: below the ceiling the same samples, later by", (int)rate, look);
        check(!wrong && late >= look * rate / 1000 && late <= look * rate / 1000 + 12, name, late);
        check(m->getGainDb() == 0, "and the meter shows no reduction", m->getGainDb());
        drop(m);
    }
}

static void release() {
    // 12 dB too loud, then quiet: how long until the gain is back
    for (int32_t rate : { 48000, 96000 }) for (float ms : { 20.0f, 100.0f, 1000.0f }) {
        Limiter* m = make(rate, 0, ms);
        const long stop = rate / 2;
        const Sound y = play(*m, record(1.5 + 12 * ms / 1000, rate, [&](long i, int) { return i < stop ? 4.0 : 0.1; }));
        const auto at = [&](double t) { return y[2 * (stop + (long)(t * rate) + m->latencySamples() + rate / 500)] / 0.1; };     // it is held for a moment, 2 ms
        char name[100]; snprintf(name, sizeof(name), "%d Hz, release %g ms: gain after that time, 0.75 * (1 - 1/e) + 0.25", (int)rate, ms);
        check(fabs(at(ms / 1000) - 0.724) < 0.02, name, at(ms / 1000));
        check(y.back() == 0.1f, "and in the end exactly 1", y.back() / 0.1);
        drop(m);
    }
}

static void sound() {
    // Steady and 6 dB too loud: how much of what comes out is not the tone. In dB below it
    const auto dirt = [](double hz, float release, float look) {
        const int rate = 48000; Limiter* m = make(rate, 0, release, look);
        const Sound y = play(*m, record(2.1, rate, [&](long i, int) { return 2 * sin(2 * M_PI * hz * i / rate); }));
        double re = 0, im = 0, all = 0;
        for (long i = rate; i < 2 * rate; i++) { const double v = y[2 * i], a = 2 * M_PI * hz * i / rate; re += v * cos(a); im += v * sin(a); all += v * v; }
        const double tone = (re * re + im * im) * 2 / rate; drop(m);
        return 10 * log10((all - tone) / tone);
    };
    check(dirt(1000, 100, 2) < -60, "1 kHz, limited by 6 dB: distortion, dB", dirt(1000, 100, 2));
    check(dirt(100, 100, 2) < -35, "100 Hz: distortion, dB", dirt(100, 100, 2));
    check(dirt(40, 100, 2) < -28, "40 Hz: distortion, dB", dirt(40, 100, 2));
    check(dirt(40, 500, 2) < -40, "40 Hz with a release of 500 ms: distortion, dB", dirt(40, 500, 2));
    // Both channels get the same gain: the picture stays where it is
    Limiter* m = make(48000);
    const Sound x = music(0.5, 48000, 12000, 8, 3), y = play(*m, x);
    const int late = m->latencySamples(); double apart = 0;
    for (size_t i = late; i < x.size() / 2; i++) {
        const double l = x[2 * (i - late)], r = x[2 * (i - late) + 1];
        apart = std::max(apart, fabs(y[2 * i] * r - y[2 * i + 1] * l));
    }
    check(apart < 1e-6, "both channels get the same gain", apart); drop(m);
}

static void changes() {
    // Ceiling and release while it limits: no more bend than the tone has by itself
    const auto bend = [](std::function<void(Limiter&, int)> f) {
        Limiter* m = make(48000, -6); double most = 0;
        const Sound y = play(*m, record(1, 48000, [](long i, int) { return 1.2 * sin(2 * M_PI * 100 * i / 48000); }), [&](int k) { f(*m, k); });
        for (size_t i = 48000; i + 4 < y.size(); i += 2) most = std::max(most, (double)fabsf(y[i + 2] - 2 * y[i] + y[i - 2]));
        drop(m); return most;
    };
    const double still = bend([](Limiter&, int) {}), moved = bend([](Limiter& m, int k) { m.setCeiling(k % 8 < 4 ? -12 : 0); m.setRelease(k % 6 ? 10 : 500); });
    check(moved < 3 * still + 2e-3, "ceiling and release while it plays: largest bend", moved);

    Limiter* m = make(48000);
    Sound y = play(*m, record(0.5, 48000, [](long i, int c) { return i == 3000 ? (c ? NAN : INFINITY) : i == 5000 ? -INFINITY : 0.25; }));
    bool same = true; for (size_t i = y.size() - 2 * N; i < y.size(); i++) same &= y[i] == 0.25f;
    check(same, "NaN and Inf: it goes on as if nothing had been", y.back());
    y = play(*m, record(0.1, 48000, [](long, int) { return 0.0; }));
    check(loudest(y, y.size() / 2) == 0, "silence stays silence");
    y = play(*m, record(1, 48000, [](long, int) { return 2.0; }));
    check(fabs(m->getGainDb() + 7.02) < 0.05 && fabs(m->getLevelDb() - 6.02) < 0.2, "meter: 6 dB over, ceiling -1", m->getGainDb());
    m->disable(); m->enable();
    y = play(*m, record(0.1, 48000, [](long, int) { return 0.5; }));
    check(y[0] == 0 && y.back() == 0.5f, "switched off and on: starts from nothing", y.back());
    m->disable(); y = play(*m, record(0.1, 48000, [](long, int) { return 3.0; }));
    check(y[0] == 3 && y.back() == 3, "switched off: passes everything"); 
    m->setCeiling(5); m->setRelease(1); m->setLookahead(0); const float c = m->getCeiling(), r = m->getRelease(), l = m->getLookahead();
    m->setCeiling(-90); m->setRelease(1e6f); m->setLookahead(50);
    check(c == 0 && r == 10 && l == 0.5f && m->getCeiling() == -24 && m->getRelease() == 2000 && m->getLookahead() == 5, "values outside are limited", m->getCeiling());
    m->setCeiling(NAN); m->setRelease(NAN); m->setLookahead(NAN);
    check(m->getCeiling() == m->getCeiling() && m->getRelease() == m->getRelease() && m->getLookahead() == m->getLookahead(), "NaN is no value");
    m->setLookahead(5); m->init(96000, 2); check(m->getLookahead() == 5 && m->latencySamples() == 5 * 96 + 6, "another sample rate: the most delay there is", m->latencySamples());
    drop(m);
}

// The battery gets weak: every Limiter lowers its ceiling by as much of its own cut as setBattery() says
static void battery() {
    const auto loud = [](long i, int) { return 0.9 * sin(2 * M_PI * 1000 * i / 48000); };
    const auto top = [&](float cut, float part) {
        Limiter* m = make(48000); m->setBatteryCut(cut); Limiter::setBattery(part);
        const Sound y = play(*m, record(6, 48000, loud)); drop(m); Limiter::setBattery(0);
        return dB(loudest(y, y.size() - 48000));
    };
    check(fabs(top(12, 1) + 13) < 0.1, "empty battery: the ceiling is lower by the cut", top(12, 1));
    check(top(12, 0.5f) < -3.5 && top(12, 0.5f) > -8.5, "half of the way", top(12, 0.5f));
    check(fabs(top(12, 0) - dB(0.9)) < 0.1, "full battery: as set", top(12, 0));
    Limiter *a = make(48000), *b = make(48000); b->setBatteryCut(6); Limiter::setBattery(1);
    const Sound x = music(0.5, 48000, 12000, 8, 5), y = play(*a, x);
    Limiter::setBattery(0); const Sound z = play(*b, x);
    check(memcmp(y.data(), z.data(), y.size() * sizeof(float)) == 0, "without a cut, or with a full battery: bit by bit the same", 0);
    drop(a); drop(b);
    // It comes and goes without a click
    Limiter* m = make(48000, -6); m->setBatteryCut(12); double most = 0;
    const Sound q = play(*m, record(4, 48000, [](long i, int) { return 1.2 * sin(2 * M_PI * 100 * i / 48000); }), [](int k) { Limiter::setBattery(k / 100 & 1 ? 1 : 0); });
    for (size_t i = 48000; i + 4 < q.size(); i += 2) most = std::max(most, (double)fabsf(q[i + 2] - 2 * q[i] + q[i - 2]));
    check(most < 3e-3, "to and fro while it plays: largest bend", most);
    Limiter::setBattery(NAN); m->setBatteryCut(99); const float high = m->getBatteryCut(); m->setBatteryCut(NAN);
    check(high == 24 && m->getBatteryCut() == 0 && fabs(top(6, NAN) - dB(0.9)) < 0.1, "battery: values outside are limited, NaN is none", high);
    Limiter::setBattery(0); drop(m);
}

int main() {
    battery();
    ceiling();
    between();
    quiet();
    release();
    sound();
    changes();
    return fails ? 1 : 0;
}

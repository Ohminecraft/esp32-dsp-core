// Compander: the curve of level and gain (up to five points with knees), the two ways to measure the level, the times, and
// changes while it plays. That the settings of v20 sound as they did there is checked by test_pipeline.cpp.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include "effects/compander.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  compander: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
struct Rng {
    uint32_t s;
    float in(float a, float b) { s = s * 1664525u + 1013904223u; return a + (b - a) * (float)(s >> 8) / (float)(1 << 24); }
    int   pick(int n) { return (int)in(0, n - 0.001f); }
};
static double lin(double db) { return pow(10, db / 20); }
static double dB(double x)   { return 20 * log10(std::max(fabs(x), 1e-9)); }

static Compander* make(int32_t rate = 48000) { Compander* c = new (calloc(1, sizeof(Compander))) Compander; c->init(rate, 2); c->enable(); return c; }

/** `seconds` of a signal through c; f(i) is sample i of both channels. Returns the left output. */
template <class F> static std::vector<float> play(Compander& c, double seconds, int32_t rate, F f) {
    std::vector<float> out;
    float b[2 * N];
    for (int i = 0; i < seconds * rate; i += N) {
        for (int k = 0; k < N; k++) b[2 * k] = b[2 * k + 1] = (float)f(i + k);
        c.process(b, N);
        for (int k = 0; k < N; k++) out.push_back(b[2 * k]);
    }
    return out;
}

// ── The curve, written in another way: its slope added up from far below, over a knee it goes evenly from one to the other ──
struct Point { double level, gain, width; };
static double curve(std::vector<Point> p, double below, double above, double at) {
    std::sort(p.begin(), p.end(), [](const Point& a, const Point& b) { return a.level < b.level; });
    const int n = (int)p.size();
    std::vector<double> slope(n + 1), half(n);
    slope[0] = 1 / below - 1; slope[n] = 1 / above - 1;
    for (int i = 1; i < n; i++) slope[i] = (p[i].gain - p[i - 1].gain) / (p[i].level - p[i - 1].level);
    for (int i = 0; i < n; i++) {
        half[i] = p[i].width / 2;
        if (i) half[i] = std::min(half[i], (p[i].level - p[i - 1].level) / 2);
        if (i + 1 < n) half[i] = std::min(half[i], (p[i + 1].level - p[i].level) / 2);
    }
    const double from = p[0].level - 200, step = 1e-3;
    double g = p[0].gain - 200 * slope[0];
    for (double l = from + step / 2; l < at; l += step) {
        double s = slope[0];
        for (int i = 0; i < n; i++) s += (slope[i + 1] - slope[i]) * std::clamp((l - p[i].level + half[i]) / std::max(2 * half[i], 1e-9), 0.0, 1.0);
        g += s * step;
    }
    return std::clamp(g, -96.0, 36.0);
}

static void set(Compander& c, const std::vector<Point>& p, double below, double above) {
    for (int i = 0; i < COMP_KNEES; i++) c.setKnee(i, i < (int)p.size(), i < (int)p.size() ? p[i].level : -40, i < (int)p.size() ? p[i].gain : 0, i < (int)p.size() ? p[i].width : 0);
    c.setRatioBelow((int32_t)lround(below * 100)); c.setRatioAbove((int32_t)lround(above * 100));
}

static void curves() {
    // One by hand: gate below -60, 1:1 up to -30, 2:1 up to -10, limit above
    Compander* c = make();
    set(*c, { { -60, 0, 0 }, { -30, 0, 0 }, { -10, -10, 0 } }, 0.25, 100);
    const double by[][2] = { { -70, -30 }, { -60, 0 }, { -45, 0 }, { -30, 0 }, { -20, -5 }, { -10, -10 }, { 0, -19.9 } };
    double off = 0;
    for (auto& t : by) off = std::max(off, fabs(c->gainAt((float)t[0]) - t[1]));
    check(off < 1e-3, "gate, 1:1, 2:1 and limit", off);
    // A knee of 6 dB between 1:1 and 2:1 takes 6 / 8 * 1/2 at its middle
    set(*c, { { -20, 0, 6 } }, 1, 2);
    check(fabs(c->gainAt(-20) + 0.375) < 1e-4 && c->gainAt(-23) == 0 && fabs(c->gainAt(-17) + 1.5) < 1e-4, "knee: rounded between its ends only", c->gainAt(-20));

    // The same table is in test_schematic.mjs: the graph of the app calculates the curve by itself
    const double levels[] = { -85, -70, -54, -45, -28, -20, -17, -10, 0 };
    struct { std::vector<Point> points; double below, above, gains[9]; } app[] = {
        { { { -60, 0, 0 }, { -30, 0, 0 }, { -10, -10, 0 } }, 0.25, 100, { -75, -30, 0, 0, -1, -5, -6.5, -10, -19.9 } },
        { { { -20, 0, 6 } }, 1, 2, { 0, 0, 0, 0, 0, -0.375, -1.5, -5, -10 } },
        { { { -12, -6, 20 }, { -50, 8, 24 }, { -26, 3, 10 } }, 0.5, 20, { -27, -12, 2.3889, 5.7248, 3.2211, -0.8571, -2.8296, -8.1742, -17.4 } },
        { { { -70, -20, 12 }, { -55, 0, 24 }, { -20, 4, 8 }, { -6, -3, 24 } }, 0.1, 4, { -96, -31.5, -1.6025, 1.1429, 3.0857, 3.3857, 2.4616, -1.0804, -7.5089 } }
    };
    off = 0;
    for (auto& t : app) { set(*c, t.points, t.below, t.above); for (int i = 0; i < 9; i++) off = std::max(off, fabs(c->gainAt((float)levels[i]) - t.gains[i])); }
    check(off < 1e-3, "the curve that the app draws", off);

    Rng r{ 5 };
    double most = 0; int order = 0;
    for (int k = 0; k < 60; k++) {
        std::vector<Point> p;
        const int n = 1 + r.pick(5);
        for (int i = 0; i < n; i++) p.push_back({ -85 + 80.0 * (i + r.in(0.05f, 0.95f)) / n, r.in(-20, 12), r.pick(3) ? r.in(0, 24) : 0 });
        const double below = r.in(0.1f, 4), above = r.in(1, 20);
        set(*c, p, below, above);
        const double b = c->getRatioBelow(), a = c->getRatioAbove();
        std::vector<float> g;
        for (double l = -96; l <= 6; l += 0.7) { g.push_back(c->gainAt((float)l)); most = std::max(most, fabs(g.back() - curve(p, b, a, l))); }
        // The same points given in another order
        std::vector<Point> q(p.rbegin(), p.rend());
        set(*c, q, below, above);
        for (size_t i = 0; i < g.size(); i++) order += fabs(g[i] - c->gainAt((float)(-96 + 0.7 * i))) > 1e-3f;
    }
    check(most < 0.02, "random points, ratios and knees: largest difference in dB", most);
    check(!order, "the order of the points does not matter", order);

    // What the sound gets: a steady level, with both ways to measure it
    most = 0;
    for (int rms = 0; rms < 2; rms++) for (double l : { -72.0, -55.0, -31.0, -21.0, -12.0, -3.0 }) {
        Compander* s = make();
        const std::vector<Point> p = { { -60, -3, 4 }, { -30, 2, 8 }, { -10, -8, 2 } };
        set(*s, p, 0.5, 10);
        s->setRms(rms); s->setAttackTime(1); s->setReleaseTime(1); s->setAverageTime(1); s->setMakeup(4);
        const std::vector<float> y = play(*s, 0.1, 48000, [&](int) { return lin(l); });
        most = std::max(most, fabs(dB(y.back()) - l - 4 - curve(p, 0.5, 10, l)));
        most = std::max(most, fabs(s->getGainDb() - curve(p, 0.5, 10, l)));        // the meter: without the make-up gain
    }
    check(most < 0.12, "steady level, peak and RMS, with make-up gain: largest difference in dB", most);

    // Points on the same level, all off but the first, far too much of everything
    int bad = 0;
    for (int k = 0; k < 300; k++) {
        const float level = r.pick(2) ? -30.0f : r.in(-200, 100);
        for (int i = 0; i < COMP_KNEES; i++) c->setKnee(i, r.pick(2), r.pick(2) ? level : r.in(-90, 0), r.in(-90, 90), r.in(-10, 90));
        c->setRatioBelow(r.pick(2000)); c->setRatioAbove(r.pick(30000)); c->setMakeup(r.in(-99, 99));
        for (float l = -96; l < 20; l += 3) { const float g = c->gainAt(l); bad += !(g >= -96 && g <= 36); }
        const std::vector<float> y = play(*c, 0.006, 48000, [&](int i) { return i % 7 ? 0.3 : -1; });
        for (float v : y) bad += !(fabsf(v) <= 1.001 * lin(36));
    }
    check(!bad, "any settings: a finite gain of at most 36 dB", bad);
}

// ── Times ──
static void times() {
    double most = 0;
    for (int32_t rate : { 44100, 48000, 96000 }) for (double ms : { 5.0, 80.0 }) {
        // Average of the magnitude: of a tone with a peak of -20 dB it is -23.9, and a step has reached 63 % after the average time
        Compander* c = make(rate);
        c->setRms(true); c->setAverageTime((float)ms);
        const double w = 2 * M_PI * 997 / rate, a = lin(-20);
        play(*c, ms * 1e-3, rate, [&](int i) { return a * sin(w * i); });
        const double blocks = ceil(ms * 1e-3 * rate / N) * N / rate / (ms * 1e-3);
        most = std::max(most, fabs(dB(c->getEnvLinear()) - (-23.92 + 20 * log10(1 - exp(-blocks)))));
        play(*c, 12 * ms * 1e-3, rate, [&](int i) { return a * sin(w * i); });
        most = std::max(most, fabs(dB(c->getEnvLinear()) + 23.92));
    }
    check(most < 0.35, "RMS: level of a tone and average time, largest difference in dB", most);
    {
        Compander* c = make();
        c->setRms(true); c->setAverageTime(1);
        float b[2 * N];
        for (int k = 0; k < 10; k++) { for (int i = 0; i < N; i++) { b[2 * i] = 0.02f; b[2 * i + 1] = i & 1 ? 0.01f : -0.01f; } c->process(b, N); }
        check(fabs(c->getEnvLinear() - 0.015) < 1e-5, "RMS: the mean of both channels", c->getEnvLinear());
    }

    // The gain follows the curve with times of its own: 63 % of the way in dB
    most = 0;
    for (int32_t rate : { 44100, 96000 }) for (double ms : { 20.0, 150.0 }) {
        Compander* c = make(rate);
        set(*c, { { -40, 0, 0 } }, 1, 100);
        c->setAttackTime(0.01f); c->setReleaseTime(0.01f);
        c->setGainAttack((float)ms); c->setGainRelease((float)(ms * 2));
        play(*c, 0.05, rate, [&](int) { return lin(-60); });
        std::vector<float> y = play(*c, ms * 1e-3 * 10, rate, [&](int) { return lin(-20); });
        const double all = curve({ { -40, 0, 0 } }, 1, 100, -20);
        most = std::max(most, fabs((dB(y[(size_t)(ms * 1e-3 * rate)]) + 20) / all - (1 - exp(-1.0))));
        y = play(*c, ms * 1e-3 * 2.5, rate, [&](int) { return lin(-50); });
        most = std::max(most, fabs((dB(y[(size_t)(2 * ms * 1e-3 * rate)]) + 50) / all - exp(-1.0)));
    }
    check(most < 0.02, "gain attack and release: part of the way that is missing", most);

    // Between two values the gain goes in a straight line: no steps, however fast it moves
    most = 0;
    for (int rms = 0; rms < 2; rms++) for (double ms : { 0.0, 1.0, 20.0 }) {
        if (!rms && !ms) continue;                                      // as in v20, see test_pipeline.cpp
        Compander* c = make();
        set(*c, { { -40, 0, 0 } }, 1, 20);
        c->setRms(rms); c->setAttackTime(0.01f); c->setReleaseTime(0.01f); c->setAverageTime(ms > 0 ? 0.01f : 5.0f); c->setGainAttack((float)ms); c->setGainRelease((float)ms);
        play(*c, 0.2, 48000, [&](int) { return lin(-60); });
        const std::vector<float> y = play(*c, 0.2, 48000, [&](int) { return lin(-10); });
        double all = 0, step = 0;
        for (size_t i = 41; i < y.size(); i++) step = std::max(step, (double)fabsf(y[i] - y[i - 1]));
        for (size_t i = 48; i < y.size(); i += 8) all = std::max(all, (double)fabsf(y[i] - y[i - 8]));
        most = std::max(most, step / all);
    }
    check(most < 0.2, "the gain moves evenly: largest step from sample to sample, as part of the change in 8", most);

    // Short attack: a limiter with lookahead lets nothing through
    Compander* c = make(96000);
    set(*c, { { -20, 0, 0 } }, 1, 100);
    c->setAttackTime(0.05f); c->setReleaseTime(100); c->setLookahead(1);
    const std::vector<float> y = play(*c, 0.1, 96000, [&](int i) { return i < 2000 ? 0.0 : 0.9 * (i / 48 & 1 ? 1 : -1); });
    double peak = 0; for (float v : y) peak = std::max(peak, (double)fabsf(v));
    check(peak < lin(-18.5) && c->latencySamples() == 96, "limiter with 0.05 ms attack and 1 ms lookahead: peak in dB", dB(peak));
}

// ── Changes while it plays ──
static void live() {
    // The largest bend of a low tone between three samples: a click has a much larger one
    auto bend = [](const std::vector<float>& y) { double m = 0; for (size_t i = 2; i < y.size(); i++) m = std::max(m, (double)fabsf(y[i] - 2 * y[i - 1] + y[i - 2])); return m; };
    const double w = 2 * M_PI * 60 / 48000;
    auto tone = [&](int k) { return [=](int i) { return 0.5 * sin(w * (k * N * 8 + i)); }; };
    auto start = [&](int rms) { Compander* c = make(); set(*c, { { -30, 0, 0 } }, 1, 4); c->setRms(rms); c->setAttackTime(200); c->setReleaseTime(500); c->setAverageTime(300); play(*c, 2, 48000, tone(0)); return c; };
    double still = 0, most = 0;
    for (int rms = 0; rms < 2; rms++) {
        Compander* c = start(rms);
        std::vector<float> y;
        auto more = [&](std::vector<float> p) { y.insert(y.end(), p.begin(), p.end()); };
        int k = 0;
        for (; k < 6; k++) more(play(*c, 8.0 * N / 48000, 48000, tone(k)));
        still = std::max(still, bend(y)); y.clear();
        for (int e = 0; e < 40; e++, k++) {
            const float was = c->gainNow();
            switch (e % 8) {
                case 0: c->setThreshold(e % 16 ? -30 : -18);  break;
                case 1: c->setKnee(1, true, -12, -14, 4);     break;
                case 2: c->setRatioAbove(e % 16 < 8 ? 2000 : 150); break;
                case 3: c->setMakeup(e % 16 < 8 ? 6 : -3);    break;
                case 4: c->setKnee(1, false, -12, -14, 4);    break;
                case 5: c->setRms(!c->isRms());               break;
                case 6: c->setKnee(0, true, -30, -6, 12);     break;
                case 7: c->setRms(rms); c->setKnee(0, true, -30, 0, 0); break;
            }
            c->glideFrom(was);
            more(play(*c, 8.0 * N / 48000, 48000, tone(k)));
        }
        most = std::max(most, bend(y));
        // and it arrives where a new one with these settings is
        c->setMakeup(0); c->setRatioAbove(400); c->setThreshold(-30);
        const std::vector<float> a = play(*c, 4, 48000, tone(0)), b = play(*start(rms), 4, 48000, tone(0));
        double apart = 0; for (size_t i = a.size() - 4800; i < a.size(); i++) apart = std::max(apart, (double)fabsf(a[i] - b[i]));
        check(apart < 1e-4, rms ? "changed back, RMS: as before" : "changed back, peak: as before", apart);
    }
    check(still < 3e-5 && most < 1e-3, "no click when something is changed: largest bend of the tone", most);

    // Off, and what a new one is: v20
    Compander* c = make();
    const std::vector<float> y = play(*c, 0.5, 48000, tone(0));
    check(fabs(c->gainAt(-10) + 7.5) < 1e-4 && c->gainAt(-60) == 0 && !c->isRms(), "a new one: 4:1 above -20 dB", c->gainAt(-10));
}

int main() {
    curves();
    times();
    live();
    return fails ? 1 : 0;
}

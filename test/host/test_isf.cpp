// Level detection of the ISF: what it reads for signals that are not the same in both channels, and that it does not move to
// and fro between two presets when the level is close to a threshold.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include "effects/dsp_blocks.h"
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  isf: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
static SharedScratchpad pad;
typedef std::function<double(long, int)> Signal;
static double lin(double db) { return pow(10, db / 20); }

// ISF 1 with its factory curve: thresholds -96, -50, -35, -25, -15
static IndexSelectableFilter* make(int rate = 48000) {
    auto* f = static_cast<IndexSelectableFilter*>(createBlock(BLOCK_ISF, MODULE_ID_ISF_1, rate));
    f->setScratchpad(&pad);
    f->enable();
    return f;
}
struct Seen { int up = 0, down = 0; double between = 0; };
/** Plays it; counts the way of the preset index from second `from` on. */
static Seen play(IndexSelectableFilter& f, double seconds, int rate, Signal s, double from = 0) {
    static float x[2 * N];
    Seen seen; long blocks = 0; float last = -1, way = 0;
    for (long t = 0; t < seconds * rate; t += N) {
        for (int i = 0; i < N; i++) for (int c = 0; c < 2; c++) x[2 * i + c] = (float)s(t + i, c);
        f.process(x, N);
        if (t < from * rate) { last = f.getSlewIndex(); continue; }
        const float now = f.getSlewIndex();
        if (now > last && way <= 0) { seen.up++; way = 1; }
        if (now < last && way >= 0) { seen.down++; way = -1; }
        seen.between += now != floorf(now); blocks++; last = now;
    }
    seen.between = blocks ? 100 * seen.between / blocks : 0;
    return seen;
}
static double reads(Signal s, int rate = 48000) { auto* f = make(rate); play(*f, 4, rate, s); const double db = f->getCurrentLevelDb(); destroyBlock(f); return db; }

static void level() {
    const auto sine = [](double l, double r) { return [=](long i, int c) { return 0.1 * (c ? r : l) * sin(2 * M_PI * 200 * i / 48000); }; };
    const double both = reads(sine(1, 1));
    check(fabs(both + 23.01) < 0.1, "the same in both channels: RMS", both);
    check(fabs(reads(sine(1, -1)) - both) < 0.02, "one channel turned round: the same level", reads(sine(1, -1)) - both);
    check(fabs(reads(sine(1, 0)) - both + 3.01) < 0.02, "one channel only: 3 dB less", reads(sine(1, 0)) - both);
    check(fabs(reads(sine(0, 1)) - reads(sine(1, 0))) < 1e-6, "left and right count alike");
    std::mt19937 g(1); std::normal_distribution<double> d(0, 0.1); double last = 0;
    const double wide = reads([&](long, int) { return d(g); }), mono = reads([&](long, int c) { if (!c) last = d(g); return last; });
    check(fabs(wide - mono) < 0.3, "noise that differs in both channels against the same in both, dB", wide - mono);
}

static Signal steady(double db) { return [=](long i, int) { return sqrt(2) * lin(db) * sin(2 * M_PI * 1000 * i / 48000); }; }
static void thresholds() {
    auto* f = make();
    const auto at = [&](double db) { play(*f, 6, 48000, steady(db)); return f->getSlewIndex(); };
    check(at(-35.5) == 1 && at(-34.7) == 2, "upwards: at the threshold itself", f->getSlewIndex());
    check(at(-35.3) == 2 && at(-37.8) == 2, "downwards: not yet 2.8 dB below it", f->getSlewIndex());
    check(at(-38.2) == 1, "3.2 dB below it: the preset before", f->getSlewIndex());
    check(at(-10) == 4 && at(-60) == 0, "over several presets, up and down", f->getSlewIndex());
    // Set by hand: what is asked for, at once
    at(-34.7); f->setOverrideDb(-35.3f); play(*f, 3, 48000, steady(-34.7)); check(f->getSlewIndex() == 1, "override: exactly by the thresholds", f->getSlewIndex());
    f->setOverrideDb(IndexSelectableFilter::ISF_OVERRIDE_AUTO);
    // Without it, as before
    check(setHidden(*f, 0, 0) && at(-34.7) == 2 && at(-35.3) == 1, "hysteresis 0: down where it went up", f->getSlewIndex());
    destroyBlock(f);

    f = make(); at(-34.7); f->init(96000, 2); float v = 0;
    check(f->getSlewIndex() == 0 && getHidden(*f, 0, v) && v == 3, "a new sample rate: starts again and keeps the hysteresis", v);
    destroyBlock(f);
    f = make(); f->setNumPresets(5); play(*f, 5, 48000, steady(-10)); f->setNumPresets(2); play(*f, 3, 48000, steady(-10));
    check(f->getSlewIndex() == 1, "fewer presets while it plays: the last one there is", f->getSlewIndex());
    destroyBlock(f);
}

// Music with a beat, its level around a threshold: noise, louder for a moment twice a second
static void beat() {
    int most = 0; double between = 0;
    for (double db = -40; db < -20; db += 0.5) {
        auto* f = make();
        std::mt19937 g(3); std::normal_distribution<double> d(0, 1); double p = 0;
        const Seen s = play(*f, 25, 48000, [&](long i, int c) { if (!c) p = 0.99 * p + d(g); return p * 0.141 * lin(db) * (0.5 + 1.2 * exp(-fmod(i / 48000., 0.5) / 0.1)); }, 5);
        most = std::max(most, s.up + s.down); between = std::max(between, s.between);
        destroyBlock(f);
    }
    check(most <= 8, "a beat near a threshold: changes of direction in 20 s, at most", most);
    check(between < 20, "and percent of the time between two presets, at most", between);
}

int main() { level(); thresholds(); beat(); return fails ? 1 : 0; }

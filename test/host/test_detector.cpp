// The exact way to measure the level (adv.measure = exact) of the Compander and the DRC: a tone reads its peak and its RMS value,
// whatever its frequency and the times, the times are what they say, and nothing is heard when it is switched while music plays.
// That the classic way sounds as in v20 is checked by test_pipeline.cpp.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>
#include "effects/dsp_blocks.h"
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  detector: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
static SharedScratchpad g_pad;
static double lin(double db) { return pow(10, db / 20); }
static double dB(double x)   { return 20 * log10(std::max(fabs(x), 1e-9)); }
using Signal = std::function<void(int, float&, float&)>;
static Signal tone(double hz, double rate, double peak) { const double w = 2 * M_PI * hz / rate; return [=](int i, float& l, float& r) { l = r = (float)(peak * sin(w * i)); }; }

/** One of them, and the level that it works with, dB. That of the DRC is what its gain says: 100:1 from -80 dB on. */
struct Under {
    const char* name;
    DspModule*  m;
    int32_t     rate;
    std::vector<float> y;                       // what came out last, left
    int         band = 0;
    int         i = 0;                          // samples so far

    Under(const char* what, int32_t fs, bool exact, double attack, double release, int bands = 1) : name(what), rate(fs) {
        const bool comp = what[0] == 'c';
        m = createBlock(comp ? BLOCK_COMPANDER : BLOCK_DRC, 0x20, fs);
        m->setScratchpad(&g_pad);
        if (comp) { Compander& c = static_cast<Compander&>(*m); c.setAttackTime((float)attack); c.setReleaseTime((float)release); }
        else {
            DRC& d = static_cast<DRC&>(*m);
            d.setMode((DRCMode)(bands - 1)); d.setCrossoverType(DRC_CF_LR4); d.setCrossoverFreq(0, 300); d.setCrossoverFreq(1, 3000);
            for (int b = bands > 1; b <= (bands > 1 ? bands : 0); b++) { d.setAttackTime(b, (int)attack); d.setReleaseTime(b, (int)release); d.setThreshold(b, -80); d.setRatio(b, 10000); }
            band = bands > 1 ? 2 : 0;           // the middle one
        }
        if (exact && !setHidden(*m, comp ? 3 : 0, 1)) { printf("FAIL  detector: %s has no adv.measure\n", what); fails++; }
        m->enable(); m->reset();
    }
    ~Under() { destroyBlock(m); }
    bool   comp() const { return name[0] == 'c'; }
    double level() const {
        if (comp()) return dB(static_cast<Compander*>(m)->getEnvLinear());
        return -80 - static_cast<DRC*>(m)->getBandGainDb((uint8_t)band) / 0.99;
    }
    double play(double ms, const Signal& f) {
        float b[2 * N];
        y.clear();
        const int end = i + (int)lround(ms * 1e-3 * rate);
        while (i < end) {
            const int n = std::min(N, end - i);
            for (int k = 0; k < n; k++) f(i + k, b[2 * k], b[2 * k + 1]);
            m->process(b, n);
            for (int k = 0; k < n; k++) y.push_back(b[2 * k]);
            i += n;
        }
        return level();
    }
};

static void conversions() {
    double most = 0;
    for (double db = -139; db < 40; db += 0.0137) most = std::max(most, fabs(exact_linear_to_db((float)lin(db)) - 20 * log10((double)(float)lin(db))));
    check(most < 0.0005, "level to dB, largest error in dB", most);
    most = 0;
    for (double db = -139; db < 39.9; db += 0.0137) most = std::max(most, fabs(20 * log10((double)exact_db_to_gain((float)db)) - (double)(float)db));
    check(most < 0.0005, "dB to gain, largest error in dB", most);
    // From one value to the next it never goes back, not where the exponent changes either
    int back = 0;
    for (float x = 0.249f; x < 4.01f; x *= 1.00001f) back += exact_linear_to_db(x * 1.00001f) <= exact_linear_to_db(x);
    check(!back && exact_linear_to_db(1.0f) == 0.0f && exact_db_to_gain(0.0f) == 1.0f && exact_db_to_gain(-200) == 0 && exact_linear_to_db(NAN) == -140, "0 dB is 1, no steps", back);
}

static void peak() {
    static const double TIMES[][2] = { { 1, 50 }, { 10, 100 }, { 50, 200 }, { 200, 100 }, { 5, 1000 } };
    double worst[2][3] = {};                    // [exact][compander, DRC, DRC with three bands]
    const auto off = [](Under& u, double ms, const Signal& f) {         // at any time once it has settled
        u.play(ms, f);
        double most = 0; for (int k = 0; k < 80; k++) most = std::max(most, fabs(u.play(1.3, f) + 20));
        return most;
    };
    for (int exact = 0; exact < 2; exact++) for (auto& t : TIMES) for (int32_t rate : { 44100, 96000 }) {
        for (double hz : { 20.0, 31.0, 47.0, 60.0, 333.0, 997.0, 7001.0 }) {
            Under c("compander", rate, exact, t[0], t[1]), d("drc", rate, exact, t[0], t[1]);
            worst[exact][0] = std::max(worst[exact][0], off(c, 8 * t[0] + 100, tone(hz, rate, lin(-20))));
            worst[exact][1] = std::max(worst[exact][1], off(d, 8 * t[0] + 100, tone(hz, rate, lin(-20))));
        }
        Under m("drc", rate, exact, t[0], t[1], 3);         // 950 Hz: in the middle between 300 and 3000 Hz, both crossovers let it pass
        worst[exact][2] = std::max(worst[exact][2], off(m, 8 * t[0] + 200, tone(948.7, rate, lin(-20))));
    }
    check(worst[1][0] < 0.1, "compander: a tone from 20 Hz to 7 kHz reads its peak, dB off", worst[1][0]);
    check(worst[1][1] < 0.1, "drc: the same", worst[1][1]);
    check(worst[1][2] < 0.25, "drc: the same in a band", worst[1][2]);
    check(worst[0][0] > 5 && worst[0][1] > 5, "the classic one is off by as much as, dB", worst[0][0]);
}

static void times() {
    double up = 0, down = 0;
    for (const char* what : { "compander", "drc" }) for (int32_t rate : { 44100, 48000, 96000 }) for (double hz : { 200.0, 997.0, 5000.0 }) for (double ms : { 10.0, 80.0 }) {
        Under a(what, rate, true, ms, 200);     // 63 % of the peak after the attack time
        const double l = a.play(ms, tone(hz, rate, lin(-10)));
        up = std::max(up, fabs(l - (-10 + 20 * log10(1 - exp(-1)))));
        // 37 % after the release time, which begins when the peak has been held for 25 ms, or for the release time if that is shorter
        const double hold = std::min(ms, 25.0), third = -10 + 20 * log10(exp(-1));
        const Signal silence = [](int, float& l, float& r) { l = r = 0; };
        Under r(what, rate, true, 1, ms);
        r.play(100, tone(hz, rate, lin(-10)));
        const double held = r.play(hold - 1000 / hz, silence), q = r.play(ms + 1000 / hz, silence);
        down = std::max({ down, fabs(held + 10), fabs(q - third) });
    }
    check(up < 0.5, "attack: 63 % after its time, dB off", up);
    check(down < 1.3, "release: held, and 37 % after its time, dB off", down);        // the last peak is up to half a wave before the end
}

static void rms() {
    struct { const char* name; Signal f; double want; } S[] = {
        { "sine",                  tone(997, 48000, 0.5), 20 * log10(0.5 / sqrt(2)) },
        { "sine of 100 Hz",        tone(100, 48000, 0.5),  20 * log10(0.5 / sqrt(2)) },
        { "square",                [](int i, float& l, float& r) { l = r = i / 50 & 1 ? 0.25f : -0.25f; }, 20 * log10(0.25) },
        { "short pulses",          [](int i, float& l, float& r) { l = r = i % 100 < 4 ? 0.8f : 0.0f; }, 20 * log10(0.8 * sqrt(0.04)) },
        { "one channel",           [](int i, float& l, float& r) { l = (float)(0.5 * sin(0.13 * i)); r = 0; }, 20 * log10(0.5 / 2) },
        { "opposite channels",     [](int i, float& l, float& r) { l = (float)(0.5 * sin(0.13 * i)); r = -l; }, 20 * log10(0.5 / sqrt(2)) },
    };
    double most = 0, classic = 0;
    for (auto& s : S) for (double average : { 30.0, 300.0, 5000.0 }) for (int exact = 0; exact < 2; exact++) {
        Under c("compander", 48000, exact, 10, 100);
        static_cast<Compander*>(c.m)->setRms(true); static_cast<Compander*>(c.m)->setAverageTime((float)average);
        double off = 0;
        c.play(average * 12, s.f);
        for (int k = 0; k < 20; k++) off += fabs(c.play(3.7, s.f) - s.want) / 20;        // 100 Hz still moves it a little with 30 ms
        if (exact) most = std::max(most, off); else classic = std::max(classic, off);
    }
    check(most < 0.12, "compander, RMS: every form of wave reads its RMS value, dB off", most);
    check(classic > 2, "the classic one is off by as much as, dB", classic);
}

static void gains() {
    // What comes out is what the curve says for the peak, and the gain moves in straight lines
    Under c("compander", 48000, true, 5, 100);
    Compander& k = static_cast<Compander&>(*c.m);
    k.setThreshold(-30); k.setRatioAbove(400);
    c.play(300, tone(500, 48000, lin(-10)));
    double top = 0; for (float v : c.y) top = std::max(top, (double)fabsf(v));
    c.play(100, tone(500, 48000, lin(-10))); top = 0; for (float v : c.y) top = std::max(top, (double)fabsf(v));
    check(fabs(dB(top) - (-30 + 20 / 4.0)) < 0.05, "compander: 20 dB above the threshold with 4:1 is 5 above it", dB(top));

    double most = 0;
    for (const char* what : { "compander", "drc" }) for (int late = 0; late < 2; late++) {
        Under u(what, 48000, true, 1, 100);
        if (u.comp()) { Compander& p = static_cast<Compander&>(*u.m); p.setThreshold(-40); p.setRatioAbove(2000); p.setLookahead(late * 2.0f); }
        else static_cast<DRC*>(u.m)->setLookahead(0, late * 2.0f);
        u.play(50, [](int, float& l, float& r) { l = r = 1e-4f; });
        u.play(20, [](int, float& l, float& r) { l = r = 0.3f; });
        const std::vector<float>& y = u.y;
        double all = 0, step = 0;
        for (size_t i = 200; i < y.size(); i++) step = std::max(step, (double)fabsf(y[i] - y[i - 1]));
        for (size_t i = 200; i < y.size(); i++) all  = std::max(all, (double)fabsf(y[i] - y[i - 8]));
        most = std::max(most, step / all);
    }
    check(most < 0.2, "the gain moves evenly: largest step from sample to sample, as part of the change in 8", most);
}

// Switched to and fro while a low tone plays: a click bends it much more than it does by itself
static void live() {
    const auto bend = [](const std::vector<float>& y) { double m = 0; for (size_t i = 2; i < y.size(); i++) m = std::max(m, (double)fabsf(y[i] - 2 * y[i - 1] + y[i - 2])); return m; };
    for (int kind = 0; kind < 4; kind++) {      // compander: peak, RMS; drc: one band, three
        Under u(kind < 2 ? "compander" : "drc", 48000, false, 200, 500, kind == 3 ? 3 : 1);
        if (kind < 2) { Compander& c = static_cast<Compander&>(*u.m); c.setThreshold(-30); c.setRms(kind == 1); c.setAverageTime(300); }
        else for (int b = 0; b < 4; b++) { DRC& d = static_cast<DRC&>(*u.m); d.setThreshold(b, -30); d.setRatio(b, 400); }
        const Signal f = tone(60, 48000, 0.5);
        std::vector<float> all;
        const auto more = [&](double ms) { u.play(ms, f); all.insert(all.end(), u.y.begin(), u.y.end()); };
        u.play(3000, f); more(500);
        const double still = bend(all); all.clear();
        for (int n = 1; n < 24; n++) {
            Compander* c = kind < 2 ? static_cast<Compander*>(u.m) : nullptr;
            const float was = c ? c->gainNow() : 0.0f;
            setHidden(*u.m, c ? 3 : 0, (float)(n & 1));
            if (c) c->glideFrom(was);
            more(37 * (1 + n % 5));
        }
        static const char* NAMES[] = { "no click when it is switched: compander", "no click when it is switched: compander, RMS", "no click when it is switched: drc", "no click when it is switched: drc, three bands" };
        check(still < 4e-5 && bend(all) < 1e-3, NAMES[kind], bend(all));
    }
    // A pause between them: what the exact one had stored does not come back
    Under u("drc", 48000, true, 10, 100);
    u.play(300, tone(500, 48000, 0.9));
    setHidden(*u.m, 0, 0); u.play(2000, tone(500, 48000, 0.001));
    setHidden(*u.m, 0, 1);
    const double after = u.play(200, tone(500, 48000, 0.001));
    check(fabs(after + 60) < 0.1, "switched on again after quiet music: the level is that of now", after);
    // The peak that is held belongs to the state: reset() clears it
    u.play(50, tone(500, 48000, 0.9)); u.m->reset();
    const double fresh = u.play(100, tone(500, 48000, 0.001));
    check(fabs(fresh + 60) < 0.1, "reset() forgets the peak", fresh);
}

int main() {
    conversions();
    peak();
    times();
    rms();
    gains();
    live();
    return fails ? 1 : 0;
}

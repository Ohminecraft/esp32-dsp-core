// Bass Enhancer against its own design, calculated here from the formulas of the analogue filters: the two parts and their
// balance, how much the bass is raised at which level and strength, the second harmonic, both channels, the times, the ceiling,
// and changes while it plays.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  bassenh: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

typedef std::complex<double> Cx;
static const int N = 256;
static SharedScratchpad pad;
static double lin(double db) { return pow(10, db / 20); }
static double dB(double x)   { return 20 * log10(std::max(fabs(x), 1e-12)); }

struct Set { int strength, low, high, harmonics, xover, balance; };
static const Set FACTORY = { 50, 100, 100, 100, 200, 50 };
static void set(BassEnhancer& b, const Set& s) {
    b.setStrength(s.strength); b.setLowPass(s.low); b.setHighPass(s.high); b.setHarmonics(s.harmonics); b.setCrossover(s.xover); b.setBalance(s.balance);
}
static BassEnhancer* make(const Set& s, int32_t rate = 48000, uint8_t form = FILTER_BIQUAD) {
    BassEnhancer* b = new (calloc(1, sizeof(BassEnhancer))) BassEnhancer;
    b->setScratchpad(&pad);
    b->init(rate, 2);
    b->setFilterForm(form);
    set(*b, s);
    b->reset();
    b->enable();
    return b;
}

// ── The design ──
struct Design {
    Set s;
    double lo, hi;                              // corners in Hz of what is raised: its lower and its upper end
    explicit Design(const Set& s) : s(s), lo(8 + 0.79 * s.high), hi(8 + 1.03 * s.low) {}
    static Cx hp(double f, double f0) { const Cx p(0, f / f0); return p / (1.0 + p); }
    static Cx lp(double f, double f0) { return 1.0 / (1.0 + Cx(0, f / f0)); }
    // Crossover: Butterworth of 3rd order. Below it the sound comes out turned round
    Cx bass(double f) const { const Cx p(0, f / s.xover); return -1.0 / ((1.0 + p) * (1.0 + p + p * p)); }
    Cx rest(double f) const { const Cx p(0, f / s.xover); return p * p * p / ((1.0 + p) * (1.0 + p + p * p)); }
    /** High-pass of 2nd order that lets 1/8 through far below: at 0.35 of the corner nothing is left. */
    Cx dip(double f) const { const Cx p(0, f / lo); return (p * p + 0.125) / (p * p + p + 1.0); }
    Cx direct(double f) const { return hp(f, hi) * dip(f); }
    Cx after(double f) const { return lp(f, hi) * lp(f, hi) * dip(f); }     // what has been raised
    double toBass() const { return s.balance / 50.0; }
    double toRest() const { return 2 - toBass(); }

    /** What the bass is brought to one level with: 1 / sqrt(level) for something steady. It rises all the time and falls only while
     *  the sound is above that, so for a sine it stays a little higher, where the two are equal over a period. */
    double levelling(double level) const {
        double from = 1 / sqrt(level), to = 2 * from;
        for (int k = 0; k < 40; k++) {
            const double n = (from + to) / 2;
            double fall = 0, rise = 0;
            for (int i = 0; i < 500; i++) { const double over = level * sin(M_PI * (i + 0.5) / 500) * n * n - 1; if (over > 0) fall += 1.035 * lo * over; else rise += 236 / lo; }
            (fall > rise ? to : from) = n;
        }
        return std::min(from, lin(90 / 2.0));                  // the level at which raising ends
    }
    double raise(double level) const {
        const double x = lo / 115, reach = lin(0.635 * s.strength - 55.1) * x * exp(1 - x);
        return 5 * pow(1 + lo / hi, 2) * std::min(1.0, reach * levelling(level));
    }
    /** The output for a sine of amplitude a; loudest = level of the bass in the louder channel. */
    Cx first(double f, double a, double loudest) const {
        const Cx added = raise(loudest) * (1 - s.harmonics / 100.0) * hp(f, lo) * after(f);
        return a * (toRest() * rest(f) + toBass() * bass(f) * (direct(f) - added));
    }
    Cx first(double f, double a) const { return first(f, a, a * std::abs(bass(f))); }
    double second(double f, double a, double loudest) const {
        const double level = a * std::abs(bass(f)), even = levelling(level) * level * std::abs(hp(f, lo) * lp(f, lo / 2) * lp(f, lo / 2));
        return toBass() * raise(loudest) * s.harmonics / 100.0 * 43 * even * even / 2 * std::abs(hp(2 * f, lo) * after(2 * f));
    }
    double second(double f, double a) const { return second(f, a, a * std::abs(bass(f))); }
};

/** `seconds` of f(i, channel) through b; the output, interleaved. each(block) is called before every block. */
template <class F, class G> static std::vector<float> play(BassEnhancer& b, double seconds, int32_t rate, F f, G each) {
    std::vector<float> out;
    float x[2 * N];
    for (int i = 0, k = 0; i < seconds * rate; i += N, k++) {
        each(k);
        for (int j = 0; j < N; j++) for (int c = 0; c < 2; c++) x[2 * j + c] = (float)f(i + j, c);
        b.process(x, N);
        out.insert(out.end(), x, x + 2 * N);
    }
    return out;
}
template <class F> static std::vector<float> play(BassEnhancer& b, double seconds, int32_t rate, F f) { return play(b, seconds, rate, f, [](int) {}); }

/** Amplitude of a frequency in the last second of channel c (whole Hz: a second holds whole periods). */
static Cx part(const std::vector<float>& y, double hz, int32_t rate, int c = 0) {
    Cx s = 0;
    const size_t n = y.size() / 2, from = n - rate;
    for (size_t i = from; i < n; i++) s += (double)y[2 * i + c] * std::polar(1.0, -2 * M_PI * hz * (double)i / rate);
    return s * 2.0 / (double)rate;
}
static auto sine(double hz, double db, int32_t rate) { return [=](int i, int) { return lin(db) * sin(2 * M_PI * hz * i / rate); }; }

/** The two parts by themselves: too quiet to be raised (-100 dBFS). */
static void parts() {
    const double freqs[] = { 20, 45, 70, 100, 150, 200, 300, 500, 1000, 5000, 15000 };
    for (int32_t rate : { 44100, 48000, 96000 }) for (uint8_t form : { FILTER_BIQUAD, FILTER_SVF }) {
        double off = 0;
        for (int balance : { 0, 30, 50, 100 }) for (double f : freqs) {
            const Set s = { 100, 100, 60, 40, 200, balance };
            const double want = dB(std::abs(Design(s).first(f, 1)
                                            + Design(s).toBass() * Design(s).bass(f) * Design(s).raise(1) * 0.6 * Design::hp(f, Design(s).lo) * Design(s).after(f)));      // without what is raised
            BassEnhancer* b = make(s, rate, form);
            const double got = dB(std::abs(part(play(*b, 1.5, rate, sine(f, -100, rate)), f, rate)) / lin(-100));
            // The bilinear transform squeezes the top: compared below 0.1 fs, above it only that nothing is missing
            if (want > -50 && f < 0.1 * rate) off = std::max(off, fabs(got - want));
            else if (want > -1 && f >= 0.1 * rate) off = std::max(off, fabs(got - want));
        }
        char name[100];
        snprintf(name, sizeof(name), "%d Hz, %s: both parts and their balance, largest difference in dB", (int)rate, form == FILTER_SVF ? "SVF" : "biquad");
        check(off < 0.12, name, off);
    }
}

/** The bass that is raised: how much by which strength at which level, everywhere in its band. */
static void raised() {
    double off = 0, meter = 0; bool rises = true;
    for (int strength : { 0, 25, 50, 75, 100 }) {
        double last = -200;
        for (double l : { -60.0, -45.0, -30.0, -15.0, -4.0 }) {
            const Set s = { strength, 120, 60, 0, 200, 50 };
            const Design d(s);
            BassEnhancer* b = make(s);
            // Not above -4 dBFS at the output: there the ceiling begins
            const double want = dB(std::abs(d.first(80, lin(l)))), got = dB(std::abs(part(play(*b, 9, 48000, sine(80, l, 48000)), 80, 48000)));
            if (want < -4) off = std::max(off, fabs(got - want));
            rises = rises && got > last; last = got;
            const double mid = sqrt(d.lo * d.hi);
            const double more = dB(std::abs(1.0 - d.raise(lin(l) * std::abs(d.bass(80))) * Design::hp(mid, d.lo) * Design::lp(mid, d.hi) * Design::lp(mid, d.hi) / Design::hp(mid, d.hi)));
            meter = std::max({ meter, fabs(b->getBoostDb() - more), fabs(b->getLevelDb() - dB(lin(l) * std::abs(d.bass(80)))) });
        }
    }
    check(off < 0.35, "raised by strength and level: largest difference in dB", off);
    check(rises, "louder in, louder out");
    check(meter < 0.4, "meter: level and boost, largest difference in dB", meter);
    for (int32_t rate : { 44100, 96000 }) {
        off = 0;
        for (double f : { 30, 50, 80, 120, 200, 400 }) {
            const Set s = { 60, 100, 50, 0, 180, 50 };
            const double want = dB(std::abs(Design(s).first(f, lin(-30))));
            BassEnhancer* b = make(s, rate);
            off = std::max(off, fabs(dB(std::abs(part(play(*b, 7, rate, sine(f, -30, rate)), f, rate))) - want));
        }
        check(off < 0.4, rate == 96000 ? "its band at 96 kHz, dB" : "its band at 44.1 kHz, dB", off);
    }
}

/** Played at a very low volume: the bass gets as much as at -50 dBFS, where it is raised in full, down to where raising ends. */
static void quiet() {
    for (int content : { 0, 50, 100 }) {
        Set s = FACTORY; s.harmonics = content;
        double most = 0, full = 0, worst = 0;
        for (double l : { -50.0, -55.0, -60.0, -66.0, -72.0, -78.0, -84.0 }) {
            BassEnhancer* b = make(s);
            const auto y = play(*b, 4, 48000, sine(80, l, 48000));
            const double more = dB(std::hypot(std::abs(part(y, 80, 48000)), std::abs(part(y, 160, 48000))) / lin(l));
            if (l == -50) full = more;
            else if (fabs(more - full) > most) { most = fabs(more - full); worst = l; }
        }
        char name[100];
        snprintf(name, sizeof(name), "%d %% harmonics, -50 to -84 dBFS: %.1f dB, most apart at %.0f dBFS", content, full, worst);
        check(full > 6 && most < 0.3, name, most);
    }
}

static void harmonics() {
    double off = 0, mixed = 0, strange = 0, others = 0;
    for (double l : { -45.0, -20.0, -8.0 }) for (int content : { 100, 50 }) {
        Set s = FACTORY; s.harmonics = content;
        BassEnhancer* b = make(s);
        const auto y = play(*b, 8, 48000, sine(50, l, 48000));
        const double h1 = std::abs(part(y, 50, 48000)), h2 = std::abs(part(y, 100, 48000));
        off   = std::max(off, fabs(dB(h2 / Design(s).second(50, lin(l)))));
        mixed = std::max(mixed, fabs(dB(h1 / std::abs(Design(s).first(50, lin(l))))));
        for (int f = 0; f <= 1000; f += 25) if (f != 50 && f != 100) (f % 50 ? strange : others) = std::max(f % 50 ? strange : others, std::abs(part(y, f, 48000)) / lin(l));
    }
    check(off < 0.4, "the second harmonic: largest difference in dB", off);
    check(mixed < 0.4, "the more of it, the less of the note itself: largest difference in dB", mixed);
    check(dB(others) < -40, "nothing else in the output, no DC: dB re the bass", dB(others));
    check(dB(strange) < -70, "and nothing between its harmonics", dB(strange));
    Set none = FACTORY; none.harmonics = 0;
    BassEnhancer* b = make(none);
    check(dB(std::abs(part(play(*b, 6, 48000, sine(50, -20, 48000)), 100, 48000))) < -90, "0 %: none");

    // Every channel makes its own, from its own level. The louder one decides how much both are raised
    Set s = FACTORY; s.harmonics = 60;
    const Design d(s);
    b = make(s);
    const auto y = play(*b, 8, 48000, [](int i, int c) { return lin(c ? -42 : -20) * sin(2 * M_PI * 50 * i / 48000); });
    const double loudest = lin(-20) * std::abs(d.bass(50));
    off = std::max({ fabs(dB(std::abs(part(y, 100, 48000, 0)) / d.second(50, lin(-20), loudest))), fabs(dB(std::abs(part(y, 100, 48000, 1)) / d.second(50, lin(-42), loudest))),
                     fabs(dB(std::abs(part(y, 50, 48000, 1)) / std::abs(d.first(50, lin(-42), loudest)))) });
    check(off < 0.4, "two channels: raised alike, each with its own harmonics, dB", off);
}

static void times() {
    // Loud: it gives way at once. Quiet again: the levelling comes back in a straight line, 236 / corner in a second
    const Set s = { 50, 100, 60, 0, 150, 50 };
    const Design d(s);
    BassEnhancer* b = make(s);
    const double quiet = lin(-42), loud = lin(-6), reach = std::abs(d.bass(70));
    double down = 0, up = 0;
    auto shown = [&](double level) { const double mid = sqrt(d.lo * d.hi); return dB(std::abs(1.0 - 5 * pow(1 + d.lo / d.hi, 2) * level * Design::hp(mid, d.lo) * Design::lp(mid, d.hi) * Design::lp(mid, d.hi) / Design::hp(mid, d.hi))); };
    const double x = d.lo / 115, gain = lin(0.635 * 50 - 55.1) * x * exp(1 - x);
    const double from = d.levelling(loud * reach), to = 0.5 / gain;                    // half of the full boost
    play(*b, 14, 48000, [&](int i, int) { const double t = i / 48000.0; return (t > 6 && t < 7 ? loud : quiet) * sin(2 * M_PI * 70 * t); }, [&](int k) {
        const double t = k * N / 48000.0;
        if (!down && t > 6 && b->getBoostDb() < shown(gain * from) + 1) down = t - 6;
        if (!up && t > 7 && b->getBoostDb() > shown(0.5)) up = t - 7;
    });
    check(down > 0.005 && down < 0.12, "it gives way to loud bass within, s", down);
    check(fabs(up / ((to - from) * d.lo / 236) - 1) < 0.1, "and comes back slowly: part of the calculated time", up / ((to - from) * d.lo / 236));

    // Noise of a pause is not raised, and the first note after it comes in softly
    b = make(s);
    play(*b, 5, 48000, sine(70, -92, 48000));
    check(b->getBoostDb() < 0.01, "-92 dBFS: not raised, dB", b->getBoostDb());
    double at10 = 99, at200 = 0;
    play(*b, 0.4, 48000, sine(70, -42, 48000), [&](int k) { const double t = k * N / 48000.0; if (t < 0.01) at10 = b->getBoostDb(); if (t < 0.25) at200 = b->getBoostDb(); });
    const double full = shown(std::min(1.0, gain * d.levelling(quiet * reach)));
    check(at10 < 0.3 * full && at200 > 0.9 * full, "the first note: soft, then complete, dB after 10 ms", at10);
    play(*b, 6, 48000, sine(70, -200, 48000));
    check(b->getBoostDb() < 0.01, "silence: back to nothing", b->getBoostDb());

    // The volume is turned down from -30 to -72 dBFS: the harmonics come back, in a straight line up to a level of about -54 dBFS,
    // and from there on by the same part in every second
    b = make(FACTORY);
    const Design f(FACTORY);
    const double knee = 1930 / f.lo, n1 = f.levelling(lin(-30) * std::abs(f.bass(80))), n2 = f.levelling(lin(-72) * std::abs(f.bass(80)));
    const double wait = (knee - n1) * f.lo / 236 + log(n2 / knee) * 1930 / 236;
    auto down42 = [](int i, int) { return lin(i < 3 * 48000 ? -30 : -72) * sin(2 * M_PI * 80 * i / 48000); };
    const auto y = play(*b, 3 + wait + 2, 48000, down42);
    auto second = [&](double t) { const size_t to = 2 * (size_t)(t * 48000); return std::abs(part(std::vector<float>(y.begin(), y.begin() + to), 160, 48000)); };
    const double end = second(3 + wait + 2);
    check(fabs(dB(end / f.second(80, lin(-72)))) < 0.4, "turned down by 42 dB: the harmonics are back, dB", dB(end / f.second(80, lin(-72))));
    check(dB(second(3 + wait - 1) / end) < -1 && dB(second(3 + wait + 1) / end) > -0.5, "after the calculated time, s", wait);
}

static void limits() {
    double peak = 0;
    for (int harm : { 0, 50, 100 }) for (double f : { 31.0, 60.0, 97.0 }) { BassEnhancer* b = make({ 100, 120, 40, harm, 200, 50 }); for (float v : play(*b, 2, 48000, sine(f, -0.05, 48000))) peak = std::max(peak, (double)fabs(v)); }
    check(peak <= 1.0, "bass at full scale: never above it", peak);
    peak = 0;                       // the hardest case: out of silence
    { BassEnhancer* b = make({ 100, 120, 40, 50, 200, 50 }); for (float v : play(*b, 2, 48000, [](int i, int) { return i < 24000 ? 0 : 0.9 * sin(2 * M_PI * 50 * i / 48000); })) peak = std::max(peak, (double)fabs(v)); }
    check(peak <= 1.0, "out of silence: the same", peak);
    peak = 0;                       // and from very quiet to full scale, when it is levelled as much as it can be
    for (int harm : { 0, 50, 100 }) { BassEnhancer* b = make({ 100, 120, 40, harm, 200, 50 }); for (float v : play(*b, 5, 48000, [](int i, int) { return lin(i < 96000 ? -84 : -0.5) * sin(2 * M_PI * 50 * i / 48000); })) peak = std::max(peak, (double)fabs(v)); }
    check(peak <= 1.0, "from very quiet to full scale: the same", peak);
    peak = 0;                       // far above full scale, as a gain before it can make it
    { BassEnhancer* b = make({ 100, 120, 40, 50, 200, 50 }); for (float v : play(*b, 3, 48000, [](int i, int) { return 6 * sin(2 * M_PI * 50 * i / 48000); })) if (!(fabsf(v) < 7)) peak = 99; }
    check(!peak, "six times full scale: no more than that comes out", peak);

    BassEnhancer* b = make(FACTORY);
    b->setStrength(-5); b->setLowPass(7); b->setHighPass(100000); b->setHarmonics(5000); b->setCrossover(-1); b->setBalance(101);
    check(b->getStrength() == 0 && b->getLowPass() == 40 && b->getHighPass() == 200 && b->getHarmonics() == 100 && b->getCrossover() == 40 && b->getBalance() == 100, "values outside are limited");

    b = make({ 80, 120, 40, 50, 150, 50 });
    auto y = play(*b, 6, 48000, [](int i, int) { return i < 48000 ? 0.5 * sin(2 * M_PI * 50 * i / 48000) : 0.0; });
    double rest = 0; for (size_t i = y.size() - 48000; i < y.size(); i++) rest = std::max(rest, (double)fabs(y[i]));
    check(rest < 1e-9, "silence after music", rest);

    // Both sides are treated alike
    const Set s = { 80, 120, 40, 50, 150, 60 };
    b = make(s); BassEnhancer* m = make(s);
    auto two = [](int i, int c) { return 0.3 * sin(2 * M_PI * 50 * i / 48000 + c) + 0.1 * sin(2 * M_PI * (c ? 700 : 900) * i / 48000); };
    const auto a = play(*b, 1, 48000, two), o = play(*m, 1, 48000, [&](int i, int c) { return two(i, 1 - c); });
    double d = 0; for (size_t i = 0; i < a.size(); i += 2) d = std::max({ d, (double)fabs(a[i] - o[i + 1]), (double)fabs(a[i + 1] - o[i]) });
    check(d < 1e-5, "left and right exchanged: so is the output", d);
}

/** Largest bend of the output (second difference): a click has a large one. */
template <class G> static double bend(const Set& s, G each) {
    BassEnhancer* b = make(s);
    const auto y = play(*b, 3, 48000, sine(50, -30, 48000), [&](int k) { each(*b, k); });
    double most = 0;
    for (size_t i = 48000; i + 4 < y.size(); i += 2) most = std::max(most, (double)fabs(y[i + 4] - 2 * y[i + 2] + y[i]));
    return most;
}
static void changes() {
    // From one end to the other at once, with a sine of -30 dBFS that comes out at up to -15. A jump would bend it by up to 0.17
    // (the balance: from nothing to twice the bass)
    const Set s = { 70, 100, 60, 0, 150, 50 };
    const double still = bend(s, [](BassEnhancer&, int) {});
    double most = bend(s, [](BassEnhancer& b, int k) { if (k % 20 == 0) b.setStrength(k % 40 ? 100 : 0); });
    check(most < 4e-4, "strength while it plays: largest bend", most);
    most = bend(s, [](BassEnhancer& b, int k) { if (k % 20 == 0) b.setBalance(k % 40 ? 0 : 100); });
    check(most < 1e-3, "balance", most);
    most = bend(s, [](BassEnhancer& b, int k) { if (k % 20 == 0) b.setHarmonics(k % 40 ? 0 : 100); });
    check(most < 4e-4, "harmonics", most);
    most = bend(s, [](BassEnhancer& b, int k) { if (k % 20 == 0) b.setFilterForm(k % 40 ? FILTER_SVF : FILTER_BIQUAD); });
    check(most < 4e-4, "the form of the filters", most);
    check(still < 2e-5, "and without a change", still);
}

/**
 * A quiet bass, and out of nothing a loud one: how many dB the output goes above what it comes to after a second.
 * A little is the filters' own: they answer the edge of the note, too, and let the quiet one ring.
 */
static double beyond(int content, float lookahead, double before, double loud, double f, int32_t rate) {
    BassEnhancer* b = make({ 50, 100, 60, content, 200, 50 }, rate);
    b->setLookahead(lookahead);
    const int on = rate / N * N;
    const auto y = play(*b, 2.5, rate, [&](int i, int) { return lin(i < on ? before : loud) * sin(2 * M_PI * (i < on ? 70 : f) * (i - on) / rate); });
    double most = 0, rest = 0;
    for (size_t i = 2 * on; i < y.size(); i += 2) { most = std::max(most, (double)fabs(y[i])); if (i > y.size() - rate / 2) rest = std::max(rest, (double)fabs(y[i])); }
    free(b);
    return dB(most / rest);
}
static void sudden() {
    const double without = beyond(100, 0, -42, -12, 60, 48000);
    check(without > 10, "a loud note out of a quiet bass, no lookahead: goes too far, dB", without);
    for (int32_t rate : { 44100, 48000, 96000 }) for (float ms : { 2.0f, 5.0f }) {
        double most = -99;
        for (int content : { 0, 50, 100 }) for (double before : { -200.0, -60.0, -42.0, -30.0 }) for (double loud : { -20.0, -12.0 }) for (double f : { 45.0, 60.0, 90.0 })
            most = std::max(most, beyond(content, ms, before, loud, f, rate));
        char name[100];
        snprintf(name, sizeof(name), "%d Hz, %g ms of lookahead: the first note no louder than the next, dB", (int)rate, ms);
        check(most < 3, name, most);
    }

    // What is not raised only comes later, sample by sample the same
    const Set s = { 100, 100, 60, 40, 200, 60 };
    for (int32_t rate : { 44100, 96000 }) {
        BassEnhancer* now = make(s, rate); BassEnhancer* late = make(s, rate);
        late->setLookahead(3.3f);
        const int d = late->latencySamples();
        auto f = [&](int i, int c) { return lin(-100) * (sin(2 * M_PI * 60 * i / rate) + sin(2 * M_PI * (c ? 700 : 5000) * i / rate)); };
        const auto a = play(*now, 1, rate, f), b = play(*late, 1, rate, f);
        double most = 0;
        for (size_t i = 0; i < b.size(); i++) most = std::max(most, (double)fabs(b[i] - (i < 2 * (size_t)d ? 0 : a[i - 2 * d])));
        check(d == (int)lround(0.0033 * rate) && most == 0, "it is late by what it reports, and nothing else, samples", d);
    }

    // A steady bass comes to the same as without
    double off = 0;
    for (int corner : { 20, 60, 100, 200 }) for (int content : { 0, 100 }) for (double l : { -50.0, -30.0, -12.0 }) {
        const Set t = { 60, 150, corner, content, 200, 50 };
        BassEnhancer* a = make(t); BassEnhancer* b = make(t);
        b->setLookahead(5);
        const auto x = play(*a, 6, 48000, sine(60, l, 48000)), y = play(*b, 6, 48000, sine(60, l, 48000));
        for (int h : { 60, 120 }) if (std::abs(part(x, h, 48000)) > lin(l - 40)) off = std::max(off, fabs(dB(std::abs(part(y, h, 48000)) / std::abs(part(x, h, 48000)))));
    }
    check(off < 0.25, "a steady bass: as without lookahead, dB", off);

    BassEnhancer* b = make(FACTORY);
    check(b->getLookahead() == 0 && b->latencySamples() == 0, "lookahead: none at first");
    b->setLookahead(99); const float most = b->getLookahead();
    b->setLookahead(-1); check(most == 5 && b->getLookahead() == 0, "lookahead: values outside are limited", most);
    b->setLookahead(4); b->init(96000, 2);
    check(b->getLookahead() == 4 && b->latencySamples() == 384, "lookahead: kept at a new sample rate", b->latencySamples());
    double peak = 0;                // the ceiling holds with it, too
    for (int harm : { 0, 100 }) { b = make({ 100, 120, 40, harm, 200, 50 }); b->setLookahead(5); for (float v : play(*b, 5, 48000, [](int i, int) { return lin(i < 96000 ? -84 : -0.5) * sin(2 * M_PI * 50 * i / 48000); })) peak = std::max(peak, (double)fabs(v)); }
    check(peak <= 1.0, "from very quiet to full scale, with lookahead: never above it", peak);
}

int main() {
    parts();
    raised();
    quiet();
    harmonics();
    times();
    limits();
    changes();
    sudden();
    return fails ? 1 : 0;
}

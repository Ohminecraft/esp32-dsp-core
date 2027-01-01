// Leveler: brings music to one loudness. How exact it gets there, how fast, what a pause, a new piece and a quiet passage do, that the
// volume knob in front of it still works, and that nothing rises above full scale.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  leveler: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
static SharedScratchpad pad;
typedef std::vector<float> Sound;
typedef std::function<float(double, int)> Source;            // of the time in seconds and the channel

static Leveler* make(int32_t rate = 48000, uint8_t form = FILTER_BIQUAD) {
    Leveler* m = new (calloc(1, sizeof(Leveler))) Leveler;
    m->setScratchpad(&pad);
    m->setFilterForm(form);
    m->init(rate, 2);
    m->enable();
    return m;
}
static void drop(Leveler* m) { m->~Leveler(); free(m); }

static double g_t = 0;                                       // the music goes on from one play() to the next
static Sound play(Leveler& m, double seconds, const Source& f, int32_t rate = 48000, VolumeControl* knob = nullptr, const std::function<void(double)>& each = nullptr) {
    const long blocks = lround(seconds * rate / N);
    Sound y((size_t)blocks * 2 * N);
    for (long k = 0; k < blocks; k++) {
        float* b = &y[(size_t)k * 2 * N];
        for (int i = 0; i < N; i++, g_t += 1.0 / rate) for (int c = 0; c < 2; c++) b[2 * i + c] = f(g_t, c);
        if (knob) knob->process(b, N);
        m.process(b, N);
        if (each) each((double)(k + 1) * N / rate);
    }
    return y;
}
static Source tone(double hz, double db) { const double a = pow(10, db / 20); return [=](double t, int) { return (float)(a * sin(2 * M_PI * hz * t)); }; }
/** Level of a sine in both channels, dBFS of its peak: 1 kHz at that level reads the same in LUFS. */
static double level(const Sound& y, double last = 0.5, int32_t rate = 48000) {
    const size_t n = std::min(y.size(), (size_t)(2 * last * rate)); double p = 0;
    for (size_t i = y.size() - n; i < y.size(); i++) p += (double)y[i] * y[i];
    return 10 * log10(2 * p / (double)n + 1e-20);
}
static double peakOf(const Sound& y) { double p = 0; for (float v : y) p = std::max(p, (double)fabsf(v)); return p; }

static void exact() {
    double worst = 0;
    for (int32_t rate : { 44100, 48000, 96000 }) for (uint8_t form : { FILTER_BIQUAD, FILTER_SVF }) for (double db : { -28., -20., -9. }) {
        Leveler* m = make(rate, form);
        m->setTarget(-20); m->setMaxBoost(20); m->setMaxCut(24); m->setTime(2);
        const Sound y = play(*m, 8, tone(1000, db), rate);
        worst = std::max(worst, fabs(level(y, 0.5, rate) + 20));
        worst = std::max(worst, fabs(m->getLevel() - db));
        worst = std::max(worst, fabs(m->getGainDb() + 20 + db));
        drop(m);
    }
    check(worst < 0.05, "music at -28, -20 and -9 LUFS comes out at -20, all rates and filter forms: largest error, dB", worst);

    Leveler* m = make();
    m->setTarget(-20); m->setMaxBoost(5); m->setMaxCut(7);
    Sound y = play(*m, 6, tone(1000, -40));
    check(fabs(level(y) + 35) < 0.02, "not raised by more than allowed", level(y));
    m->reset(); y = play(*m, 6, tone(1000, -3));
    check(fabs(level(y) + 10) < 0.02, "not lowered by more than allowed", level(y));
    m->setMaxBoost(0); m->setMaxCut(0); m->reset();
    int wrong = 0; const double from = g_t; y = play(*m, 3, tone(700, -30)); g_t = from;
    Leveler* off = make(); off->disable(); const Sound x = play(*off, 3, tone(700, -30));
    for (size_t i = 0; i < y.size(); i++) wrong += x[i] != y[i];
    check(!wrong, "neither raised nor lowered: the samples are untouched", wrong);
    drop(off); drop(m);
}

static void time() {
    // Another piece without a pause, 10 dB louder: most of it is gone within three seconds
    Leveler* m = make();
    m->setTarget(-20); m->setMaxBoost(20); m->setMaxCut(24); m->setTime(15);
    play(*m, 40, tone(1000, -24));
    Sound y = play(*m, 3.5, tone(1000, -14));
    check(level(y) < -15.5 && level(y) > -19, "10 dB louder: after 3.5 s at most 4.5 dB too loud", level(y));
    y = play(*m, 40, tone(1000, -14));
    check(fabs(level(y) + 20) < 0.6, "and later at the target", level(y));

    // A quiet passage is music: it stays quiet
    const double before = m->getGainDb();
    play(*m, 6, tone(1000, -26));
    check(m->getGainDb() - before > 0 && m->getGainDb() - before < 2, "a quiet passage of 6 s is raised by less than 2 dB", m->getGainDb() - before);
    y = play(*m, 90, tone(1000, -26));
    check(fabs(level(y) + 20) < 0.3, "but music that stays quiet gets there", level(y));

    // A pause: nothing moves. Then another piece, 12 dB louder or quieter: it counts at once
    const double held = m->getGainDb();
    y = play(*m, 30, [](double, int) { return 0.0f; });
    check(fabs(m->getGainDb() - held) < 0.03 && peakOf(Sound(y.end() - 48000, y.end())) < 1e-9, "a pause: the gain stands still, silence stays silence", m->getGainDb() - held);
    const double still = m->getGainDb(); y = play(*m, 30, tone(1000, -70));
    check(m->getGainDb() == still, "noise below the gate does not count", m->getGainDb() - still);
    y = play(*m, 4, tone(1000, -14));
    check(fabs(level(y) + 20) < 1, "a louder piece after a pause: there after 4 s", level(y));
    play(*m, 3, tone(1000, -90));
    const double loud = m->getGainDb(); play(*m, 2.8, tone(1000, -26));
    check(m->getGainDb() == loud, "a quieter piece after a pause: 3 s of it are heard before it is raised", m->getGainDb() - loud);
    y = play(*m, 5, tone(1000, -26));
    check(fabs(level(y) + 20) < 0.3, "... and there after 8 s", level(y));
    drop(m);

    // The first music there is
    m = make(); m->setTarget(-20); m->setMaxCut(24); y = play(*m, 2, tone(1000, -8));
    check(fabs(level(y, 0.2) + 20) < 0.3, "the first music, 12 dB too loud: right after 2 s", level(y, 0.2));
    // Another sample rate: the gain is kept
    const double was = m->getGainDb(); m->init(96000, 2);
    check(m->getGainDb() == (float)was, "a new sample rate does not begin again", m->getGainDb() - was);
    m->reset(); check(m->getGainDb() == 0 && m->getLevel() < -90, "a reset does", m->getGainDb());
    drop(m);
}

// The volume of the device is the first block of every graph. What the Leveler measures is the music, not the knob
static void volume() {
    VolumeControl* knob = new (calloc(1, sizeof(VolumeControl))) VolumeControl; knob->init(48000, 2); knob->enable(); knob->setMuteGain(1e-5f);
    Leveler* m = make(); m->setTarget(-20); m->setMaxBoost(20); m->setMaxCut(24); m->setTime(5); m->followVolume(knob);
    play(*m, 10, tone(1000, -12), 48000, knob);
    const double before = m->getGainDb(); double most = 0;
    for (int db : { -30, -60, 0, -90, 0, 6, -10 }) {
        knob->setGainDb((int16_t)(db * 256));
        const Sound y = play(*m, 4, tone(1000, -12), 48000, knob, [&](double) { most = std::max(most, fabs(m->getGainDb() - before)); });
        most = std::max(most, fabs(level(y) - (-20 + db)));
    }
    check(most < 0.3, "the volume knob works as without it: largest difference, dB", most);
    knob->setMute(true); play(*m, 3, tone(1000, -12), 48000, knob); knob->setMute(false);
    Sound y = play(*m, 1, tone(1000, -12), 48000, knob);
    check(fabs(m->getGainDb() - before) < 0.3 && fabs(m->getLevel() + 12) < 0.3, "Silent and back: nothing has changed", m->getGainDb() - before);
    knob->setInvert(true); y = play(*m, 2, tone(1000, -12), 48000, knob);
    check(fabs(m->getGainDb() - before) < 0.3, "inverted: the same", m->getGainDb() - before);

    // Without the knob in front of it, as in a branch of the second input, what comes in counts
    m->followVolume(nullptr); knob->setGainDb(-10 * 256); y = play(*m, 40, tone(1000, -12), 48000, knob);
    check(fabs(level(y) + 20) < 0.3, "not behind the volume: what comes in counts", level(y));
    drop(m); free(knob);
}

static void clean() {
    // Quiet music with high peaks: raised only as far as there is room
    const Source peaks = [](double t, int) { const double beat = fmod(t, 0.5); return (float)(0.02 * sin(2 * M_PI * 400 * t) + (t > 8 ? 0.93 * exp(-beat * 60) * sin(2 * M_PI * 90 * beat) : 0)); };
    Leveler* m = make(); m->setTarget(-14); m->setMaxBoost(20);
    g_t = 0; Sound y = play(*m, 16, peaks);
    const double at8 = level(Sound(y.begin(), y.begin() + 8 * 96000));
    check(at8 > -22, "quiet music is raised", at8);
    check(peakOf(y) <= 0.9951 && peakOf(Sound(y.begin() + 9 * 96000, y.end())) > 0.7, "high peaks come later: nothing above full scale", peakOf(y));
    check(m->getGainDb() >= 0 && m->getGainDb() < 6, "the gain keeps the room that the peaks need", m->getGainDb());
    // What is already too loud is not made louder, and not cut either when it is not allowed to
    m->reset(); m->setMaxCut(0); m->setTarget(-8); y = play(*m, 3, [](double t, int) { return (float)(1.5 * sin(2 * M_PI * 50 * t)); });
    check(peakOf(y) <= 1.5001, "above full scale already: left as it is", peakOf(y));
    drop(m);

    // Gain changes are glides: a low tone bends no more than its own level asks for
    m = make(); m->setTarget(-20); m->setMaxCut(24); m->setMaxBoost(20);
    y = play(*m, 6, tone(50, -6));
    double most = 0, own = 0.5012 * pow(2 * M_PI * 50 / 48000, 2);
    for (size_t i = 0; i + 4 < y.size(); i += 2) most = std::max(most, fabs(y[i + 4] - 2.0 * y[i + 2] + y[i]));
    check(most < 1.5 * own, "no click while the gain moves: largest bend against that of the tone", most / own);

    m->setTarget(NAN); m->setMaxBoost(NAN); m->setMaxCut(NAN); m->setTime(NAN);
    check(m->getTarget() == -40 && m->getMaxBoost() == 0 && m->getMaxCut() == 0 && m->getTime() == 1, "NaN is not taken over", m->getTarget());
    m->setTarget(99); m->setMaxBoost(99); m->setMaxCut(99); m->setTime(99);
    check(m->getTarget() == -8 && m->getMaxBoost() == 20 && m->getMaxCut() == 24 && m->getTime() == 60, "values outside are limited", m->getTarget());
    m->reset(); m->setTarget(-20); m->setTime(5);
    play(*m, 0.5, [](double, int) { return (float)NAN; }); m->reset(); y = play(*m, 6, tone(1000, -10));
    check(fabs(level(y) + 20) < 0.3, "after NaN and a reset it works", level(y));
    drop(m);
}

int main() { exact(); time(); volume(); clean(); return fails ? 1 : 0; }

// Loudness: the meter against ITU-R BS.1770 and the test cases of EBU Tech 3341, the curve against ISO 226:2003, and what is heard
// when the level changes.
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
static void check(bool ok, const char* name, double value = 0) { printf("%s  loudness: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
static SharedScratchpad pad;
typedef std::vector<float> Sound;

static Loudness* make(int32_t rate, uint8_t form = FILTER_BIQUAD) {
    Loudness* m = new (calloc(1, sizeof(Loudness))) Loudness;
    m->setScratchpad(&pad);
    m->setFilterForm(form);
    m->init(rate, 2);
    m->enable();
    return m;
}
static void drop(Loudness* m) { m->~Loudness(); free(m); }

static Sound play(Loudness& m, double seconds, int32_t rate, std::function<float(long, int)> f, std::function<void(long)> each = nullptr) {
    const long blocks = lround(seconds * rate / N);
    Sound y((size_t)blocks * 2 * N);
    for (size_t i = 0; i < y.size(); i++) y[i] = f((long)(i / 2), (int)(i & 1));
    for (long k = 0; k < blocks; k++) { if (each) each(k); m.process(&y[(size_t)k * 2 * N], N); }
    return y;
}
static std::function<float(long, int)> tone(double hz, double db, int32_t rate, bool right = true) {
    const double a = pow(10, db / 20), w = 2 * M_PI * hz / rate;
    return [=](long i, int c) { return c && !right ? 0.0f : (float)(a * sin(w * (double)i)); };
}
/** Level of one frequency in the last second, left channel */
static double level(const Sound& y, double hz, int32_t rate) {
    const long total = (long)y.size() / 2;
    std::complex<double> s = 0; double p = 0;
    for (long i = total - rate; i < total; i++) {
        const double win = 1 - cos(2 * M_PI * (double)(i - total + rate) / rate);
        s += win * y[(size_t)(2 * i)] * std::polar(1.0, -2 * M_PI * hz * (double)i / rate); p += win;
    }
    return 20 * log10(2 * std::abs(s) / p);
}

// The two filters as BS.1770 prints them for 48 kHz
static double kWeight(double hz) {
    const std::complex<double> z = std::polar(1.0, -2 * M_PI * hz / 48000), z2 = z * z;
    const auto h = (1.53512485958697 - 2.69169618940638 * z + 1.19839281085285 * z2) / (1.0 - 1.69065929318241 * z + 0.73248077421585 * z2)
                 * (1.0 - 2.0 * z + z2) / (1.0 - 1.99004745483398 * z + 0.99007225036621 * z2);
    return 20 * log10(std::abs(h));
}

// ISO 226:2003, table 1 and formula (1)
static const double HZ[] = { 20, 25, 31.5, 40, 50, 63, 80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 12500 };
static const double AF[] = { .532, .506, .480, .455, .432, .409, .387, .367, .349, .330, .315, .301, .288, .276, .267, .259, .253, .250, .246, .244, .243, .243, .243, .242, .242, .245, .254, .271, .301 };
static const double LU[] = { -31.6, -27.2, -23, -19.1, -15.9, -13, -10.3, -8.1, -6.2, -4.5, -3.1, -2, -1.1, -.4, 0, .3, .5, 0, -2.7, -4.1, -1, 1.7, 2.5, 1.2, -2.1, -7.1, -11.2, -10.7, -3.1 };
static const double TF[] = { 78.5, 68.7, 59.5, 51.1, 44, 37.5, 31.5, 26.5, 22.1, 17.9, 14.4, 11.4, 8.6, 6.2, 4.4, 3, 2.2, 2.4, 3.5, 1.7, -1.3, -4.2, -6, -5.4, -1.5, 6, 12.6, 13.9, 12.3 };
static double contour(int i, double phon) {
    const double a = 4.47e-3 * (pow(10, .025 * phon) - 1.15) + pow(.4 * pow(10, (TF[i] + LU[i]) / 10 - 9), AF[i]);
    return 10 / AF[i] * log10(a) - LU[i] + 94;
}
static double wanted(int i, double phon, double reference) { return contour(i, phon) - phon - contour(i, reference) + reference; }

static void meter() {
    double worst = 0;
    for (int32_t rate : { 44100, 48000, 96000 }) for (uint8_t form : { FILTER_BIQUAD, FILTER_SVF }) for (double hz : { 25., 40., 100., 500., 997., 2000., 4000., 10000., 16000. }) {
        Loudness* m = make(rate, form);
        m->setStrength(0);
        play(*m, 3, rate, tone(hz, -20, rate));
        const double want = -20.0 + kWeight(hz) - 0.691;            // both channels: twice the power of a sine, which has half
        for (double got : { (double)m->getMomentary(), (double)m->getShortTerm(), (double)m->getIntegrated() }) {
            // the integrated value includes the start, where the filters settle
            worst = std::max(worst, fabs(got - want));
        }
        drop(m);
    }
    check(worst < 0.1, "K-weighting at 44.1, 48 and 96 kHz, both filter forms: largest error, LU", worst);

    Loudness* m = make(48000);
    m->setStrength(0);
    play(*m, 4, 48000, tone(997, 0, 48000, false));
    check(fabs(m->getIntegrated() + 3.01) < 0.05, "997 Hz at 0 dBFS in one channel reads -3.01 LUFS", m->getIntegrated());
    m->disable(); m->enable();
    check(m->getIntegrated() < -90 && m->getMomentary() < -90, "switched off and on: it starts again", m->getIntegrated());

    // EBU Tech 3341, cases 1 to 5: { level dBFS, seconds }
    struct Case { const char* name; std::vector<std::pair<double, double>> parts; double want; };
    const Case cases[] = {
        { "case 1", { { -23, 20 } }, -23 }, { "case 2", { { -33, 20 } }, -33 },
        { "case 3: quiet parts do not count", { { -36, 10 }, { -23, 60 }, { -36, 10 } }, -23 },
        { "case 4: nor does near silence", { { -72, 10 }, { -36, 10 }, { -23, 60 }, { -36, 10 }, { -72, 10 } }, -23 },
        { "case 5", { { -26, 20 }, { -20, 20.1 }, { -26, 20 } }, -23 } };
    for (const Case& c : cases) {
        m->reset();
        for (const auto& p : c.parts) play(*m, p.second, 48000, tone(1000, p.first, 48000));
        char name[100]; snprintf(name, sizeof(name), "EBU Tech 3341 %s", c.name);
        check(fabs(m->getIntegrated() - c.want) <= 0.1, name, m->getIntegrated());
    }
    m->reset();
    play(*m, 5, 48000, tone(1000, -20, 48000)); play(*m, 1, 48000, tone(1000, -40, 48000));
    check(fabs(m->getMomentary() + 40) < 0.1 && fabs(m->getShortTerm() + 21.75) < 0.1, "momentary: the last 400 ms, short-term: the last 3 s", m->getShortTerm());
    drop(m);
}

static void curve(int32_t rate) {
    for (double quieter : { 10., 20., 30. }) {
        double low = 0, high = 0;
        for (int i = 0; i < 29; i++) {
            const double db = std::min(-20.0, -30 - kWeight(HZ[i]) + 0.691);        // reads -30 LUFS, the lowest ones less
            const double reads = db + kWeight(HZ[i]) - 0.691;
            Loudness* m = make(rate, i & 1);
            m->setMaxBoost(20); m->setReference(80); m->setFullScale((float)(80 - quieter - reads));
            if (fabs(m->getFullScale() - (80 - quieter - reads)) > 0.01) { drop(m); continue; }
            const Sound y = play(*m, 6 + 0.6 * quieter, rate, tone(HZ[i], db, rate));
            const double error = fabs(level(y, HZ[i], rate) - db - wanted(i, 80 - quieter, 80));
            (HZ[i] <= 1000 ? low : high) = std::max(HZ[i] <= 1000 ? low : high, error);
            drop(m);
        }
        char name[120]; snprintf(name, sizeof(name), "%d Hz, %g phon below the reference: error against ISO 226 up to 1 kHz, dB", (int)rate, quieter);
        check(low < 0.8, name, low);
        snprintf(name, sizeof(name), "%d Hz, %g phon below the reference: above 1 kHz", (int)rate, quieter);
        check(high < 1.3, name, high);
    }
}

static void use() {
    Loudness* m = make(48000);
    const auto noise = [](long i, int c) { return (float)(((i * 7919 + c * 104729) % 20011) / 20011.0 - 0.5); };
    int wrong = 0;
    m->setFullScale(110);
    Sound y = play(*m, 5, 48000, noise);
    for (size_t i = 0; i < y.size(); i++) wrong += y[i] != noise((long)(i / 2), i & 1);
    check(!wrong, "louder than the reference: nothing is changed", wrong);
    m->setFullScale(70); m->setStrength(0); m->reset();
    y = play(*m, 5, 48000, noise); wrong = 0;
    for (size_t i = 0; i < y.size(); i++) wrong += y[i] != noise((long)(i / 2), i & 1);
    check(!wrong && m->getShortTerm() > -30, "strength 0: only a meter", m->getShortTerm());

    // 30 phon below: 15.7 dB at 20 Hz. Half the strength is the curve for 15 phon, and a limit is a limit
    m->setReference(80); m->setFullScale(80); m->setMaxBoost(20); m->setStrength(100); m->reset();
    play(*m, 24, 48000, tone(1000, -30, 48000));
    const float full = m->getBoostDb();
    m->setStrength(50); play(*m, 1, 48000, tone(1000, -30, 48000));
    const float half = m->getBoostDb();
    m->setStrength(100); m->setMaxBoost(6); play(*m, 1, 48000, tone(1000, -30, 48000));
    check(fabs(full - 15.7) < 0.3 && fabs(half - full / 2) < 0.2, "strength 50: half the difference", half);
    check(fabs(m->getBoostDb() - 6) < 0.1, "not more than the limit", m->getBoostDb());
    m->setMaxBoost(20);

    // A pause: the boost stays as it was, and comes out of it with the music
    m->reset(); play(*m, 14, 48000, tone(1000, -30, 48000));
    const float before = m->getBoostDb();
    y = play(*m, 20, 48000, [](long, int) { return 0.0f; });
    check(fabs(m->getBoostDb() - before) < 0.1 && *std::max_element(y.begin() + 48000, y.end()) < 1e-6f, "a pause does not change it, and stays silent", m->getBoostDb());

    // 35 dB louder from one sample to the next: no more than full scale, and the boost is gone soon
    m->setMaxBoost(20); m->setFullScale(80);
    const auto jump = [](long i, int) { return (float)((i < 48000 * 14 ? 0.0178 : 0.98) * sin(2 * M_PI * 50 * (double)i / 48000)); };
    m->reset();
    std::vector<float> boost;
    y = play(*m, 18, 48000, jump, [&](long) { boost.push_back(m->getBoostDb()); });
    float peak = 0; for (float v : y) peak = std::max(peak, fabsf(v));
    check(peak <= 1.0f, "from quiet to loud: never above full scale", peak);
    const size_t at = 48000 * 14 / N;
    check(boost[at - 1] > 10 && boost[at + 48000 / N / 2] < boost[at - 1] / 2, "half a second later less than half the boost", boost[at + 48000 / N / 2]);

    // Turned down by 30 dB while it plays: the gains glide, no step in the sound
    const auto down = [](long i, int) { return (float)((i < 48000 * 3 ? 0.5 : 0.0158) * sin(2 * M_PI * 50 * (double)i / 48000)); };
    m->reset();
    y = play(*m, 14, 48000, down);
    double most = 0, end = 0;
    for (size_t i = 48000 * 2 * 4; i + 4 < y.size(); i++) {
        const double bend = fabs(y[i + 4] - 2.0 * y[i + 2] + y[i]);
        most = std::max(most, bend); if (i > y.size() - 48000) end = std::max(end, bend);
    }
    check(most < 1.1 * end, "turned down: the boost comes without a click, largest bend against the tone at the end", most / end);

    m->setStrength(-5); const int lo = m->getStrength(); m->setStrength(500);
    check(lo == 0 && m->getStrength() == 100, "strength is limited", m->getStrength());
    m->setFullScale(NAN); m->setReference(NAN); m->setMaxBoost(NAN);
    check(m->getFullScale() == 70 && m->getReference() == 60 && m->getMaxBoost() == 0, "NaN is not taken over", m->getFullScale());
    m->setFullScale(500); m->setReference(500); m->setMaxBoost(500);
    check(m->getFullScale() == 120 && m->getReference() == 90 && m->getMaxBoost() == 20, "values outside are limited", m->getFullScale());
    drop(m);
}

// Without an argument everything, else one part: use, or the curve at a sample rate
int main(int argc, char** argv) {
    const int rate = argc > 1 ? atoi(argv[1]) : -1;
    if (rate <= 0) { meter(); use(); }
    if (rate) for (int32_t r : { 44100, 48000, 96000 }) if (rate < 0 || r == rate) curve(r);
    return fails ? 1 : 0;
}

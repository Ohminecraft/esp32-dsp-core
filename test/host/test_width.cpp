// Stereo Width: the side signal against the formula, that mono is never touched, mono bass, and that nothing clicks or rises above full scale.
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
static void check(bool ok, const char* name, double value = 0) { printf("%s  width: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
static SharedScratchpad pad;
typedef std::vector<float> Sound;

static StereoWidth* make(int32_t rate = 48000, uint8_t form = FILTER_BIQUAD) {
    StereoWidth* m = new (calloc(1, sizeof(StereoWidth))) StereoWidth;
    m->setScratchpad(&pad);
    m->setFilterForm(form);
    m->init(rate, 2);
    m->enable();
    return m;
}
static void drop(StereoWidth* m) { m->~StereoWidth(); free(m); }
static Sound play(StereoWidth& m, double seconds, int32_t rate, std::function<float(double, int)> f, std::function<void(int)> each = nullptr) {
    const int blocks = (int)lround(seconds * rate / N);
    Sound y((size_t)blocks * 2 * N);
    for (size_t i = 0; i < y.size(); i++) y[i] = f((double)(i / 2) / rate, (int)(i & 1));
    for (int k = 0; k < blocks; k++) { if (each) each(k); m.process(&y[(size_t)k * 2 * N], N); }
    return y;
}
/** Level of one frequency in the last half second: of (L-R)/2 or (L+R)/2 */
static double level(const Sound& y, double hz, int32_t rate, bool side) {
    const long total = (long)y.size() / 2, from = total - rate / 2;
    std::complex<double> s = 0; double p = 0;
    for (long i = from; i < total; i++) {
        const double win = 1 - cos(4 * M_PI * (double)(i - from) / rate), l = y[(size_t)(2 * i)], r = y[(size_t)(2 * i + 1)];
        s += win * 0.5 * (side ? l - r : l + r) * std::polar(1.0, -2 * M_PI * hz * (double)i / rate); p += win;
    }
    return 20 * log10(2 * std::abs(s) / p + 1e-12);
}
static std::function<float(double, int)> wide(double hz, double side = 0.1, double mid = 0.2) {     // one frequency in both, a quarter of a wave apart
    return [=](double t, int c) { return (float)(mid * sin(2 * M_PI * hz * t) + (c ? -1 : 1) * side * cos(2 * M_PI * hz * t)); };
}
static float noise(long i, int c) { return (float)(((i * 7919 + c * 104729) % 20011) / 20011.0 - 0.5); }

static void formula() {
    double worst = 0, mid = 0, bass = 0;
    for (int32_t rate : { 44100, 48000, 96000 }) for (uint8_t form : { FILTER_BIQUAD, FILTER_SVF }) {
        for (int percent : { 25, 60, 100, 150, 200 }) {
            StereoWidth* m = make(rate, form); m->setWidth(percent);
            const Sound y = play(*m, 1.5, rate, wide(1000));
            worst = std::max(worst, fabs(level(y, 1000, rate, true) - 20 * log10(0.1 * percent / 100)));
            mid   = std::max(mid, fabs(level(y, 1000, rate, false) - 20 * log10(0.2)));
            drop(m);
        }
        for (double hz : { 30., 60., 120., 240., 1000. }) {                     // Butterworth, 2nd order
            StereoWidth* m = make(rate, form); m->setMonoBass(120);
            const Sound y = play(*m, 2, rate, wide(hz));
            const double want = 20 * log10(0.1) - 10 * log10(1 + pow(120 / hz, 4));
            bass = std::max(bass, fabs(level(y, hz, rate, true) - want));
            mid  = std::max(mid, fabs(level(y, hz, rate, false) - 20 * log10(0.2)));
            drop(m);
        }
    }
    check(worst < 0.01, "difference of the channels at 25 to 200 %: largest error, dB", worst);
    check(bass < 0.05, "mono bass below 120 Hz: the difference falls by 12 dB per octave, largest error, dB", bass);
    check(mid < 0.001, "their sum stays as it was: largest error, dB", mid);

    StereoWidth* m = make(); m->setWidth(0);
    Sound y = play(*m, 1, 48000, [](double t, int c) { return noise(lround(t * 48000), c); });
    float apart = 0; for (size_t i = y.size() / 2; i < y.size(); i += 2) apart = std::max(apart, fabsf(y[i] - y[i + 1]));
    check(apart < 1e-6f, "0 %: mono", apart);
    m->reset(); m->setWidth(200); m->setMonoBass(300); y = play(*m, 1, 48000, [](double t, int) { return noise(lround(t * 48000), 0); });
    int wrong = 0; for (size_t i = 0; i < y.size(); i++) wrong += y[i] != noise((long)(i / 2), 0);
    check(!wrong, "mono music is never changed", wrong);
    drop(m);
    m = make(); wrong = 0; y = play(*m, 1, 48000, [](double t, int c) { return noise(lround(t * 48000), c); });
    for (size_t i = 0; i < y.size(); i++) wrong += y[i] != noise((long)(i / 2), i & 1);
    check(!wrong, "a new one changes nothing", wrong);
    drop(m);
}

static void use() {
    // Opposite channels near full scale: wider would be above it
    StereoWidth* m = make(); m->setWidth(200);
    Sound y = play(*m, 1, 48000, [](double t, int c) { return (float)((c ? -0.9 : 0.9) * sin(2 * M_PI * 60 * t)); });
    float peak = 0, sum = 0; for (size_t i = 0; i < y.size(); i += 2) { peak = std::max({ peak, fabsf(y[i]), fabsf(y[i + 1]) }); sum = std::max(sum, fabsf(y[i] + y[i + 1])); }
    check(peak <= 0.9951f && sum < 1e-6f, "never above full scale, and the sum of both is still the same", peak);

    // Every change glides: a tone bends no more than its own level asks for
    const double own = 0.4 * pow(2 * M_PI * 200 / 48000, 2); double most = 0;
    m->reset(); m->setWidth(100);
    y = play(*m, 4, 48000, wide(200, 0.2, 0), [&](int k) { if (k % 40 == 10) m->setWidth(k % 80 == 10 ? 200 : 0); if (k % 50 == 20) m->setMonoBass(k % 100 == 20 ? 200 : 0); });
    for (size_t i = 0; i + 4 < y.size(); i += 2) most = std::max(most, fabs(y[i + 4] - 2.0 * y[i + 2] + y[i]));
    check(most < 2 * own, "changes while it plays: largest bend against that of the tone", most / own);

    m->setWidth(-5); const int lo = m->getWidth(); m->setWidth(999);
    check(lo == 0 && m->getWidth() == 200, "the width is limited", m->getWidth());
    m->setMonoBass(-5); const int none = m->getMonoBass(); m->setMonoBass(3); const int least = m->getMonoBass(); m->setMonoBass(9999);
    check(none == 0 && least == 3 && m->getMonoBass() == 500, "mono bass: 0 to 500 Hz", m->getMonoBass());
    drop(m);
}

int main() { formula(); use(); return fails ? 1 : 0; }

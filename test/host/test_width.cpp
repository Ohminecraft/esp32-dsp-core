// Stereo Width: the side signal against the formula, that mono is never touched, mono bass, and that nothing clicks or rises above full scale.
// 3D: what arrives at the two ears of a spherical head (Brown and Duda, 1998) when only the left loudspeaker should be heard.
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

// ── 3D ──
typedef std::complex<double> C;
struct Seat { double spacing, distance, off; };             // m; off: the head is this much to the right of the middle
static C atEar(double hz, double speaker, double ear, const Seat& seat) {          // from a loudspeaker (-1 left, 1 right) to an ear
    const double c = 343, a = 0.0875, w = 2 * M_PI * hz, dx = speaker * seat.spacing / 2 - seat.off, r = hypot(dx, seat.distance);
    const double th = fabs(atan2(dx, seat.distance) - ear * M_PI / 2), al = 1.05 + 0.95 * cos(th / (150 * M_PI / 180) * M_PI), w0 = c / a;
    const double t = (th < M_PI / 2 ? -a / c * cos(th) : a / c * (th - M_PI / 2)) + (r - seat.distance) / c;
    return C(1, al * w / (2 * w0)) / C(1, w / (2 * w0)) * std::polar(seat.distance / r, -w * t);
}
/** How much louder the left ear hears a sound of the left channel than the right one: octaves from 400, 800, 1600 and 3200 Hz, dB */
static std::vector<double> apart(const Sound& y, int32_t rate, const Seat& seat) {
    std::vector<double> out;
    for (double lo : { 400., 800., 1600., 3200. }) {
        double near = 0, far = 0;
        for (int i = 0; i < 12; i++) {
            const double hz = lo * pow(2, (i + 0.5) / 12); C l = 0, r = 0;
            for (size_t k = 0; k < y.size() / 2; k++) { const C z = std::polar(1.0, -2 * M_PI * hz * (double)k / rate); l += (double)y[2 * k] * z; r += (double)y[2 * k + 1] * z; }
            near += std::norm(l * atEar(hz, -1, -1, seat) + r * atEar(hz, 1, -1, seat)); far += std::norm(l * atEar(hz, -1, 1, seat) + r * atEar(hz, 1, 1, seat));
        }
        out.push_back(10 * log10(near / far));
    }
    return out;
}
static Sound click(int32_t rate, int strength, double spacing, double distance) {
    StereoWidth* m = make(rate); m->setSpacing((int)lround(100 * spacing)); m->setDistance((int)lround(100 * distance)); m->setStrength(strength); m->reset();
    Sound y = play(*m, 0.05, rate, [&](double t, int c) { return !c && t == 0 ? 0.05f : 0.0f; }); drop(m); return y;
}
static void ears() {
    const double WANT[] = { 2, 6.5, 10.5, 8.5 }; double least[4] = { 99, 99, 99, 99 }, most0 = 0, worse = 99, beside = 99;
    for (int32_t rate : { 44100, 48000, 96000 }) for (Seat seat : { Seat{ 0.15, 1, 0 }, Seat{ 0.2, 0.6, 0 }, Seat{ 0.3, 1, 0 }, Seat{ 0.3, 1.5, 0 }, Seat{ 0.3, 2.5, 0 }, Seat{ 0.5, 1.5, 0 } }) {
        const Sound off = click(rate, 0, seat.spacing, seat.distance), half = click(rate, 50, seat.spacing, seat.distance), on = click(rate, 100, seat.spacing, seat.distance);
        const auto a = apart(off, rate, seat), b = apart(half, rate, seat), d = apart(on, rate, seat);
        if (rate == 48000 && seat.spacing == 0.3 && seat.distance == 1.5) printf("      30 cm, 1.5 m: 0 %% %.1f %.1f %.1f %.1f   50 %% %.1f %.1f %.1f %.1f   100 %% %.1f %.1f %.1f %.1f dB\n", a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3], d[0], d[1], d[2], d[3]);
        for (int i = 0; i < 4; i++) { least[i] = std::min(least[i], d[i]); most0 = std::max(most0, a[i]); worse = std::min(worse, b[i] - a[i]); }
        for (double x : { 0.05, 0.1 }) {
            seat.off = x; const auto e = apart(off, rate, seat), f = apart(on, rate, seat); double all = 0;
            for (int i = 0; i < 4; i++) { all += (f[i] - e[i]) / 4; if (x < 0.06) worse = std::min(worse, f[i] - e[i]); }
            beside = std::min(beside, all);
        }
    }
    for (int i = 0; i < 4; i++) check(least[i] > WANT[i], "3D: both ears are apart, at every seat and rate, octaves from 400 Hz: at least, dB", least[i]);
    check(most0 < 4, "3D: without it they are not: at most, dB", most0);
    check(worse > 0, "3D: better than without it in every octave, at 50 % and 5 cm beside the middle as well: at least, dB", worse);
    check(beside > 0, "3D: 10 cm beside the middle still no worse on average: at least, dB", beside);     // but in the highest octave
}
static void threeD() {
    ears();
    const auto hiss = [](double t, int c) { return 0.3f * noise(lround(t * 48000), c); };
    StereoWidth* m = make(); m->setStrength(100); m->setWidth(150); m->setMonoBass(120); m->reset();
    Sound y = play(*m, 1, 48000, hiss); double sum = 0; int wrong = 0;
    for (size_t i = 0; i < y.size(); i += 2) sum = std::max<double>(sum, fabsf(y[i] + y[i + 1] - hiss(i / 96000.0, 0) - hiss(i / 96000.0, 1)));
    check(sum < 2e-6, "3D: the sum of both channels stays as it was", sum);
    m->reset(); y = play(*m, 1, 48000, [](double t, int) { return noise(lround(t * 48000), 0); });
    for (size_t i = 0; i < y.size(); i++) wrong += y[i] != noise((long)(i / 2), 0);
    check(!wrong, "3D: what is in the middle is never touched", wrong);

    // Loud: above full scale never, and how clean a loud tone of one side stays
    m->setMonoBass(0); m->setWidth(100); m->reset(); y = play(*m, 1, 48000, [](double t, int c) { return noise(lround(t * 48000), c) * 1.99f; });
    float peak = 0; for (float v : y) peak = std::max(peak, fabsf(v));
    check(peak <= 0.9951f, "3D: never above full scale", peak);
    for (double db : { -20., -3. }) {
        m->reset(); y = play(*m, 2, 48000, [&](double t, int c) { return c ? 0.0f : (float)(pow(10, db / 20) * sin(2 * M_PI * 400 * t)); });
        double first = 0, rest = 0; for (int h = 1; h < 12; h++) { C s = 0; for (int i = 48000; i < 96000; i++) s += (double)y[(size_t)(2 * i)] * std::polar(1.0, -2 * M_PI * 400 * h * i / 48000); (h == 1 ? first : rest) += std::norm(s); }
        check(sqrt(rest / first) < (db < -10 ? 1e-4 : 0.03), "3D: distortion of 400 Hz on one side at -20 and at -3 dBFS", sqrt(rest / first));
    }

    // Changes while it plays
    const double own = 0.02 * 7 * pow(2 * M_PI * 500 / 48000, 2); double most = 0;
    m->setStrength(0); m->reset();
    y = play(*m, 4, 48000, wide(500, 0.02, 0), [&](int k) { if (k % 40 == 10) m->setStrength(k % 80 == 10 ? 100 : 0); if (k % 30 == 20) m->setSpacing(k % 60 == 20 ? 100 : 10); if (k % 50 == 5) m->setDistance(k % 100 == 5 ? 30 : 300); });
    for (size_t i = 0; i + 4 < y.size(); i += 2) most = std::max(most, fabs(y[i + 4] - 2.0 * y[i + 2] + y[i]));
    check(most < 2 * own, "3D: changes while it plays: largest bend against that of the tone at its loudest", most / own);
    m->setStrength(0); play(*m, 1, 48000, hiss); y = play(*m, 0.5, 48000, hiss); wrong = 0;
    for (size_t i = 0; i < y.size(); i++) wrong += y[i] != hiss((double)(i / 2) / 48000, i & 1);
    check(!wrong, "3D: switched off again, nothing is left of it", wrong);

    bool ok = m->getSpacing() >= 10; m->setStrength(-1); m->setSpacing(-1); m->setDistance(-1); ok = ok && m->getStrength() == 0 && m->getSpacing() == 5 && m->getDistance() == 30;
    m->setStrength(999); m->setSpacing(999); m->setDistance(9999); check(ok && m->getStrength() == 100 && m->getSpacing() == 100 && m->getDistance() == 500, "3D: the values are limited", m->getDistance());
    for (int rate : { 44100, 96000 }) for (int s : { 5, 100 }) for (int d : { 30, 500 }) {       // shortest and longest delay
        m->init(rate, 2); m->setSpacing(s); m->setDistance(d); m->reset(); y = play(*m, 2, rate, [&](double t, int c) { return 0.02f * noise(lround(t * rate), c); });
        float top = 0; for (float v : y) top = std::max(top, fabsf(v)); ok = ok && top < 0.12f;
    }
    check(ok, "3D: every distance: it stays stable");
    drop(m);
}

int main() { formula(); use(); threeD(); return fails ? 1 : 0; }

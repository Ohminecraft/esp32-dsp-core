// DC Blocker against the formula of its filter: response, what is left of an offset and how fast it goes, no thump when the
// block is switched on, both channels apart, a change while it plays, and silence.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  dcblock: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }
static double dB(double x) { return 20 * log10(std::max(fabs(x), 1e-12)); }

static const int N = 256;
static DcBlocker* make(float freq, int32_t rate) {
    DcBlocker* b = new (calloc(1, sizeof(DcBlocker))) DcBlocker;
    b->init(rate, 2);
    b->setFreq(freq);
    b->reset();
    b->enable();
    return b;
}
/** What comes out for f(frame, channel); each(block) is called before every block. */
template <class F, class G> static std::vector<float> play(DcBlocker& b, double seconds, int32_t rate, F f, G each) {
    std::vector<float> y((size_t)(seconds * rate) / N * N * 2);
    for (size_t i = 0; i < y.size(); i++) y[i] = (float)f((int)(i / 2), (int)(i & 1));
    for (size_t k = 0; k < y.size() / (2 * N); k++) { each((int)k); b.process(&y[k * 2 * N], N); }
    return y;
}
template <class F> static std::vector<float> play(DcBlocker& b, double seconds, int32_t rate, F f) { return play(b, seconds, rate, f, [](int) {}); }

static void response() {
    for (int32_t rate : { 44100, 48000, 96000 }) {
        double most = 0;
        for (float fc : { 1.0f, 5.0f, 20.0f }) for (double hz : { 2.0, 5.0, 20.0, 50.0, 1000.0, 15000.0 }) {
            DcBlocker* b = make(fc, rate);
            const auto y = play(*b, 4, rate, [&](int i, int) { return 0.5 * sin(2 * M_PI * hz * i / rate); });
            double re = 0, im = 0;
            const int from = 2 * rate, n = rate;                       // whole periods: one second
            for (int i = from; i < from + n; i++) { re += y[2 * i] * cos(2 * M_PI * hz * i / rate); im += y[2 * i] * sin(2 * M_PI * hz * i / rate); }
            // The bilinear transform bends the frequencies: tan(pi f / fs) takes the place of f
            const double w = tan(M_PI * hz / rate) / tan(M_PI * fc / rate);
            most = std::max(most, fabs(dB(hypot(re, im) * 2 / n / 0.5) - dB(w / sqrt(1 + w * w))));
            free(b);
        }
        char name[80]; snprintf(name, sizeof(name), "%d Hz: response, largest difference in dB", (int)rate);
        check(most < 0.01, name, most);
    }
}

static void offset() {
    for (int32_t rate : { 44100, 48000, 96000 }) {
        // Offset with music on it: the average of the last second is what is left
        double left = 0;
        for (double dc : { 0.5, -0.1, 0.01 }) {
            DcBlocker* b = make(5, rate);
            const auto y = play(*b, 4, rate, [&](int i, int) { return dc + 0.3 * sin(2 * M_PI * 100 * i / rate); });
            double sum = 0; for (int i = 2 * rate; i < 3 * rate; i++) sum += y[2 * i];
            left = std::max(left, fabs(sum / rate)); free(b);
        }
        char name[80]; snprintf(name, sizeof(name), "%d Hz: what is left of an offset, dBFS", (int)rate);
        check(dB(left) < -90, name, dB(left));
    }
    // It goes as fast as the corner says, and without a jump at the start: switched on while an offset is there
    DcBlocker* b = make(5, 48000);
    const auto y = play(*b, 1, 48000, [](int, int) { return 0.4; });
    check(fabs(y[0] - 0.4) < 1e-3, "switched on with an offset: starts where the signal is", y[0]);
    double step = 0; for (size_t i = 2; i < y.size(); i++) step = std::max(step, (double)fabs(y[i] - y[i - 2]));
    check(step < 4e-4, "and moves without a jump: largest step", step);
    const int tau = (int)lround(48000 / (2 * M_PI * 5));
    check(fabs(y[2 * tau] / 0.4 - exp(-1)) < 2e-3, "after 1 / (2 pi f): 37 % of it", y[2 * tau] / 0.4);
    // Off and on again: nothing of the old offset is left inside
    b->disable(); b->enable();
    const auto z = play(*b, 0.1, 48000, [](int, int) { return 0.0; });
    check(*std::max_element(z.begin(), z.end()) == 0 && *std::min_element(z.begin(), z.end()) == 0, "switched off and on: starts from nothing");
    free(b);
}

static void rest() {
    DcBlocker* b = make(5, 48000);
    auto y = play(*b, 3, 48000, [](int i, int ch) { return ch ? 0.3 * sin(2 * M_PI * 100 * i / 48000) : 0.5; });
    DcBlocker* m = make(5, 48000);
    const auto r = play(*m, 3, 48000, [](int i, int ch) { return ch ? 0.3 * sin(2 * M_PI * 100 * i / 48000) : 0.0; });
    double most = 0; for (size_t i = 1; i < y.size(); i += 2) most = std::max(most, (double)fabs(y[i] - r[i]));
    check(most == 0, "an offset in one channel does not touch the other", most);

    // Music at full level passes, and stops: silence after a while, exactly
    y = play(*b, 12, 48000, [](int i, int) { return i < 48000 ? 0.9 * sin(2 * M_PI * 60 * i / 48000) : 0.0; });
    double last = 0; for (size_t i = y.size() - 2 * N; i < y.size(); i++) last = std::max(last, (double)fabs(y[i]));
    check(last == 0, "silence after music is silence", last);

    // From one end of the range to the other while it plays: no more bend than the sine has by itself
    const auto bend = [](bool change) {
        DcBlocker* d = make(5, 48000); double most = 0;
        const auto y = play(*d, 2, 48000, [](int i, int) { return 0.2 + 0.3 * sin(2 * M_PI * 50 * i / 48000); }, [&](int k) { if (change && k % 20 == 0) d->setFreq(k % 40 ? 1 : 20); });
        for (size_t i = 4; i + 4 < y.size(); i += 2) most = std::max(most, (double)fabs(y[i + 2] - 2 * y[i] + y[i - 2]));
        free(d); return most;
    };
    const double still = bend(false), moved = bend(true);
    check(moved < still + 2e-3 && moved > still, "frequency while it plays: largest bend", moved);

    b->setFreq(0);    const float lo = b->getFreq();
    b->setFreq(1000); const float hi = b->getFreq();
    b->setFreq(NAN);  const float no = b->getFreq();
    check(lo == 1 && hi == 20 && no >= 1 && no <= 20, "values outside are limited", hi);
    b->disable(); float x[2 * N]; for (float& v : x) v = 0.25f;
    b->process(x, N); check(std::all_of(x, x + 2 * N, [](float v) { return v == 0.25f; }), "switched off: passes everything");
    b->init(48000, 1); b->setFreq(5); b->enable(); for (float& v : x) v = 0.25f;
    b->process(x, N); check(x[N - 1] < 0.25f && x[N] == 0.25f, "one channel: only its samples are touched", x[N]);
}

int main() {
    response();
    offset();
    rest();
    return fails ? 1 : 0;
}

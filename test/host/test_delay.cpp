// Delay: how late each channel comes at every sample rate, a change while it plays, what is there right after the start, and
// that the graph does not take the delay back.
#include <Arduino.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>
#include "effects/dsp_pipeline.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  delay: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int N = 256;
typedef std::vector<float> Sound;
static Delay* make(int32_t rate, float left, float right) {
    Delay* m = new (calloc(1, sizeof(Delay))) Delay;
    m->init(rate, 2); m->setDelay(0, left); m->setDelay(1, right); m->reset(); m->enable();
    return m;
}
static void drop(Delay* m) { m->~Delay(); free(m); }
static float any(long i, int c) { return (float)(((i * 7919 + c * 104729) % 20011) / 20011.0 - 0.5); }
static Sound play(Delay& m, long blocks, std::function<float(long, int)> f, std::function<void(long)> each = nullptr) {
    Sound y((size_t)blocks * 2 * N);
    for (size_t i = 0; i < y.size(); i++) y[i] = f((long)(i / 2), (int)(i & 1));
    for (long k = 0; k < blocks; k++) { if (each) each(k); m.process(&y[(size_t)k * 2 * N], N); }
    return y;
}

int main() {
    for (int32_t rate : { 44100, 48000, 96000 }) {
        int wrong = 0, n = 0;
        static const float SET[][2] = { { 0, 0 }, { 0, 1.5f }, { 3.33f, 0 }, { 0.01f, 0.02f }, { 20, 20 }, { 5.3f, 20 }, { 12, 0.1f } };
        for (const auto& s : SET) {
            Delay* m = make(rate, s[0], s[1]);
            const long late[2] = { lround(s[0] * rate / 1000.0), lround(s[1] * rate / 1000.0) };
            const Sound y = play(*m, 40, any);
            for (size_t i = 0; i < y.size(); i++) { const long t = (long)(i / 2) - late[i & 1]; wrong += y[i] != (t < 0 ? 0.0f : any(t, i & 1)); }
            n += m->latencySamples() == 0; drop(m);
        }
        char name[100]; snprintf(name, sizeof(name), "%d Hz: every channel later by its time, to the sample, silence before", (int)rate);
        check(!wrong, name, wrong);
        check(n == 7, "it is wanted: nothing that the graph makes up for", n);
    }

    // From one time to another while it plays: no jump, and right after it the new time
    const auto step = [](bool change) {
        Delay* m = make(48000, 5, 0); double most = 0;
        const Sound y = play(*m, 200, [](long i, int) { return 0.5f * sinf((float)(2 * M_PI * 200 * i / 48000.0)); },
                             [&](long k) { if (change && k > 10) { m->setDelay(0, k % 6 < 3 ? 5.0f : 17.0f); m->setDelay(1, k % 8 < 4 ? 0.0f : 20.0f); } });
        for (size_t i = 12 * 2 * N; i + 2 < y.size(); i++) most = std::max(most, (double)fabsf(y[i + 2] - y[i]));
        drop(m); return most;
    };
    const double still = step(false), moved = step(true);
    check(moved < 1.6 * still, "a new time while it plays: largest step, against that of the tone", moved / still);
    Delay* m = make(48000, 2, 2);
    Sound y = play(*m, 40, any, [&](long k) { if (k == 20) m->setDelay(0, 11); });
    int wrong = 0;
    for (long i = 21 * N; i < 40 * N; i++) wrong += y[2 * i] != any(i - 528, 0) || y[2 * i + 1] != any(i - 96, 1);
    check(!wrong, "one block later it is there, the other channel stays", wrong);

    // Off and on: nothing old comes out
    m->disable(); m->enable();
    y = play(*m, 10, [](long, int) { return 0.25f; });
    wrong = 0; for (long i = 0; i < 10 * N; i++) wrong += y[2 * i] != (i < 528 ? 0.0f : 0.25f) || y[2 * i + 1] != (i < 96 ? 0.0f : 0.25f);
    check(!wrong, "switched off and on: starts from silence", wrong);
    m->disable(); y = play(*m, 2, any); wrong = 0; for (size_t i = 0; i < y.size(); i++) wrong += y[i] != any((long)(i / 2), i & 1);
    check(!wrong, "switched off: passes everything", wrong);

    m->setDelay(0, -3); m->setDelay(1, 500); const float lo = m->getDelay(0), hi = m->getDelay(1);
    m->setDelay(0, NAN); check(lo == 0 && hi == 20 && m->getDelay(0) == 0, "values outside are limited", hi);
    m->setDelay(0, 20); m->init(96000, 2); m->enable();
    y = play(*m, 20, any); wrong = 0; for (long i = 0; i < 20 * N; i++) wrong += y[2 * i] != (i < 1920 ? 0.0f : any(i - 1920, 0));
    check(m->getDelay(0) == 20 && !wrong, "another sample rate: the same time", wrong);
    drop(m);
    return fails ? 1 : 0;
}

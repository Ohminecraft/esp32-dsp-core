// Host test of the test signals (src/audio/test_signal.cpp): frequency, level, spectrum and purity, where they come out, how they begin and end, and their commands.
#include "fake_control.h"
#include "audio/test_signal.h"

uint32_t g_ms = 1000;
static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  signal: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

typedef TestSignal T;
struct Take { std::vector<float> in, aux, main, sub; };         // what the effects get, and what goes to the outputs

static Bytes order(uint8_t kind, uint8_t out, uint8_t behind, float db, float from, float to, uint32_t ms) {
    Bytes b{ kind, out, behind, 0 };
    for (float v : { db, from, to }) { uint8_t x[4]; memcpy(x, &v, 4); b.insert(b.end(), x, x + 4); }
    for (int i = 0; i < 4; i++) b.push_back((uint8_t)(ms >> 8 * i));
    return b;
}
static bool ok(const Frames& f) { for (const Frame& x : f) if (x.cmd == CMD_ACK_RESPONSE) return x.data[0] == 0; return false; }
static bool start(uint8_t kind, uint8_t out, uint8_t behind, float db, float from = 1000, float to = 1000, uint32_t ms = 10000) { return ok(send(CMD_TEST, MODULE_ID_SYSTEM, order(kind, out, behind, db, from, to, ms))); }
static bool stop() { return ok(send(CMD_TEST, MODULE_ID_SYSTEM, { 0 })); }
static Bytes told(const Frames& f) { Bytes b; for (const Frame& x : f) if (x.cmd == CMD_TEST_REPORT) b = x.data; return b; }

static float g_music = 0.25f;
/** The audio task: music at both inputs and at both outputs. */
static Take run(uint32_t rate, double seconds, bool withSub = true, bool withAux = true) {
    Take t;
    for (size_t n = 0; n < seconds * rate; n += 256) {
        float in[512], aux[512], main[512], sub[512];
        for (float* p : { in, aux, main, sub }) std::fill(p, p + 512, g_music);
        g_test.input(in, withAux ? aux : nullptr, 256, rate);
        g_test.output(main, withSub ? sub : nullptr, 256, rate);
        t.in.insert(t.in.end(), in, in + 512); t.aux.insert(t.aux.end(), aux, aux + 512);
        t.main.insert(t.main.end(), main, main + 512); t.sub.insert(t.sub.end(), sub, sub + 512);
    }
    return t;
}
static bool all(const std::vector<float>& x, float v, double from = 0, int ch = -1) {       // from: part of it
    for (size_t i = (size_t)(from * (double)(x.size() / 2)) * 2; i < x.size(); i++) if ((ch < 0 || (int)(i & 1) == ch) && x[i] != v) return false;
    return true;
}
/** Amplitude at a frequency, and what is left without it, both in dB. */
static void sine(const std::vector<float>& x, int ch, double hz, uint32_t rate, double from, double to, double& db, double& rest) {
    const size_t a = (size_t)(from * rate), n = (size_t)(to * rate) - a;
    double s = 0, c = 0, ss = 0, cc = 0, sc = 0;
    for (size_t i = 0; i < n; i++) { const double w = 2 * M_PI * hz * (double)i / rate, v = x[2 * (a + i) + ch]; s += v * sin(w); c += v * cos(w); ss += sin(w) * sin(w); cc += cos(w) * cos(w); sc += sin(w) * cos(w); }
    const double det = ss * cc - sc * sc, A = (s * cc - c * sc) / det, B = (c * ss - s * sc) / det;
    double r = 0;
    for (size_t i = 0; i < n; i++) { const double w = 2 * M_PI * hz * (double)i / rate, e = x[2 * (a + i) + ch] - A * sin(w) - B * cos(w); r += e * e; }
    db = 10 * log10(A * A + B * B); rest = 10 * log10(2 * r / n / (A * A + B * B) + 1e-30);
}
static double bend(const std::vector<float>& x) { double m = 0; for (size_t i = 4; i < x.size(); i++) m = std::max(m, (double)fabsf(x[i] - 2 * x[i - 2] + x[i - 4])); return m; }

static void sines() {
    for (uint32_t rate : { 44100u, 48000u, 96000u }) for (double hz : { 20.0, 997.0, 15000.0 }) {
        check(start(T::SINE, T::BOTH, 0, -20, (float)hz), "sine started", hz);
        const Take t = run(rate, 1.1);
        // Its frequency may be off by 0.1 ppm, which would count as noise in a long piece
        double db, rest, r2, late = 0; sine(t.in, 0, hz, rate, 0.1, 0.2, db, rest); check(fabs(db + 20) < 0.001, "its level", db);
        for (double off : { 0.0, -1.0, 1.0 }) { double d, r; sine(t.in, 0, hz * (1 + off * 5e-6), rate, 0.1, 1.1, d, r); if (!off) late = r; else check(r > late, "its frequency: 5 ppm beside it fits less", r - late); }
        for (double ppm = -0.1; ppm <= 0.1; ppm += 0.01) { double d, r; sine(t.in, 0, hz * (1 + ppm * 1e-6), rate, 0.1, 0.2, d, r); rest = std::min(rest, r); }
        check(rest < -110, "its purity", rest);
        sine(t.in, 1, hz, rate, 0.1, 1.1, db, r2); check(fabs(db + 20) < 0.001 && all(t.aux, 0, 0.1) && all(t.main, g_music) && all(t.sub, g_music), "the same on the right, no music under it, the outputs are left alone", db);
        stop(); run(rate, 0.1);
    }
}

static void places() {
    const uint32_t rate = 48000;
    double db, rest;
    for (uint8_t behind : { 0, 1 }) for (uint8_t out : { T::LEFT, T::RIGHT }) {
        start(T::SINE, out, behind, -12, 1000); const Take t = run(rate, 0.5);
        const std::vector<float>& x = behind ? t.main : t.in, &quiet = behind ? t.sub : t.aux;
        sine(x, out == T::RIGHT, 1000, rate, 0.1, 0.5, db, rest);
        check(fabs(db + 12) < 0.001 && all(x, 0, 0.1, out == T::LEFT) && all(quiet, 0, 0.1) && all(behind ? t.in : t.main, g_music), "one channel, silence on the other", db);
        stop(); run(rate, 0.1);
    }
    start(T::SINE, T::BOTH, 1, -40, 1000); Take t = run(rate, 0.5); sine(t.main, 1, 1000, rate, 0.1, 0.5, db, rest);
    check(fabs(db + 40) < 0.001 && all(t.sub, 0, 0.1), "behind the effects: the sub is silent", db);
    stop(); run(rate, 0.1);
    check(start(T::SINE, T::SUB, 1, -30, 50), "sub"); t = run(rate, 0.5); sine(t.sub, 0, 50, rate, 0.1, 0.5, db, rest); sine(t.sub, 1, 50, rate, 0.1, 0.5, db, rest);
    check(fabs(db + 30) < 0.001 && all(t.main, 0, 0.1), "sub: both channels of it, nothing at the main output", db);
    run(rate, 0.1, false, false); check(g_test.running(), "the sub output or the second input goes away: nothing happens");
    stop(); run(rate, 0.1);
}

static void edges() {
    for (uint32_t rate : { 44100u, 96000u }) {
        g_music = 0; run(rate, 0.1);
        start(T::SINE, T::BOTH, 1, 0, 1000, 0, 300); const Take t = run(rate, 0.6);
        const double w = 2 * M_PI * 1000 / rate;
        check(t.main[0] == 0 && bend(t.main) < 1.1 * w * w, "begins and ends without a click", bend(t.main) / w / w);
        size_t last = 0; for (size_t i = 0; i < t.main.size(); i++) if (t.main[i] != 0) last = i / 2;
        check(fabs((double)last / rate - 0.32) < 0.002 && !g_test.running(), "ends by itself after its time", (double)last / rate);
        g_music = 0.25f; run(rate, 0.1);

        start(T::SINE, T::BOTH, 1, -6, 1000); Take a = run(rate, 0.2); start(T::SINE, T::BOTH, 1, -6, 300); const Take b = run(rate, 0.3);
        a.main.insert(a.main.end(), b.main.begin(), b.main.end());
        double db, rest; sine(b.main, 0, 300, rate, 0.1, 0.3, db, rest);
        check(bend(a.main) < 1.2 * 0.5 * w * w && fabs(db + 6) < 0.001 && rest < -100, "another one while it runs: the first fades out", bend(a.main) / w / w);
        start(T::SINE, T::BOTH, 0, -6, 300); const Take c = run(rate, 0.3); sine(c.in, 0, 300, rate, 0.1, 0.3, db, rest);
        check(fabs(db + 6) < 0.001 && all(c.main, g_music, 0.3) && all(c.sub, g_music, 0.3) && bend(c.main) < 0.01, "to the other place", db);
        stop(); const Take d = run(rate, 0.2); check(all(d.in, g_music, 0.4) && all(d.aux, g_music, 0.4) && !g_test.running(), "stopped: the music is back, unchanged");
        check(bend(d.in) < 0.01, "without a click", bend(d.in));
    }
    start(T::SINE, T::BOTH, 0, -6); run(48000, 0.1); g_test.abort(); const Take t = run(48000, 0.1);
    check(!g_test.running() && all(t.in, g_music) && all(t.main, g_music), "a restart of the audio ends it");
}

static void sweeps() {
    for (uint32_t rate : { 44100u, 96000u }) for (bool down : { false, true }) {
        const double lo = down ? 10000 : 20, hi = down ? 100 : 20000, len = 4;
        g_music = 0; start(T::SWEEP, T::BOTH, 0, -6.0206f, (float)lo, (float)hi, (uint32_t)(len * 1000)); const Take t = run(rate, len + 0.2);
        // The phase of a logarithmic sweep is known at every time: correlate short pieces with it
        const double k = log(hi / lo) / len; double worst = 0, worstDb = 0;
        for (double at = 0.1; at < len - 0.05; at += 0.05) {
            double s = 0, c = 0; const size_t a = (size_t)(at * rate), n = (size_t)(std::max(0.02, 2 / (lo * exp(k * at))) * rate);
            double ss = 0;
            for (size_t i = a; i < a + n; i++) { const double p = 2 * M_PI * lo * (exp(k * (double)i / rate) - 1) / k, w = 0.5 - 0.5 * cos(2 * M_PI * (double)(i - a) / (double)n); s += t.in[2 * i] * sin(p) * w; c += t.in[2 * i] * cos(p) * w; ss += 0.5 * w; }
            worst = std::max(worst, fabs(atan2(c, s))); worstDb = std::max(worstDb, fabs(20 * log10(sqrt(s * s + c * c) / ss) + 6.0206));
        }
        check(worst < 1.2, down ? "sweep downwards: the right frequency at every time, at the end off by (rad)" : "sweep upwards: the right frequency at every time, at the end off by (rad)", worst);
        check(worstDb < 0.1, "sweep: the same level everywhere", worstDb); check(!g_test.running(), "sweep: once");
        g_music = 0.25f; run(rate, 0.1);
    }
}

static void pink() {
    for (uint32_t rate : { 44100u, 96000u }) {
        start(T::PINK, T::BOTH, 0, -12, 0, 0, 100000); run(rate, 1); const Take t = run(rate, 40);
        double sum = 0, peak = 0; const size_t n = t.in.size() / 2; bool same = true;
        for (size_t i = 0; i < n; i++) { const double v = t.in[2 * i]; sum += v * v; peak = std::max(peak, fabs(v)); same = same && t.in[2 * i] == t.in[2 * i + 1]; }
        check(fabs(10 * log10(2 * sum / n) + 12) < 0.4, "pink noise: as loud as a sine of this level", 10 * log10(2 * sum / n));
        check(peak < 1 && same, "pink noise: does not clip at the highest level allowed, the same on both sides", peak);
        // Octaves by a resonator each: the power of two poles is that of white noise of the same density
        double lo = 1e9, hi = -1e9;
        for (double f : { 31.5, 63.0, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0 }) {
            const double w = 2 * M_PI * f / rate, al = sin(w) / 2 / 1.4142, a0 = 1 + al, b0 = al / a0, a1 = -2 * cos(w) / a0, a2 = (1 - al) / a0; double z1 = 0, z2 = 0, p = 0;
            for (size_t i = 0; i < n; i++) { const double x = t.in[2 * i], y = b0 * x + z1; z1 = z2 - a1 * y; z2 = -b0 * x - a2 * y; p += y * y; }
            // what a perfect 1/f spectrum gives in the same band
            double want = 0; for (int i = 1; i < 20000; i++) { const double g = 20.0 * pow(rate / 2 / 20.0, i / 20000.0), u = 2 * M_PI * g / rate; const double cr = 1 + a1 * cos(u) + a2 * cos(2 * u), ci = a1 * sin(u) + a2 * sin(2 * u), nr = b0 * (1 - cos(2 * u)), ni = b0 * sin(2 * u); want += (nr * nr + ni * ni) / (cr * cr + ci * ci); }
            const double d = 10 * log10(p / n / want); lo = std::min(lo, d); hi = std::max(hi, d);
        }
        check(hi - lo < 1.5, "pink noise: the same power in every octave from 31 Hz to 16 kHz", hi - lo);
        stop(); run(rate, 0.1);
    }
}

static void commands() {
    const auto no = [](Bytes b) { return !ok(send(CMD_TEST, MODULE_ID_SYSTEM, b)) && !g_test.running(); };
    const float nan = NAN;
    check(no(order(4, 0, 0, -20, 1000, 1000, 1000)) && no(order(1, 4, 0, -20, 1000, 1000, 1000)) && no(order(1, 3, 0, -20, 50, 50, 1000)), "unknown signal or output, sub in front of the effects: refused");
    check(no(order(1, 0, 1, 0.1f, 1000, 1000, 1000)) && no(order(1, 0, 1, -81, 1000, 1000, 1000)) && no(order(1, 0, 1, nan, 1000, 1000, 1000)) && no(order(2, 0, 1, -11, 0, 0, 1000)), "level: up to 0 dB, pink noise up to -12 dB");
    check(no(order(1, 0, 1, -20, 9, 1000, 1000)) && no(order(3, 0, 1, -20, 20, 22001, 1000)) && no(order(3, 0, 1, -20, nan, 2000, 1000)) && no(order(1, 0, 1, -20, 1000, 1000, 99)) && no(order(1, 0, 1, -20, 1000, 1000, 600001)), "frequency and time out of range: refused");
    Bytes cut = order(1, 0, 1, -20, 1000, 1000, 1000); cut.pop_back(); check(no(cut), "too short: refused");
    pl->getSubGain().setEnabled(false); check(no(order(1, 3, 1, -20, 50, 50, 1000)), "sub output switched off: refused"); pl->getSubGain().setEnabled(true);

    const Bytes o = order(1, 1, 1, -20, 440, 440, 500);
    const Frames f = send(CMD_TEST, MODULE_ID_SYSTEM, o); check(ok(f) && told(f) == o, "accepted and reported");
    run(48000, 0.2);
    Bytes now = told(send(CMD_TEST)); uint32_t left = 0; if (now.size() == 20) memcpy(&left, &now[16], 4);
    check(now.size() == 20 && std::equal(o.begin(), o.begin() + 16, now.begin()) && abs((int)left - 300) < 10, "asked for: what is left of it", left);
    const Frames dump = send(CMD_GET_ALL_STATE); now = told(dump); check(now.size() == 20 && now[0] == 1, "part of a state dump");
    g_sent.clear(); g_test.service(uart, true); check(g_sent.empty(), "nothing new, nothing told");
    run(48000, 0.5); g_test.service(uart, true); now = told(g_sent); check(now.size() == 20 && now[0] == 0, "its end is told");
    g_sent.clear(); g_test.service(uart, true); check(g_sent.empty(), "once");
    check(stop() && ok(send(CMD_TEST, MODULE_ID_SYSTEM, o)) && stop() && told(send(CMD_TEST))[0] == 0, "stopped by a command"); run(48000, 0.1);
    g_test.service(uart, false); check(!start(T::SINE, T::BOTH, 0, -20), "refused while there is no clock"); g_test.service(uart, true);
}

int main() {
    startDevice();
    pl->getSubGain().setEnabled(true);
    { const Take t = run(48000, 0.1); check(!g_test.running() && all(t.in, 0.25f) && all(t.aux, 0.25f) && all(t.main, 0.25f) && all(t.sub, 0.25f), "nothing asked for: all of it passes unchanged"); }
    sines(); places(); edges(); sweeps(); pink(); commands();
    return fails != 0;
}

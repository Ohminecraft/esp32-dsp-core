// Host test of the comparison of two settings at the same loudness (src/audio/compare.cpp): what it measures, which of the two it lowers and how
// fast, the silence while the other settings are on their way, its end, and its commands.
#include <functional>
#include "fake_control.h"
#include "audio/compare.h"

uint32_t g_ms = 1000;
static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  compare: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

typedef Compare C;
static uint32_t rate = 48000;
static float    volume = 1.0f;                                 // MM Param Gain
static bool     settled = true;
static double   at = 0;                                        // frames so far
static uint32_t seed = 1;
static float noise() { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed / 2147483648.0f; }

/** The effects: from a frame of the input (both channels alike) to one of the main output and one of the sub. */
typedef std::function<void(float x, float& main, float& sub)> Fx;
static Fx gain(float db) { const float g = powf(10, db / 20); return [g](float x, float& m, float& s) { m = g * volume * x; s = 0; }; }

struct Take { std::vector<float> in, out, sub; };              // in: what would come out without the comparison. Left channels
static std::function<float()> music = [] { return 0.2f * noise(); };
static Take run(double seconds, const Fx& fx, bool withSub = true) {
    static SharedScratchpad pad;
    Take t;
    for (size_t n = 0; n < seconds * rate; n += 256) {
        float in[512], main[512], sub[512];
        for (int i = 0; i < 256; i++, at++) { const float x = music(); in[2 * i] = in[2 * i + 1] = x; fx(x, main[2 * i], sub[2 * i]); main[2 * i + 1] = main[2 * i]; sub[2 * i + 1] = sub[2 * i]; }
        const std::vector<float> was(in, in + 512), m0(main, main + 512);
        g_compare.input(in, nullptr, 256, pad, volume);
        for (int i = 0; i < 512; i++) if (in[i] != was[i]) { check(false, "the input is only read"); return t; }
        g_compare.output(main, withSub ? sub : nullptr, 256, pad, settled);
        for (int i = 0; i < 256; i++) { t.in.push_back(m0[2 * i]); t.out.push_back(main[2 * i]); t.sub.push_back(sub[2 * i]); }
        static double ms = 1000; ms += 256000.0 / rate; g_ms = (uint32_t)ms;
    }
    return t;
}
/** Level of the last part of it against what went in. */
static double trim(const Take& t, double last = 0.05) {
    double a = 0, b = 0;
    for (size_t i = t.in.size() - (size_t)(last * rate); i < t.in.size(); i++) { a += t.in[i] * t.in[i]; b += t.out[i] * t.out[i]; }
    return 10 * log10(b / a + 1e-20);
}

static bool ok(const Frames& f) { for (const Frame& x : f) if (x.cmd == CMD_ACK_RESPONSE) return x.data[0] == 0; return false; }
static Bytes told(const Frames& f) { Bytes b; for (const Frame& x : f) if (x.cmd == CMD_COMPARE_REPORT) b = x.data; return b; }
static float f32At(const Bytes& b, int i) { float v = NAN; if ((int)b.size() >= i + 4) memcpy(&v, &b[i], 4); return v; }
static bool pick(uint8_t slot, uint8_t flags = 0) { return ok(send(CMD_COMPARE, MODULE_ID_SYSTEM, { slot, flags })); }

static void levels() {
    for (uint32_t r : { 44100u, 48000u, 96000u }) {
        rate = r; pl->init((int32_t)r, 2); g_compare.restart(r);
        check(pick(C::A), "started", r);
        Take t = run(2, gain(0)); check(t.in == t.out, "A alone: nothing is changed");
        pick(C::B); t = run(1, gain(6)); check(fabs(trim(t) + 6) < 0.1, "B is 6 dB louder: lowered within a second", trim(t));
        double first = 0; for (size_t i = 0; i < t.in.size(); i++) if (fabsf(t.out[i] - t.in[i]) > 0.02f * fabsf(t.in[i])) { first = (double)i / r; break; }
        check(first < 0.75, "from when on", first);
        pick(C::A); t = run(0.1, gain(0)); check(fabs(trim(t)) < 0.01, "back to A: at once at its own level", trim(t));
        pick(C::B); t = run(0.1, gain(6)); check(fabs(trim(t) + 6) < 0.1, "B again: at once at the level of A", trim(t));
        pick(C::A); run(0.5, gain(0));
        pick(C::B, C::NEW); t = run(2, gain(-4)); check(fabs(trim(t)) < 0.01, "another B, 4 dB quieter than A: it stays as it is", trim(t));
        pick(C::A); t = run(0.1, gain(0)); check(fabs(trim(t) + 4) < 0.1, "and A is lowered to it", trim(t));
        pick(C::OFF); run(0.1, gain(0)); t = run(0.5, gain(0)); check(t.in == t.out, "ended: nothing is changed");
    }
    rate = 48000; pl->init(rate, 2); g_compare.restart(rate);
}

/** What counts is how loud it sounds: bass less than treble, and the bass of the sub as much as that of the main path. */
static void weighting() {
    const auto tone = [](double hz) { return [hz] { return 0.1f * (float)sin(2 * M_PI * hz * at / rate); }; };
    const auto was = music;
    double phase = 0;
    const auto add = [&](double hz) { return Fx([&phase, hz](float x, float& m, float& s) { phase += 2 * M_PI * hz / rate; m = x + 0.1f * (float)sin(phase); s = 0; }); };
    music = tone(1000);
    pick(C::A); run(1, gain(0)); pick(C::B); Take t = run(1, add(40)); run(1, add(40));
    const Bytes low = told(send(CMD_COMPARE)); pick(C::B, C::NEW); run(2, add(4000)); const Bytes high = told(send(CMD_COMPARE));
    check(f32At(low, 8) > 0.2 && f32At(low, 8) < 1.2, "a tone of 40 Hz more: loudness, dB", f32At(low, 8));           // BS.1770: -7 dB at 40 Hz, +3.3 at 4 kHz
    check(f32At(high, 8) > 4.2 && f32At(high, 8) < 5.0, "a tone of 4 kHz more: loudness, dB", f32At(high, 8));
    music = tone(50);
    const Fx split = [](float x, float& m, float& s) { m = 0.6f * x; s = 0.8f * x; };                                   // the same power
    pick(C::B, C::NEW); run(0.5, split); t = run(1, split);
    check(fabs(f32At(told(send(CMD_COMPARE)), 8)) < 0.05 && fabs(trim(t)) < 0.05, "bass that moves to the sub", f32At(told(send(CMD_COMPARE)), 8));
    pick(C::B, C::NEW); t = run(2, [](float x, float& m, float& s) { m = x; s = 2 * x; });
    double a = 0, b = 0; for (size_t i = t.sub.size() - 4800; i < t.sub.size(); i++) { a += t.sub[i] * t.sub[i]; b += 4 * t.in[i] * t.in[i]; }
    check(fabs(10 * log10(a / b) + 7) < 0.1 && fabs(trim(t) + 7) < 0.1, "a louder sub: both outputs are lowered together", 10 * log10(a / b));
    pick(C::B, C::NEW); t = run(2, gain(3), false); check(fabs(trim(t) + 3) < 0.1, "no sub output", trim(t));
    pick(C::OFF); run(0.1, gain(0)); music = was;
}

static void moving() {
    pick(C::A); run(2, gain(0)); pick(C::B); run(2, gain(6));
    volume = 0.1f; Take t = run(2, gain(6)); check(fabs(trim(t) + 6) < 0.1, "the volume of the device does not count", trim(t));
    pick(C::A); t = run(0.1, gain(0)); check(fabs(trim(t)) < 0.1, "nor does it for the other one", trim(t));
    volume = 1e-5f; run(2, gain(0)); volume = 1; t = run(0.5, gain(0)); check(fabs(trim(t)) < 0.1, "nor when it is at Silent", trim(t));
    pick(C::B); run(0.5, gain(6));
    const auto was = music; music = [] { return 0.0f; }; run(5, gain(6)); music = was;
    t = run(0.02, gain(6)); check(fabs(trim(t, 0.02) + 6) < 0.1, "a pause in the music changes nothing", trim(t, 0.02));
    g_compare.restart(rate); t = run(0.1, gain(6)); check(fabs(trim(t) + 6) < 0.1, "a restart of the audio keeps what is known", trim(t));
    run(0.3, [](float, float& m, float& s) { m = s = NAN; }); pick(C::B, C::NEW); t = run(2, gain(9)); check(fabs(trim(t) + 9) < 0.1, "a NaN does not get stuck", trim(t));
    // An edit
    send(CMD_ENABLE_MODULE, MODULE_ID_EQ_DSP_1); t = run(1, gain(12)); check(fabs(trim(t) + 12) < 0.15, "another setting in B: measured anew", trim(t));
    send(CMD_SET_PARAM, MODULE_ID_MMPARAM_GAIN, Bytes{ 0 } + f32({ -3 }));
    t = run(0.3, gain(12)); check(fabs(trim(t) + 12) < 0.15, "turning the volume is no other setting", trim(t));
    run(3, gain(40)); t = run(20, gain(40)); check(fabs(trim(t) + C::TRIM_MAX) < 0.01, "at most so much", trim(t));
    settled = false; pick(C::B, C::NEW); t = run(2, gain(6)); check(fabs(trim(t)) < 0.01, "while another graph takes over nothing is measured", trim(t)); settled = true;
    pick(C::OFF); run(0.1, gain(0));
}

/** The other settings are on their way: silence, without a click. */
static void hush() {
    const auto was = music; music = [] { return 0.25f; };
    const auto jump = [](const Take& t) { double m = 0; for (size_t i = 1; i < t.out.size(); i++) m = std::max(m, (double)fabsf(t.out[i] - t.out[i - 1])); return m; };
    pick(C::A); run(0.5, gain(0));
    check(pick(C::B, C::HUSH), "silence asked for"); const Fx both = [](float x, float& m, float& s) { m = s = x; }; Take t = run(0.3, both);
    double quiet = 0; for (size_t i = 0; i < t.out.size(); i++) if (t.out[i] != 0) quiet = (double)(i + 1) / rate;
    check(quiet > 0.005 && quiet < 0.025 && t.sub.back() == 0, "silent after", quiet); check(jump(t) < 0.25 / 200, "fades", jump(t));
    pick(C::B); t = run(0.3, both); check(t.out.back() == t.in.back() && jump(t) < 0.25 / 200, "comes back when they are there", jump(t));
    music = was; pick(C::A); run(1, gain(0)); pick(C::B); run(1, gain(6));
    pick(C::A, C::HUSH); run(0.1, gain(6)); send(CMD_ENABLE_MODULE, MODULE_ID_EQ_DSP_1); run(0.3, gain(30)); pick(C::A); run(0.1, gain(0));
    pick(C::B, C::HUSH); run(0.1, gain(0)); send(CMD_DISABLE_MODULE, MODULE_ID_EQ_DSP_1); pick(C::B); t = run(0.1, gain(6));
    check(fabs(trim(t) + 6) < 0.1, "what comes while it is silent is no edit, and is not measured", trim(t));
    pick(C::A, C::HUSH); t = run(4.9, gain(0)); const double still = trim(t); t = run(0.3, gain(0));
    check(still < -100 && fabs(trim(t)) < 0.1, "the app never says more: it ends after 5 s", trim(t));
    pick(C::OFF); run(0.1, gain(0));
}

static void commands() {
    const auto no = [](Bytes b) { return !ok(send(CMD_COMPARE, MODULE_ID_SYSTEM, b)) && told(send(CMD_COMPARE))[0] == 0; };
    check(no({ 3, 0 }) && no({ 1 }) && no({ 1, 4 }) && no({ 0xFF, 0 }), "nonsense is refused");
    Bytes now = told(send(CMD_COMPARE)); check(now.size() == 16 && now == Bytes(16, 0), "no comparison");
    Frames f = send(CMD_COMPARE, MODULE_ID_SYSTEM, { 1, 0 }); now = told(f); check(ok(f) && now.size() == 16 && now[0] == 1 && now[1] == 0, "a report follows: nothing known yet");
    run(1, gain(2)); now = told(send(CMD_COMPARE)); check(now[0] == 1 && now[1] == 1 && fabs(f32At(now, 4) - 2) < 0.1 && f32At(now, 12) == 0, "A is known", f32At(now, 4));
    pick(C::B); run(1, gain(5)); now = told(send(CMD_COMPARE)); check(now[0] == 2 && now[1] == 3 && fabs(f32At(now, 8) - 5) < 0.1 && fabs(f32At(now, 12) + 3) < 0.1, "B too, and what it is lowered by", f32At(now, 12));
    Bytes dump = told(send(CMD_GET_ALL_STATE)); check(dump.size() == 16 && dump[0] == 2, "in the dump of the state");

    for (int i = 0; i < 20; i++) { run(1, gain(5)); send(CMD_COMPARE); g_compare.service(nullptr); } check(told(send(CMD_COMPARE))[0] == 2, "goes on while the app asks");
    run(9.5, gain(5)); g_compare.service(nullptr); check(g_compare.running(), "9.5 s without the app");
    run(1, gain(5)); g_compare.service(nullptr); run(0.1, gain(5)); const Take t = run(0.1, gain(5));
    check(!g_compare.running() && t.in == t.out, "10 s without it: ended, the level is back"); check(told(send(CMD_COMPARE)) == Bytes(16, 0), "and nothing is left of it");
}

int main() {
    startDevice();
    { const Take t = run(0.5, gain(0)); check(!g_compare.running() && t.in == t.out, "never asked for: all of it passes unchanged"); }
    levels(); weighting(); moving(); hush(); commands();
    return fails != 0;
}

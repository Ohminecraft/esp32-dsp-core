// The music over the frequency on the home page of the TFT (src/control/display/spectrum.*), and whether it is shown: stored with the brightness.
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "fake_nvs.h"
#define private public
#include "control/display/spectrum.h"
#undef private
#include "control/param/settings_manager.h"

HardwareSerial Serial, Serial0, Serial2;
void logPrintf(Print*, const char*, ...) {}
static int fails = 0;
static void check(bool ok, const char* name, const std::string& got = "") { printf("%s  spectrum: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) { printf("      %s\n", got.c_str()); fails++; } }

typedef std::function<void(double t, float* lr)> Sound;
static constexpr int P = Spectrum::POINTS;
static float hz(int i) { return 20.0f * powf(1000.0f, (float)i / (P - 1)); }
static int at(float f) { return (int)lroundf(160.0f * log10f(f / 20.0f) / 3.0f); }
static std::string n(float x) { char s[32]; snprintf(s, sizeof(s), "%.2f ", x); return s; }

/** A device that plays for so long, the picture every 33 ms. */
struct Device {
    std::unique_ptr<Spectrum> s{ new Spectrum };
    uint32_t fs; size_t block; double t = 0; int16_t q[P];
    Device(uint32_t rate, size_t frames = 256) : fs(rate), block(frames) { s->begin(); s->want(true); }
    void play(int pictures, const Sound& sound, bool second = false) {
        std::vector<float> a(2 * block), none(2 * block);
        for (int k = 0; k < pictures; k++) {
            for (size_t done = 0; done < fs * 33 / 1000; done += block) {
                for (size_t i = 0; i < block; i++, t += 1.0 / fs) sound(t, &a[2 * i]);
                s->feed(second ? none.data() : a.data(), second ? a.data() : nullptr, block, fs);
            }
            s->update(33, q);
        }
    }
    float db(int i) const { return q[i] / 64.0f; }
    int top() const { int m = 0; for (int i = 1; i < P; i++) if (q[i] > q[m]) m = i; return m; }
};
static Sound sine(float f, float l = 1, float r = 1) { return [=](double t, float* x) { const float s = (float)sin(2 * M_PI * f * t); x[0] = l * s; x[1] = r * s; }; }

static void tones() {
    std::string where, level;
    for (uint32_t fs : { 44100u, 48000u, 96000u }) for (float f : { 31.5f, 50.0f, 80.0f, 200.0f, 690.0f, 1000.0f, 1390.0f, 3000.0f, 9000.0f, 16000.0f }) {
        Device d(fs); d.play(20, sine(f));
        const int is = d.top();
        // Two of the points (1/16 octave each) around it, and a bass note not further than what 12 Hz can tell
        if (abs(is - at(f)) > (f < 60 ? 4 : 2)) where += n((float)fs) + n(f) + "at " + n(hz(is));
        const float loud = d.s->_w->db[at(f)];              // the line is rounded off, a single tone is lower there
        if (loud > 0.6f || loud < (f < 60 ? -2.5f : fs == 96000 && f > 8000 ? -2.5f : -1.5f) || d.db(is) < -6.0f) level += n((float)fs) + n(f) + "is " + n(loud) + n(d.db(is)) + "; ";
    }
    check(where.empty(), "a tone is where it belongs, at 44.1, 48 and 96 kHz", where);
    check(level.empty(), "and as loud as it is", level);

    Device one(48000), against(48000), second(48000), quiet(48000);
    one.play(20, sine(1000, 1, 0)); against.play(20, sine(1000, 1, -1)); second.play(20, sine(1000), true); quiet.play(20, sine(1000, 0.01f, 0.01f));
    const float full = second.db(at(1000)), a = one.db(at(1000)) - full, b = against.db(at(1000)) - full, c = quiet.db(at(1000)) - full;
    check(fabsf(a + 3) < 0.2f && fabsf(b) < 0.2f && fabsf(c + 40) < 0.3f, "one channel 3 dB less, opposite channels the same, 40 dB less are 40 dB, the second input counts", n(a) + n(b) + n(c));
    std::string far;
    for (int i = 0; i < P; i++) if (fabsf(log2f(hz(i) / 1000)) > 1.0f && second.db(i) > -50) far += n(hz(i)) + n(second.db(i));
    check(far.empty(), "an octave away from it is next to nothing", far);
}

static void noise() {
    uint32_t seed = 5;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed * 4.6566e-10f; };
    // Pink: white noise through Paul Kellet's filter, +-0.05 dB from 10 Hz on at 44.1 kHz
    float s[2][7] = {};
    auto pink = [&](double, float* x) { for (int c = 0; c < 2; c++) { float* b = s[c]; const float w = rnd(); b[0] = 0.99886f * b[0] + w * 0.0555179f; b[1] = 0.99332f * b[1] + w * 0.0750759f; b[2] = 0.96900f * b[2] + w * 0.1538520f;
        b[3] = 0.86650f * b[3] + w * 0.3104856f; b[4] = 0.55000f * b[4] + w * 0.5329522f; b[5] = -0.7616f * b[5] - w * 0.0168980f; x[c] = 0.05f * (b[0] + b[1] + b[2] + b[3] + b[4] + b[5] + b[6] + w * 0.5362f); b[6] = w * 0.115926f; } };
    Device d(44100);
    std::vector<double> sum(P);
    float jump = 0; int pictures = 0;
    for (int k = 0; k < 900; k++) {
        d.play(1, pink);
        if (k < 30) continue;
        pictures++;
        for (int i = 0; i < P; i++) sum[i] += pow(10, d.db(i) / 10);
        for (int i = 1; i < P; i++) jump = std::max(jump, fabsf(d.db(i) - d.db(i - 1)));
    }
    float lo = 99, hi = -99; std::string s1;
    for (int i = at(100); i < P; i++) { const float x = (float)(10 * log10(sum[i] / pictures)); lo = std::min(lo, x); hi = std::max(hi, x); if (i % 16 == 0) s1 += n(x); }
    check(hi - lo < 5, "pink noise is a level line from 100 Hz on", n(lo) + n(hi) + ": " + s1);
    check(jump < 2.5f, "smooth: from one point to the next one never more than a small step", n(jump));
}

static void time() {
    Device d(48000);
    const int i = at(1000);
    int16_t none[P];
    d.play(3, [](double, float* x) { x[0] = x[1] = 0; });
    const float before = d.db(i);
    d.play(3, sine(1000)); const float up = d.db(i);
    d.play(20, sine(1000)); const float full = d.db(i);
    d.play(10, [](double, float* x) { x[0] = x[1] = 0; }); const float down = d.db(i);
    check(before == Spectrum::SILENT && up > full - 12 && down < full - 7 && down > full - 13, "up within 0.1 s, down by 36 dB in a second", n(before) + n(up) + n(full) + n(down));
    d.play(100, [](double, float* x) { x[0] = x[1] = 0; });
    check(d.db(i) == Spectrum::SILENT, "then nothing is left", n(d.db(i)));

    d.play(20, sine(1000));
    for (int k = 0; k < 100; k++) d.s->update(33, none);
    check(none[i] == (int16_t)(Spectrum::SILENT * 64), "no clock: it comes down, too", n(none[i] / 64.0f));

    d.play(20, sine(1000)); d.s->want(false);
    for (int k = 0; k < 100; k++) d.s->update(33, none);
    d.s->want(true); d.play(1, [](double, float* x) { x[0] = x[1] = 0; });
    check(d.db(i) == Spectrum::SILENT, "looked at again: nothing from before", n(d.db(i)));

    d.play(5, [](double, float* x) { x[0] = NAN; x[1] = INFINITY; }); d.play(150, [](double, float* x) { x[0] = x[1] = 0; });
    check(d.db(i) == Spectrum::SILENT, "NaN and Inf leave no trace", n(d.db(i)));

    Spectrum empty; empty.update(33, none);
    check(!empty.there() && none[0] == (int16_t)(Spectrum::SILENT * 64), "without memory there is nothing, and nothing breaks");
}

/** What the page is made for: it follows a source that is turned up at once, one that is turned down after a while. */
static void scale() {
    auto beat = [](float level) { return [=](double t, float* x) { const double b = fmod(t, 0.5); x[0] = x[1] = (float)(level * exp(-b / 0.1) * sin(2 * M_PI * 100 * t)); }; };
    Sound off = [](double, float* x) { x[0] = x[1] = 0; };
    Device d(48000);
    auto top = [&] { return d.s->loudest(); };
    d.play(90, beat(0.5f)); const float loud = top();
    float lo = 99, hi = -99;
    for (int k = 0; k < 150; k++) { d.play(1, beat(0.5f)); lo = std::min(lo, top()); hi = std::max(hi, top()); }
    check(loud > -16 && loud < -5 && hi - lo < 1, "the loudest of the last seconds does not move with the beat", n(loud) + n(lo) + n(hi));
    d.play(60, beat(0.0158f)); const float still = top();          // 30 dB less, 2 s
    d.play(210, beat(0.0158f)); const float low = top();           // and 7 s more
    check(still > hi - 1 && fabsf(low - loud + 30) < 2, "a quieter source: the same for 3 s, then down to it", n(loud) + n(still) + n(low));
    d.play(900, off); const float pause = top();
    check(pause == low, "nothing plays: it stays", n(pause));
    d.play(20, beat(0.5f));
    check(fabsf(top() - loud) < 1.5f, "a loud one: there at once", n(top()));
    d.play(700, beat(0.003f));
    check(top() == Spectrum::QUIET, "but not down to any noise", n(top()));
}

/** Both tasks at once: the samples that are read are never the ones that are written. */
static void together() {
    Device d(48000);
    std::atomic<bool> stop{false};
    // A block every 0.3 ms, 18 times as fast as in the device: a picture that took longer than 5 ms here would read what is being written
    std::thread audio([&] { float a[512]; double t = 0; auto next = std::chrono::steady_clock::now(); while (!stop) { for (int i = 0; i < 256; i++, t += 1.0 / 48000) a[2 * i] = a[2 * i + 1] = (float)sin(2 * M_PI * 1000 * t); d.s->feed(a, nullptr, 256, 48000);
        next += std::chrono::microseconds(300); while (std::chrono::steady_clock::now() < next) std::this_thread::yield(); } });
    while (d.s->_at < 8192) std::this_thread::yield();
    int bad = 0; double us = 0;
    for (int k = 0; k < 500; k++) {
        const uint32_t was = d.s->_at;
        while (d.s->_at == was) std::this_thread::yield();
        const auto from = std::chrono::steady_clock::now();
        d.s->update(33, d.q);
        us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - from).count();
        bool good = d.s->_w->to[at(1000)] > -2;
        for (int i = 0; i < P; i++) good &= fabsf(log2f(hz(i) / 1000)) < 1.0f || d.s->_w->to[i] < -50;
        bad += !good;
    }
    stop = true; audio.join();
    check(bad < 10, "while the audio task goes on storing", std::to_string(bad) + " of 500 pictures");
    printf("      one picture: %.0f us on this computer\n", us / 500);
}

static void stored() {
    { SettingsManager s; s.init(); check(s.getSpectrum(), "shown unless somebody switched it off"); s.setBrightness(90); s.setSpectrum(false); }
    { SettingsManager s; s.init(); check(!s.getSpectrum() && s.getBrightness() == 90, "kept over a restart, with the brightness"); s.setSpectrum(true); }
    { SettingsManager s; s.init(); check(s.getSpectrum() && s.getBrightness() == 90, "and on again"); }
}

int main() {
    tones(); noise(); time(); scale(); together(); stored();
    return fails ? 1 : 0;
}

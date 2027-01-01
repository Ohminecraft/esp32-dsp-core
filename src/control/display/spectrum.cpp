/** @file spectrum.cpp — see spectrum.h */
#include "spectrum.h"

#ifdef HAS_DISPLAY

#include <math.h>
#include <string.h>
#include "../../utils/psram.h"

Spectrum g_spectrum;

static constexpr float RISE_MS = 30.0f, FALL = 0.036f;      // dB per ms
static constexpr float FLOOR = -100.0f;                     // below it is nothing to be seen
static constexpr uint32_t TOP_MS = 3000;                    // loudest() waits so long, so that it does not move with a beat,
static constexpr float TOP_FALL = 0.006f, PAUSE = -80.0f;   // then comes down, dB per ms, but not while nothing plays
static constexpr float NEAR = 2.0f;                         // dB: beats that are not all the same count as equally loud
static constexpr float LOWS = 700.0f;                       // Hz: up to here from the slow FFT, from an octave higher on from the fast one

bool Spectrum::begin() {
    if (_w) return true;
    _w = (Work*)PSRAM_MALLOC(sizeof(Work));
    if (!_w) return false;
    memset(_w, 0, sizeof(Work));
    for (uint32_t i = 0; i < N; i++) _w->window[i] = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * (float)i / N);
    for (uint32_t i = 0; i < N / 2; i++) { _w->turn[2 * i] = cosf(2.0f * (float)M_PI * (float)i / N); _w->turn[2 * i + 1] = -sinf(2.0f * (float)M_PI * (float)i / N); }
    for (float& d : _w->db) d = SILENT;
    return true;
}

void Spectrum::want(bool on) {
    if (!_w || on == _want.load(std::memory_order_relaxed)) return;
    if (on) { memset(_w->ring, 0, sizeof(_w->ring)); _slow = true; }         // what was there is old
    _want.store(on, std::memory_order_release);
}

void Spectrum::feed(const float* a, const float* b, size_t frames, uint32_t fs) {
    if (!_want.load(std::memory_order_acquire)) return;
    const size_t half = fs > 50000 ? 2 : 1;
    const float gain = 32767.0f / (float)half;
    uint32_t at = _at.load(std::memory_order_relaxed);
    for (size_t i = 0; i + half <= frames; i += half, at++) {
        int16_t* to = _w->ring + 2 * (at & (RING - 1));
        for (int c = 0; c < 2; c++) {
            float x = a[2 * i + c];
            if (half == 2) x += a[2 * i + 2 + c];
            if (b) { x += b[2 * i + c]; if (half == 2) x += b[2 * i + 2 + c]; }
            x *= gain;
            to[c] = (int16_t)(x > 32767.0f ? 32767.0f : x > -32767.0f ? x : -32767.0f);      // NaN: -32767
        }
    }
    _rate.store(fs / half, std::memory_order_relaxed);
    _at.store(at, std::memory_order_release);
}

/** z, which lies there in bit-reversed order. */
void Spectrum::fft() {
    float* z = _w->z;
    for (uint32_t i = 0; i < 2 * N; i += 8) {               // the first two stages need no multiplication
        const float ar = z[i] + z[i + 2], ai = z[i + 1] + z[i + 3], br = z[i] - z[i + 2], bi = z[i + 1] - z[i + 3];
        const float cr = z[i + 4] + z[i + 6], ci = z[i + 5] + z[i + 7], dr = z[i + 4] - z[i + 6], di = z[i + 5] - z[i + 7];
        z[i] = ar + cr;     z[i + 1] = ai + ci;     z[i + 4] = ar - cr; z[i + 5] = ai - ci;
        z[i + 2] = br + di; z[i + 3] = bi - dr;     z[i + 6] = br - di; z[i + 7] = bi + dr;
    }
    for (uint32_t half = 8; half < 2 * N; half *= 2) {      // floats in half a group
        const uint32_t step = 2 * N / half;
        for (uint32_t from = 0; from < 2 * N; from += 2 * half) {
            float *p = z + from, *q = p + half;
            const float* t = _w->turn;
            for (uint32_t k = 0; k < half; k += 2, p += 2, q += 2, t += step) {
                const float r = q[0] * t[0] - q[1] * t[1], i = q[0] * t[1] + q[1] * t[0];
                q[0] = p[0] - r; q[1] = p[1] - i;
                p[0] += r;       p[1] += i;
            }
        }
    }
}

/** L went in as the real part and R as the imaginary one: both together are in the bins k and N - k. */
void Spectrum::energy(float* to) {
    fft();
    const float* z = _w->z;
    const float scale = 8.0f / (3.0f * (float)N * (float)N * 32767.0f * 32767.0f);           // 3/8: what the window leaves
    to[0] = (z[0] * z[0] + z[1] * z[1]) * scale;
    for (uint32_t k = 1; k < N / 2; k++) {
        const float *a = z + 2 * k, *b = z + 2 * (N - k);
        to[k] = (a[0] * a[0] + a[1] * a[1] + b[0] * b[0] + b[1] * b[1]) * scale;
    }
}

/** From lo to hi, in bins: bin k goes from k - 0.5 to k + 0.5. */
static float between(const float* e, int bins, float lo, float hi) {
    lo = fmaxf(lo + 0.5f, 0.0f);
    hi = fminf(hi + 0.5f, (float)bins - 0.001f);
    const int a = (int)lo, b = (int)hi;
    if (a >= b) return hi > lo ? e[a] * (hi - lo) : 0.0f;
    float sum = e[a] * ((float)(a + 1) - lo) + e[b] * (hi - (float)b);
    for (int k = a + 1; k < b; k++) sum += e[k];
    return sum;
}

/** Each point takes half of its neighbours, so many times. */
static void round(float* y, int times) {
    static constexpr int LAST = Spectrum::POINTS - 1;
    while (times--) {
        float before = y[0];
        for (int i = 0; i <= LAST; i++) { const float is = y[i]; y[i] = 0.25f * (before + y[i < LAST ? i + 1 : LAST]) + 0.5f * is; before = is; }
    }
}

void Spectrum::measure(uint32_t at) {
    Work& w = *_w;
    const auto frame = [&w, at](uint32_t ago) { return w.ring + 2 * ((at - ago) & (RING - 1)); };
    // Goes through the places of the FFT in bit-reversed order
    const auto each = [&w](auto sample) {
        for (uint32_t i = 0, j = 0; i < N; i++) {
            sample(i, w.z + 2 * j);
            uint32_t bit = N / 2;
            while (j & bit) { j ^= bit; bit /= 2; }
            j |= bit;
        }
    };
    each([&](uint32_t i, float* z) { const int16_t* s = frame(N - i); z[0] = (float)s[0] * w.window[i]; z[1] = (float)s[1] * w.window[i]; });
    energy(w.high);
    if (_slow) each([&](uint32_t i, float* z) {             // every fourth of a triangle of 7 frames: nothing of 12 kHz is left that would appear at 0 Hz
        static const int8_t PART[] = { 1, 2, 3, 4, 3, 2, 1 };
        int l = 0, r = 0;
        for (uint32_t k = 0; k < 7; k++) { const int16_t* s = frame(4 * (N - i) + 3 - k); l += s[0] * PART[k]; r += s[1] * PART[k]; }
        const float g = w.window[i] / 16.0f;
        z[0] = (float)l * g; z[1] = (float)r * g;
    });
    if (_slow) energy(w.low);
    _slow = !_slow;

    const float fastBin = (float)_rate.load(std::memory_order_relaxed) / N, slowBin = fastBin / 4.0f;
    static constexpr float EDGE = 1.122462f, STEP = 1.0441206f;           // 1/6 octave, and from point to point: 1000^(1/160)
    float f = 20.0f;
    for (int i = 0; i < POINTS; i++, f *= STEP) {
        const auto band = [f](const float* e, float bin) { const float at = f / bin; return between(e, N / 2, fminf(at / EDGE, at - 1.0f), fmaxf(at * EDGE, at + 1.0f)); };
        const float high = f <= LOWS ? 0.0f : f >= 2.0f * LOWS ? 1.0f : f / LOWS - 1.0f;
        const float e = (high < 1.0f ? band(w.low, slowBin) * (1.0f - high) : 0.0f) + (high > 0.0f ? band(w.high, fastBin) * high : 0.0f);
        w.to[i] = e;
    }
    round(w.to, 4);                                         // the edges of the bands
    for (float& e : w.to) e = e > 1e-10f ? 10.0f * log10f(e) : FLOOR;
}

void Spectrum::follow(uint32_t dt) {
    float now = SILENT;
    for (float d : _w->line) now = fmaxf(now, d);
    if (now > _top - NEAR) { _top = fmaxf(_top, now); _topMs = 0; }
    else if (now > PAUSE && (_topMs += dt) > TOP_MS) _top = fmaxf(fmaxf(now, QUIET), _top - TOP_FALL * (float)dt);
}

void Spectrum::update(uint32_t dt, int16_t* db) {
    if (!_w) { for (int i = 0; i < POINTS; i++) db[i] = (int16_t)(SILENT * 64.0f); return; }
    const uint32_t at = _at.load(std::memory_order_acquire);
    _idleMs = at == _seen ? _idleMs + dt : 0;
    _seen = at;
    const bool music = _idleMs < 100;                       // else there is no clock
    if (music) measure(at);
    const float rise = 1.0f - expf(-(float)dt / RISE_MS), fall = FALL * (float)dt;
    for (int i = 0; i < POINTS; i++) {
        float& is = _w->db[i];
        const float to = music && _w->to[i] > FLOOR ? _w->to[i] : SILENT;
        is = to > is ? is + (to - is) * rise : fmaxf(to, is - fall);
    }
    // No corners in the line that is drawn, also not where a part that falls meets one that has just come up
    memcpy(_w->line, _w->db, sizeof(_w->line));
    round(_w->line, 16);
    follow(dt);
    for (int i = 0; i < POINTS; i++) db[i] = (int16_t)lroundf(_w->line[i] * 64.0f);
}

#endif // HAS_DISPLAY

/**
 * @file k_meter.h
 * @brief How loud music is after ITU-R BS.1770: K-weighting, then the power of both channels in steps of 100 ms
 *
 * Used by Loudness, by the Leveler and by the comparison of two settings.
 */

#ifndef K_METER_H
#define K_METER_H

#include "biquad.h"
#include <math.h>
#include <string.h>

class KMeter {
public:
    static constexpr int   LAST = 30;                   // steps of the short-term value: 3 s
    static constexpr float OFFSET = -0.648f;            // -0.691 of BS.1770, and 0.043 that its high-pass has above 1

    float momentary = 0.0f, shortTerm = 0.0f;           // mean power over 400 ms and 3 s, or since the reset

    void setForm(uint8_t form) { _shelf.setForm(form); _rumble.setForm(form); }

    /** BS.1770 gives coefficients for 48 kHz. As analog filters they are a shelf of 4 dB whose poles are at 1682 Hz and a high-pass at
     *  38.1 Hz (Q 0.5). The shelf here is named by its middle. */
    void design(int32_t rate) {
        const float fs = (float)rate, pi = (float)M_PI;
        const float middle = tanf(pi * 1681.974f / fs) / powf(10.0f, 3.99984f / 80.0f);
        _shelf.design(EQ_FILTER_TYPE_HIGH_SHELF, atanf(middle) * fs / pi, 1.0002f, 3.99984f, fs);
        _rumble.design(EQ_FILTER_TYPE_HIGH_PASS, 38.13547f, 0.500327f, 0.0f, fs);
        _step = rate / 10;
    }

    void reset() {
        _shelf.reset();
        _rumble.reset();
        _filled = _at = _have = 0;
        _sum = momentary = shortTerm = 0.0f;
        memset(_last, 0, sizeof(_last));
    }

    /** Steps so far, at most LAST. */
    int have() const { return _have; }

    /** One block; w1 and w2 are work buffers of n floats. After each 100 ms: step(mean power of these). The power is multiplied by `scale`.
     *  Returns the mean power of the block, without it. */
    template <class F> __attribute__((always_inline)) inline float block(const float* l, const float* r, float* w1, float* w2, int n, float scale, F&& step) {
        _shelf.processPlanarTo(l, r, w1, w2, n);
        _rumble.processPlanar(w1, w2, n);
        float power = 0.0f;
        for (int i = 0; i < n; ) {
            const int to = n - i < _step - _filled ? n : i + _step - _filled;
            float sum = 0.0f;
            _filled += to - i;
            for (; i < to; i++) sum += w1[i] * w1[i] + w2[i] * w2[i];
            _sum  += sum;
            power += sum;
            if (_filled == _step) step(next(scale));
        }
        return power / (float)n;
    }

private:
    __attribute__((always_inline)) inline float next(float scale) {
        const float power = _sum / (float)_step * scale;
        _sum    = 0.0f;
        _filled = 0;
        _last[_at] = power < 1e6f ? power : 0.0f;       // also NaN
        const float now = _last[_at];
        _at = _at + 1 < LAST ? _at + 1 : 0;
        if (_have < LAST) _have++;
        float sum = 0.0f, last4 = 0.0f;
        for (int k = 1; k <= _have; k++) {
            sum += _last[_at >= k ? _at - k : _at - k + LAST];
            if (k == 4) last4 = sum;
        }
        shortTerm = sum / (float)_have;
        momentary = _have < 4 ? shortTerm : 0.25f * last4;
        return now;
    }

    Biquad _shelf, _rumble;
    int    _step = 4800, _filled = 0;                   // frames in 100 ms
    float  _sum  = 0.0f;
    float  _last[LAST] = {};
    int    _at = 0, _have = 0;
};

#endif // K_METER_H

/** @file mix_input.cpp — see mix_input.h */
#include "mix_input.h"
#include <string.h>
#include "../utils/psram.h"

bool MixInput::begin(uint8_t mixer, uint8_t late, float gain, bool sync) {
    _mixer = mixer;
    _gain  = _target = gain;
    _sync  = _syncTo = sync;
    if (!late) return true;
    _size = (size_t)late * MIX_LATE_MAX + DSP_FRAME_SIZE;
    _ring = (float*)PSRAM_MALLOC(_size * 2 * sizeof(float));
    return _ring != nullptr;
}

MixInput::~MixInput() { if (_ring) PSRAM_FREE(_ring); }

// d = g * a, or d += g * a, on n frames; g moves by `step` per frame
static void IRAM_ATTR scale(float* d, const float* a, size_t n, bool add, float g, float step) {
    if (step != 0.0f) {
        for (size_t i = 0; i < n; i++) {
            g += step;
            const float l = g * a[2 * i], r = g * a[2 * i + 1];
            d[2 * i]     = add ? d[2 * i] + l : l;
            d[2 * i + 1] = add ? d[2 * i + 1] + r : r;
        }
    } else if (add) {
        if (g != 0.0f) for (size_t i = 0; i < 2 * n; i++) d[i] += g * a[i];
    } else if (g != 1.0f) {
        for (size_t i = 0; i < 2 * n; i++) d[i] = g * a[i];
    } else if (d != a) {
        memcpy(d, a, n * 2 * sizeof(float));
    }
}

void IRAM_ATTR MixInput::mix(float* dst, const float* src, size_t n, bool add, size_t delay) {
    if (n == 0) return;
    const bool  other = _ring && _sync != _syncTo;       // to silence with the delay it had
    const float to = other ? 0.0f : _target, step = (to - _gain) / (float)n;
    float g = _gain;
    _gain = to;
    if (!_sync) delay = 0;
    _sync = _syncTo;
    if (!_ring || n > _size) { scale(dst, src, n, add, g, step); return; }

    // The ring is fed even when the delay is 0, so that a new delay reads real history
    const size_t w = _w, first = n < _size - w ? n : _size - w;
    memcpy(_ring + 2 * w, src, first * 2 * sizeof(float));
    memcpy(_ring, src + 2 * first, (n - first) * 2 * sizeof(float));
    _w = w + n < _size ? w + n : w + n - _size;
    const size_t had = _valid;
    _valid = had + n < _size ? had + n : _size;
    if (delay == 0) { scale(dst, src, n, add, g, step); return; }
    if (delay > _size - n) delay = _size - n;

    size_t i = delay > had ? (delay - had < n ? delay - had : n) : 0;       // nothing there yet: silence
    if (!add) memset(dst, 0, i * 2 * sizeof(float));
    g += step * (float)i;
    size_t at = w + _size - delay + i;
    if (at >= _size) at -= _size;
    while (i < n) {
        const size_t run = n - i < _size - at ? n - i : _size - at;
        scale(dst + 2 * i, _ring + 2 * at, run, add, g, step);
        g  += step * (float)run;
        i  += run;
        at  = 0;
    }
}

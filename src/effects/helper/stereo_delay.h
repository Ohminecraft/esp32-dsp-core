/**
 * @file stereo_delay.h
 * @brief In-place delay of an interleaved buffer through a ring buffer (lookahead).
 */

#ifndef STEREO_DELAY_H
#define STEREO_DELAY_H

#include <stddef.h>
#include <esp_attr.h>

// ring: capacity frames x 2 floats; delay must be < capacity. Mono input is stored in both slots.
static inline void IRAM_ATTR stereoDelayInPlace(float* __restrict samples, size_t frames, int numCh,
                                                float* __restrict ring, int capacity, int delay,
                                                int& writeIdx)
{
    int w = writeIdx;
    for (size_t i = 0; i < frames; i++) {
        float* s = samples + i * (size_t)numCh;
        ring[2 * w]     = s[0];
        ring[2 * w + 1] = (numCh > 1) ? s[1] : s[0];
        int r = w - delay;
        if (r < 0) r += capacity;
        s[0] = ring[2 * r];
        if (numCh > 1) s[1] = ring[2 * r + 1];
        if (++w >= capacity) w = 0;
    }
    writeIdx = w;
}

#endif // STEREO_DELAY_H

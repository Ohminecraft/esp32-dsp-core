/**
 * @file dynamics_processor.h
 * @brief Common state and math for dynamic range processors (Compander, DRC, etc.)
 */

#ifndef DYNAMICS_PROCESSOR_H
#define DYNAMICS_PROCESSOR_H

#include "fixed_math.h"

/**
 * Peak level of the exact kind (hidden parameter `measure`). The classic follower takes the attack or the release for every
 * sample of the wave, so it stays below the peak of a tone by an amount that depends on the ratio of the two times and on the
 * frequency. Here the peak itself is held over the longest half wave (25 ms, 20 Hz; hidden parameter `hold`) and then falls with the release time;
 * the level goes up to it with the attack time and down with it.
 */
struct PeakHold {
    float peak = 0.0f;
    int   left = 0;                     // samples for which it is still held

    void reset() { peak = 0.0f; left = 0; }
    static int samples(int32_t sampleRate, float releaseMs, float holdMs) { return (int)((releaseMs < holdMs ? releaseMs : holdMs) * 0.001f * (float)sampleRate); }
    /** The next level after a sample with the magnitude x. fall = 1 - coefficient of the release. */
    __attribute__((always_inline)) inline float step(float x, float level, int hold, float attack, float fall) {
        if (x >= 0.99f * peak) { if (x > peak) peak = x; left = hold; }        // the samples miss the top of a wave by a little
        else if (left > 0)     left--;
        else                   peak *= fall;
        return peak > level ? level + attack * (peak - level) : peak;
    }
};

struct EnvelopeState {
    float envelope = 0.0f;
    float gainLinear = 1.0f;
    int decimCount = 0;
    PeakHold top;                       // only the exact kind uses it

    inline void reset() {
        envelope = 0.0f;
        gainLinear = 1.0f;
        decimCount = 0;
        top.reset();
    }
};

class DynamicsProcessor {
public:
    /**
     * Compute slope given a ratio in Q88 format (where 100 = 1.00:1)
     * e.g., ratio = 400 -> slope = 1 - 1/4 = 0.75
     */
    static inline float ratioToSlope(int32_t ratio_q88) {
        float r = (float)ratio_q88 / 100.0f;
        if (r < 0.01f) r = 0.01f;
        return 1.0f - (1.0f / r);
    }
    
    /**
     * Compute envelope coefficient from ms and sample rate
     */
    static inline float calcCoeff(int32_t sampleRate, int32_t ms) {
        return calc_envelope_coeff(sampleRate, ms);
    }
};

#endif // DYNAMICS_PROCESSOR_H

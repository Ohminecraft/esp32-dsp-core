/**
 * @file headroom_guard.h
 * @brief Peak-safe scaling for an *added* signal component (bass boost, harmonics).
 *
 * Problem: when a module computes  out = x + inc  (inc = boost / harmonics) and x is already
 * near full scale, the sum exceeds 1.0 and a downstream hard clip distorts the WHOLE signal.
 *
 * Solution: find the largest scale s in [0,1] such that |x + s*inc| <= ceil, and apply it to
 * `inc` only. The dry signal is never touched, and the guard has an instant attack, so the sum
 * can never exceed `ceil` because of this module (as long as |x| <= ceil itself).
 *
 * Typical use (per frame, channels linked so the stereo image does not move):
 *
 *     float sT = 1.0f;
 *     for (ch...) sT = min(sT, boost_headroom_scale(x[ch], inc[ch], HEADROOM_CEIL));
 *     guard = headroom_guard_step(guard, sT, relCoeff);
 *     for (ch...) out[ch] = x[ch] + guard * inc[ch];
 */

#ifndef HEADROOM_GUARD_H
#define HEADROOM_GUARD_H

#include <esp_attr.h>

// Just below full scale; leaves ~0.04 dB so that float rounding never lands on 1.0000001.
#define HEADROOM_CEIL 0.995f

/**
 * Largest s in [0,1] with |x + s*inc| <= ceil.
 * The division only runs on the (rare) overshoot path, never in the common case.
 */
__attribute__((always_inline)) static inline float IRAM_ATTR
boost_headroom_scale(float x, float inc, float ceil)
{
    const float y = x + inc;
    if (y <= ceil && y >= -ceil) return 1.0f;           // common case: fits, no work

    const float target  = (y > 0.0f) ? ceil : -ceil;    // the rail we would cross
    const float allowed = target - x;                   // room left before that rail
    // allowed and inc share a sign unless x is already beyond the rail -> no room at all.
    if (allowed * inc <= 0.0f) return 0.0f;
    return allowed / inc;                               // |allowed| < |inc| => result in (0,1)
}

/**
 * One-pole guard: instant attack (follow the minimum immediately), exponential release.
 * The release can never rise above the instantaneous target, otherwise the sum would be allowed
 * to overshoot the ceiling by (guard step * inc) on the way up.
 * @param guard   previous smoothed scale in [0,1]
 * @param target  instantaneous required scale from boost_headroom_scale()
 * @param relCoeff release coefficient, 1 - exp(-1/(fs*tau))
 */
__attribute__((always_inline)) static inline float IRAM_ATTR
headroom_guard_step(float guard, float target, float relCoeff)
{
    if (target <= guard) return target;
    const float up = guard + (1.0f - guard) * relCoeff;
    return (up < target) ? up : target;
}

#endif // HEADROOM_GUARD_H

/**
 * @file fixed_math.h
 * @brief Math operations for real-time DSP processing (Float32 optimized)
 */

#ifndef FIXED_MATH_H
#define FIXED_MATH_H

#include "dsp_types.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <esp_attr.h>

// ============================================================================
// Basic Math Helpers
// ============================================================================

__attribute__((always_inline)) static inline float IRAM_ATTR fast_abs(float x) {
    return (x < 0.0f) ? -x : x;
}

// ============================================================================
// Some Conversion Function
// ============================================================================

static inline float db_to_linear_gain(float db) {
    if (db <= -96.0f) return 0.0f;
    return powf(10.0f, db / 20.0f);
}

static inline float linear_to_db(float linear) {
    if (linear <= 0.0000158489f) return -96.0f; // Floor at -96dB
    return 20.0f * log10f(linear);
}

/**
 * Fast log2 approximation using IEEE754 float representation, with a parabolic
 * correction on the mantissa. Max error ~0.008 (~0.05 dB when used for levels).
 */
__attribute__((always_inline)) static inline float IRAM_ATTR fast_log2(float x) {
    union { float f; uint32_t i; } u = {x};
    const float m = (float)(u.i & 0x007FFFFF) * (1.0f / (float)(1 << 23));   // mantissa fraction
    return (float)((int32_t)(u.i) - (int32_t)0x3F800000) * (1.0f / (float)(1 << 23))
           + 0.3466f * m * (1.0f - m);
}

/**
 * Fast linear amplitude to dBFS.
 * Uses IEEE754 bit trick instead of log10f.
 * 20*log10(x) = 20 * log2(x) / log2(10) ≈ 6.0206 * log2(x)
 */
__attribute__((always_inline)) static inline float IRAM_ATTR fast_linear_to_db(float linear) {
    if (!(linear > 1e-7f)) return -140.0f; // Handles NaN/Inf/0
    return 6.0206f * fast_log2(linear);
}

/**
 * Fast energy-squared to dBFS (eliminates sqrtf entirely).
 * 20*log10(sqrt(E²)) = 10*log10(E²) = 3.0103 * log2(E²)
 */
__attribute__((always_inline)) static inline float IRAM_ATTR fast_energy_sq_to_db(float energySq) {
    if (energySq <= 1e-12f) return -96.0f;
    return 3.0103f * fast_log2(energySq);
}

/**
 * Fast dB to linear gain approximation via IEEE754 bit trick.
 * 10^(dB/20) = 2^(dB/6.0206)
 * Max error ~0.03 dB (parabolic correction on the mantissa).
 */
__attribute__((always_inline)) static inline float IRAM_ATTR fast_db_to_gain(float db) {
    if (!(db > -140.0f)) return 0.0f; // Handles NaN/Inf/Small
    if (db >= 40.0f) return 100.0f;  // Safe ceiling (40dB boost max)
    
    const float log2_gain = db * 0.1660964f; // 1/6.0206
    union { float f; int32_t i; } u;
    const int32_t shift = (int32_t)(log2_gain * 8388608.0f);
    const float frac = (float)(shift & 0x007FFFFF) * (1.0f / 8388608.0f);
    u.i = shift - (int32_t)(frac * (1.0f - frac) * (0.3431f * 8388608.0f)) + 0x3F800000;
    
    if (u.i < 0x00800000) return 0.0f; // Underflow
    return u.f;
}

/**
 * The same two again where an error of 0.05 dB is too much: below 0.0005 dB from -139 to 40 dB, for about 10 instructions more.
 * log2(1 + m) = m + m(1 - m) q(m) and 2^f = 1 + f - f(1 - f) r(f) are right at both ends of an octave, so there is no step.
 */
__attribute__((always_inline)) static inline float IRAM_ATTR exact_linear_to_db(float linear) {
    if (!(linear > 1e-7f)) return -140.0f;
    union { float f; int32_t i; } u = { linear };
    const float e = (float)((u.i >> 23) - 127);
    u.i = (u.i & 0x007FFFFF) | 0x3F800000;
    const float m = u.f - 1.0f;
    const float q = 0.441917032f + m * (-0.267179400f + m * (0.148426607f - 0.045149013f * m));
    return 6.02059991f * (e + (m + m * (1.0f - m) * q));
}
__attribute__((always_inline)) static inline float IRAM_ATTR exact_db_to_gain(float db) {
    if (!(db > -140.0f)) return 0.0f;
    if (db >= 40.0f) return 100.0f;
    const float x = db * 0.166096405f;
    const int32_t e = (int32_t)x - (x < 0.0f);
    const float f = x - (float)e;
    union { float f; int32_t i; } u = { 1.0f + (f - f * (1.0f - f) * (0.306996077f + f * (0.065446258f + 0.013701999f * f))) };
    u.i += e * (1 << 23);
    return u.f;
}

/**
 * Convert Q8.8 dB value to linear float gain
 */
static inline float db_q88_to_linear_gain(int16_t db_q88) {
    return db_to_linear_gain(DB_Q8_TO_FLOAT(db_q88));
}

/**
 * Convert dB to sq
 */
static inline float db001_to_sq(int32_t db_001) {
    float db = (float)db_001 / 100.0f;
    return powf(10.0f, db / 10.0f);
}

// 1/sqrt(a) for a > 0, two Newton steps (~1e-5 relative error).
__attribute__((always_inline)) static inline float IRAM_ATTR fast_rsqrt(float a) {
    union { float f; uint32_t i; } u = { a };
    u.i = 0x5f3759dfu - (u.i >> 1);
    float y = u.f;
    const float h = 0.5f * a;
    y = y * (1.5f - h * y * y);
    y = y * (1.5f - h * y * y);
    return y;
}

// ============================================================================
// Envelope Follower & RMS
// ============================================================================

/**
 * Calculate attack/release coefficient.
 * alpha = 1 - exp(-1 / (sample_rate * time_ms / 1000))
 */
static inline float calc_envelope_coeff(int32_t sample_rate, int32_t time_ms) {
    if (time_ms <= 0) return 1.0f;
    float tau = (float)sample_rate * (float)time_ms / 1000.0f;
    return 1.0f - expf(-1.0f / tau);
}

/** The same for a time with a fraction, and for a filter that runs `rate` times a second. 0 ms = at once. */
static inline float calc_envelope_coeff_f(float rate, float time_ms) {
    if (!(time_ms > 0.0f)) return 1.0f;
    const float tau = rate * time_ms / 1000.0f;
    return 1.0f - expf(-1.0f / tau);
}

/**
 * Calculate attack/release coefficient for frame-based updates.
 * alpha = 1 - exp(-frame_size / (sample_rate * time_ms / 1000))
 */
static inline float calc_envelope_coeff_frame(int32_t sample_rate, int32_t frame_size, int32_t time_ms) {
    if (time_ms <= 0) return 1.0f;
    float tau = (float)sample_rate * (float)time_ms / 1000.0f;
    return 1.0f - expf(-(float)frame_size / tau);
}

/**
 * One-pole envelope follower step.
 * y[n] = y[n-1] + alpha * (x[n] - y[n-1])
 */
__attribute__((always_inline)) static inline float IRAM_ATTR envelope_follow(float current_env, float target_val, float alpha) {
    return current_env + alpha * (target_val - current_env);
}

/**
 * One-pole RMS squared update.
 */
__attribute__((always_inline)) static inline float IRAM_ATTR rms_update(float current_rms_sq, float sample, float coeff) {
    float sample_sq = sample * sample;
    return current_rms_sq + coeff * (sample_sq - current_rms_sq);
}


// ============================================================================
// Saturation / Clipping
// ============================================================================

/**
 * Hard clip to [-1.0, 1.0]
 */
__attribute__((always_inline)) static inline float IRAM_ATTR sat_float(float x) {
    if (x > 1.0f) return 1.0f;
    if (x < -1.0f) return -1.0f;
    return x;
}

/**
 * Soft clip using cubic polynomial: y = 1.5*x - 0.5*x^3
 */
__attribute__((always_inline)) static inline float IRAM_ATTR soft_clip_cubic(float x) {
    if (x > 1.0f) return 1.0f;
    if (x < -1.0f) return -1.0f;
    // 1.5*x - 0.5*x^3
    return x * (1.5f - 0.5f * x * x);
}

#endif // FIXED_MATH_H

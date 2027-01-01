/**
 * @file biquad.h
 * @brief Second-order filter (Float32), calculated in one of two forms with the same curve:
 *
 *   FILTER_BIQUAD  transposed direct form II, b0 b1 b2 a1 a2. Its poles are the difference of numbers close to each other, so
 *                  the lower the frequency and the higher the sample rate, the more rounding noise: a 20 Hz high-pass at
 *                  96 kHz has it 62 dB below the signal (float32 against float64 on a computer, test/host/test_filter.cpp).
 *   FILTER_SVF     state-variable filter with trapezoidal integrators (as published by Andrew Simper), transposed: the
 *                  signal goes in through the mix and comes out through the integrators. Same case: 123 dB below. About
 *                  twice the multiplications. The transposed one keeps ringing smoothly when the gain changes.
 */

#ifndef BIQUAD_H
#define BIQUAD_H

#include "dsp_types.h"
#include "../../utils/debug_log.h"
#include <esp_dsp.h>
#include <string.h>

/**
 * BQ_USE_TDF2
 *   1 (default): portable C, Transposed Direct Form II for ALL targets.
 *                Measured offline (float32 vs float64, same coefficients): much lower
 *                rounding noise on low-frequency filters than DF-II, and a far shorter
 *                ring-out when state is stale or a coefficient set is swapped.
 *   0          : previous behaviour on ESP32-S3 (ESP-DSP aes3 / ae32 asm, Direct Form II).
 *                Use only for A/B CPU benchmarking.
 */
#ifndef BQ_USE_TDF2
#define BQ_USE_TDF2 1
#endif

#if (dsps_biquad_f32_ae32_enabled == 1)

static inline float IRAM_ATTR dsps_biquad_sample_ae32(float x, const  float* coef, float* w)
{
    float d0, y;
    asm volatile (
        "lsi    f0, %[c], 0     \n"
        "lsi    f1, %[c], 4     \n"
        "lsi    f2, %[c], 8     \n"
        "lsi    f3, %[c], 12    \n"
        "lsi    f4, %[c], 16    \n"
        "neg.s  f3, f3          \n"
        "neg.s  f4, f4          \n"

        "lsi    f7, %[w], 0     \n"
        "lsi    f8, %[w], 4     \n"

        "mov.s  f9, %[x]        \n"
        "madd.s f9, f7, f3      \n"
        "madd.s f9, f8, f4      \n"

        "mul.s  f10, f1, f7     \n"
        "madd.s f10, f9, f0     \n"
        "madd.s f10, f2, f8     \n"

        "ssi    f7, %[w], 4     \n"
        "ssi    f9, %[w], 0     \n"

        "mov.s  %[y],  f10      \n"
        "mov.s  %[d0], f9       \n"

        : [y]  "=f" (y),
          [d0] "=f" (d0)
        : [x]  "f"  (x),
          [c]  "r"  (coef),
          [w]  "r"  (w)
        : "f0","f1","f2","f3","f4","f7","f8","f9","f10"
    );
    return y;
}

#endif // dsps_biquad_f32_ae32_enabled

#if (dsps_biquad_f32_arp4_enabled == 1)

static inline float IRAM_ATTR dsps_biquad_sample_arp4(float x, const float* coef, float* w)
{
    float y;
    asm volatile (
        "flw    fa1,  0(%[c])   \n"  // b0
        "flw    fa2,  4(%[c])   \n"  // b1
        "flw    fa3,  8(%[c])   \n"  // b2
        "flw    fa4, 12(%[c])   \n"  // a1
        "flw    fa5, 16(%[c])   \n"  // a2
        "fneg.s fa4, fa4        \n"  // -a1
        "fneg.s fa5, fa5        \n"  // -a2

        "flw    ft0, 0(%[w])    \n"  // w[0]
        "flw    ft1, 4(%[w])    \n"  // w[1]

        // d0 = x + (-a1)*w0 + (-a2)*w1
        "fmadd.s %[x], fa4, ft0, %[x]  \n"  // x = -a1*w0 + x
        "fmadd.s %[x], fa5, ft1, %[x]  \n"  // x = -a2*w1 + d0  → d0 in %[x]

        // y = b1*w0 + b0*d0 + b2*w1
        "fmul.s  ft2, fa2, ft0          \n"  // ft2  = b1*w0
        "fmadd.s ft2, fa1, %[x], ft2   \n"  // ft2 += b0*d0
        "fmadd.s ft2, fa3, ft1, ft2    \n"  // ft2 += b2*w1  → y

        // update delay line
        "fsw    ft0,  4(%[w])   \n"  // w[1] = w[0]
        "fsw    %[x], 0(%[w])   \n"  // w[0] = d0

        "fmv.s  %[y], ft2       \n"

        : [y] "=f" (y),
          [x] "+f" (x)       
        : [c] "r"  (coef),
          [w] "r"  (w)
        : "fa1","fa2","fa3","fa4","fa5","ft0","ft1","ft2"
    );
    return y;
}

#endif // dsps_biquad_f32_arp4_enabled

#if (dsps_biquad_f32_arp4_enabled == 1)
    #define dsps_biquad_f32_sample  dsps_biquad_sample_arp4

#elif (dsps_biquad_f32_ae32_enabled == 1)
    #define dsps_biquad_f32_sample  dsps_biquad_sample_ae32

#else
    static inline float IRAM_ATTR dsps_biquad_sample_ansi(float x, const float* c, float* w)
    {
        float d0 = x - c[3] * w[0] - c[4] * w[1];
        float y  = c[0] * d0 + c[1] * w[0] + c[2] * w[1];
        w[1] = w[0];
        w[0] = d0;
        return y;
    }
    #define dsps_biquad_f32_sample  dsps_biquad_sample_ansi
#endif

class Biquad {
public:
    Biquad() {
        memset(_coeffs, 0, sizeof(_coeffs));
        memset(_state, 0, sizeof(_state));
    }

    /** FilterForm from the next design on. What still rings goes over into the new form. */
    void setForm(uint8_t form) { _form = form; }
    bool isSvf() const { return _svf; }         // form of the coefficients that are in use

    // Kernels of the state-variable form, in == out is allowed. c, state: as in getCoeffs(), getState()
    static void svfStereo(const float* c, float* state, const float* inL, const float* inR, float* outL, float* outR, size_t numFrames);
    static void svfMono(const float* c, float* state, float* inOut, size_t numFrames);

    /**
     * Design coefficients from standard filter parameters.
     * @param type Filter type (EQFilterType)
     * @param f0 Center frequency in Hz
     * @param Q Q factor (dimensionless)
     * @param gain_dB Gain in dB (for peaking and shelving filters)
     * @param fs Sample rate in Hz
     */
    void design(EQFilterType type, float f0, float Q, float gain_dB, float fs);

    /**
     * Design coefficients from MVSilicon parameter structure.
     * @param params EQFilterParams structure containing filter parameters
     * @param sampleRate Sample rate in Hz
     */
    void designFromParams(const EQFilterParams& params, int32_t sampleRate);

    /**
     * 2nd-order all-pass. With Q = 0.7071 it equals LR4 low-pass + high-pass at the same f0.
     */
    void designAllPass(float f0, float Q, float fs);
    /** All-pass of 1st order: what the low-pass and the inverted high-pass of LR2 at the same f0 add up to. */
    void designAllPass1(float f0, float fs);

    /**
     * 2nd-order high-pass that lets `floor` (0..1, linear) through far below f0. Nothing is left at f0 * sqrt(floor), so below
     * f0 it is steeper than a plain high-pass.
     */
    void designHighPassFloor(float f0, float Q, float floor, float fs);

    /**
     * Process two planar arrays (L and R separated)
     * @param inOutL Left channel buffer (in-place)
     * @param inOutR Right channel buffer (in-place)
     * @param numFrames Number of samples per channel
     */
    inline void IRAM_ATTR processPlanar(float* __restrict inOutL, float* __restrict inOutR, size_t numFrames) {
        if (_svf) { svfStereo(_coeffs, _state, inOutL, inOutR, inOutL, inOutR, numFrames); return; }
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32) // ESP32 not have SIMD-optimized biquad, so use interleaved processing as fallback
            processPlanarTo(inOutL, inOutR, inOutL, inOutR, numFrames);
        #elif defined(CONFIG_IDF_TARGET_ESP32S3)// Use AES3-optimized biquad for best performance on ESP32-S3
            dsps_biquad_f32_aes3(inOutL, inOutL, numFrames, _coeffs, &_state[0]);
            dsps_biquad_f32_aes3(inOutR, inOutR, numFrames, _coeffs, &_state[2]);
        #else 
            dsps_biquad_f32(inOutL, inOutL, numFrames, _coeffs, &_state[0]);
            dsps_biquad_f32(inOutR, inOutR, numFrames, _coeffs, &_state[2]);
        #endif
    }

    /**
     * Stereo block filter, out of place (in == out is allowed). Coefficients and state live in
     * registers for the whole block: the per-sample form reloads them from memory every sample.
     * @param inL Left channel input
     * @param inR Right channel input
     * @param outL Left channel output
     * @param outR Right channel output
     * @param numFrames Number of samples per channel
     */
    inline void IRAM_ATTR processPlanarTo(const float* inL, const float* inR, float* outL, float* outR, size_t numFrames) {
        if (_svf) { svfStereo(_coeffs, _state, inL, inR, outL, outR, numFrames); return; }
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
            const float b0 = _coeffs[0], b1 = _coeffs[1], b2 = _coeffs[2];
            const float a1 = _coeffs[3], a2 = _coeffs[4];
            float l0 = _state[0], l1 = _state[1];
            float r0 = _state[2], r1 = _state[3];
            for (size_t i = 0; i < numFrames; i++) {
                const float xl = inL[i], xr = inR[i];
                const float yl = b0 * xl + l0;
                const float yr = b0 * xr + r0;
                l0 = b1 * xl - a1 * yl + l1;
                r0 = b1 * xr - a1 * yr + r1;
                l1 = b2 * xl - a2 * yl;
                r1 = b2 * xr - a2 * yr;
                outL[i] = yl;
                outR[i] = yr;
            }
            _state[0] = l0; _state[1] = l1;
            _state[2] = r0; _state[3] = r1;
        #else   // DF-II kernels (ESP-DSP) work in place only
            if (outL != inL) memcpy(outL, inL, numFrames * sizeof(float));
            if (outR != inR) memcpy(outR, inR, numFrames * sizeof(float));
            processPlanar(outL, outR, numFrames);
        #endif
    }

    /**
     * Two sections in series on one mono block, in ONE loop, so the FPU has two recursions to
     * overlap (one section alone stalls on its own feedback). Same result as a then b.
     * @param a First Biquad section
     * @param b Second Biquad section
     * @param buf Buffer to process (in-place)
     * @param numFrames Number of samples
     * @param channel Channel index (0 for Left, 1 for Right)
     */
    static inline void IRAM_ATTR processCascade2(Biquad& a, Biquad& b, float* __restrict buf, size_t numFrames, int channel) {
        if (a._svf || b._svf) {
            a.processPlanarChannel(buf, numFrames, channel);
            b.processPlanarChannel(buf, numFrames, channel);
            return;
        }
#if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
        const float a0 = a._coeffs[0], a1 = a._coeffs[1], a2 = a._coeffs[2], a3 = a._coeffs[3], a4 = a._coeffs[4];
        const float b0 = b._coeffs[0], b1 = b._coeffs[1], b2 = b._coeffs[2], b3 = b._coeffs[3], b4 = b._coeffs[4];
        float p0 = a._state[channel * 2], p1 = a._state[channel * 2 + 1];
        float q0 = b._state[channel * 2], q1 = b._state[channel * 2 + 1];
        for (size_t i = 0; i < numFrames; i++) {
            const float x = buf[i];
            const float y = a0 * x + p0;
            p0 = a1 * x - a3 * y + p1;
            p1 = a2 * x - a4 * y;
            const float z = b0 * y + q0;
            q0 = b1 * y - b3 * z + q1;
            q1 = b2 * y - b4 * z;
            buf[i] = z;
        }
        a._state[channel * 2] = p0; a._state[channel * 2 + 1] = p1;
        b._state[channel * 2] = q0; b._state[channel * 2 + 1] = q1;
#else
        a.processPlanarChannel(buf, numFrames, channel);
        b.processPlanarChannel(buf, numFrames, channel);
#endif
    }

    /**
     * Process a single planar array (e.g. just Left or just Right).
     * @param inOut Buffer to process
     * @param numFrames Number of samples
     * @param channel 0 for Left state, 1 for Right state
     */
    inline void IRAM_ATTR processPlanarChannel(float* __restrict inOut, size_t numFrames, int channel) {
        if (_svf) { svfMono(_coeffs, &_state[channel * 2], inOut, numFrames); return; }
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
            const float b0 = _coeffs[0], b1 = _coeffs[1], b2 = _coeffs[2];
            const float a1 = _coeffs[3], a2 = _coeffs[4];
            float s0 = _state[channel * 2], s1 = _state[channel * 2 + 1];
            for (size_t i = 0; i < numFrames; i++) {
                const float in  = inOut[i];
                const float out = b0 * in + s0;
                s0        = b1 * in - a1 * out + s1;
                s1        = b2 * in - a2 * out;
                inOut[i]  = out;
            }
            _state[channel * 2] = s0; _state[channel * 2 + 1] = s1;
        #elif defined(CONFIG_IDF_TARGET_ESP32S3)
            dsps_biquad_f32_aes3(inOut, inOut, numFrames, _coeffs, &_state[channel * 2]);
        #else // Support for other variant in future: use default dsps_biquad_f32 which may be optimized for that target
            dsps_biquad_f32(inOut, inOut, numFrames, _coeffs, &_state[channel * 2]);
        #endif
    }

    /**
     * Run two DIFFERENT filters at once: `left` on bufL (its channel-0 state) and `right` on bufR
     * (its channel-1 state). The two recursions are independent, so interleaving them in one loop
     * gives the in-order FPU two dependency chains to overlap, like the stereo kernel does for a
     * shared coefficient set. Used by LeftRightEQ where L and R have separate bands.
     * @param left Biquad instance for left channel
     * @param bufL Left channel buffer (in-place)
     * @param right Biquad instance for right channel
     * @param bufR Right channel buffer (in-place)
     * @param numFrames Number of samples
     */
    static inline void IRAM_ATTR processPlanarPair(Biquad& left, float* __restrict bufL,
                                                   Biquad& right, float* __restrict bufR, size_t numFrames) {
        if (left._svf || right._svf) {
            left.processPlanarChannel(bufL, numFrames, 0);
            right.processPlanarChannel(bufR, numFrames, 1);
            return;
        }
#if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
        const float lb0 = left._coeffs[0],  lb1 = left._coeffs[1],  lb2 = left._coeffs[2];
        const float la1 = left._coeffs[3],  la2 = left._coeffs[4];
        const float rb0 = right._coeffs[0], rb1 = right._coeffs[1], rb2 = right._coeffs[2];
        const float ra1 = right._coeffs[3], ra2 = right._coeffs[4];
        float ls0 = left._state[0],  ls1 = left._state[1];
        float rs0 = right._state[2], rs1 = right._state[3];
        for (size_t i = 0; i < numFrames; i++) {
            const float inL = bufL[i], inR = bufR[i];
            const float outL = lb0 * inL + ls0;
            const float outR = rb0 * inR + rs0;
            ls0 = lb1 * inL - la1 * outL + ls1;
            rs0 = rb1 * inR - ra1 * outR + rs1;
            ls1 = lb2 * inL - la2 * outL;
            rs1 = rb2 * inR - ra2 * outR;
            bufL[i] = outL;
            bufR[i] = outR;
        }
        left._state[0] = ls0;  left._state[1] = ls1;
        right._state[2] = rs0; right._state[3] = rs1;
#else
        // DF-II (ESP-DSP) state layout differs from TDF-II: never mix forms, use the native kernels.
        left.processPlanarChannel(bufL, numFrames, 0);
        right.processPlanarChannel(bufR, numFrames, 1);
#endif
    }

    /**
     * Process a single sample for a specific channel.
     * @param in Input sample
     * @param channel 0 for Left state, 1 for Right state
     */
    __attribute__((always_inline)) inline float IRAM_ATTR processSample(float in, int channel) {
        if (_svf) { svfMono(_coeffs, &_state[channel * 2], &in, 1); return in; }
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
            float *s  = &_state[channel * 2];
            float out = _coeffs[0] * in + s[0];
            s[0]      = _coeffs[1] * in - _coeffs[3] * out + s[1];
            s[1]      = _coeffs[2] * in - _coeffs[4] * out;
            return out;
        #elif defined(CONFIG_IDF_TARGET_ESP32S3)
            return dsps_biquad_sample_ae32(in, _coeffs, &_state[channel * 2]);
        #else
            return dsps_biquad_f32_sample(in, _coeffs, &_state[channel * 2]);
        #endif  
        return 0.0f; // Should never reach here, but silence on unsupported targets
    }

    void reset();

    const float* getCoeffs() const { return _coeffs; }

    void setState(float* state);
    const float* getState() const { return _state; }

private:
    // What a channel still rings with, in terms both forms have: the next sample without new input, and how far the one
    // after it goes on from there
    struct Ring { float next[2], sum[2]; };
    void takeRing(Ring& r) const;
    void giveRing(const Ring& r);
    bool designBiquad(EQFilterType type, float f0, float Q, float gain_dB, float fs);
    void designSvf(EQFilterType type, float f0, float Q, float gain_dB, float fs);
    void setSvf(float g, float k, float m0, float m1, float m2);

    // Coefficients. Biquad: b0, b1, b2, a1, a2. SVF with g = tan(pi f/fs), a = 1/(1 + g(g + k)): 2ga, 2g*ga, 2g(g + k)a, and
    // the mix m0, m1/2, m2/2 of the input into output, first and second integrator
    float _coeffs[6];
    // State: w1L, w2L, w1R, w2R
    float _state[4];
    uint8_t _form = FILTER_BIQUAD;      // wanted, for the next design
    bool    _svf  = false;              // form of _coeffs and _state
};

class BiquadProcess {
public:
    /**
     * Process two planar arrays (L and R separated) using ESP-DSP SIMD.
     * @param inOutL Left channel buffer (in-place)
     * @param inOutR Right channel buffer (in-place)
     * @param numFrames Number of samples per channel
     * @param coeffs Coefficient array (b0, b1, b2, a1, a2)
     * @param state State array (w1L, w2L, w1R, w2R)
     */
    inline void IRAM_ATTR processPlanar(float* __restrict inOutL, float* __restrict inOutR, size_t numFrames, const float* coeffs, float* state) {
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32) // ESP32 not have SIMD-optimized biquad, so use interleaved processing as fallback
            const float b0 = coeffs[0], b1 = coeffs[1], b2 = coeffs[2];
            const float a1 = coeffs[3], a2 = coeffs[4];
            float *sL = &state[0], *sR = &state[2];

            for (size_t i = 0; i < numFrames; i++) {
                float inL  = inOutL[i];
                float outL = b0 * inL + sL[0];
                sL[0]      = b1 * inL - a1 * outL + sL[1];
                sL[1]      = b2 * inL - a2 * outL;
                inOutL[i] = outL;

                float inR  = inOutR[i];
                float outR = b0 * inR + sR[0];
                sR[0]      = b1 * inR - a1 * outR + sR[1];
                sR[1]      = b2 * inR - a2 * outR;
                inOutR[i] = outR;
            }
        #elif defined(CONFIG_IDF_TARGET_ESP32S3)// Use AES3-optimized biquad for best performance on ESP32-S3
            dsps_biquad_f32_aes3(inOutL, inOutL, numFrames, const_cast<float*>(coeffs), &state[0]);
            dsps_biquad_f32_aes3(inOutR, inOutR, numFrames, const_cast<float*>(coeffs), &state[2]);
        #else 
            dsps_biquad_f32(inOutL, inOutL, numFrames, const_cast<float*>(coeffs), &state[0]);
            dsps_biquad_f32(inOutR, inOutR, numFrames, const_cast<float*>(coeffs), &state[2]);
        #endif
    }

    /**
     * Process a single planar array (e.g. just Left or just Right).
     * @param inOut Buffer to process
     * @param numFrames Number of samples
     * @param coeffs Coefficient array (b0, b1, b2, a1, a2)
     * @param state State array (w1, w2)
     * @param channel 0 for Left state, 1 for Right state
     */
    inline void IRAM_ATTR processPlanarChannel(float* __restrict inOut, size_t numFrames, const float* coeffs, float* state, int channel) {
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
            float *s = &state[channel * 2];
            for (size_t i = 0; i < numFrames; i++) {
                float in  = inOut[i];
                float out = coeffs[0] * in + s[0];
                s[0]      = coeffs[1] * in - coeffs[3] * out + s[1];
                s[1]      = coeffs[2] * in - coeffs[4] * out;
                inOut[i]  = out;
            }
        #elif defined(CONFIG_IDF_TARGET_ESP32S3)
            dsps_biquad_f32_aes3(inOut, inOut, numFrames, const_cast<float*>(coeffs), &state[channel * 2]);
        #else // Support for other variant in future: use default dsps_biquad_f32 which may be optimized for that target
            dsps_biquad_f32(inOut, inOut, numFrames, const_cast<float*>(coeffs), &state[channel * 2]);
        #endif
    }

    /**
     * Process a single sample for a specific channel.
     * @param in Input sample
     * @param coeffs Coefficient array (b0, b1, b2, a1, a2)
     * @param state State array (w1, w2)
     * @param channel 0 for Left state, 1 for Right state
     */
    __attribute__((always_inline)) inline float IRAM_ATTR processSample(float in, const float* coeffs, float* state, int channel) {
        #if BQ_USE_TDF2 || defined(CONFIG_IDF_TARGET_ESP32)
            float *s  = &state[channel * 2];
            float out = coeffs[0] * in + s[0];
            s[0]      = coeffs[1] * in - coeffs[3] * out + s[1];
            s[1]      = coeffs[2] * in - coeffs[4] * out;
            return out;
        #elif defined(CONFIG_IDF_TARGET_ESP32S3)
            return dsps_biquad_sample_ae32(in, const_cast<float*>(coeffs), &state[channel * 2]);
        #else
            return dsps_biquad_f32_sample(in, const_cast<float*>(coeffs), &state[channel * 2]);
        #endif  
        return 0.0f; // Should never reach here, but silence on unsupported targets
    }
};

#endif // BIQUAD_H
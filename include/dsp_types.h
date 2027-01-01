/**
 * @file dsp_types.h
 * @brief DSP Core type definitions (Refactored for Float32)
 */

#ifndef DSP_TYPES_H
#define DSP_TYPES_H

#include <stdint.h>
#include <esp_attr.h>

// ============================================================================
// Communication Format Macros
// ============================================================================

// dB value in Q8.8 format (e.g., -768 = -3.0dB, 640 = +2.5dB)
#define DB_Q8_TO_FLOAT(x)      ((float)(x) / 256.0f)
#define FLOAT_TO_DB_Q8(x)      ((int16_t)((x) * 256.0f))

// Q factor in Q6.10 format (e.g., 717 ≈ 0.70, 1024 = 1.0)
#define Q_Q610_TO_FLOAT(x)     ((float)(x) / 1024.0f)
#define FLOAT_TO_Q_Q610(x)     ((int16_t)((x) * 1024.0f))

static inline int32_t IRAM_ATTR floatToI32Sat(float x) {
    if (x >= 1.0f)  return INT32_MAX;
    if (x <= -1.0f) return INT32_MIN;
    return (int32_t)(x * 2147483648.0f);
}

// Channels of the sub output. The classic ESP32 has no memory to spare for the second one.
#ifndef SUB_OUT_CHANNELS
  #ifdef CONFIG_IDF_TARGET_ESP32
    #define SUB_OUT_CHANNELS 1
  #else
    #define SUB_OUT_CHANNELS 2
  #endif
#endif

// ============================================================================
// EQ Filter Types
// ============================================================================

typedef enum {
    EQ_FILTER_TYPE_PEAKING = 0,
    EQ_FILTER_TYPE_LOW_SHELF,
    EQ_FILTER_TYPE_HIGH_SHELF,
    EQ_FILTER_TYPE_LOW_PASS,
    EQ_FILTER_TYPE_HIGH_PASS,
    EQ_FILTER_TYPE_BAND_PASS,
    EQ_FILTER_TYPE_NOTCH,
    EQ_FILTER_TYPE_LOW_PASS_ORDER1,
    EQ_FILTER_TYPE_HIGH_PASS_ORDER1,
    // With a slope, see helper/eq_band.h: an even distance from the first is a low-pass
    EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH,
    EQ_FILTER_TYPE_HIGH_PASS_BUTTERWORTH,
    EQ_FILTER_TYPE_LOW_PASS_BESSEL,
    EQ_FILTER_TYPE_HIGH_PASS_BESSEL,
    EQ_FILTER_TYPE_LOW_PASS_CHEBYSHEV,
    EQ_FILTER_TYPE_HIGH_PASS_CHEBYSHEV,
    EQ_FILTER_TYPE_ALL_PASS,
    EQ_FILTER_TYPE_COUNT        // at most 32: presets and the protocol have 5 bits for it
} EQFilterType;

// How a second-order filter is calculated (helper/biquad.h). The numbers are stored in presets.
enum FilterForm : uint8_t {
    FILTER_BIQUAD = 0,      // transposed direct form II: the cheaper one
    FILTER_SVF    = 1       // state-variable: the same curve with far less rounding noise at low frequencies
};

// EQ Filter Parameters. The presets of older firmware hold it as it stands in memory: its size and the places of the others must stay
typedef struct {
    uint8_t  enabled;   // 0 or 1
    uint8_t  slope;     // Butterworth, Bessel and Chebyshev: 0 to 3 = 12, 24, 36, 48 dB per octave
    int16_t  type;      // EQFilterType enum
    uint16_t f0;        // Center frequency Hz
    int16_t  Q;         // Quality factor, Q6.10 format. Chebyshev: the ripple in dB, same format
    int16_t  gain;      // Gain in dB, Q8.8 format
} EQFilterParams;

// ============================================================================
// DRC & Crossover Types
// ============================================================================

// DRC Modes (simplified to 3 modes)
typedef enum {
    DRC_MODE_FULLBAND = 0,   // Single fullband compressor
    DRC_MODE_2BAND,          // 2-band with 1 crossover
    DRC_MODE_3BAND           // 3-band with 2 crossovers
} DRCMode;

// Crossover Filter Types
typedef enum {
    DRC_CF_BUTTERWORTH_1 = 0,  // Butterworth order 1
    DRC_CF_LR2,                // Linkwitz-Riley order 2
    DRC_CF_LR4,                // Linkwitz-Riley order 4
    DRC_CF_QCTRL_2             // Q-controller order 2
} DRCCrossoverType;

#endif // DSP_TYPES_H
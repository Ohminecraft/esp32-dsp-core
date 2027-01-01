/**
 * @file eq_band.h
 * @brief What a band of an EQ consists of: one second-order filter, or a cascade of up to four
 *
 * Butterworth, Bessel and Chebyshev are low-passes and high-passes with 12, 24, 36 or 48 dB per octave, always 3 dB down at the
 * frequency of the band. Chebyshev has a ripple up to there in place of the Q (EQFilterParams::Q holds it in dB); far away from
 * the frequency it leaves the level as it is, and the ripple goes up from there.
 */

#ifndef EQ_BAND_H
#define EQ_BAND_H

#include "dsp_types.h"
#include "biquad.h"

static const int   EQ_BAND_SECTIONS = 4;
static const float EQ_RIPPLE_MIN = 0.1f, EQ_RIPPLE_MAX = 3.0f;

struct EqSection { EQFilterType type; float hz, q, db; bool svf; };      // svf: as a biquad it would not be that filter

inline bool eqHasSlope(int type)    { return type >= EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH && type <= EQ_FILTER_TYPE_HIGH_PASS_CHEBYSHEV; }
inline bool eqIsChebyshev(int type) { return type == EQ_FILTER_TYPE_LOW_PASS_CHEBYSHEV || type == EQ_FILTER_TYPE_HIGH_PASS_CHEBYSHEV; }
inline bool eqHasGain(int type)     { return type == EQ_FILTER_TYPE_PEAKING || type == EQ_FILTER_TYPE_LOW_SHELF || type == EQ_FILTER_TYPE_HIGH_SHELF; }

/** Its filters, one after another. Returns how many. */
int eqSections(const EQFilterParams& p, float fs, EqSection s[EQ_BAND_SECTIONS]);

// Type and slope in one byte, as in presets and in the protocol: bits 0-4 and 5-7
inline uint8_t eqTypeByte(const EQFilterParams& p)          { return (uint8_t)(p.type | p.slope << 5); }
inline void    eqTypeFrom(EQFilterParams& p, uint8_t byte)  { p.type = byte & 31; p.slope = byte >> 5; }
inline bool    eqTypeValid(uint8_t byte) { return (byte & 31) < EQ_FILTER_TYPE_COUNT && (byte >> 5) < (eqHasSlope(byte & 31) ? EQ_BAND_SECTIONS : 1); }

#endif // EQ_BAND_H

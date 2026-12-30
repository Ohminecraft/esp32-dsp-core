/**
 * @file menu_curve.h
 * @brief What an effect does to the sound, as curves in dB: over the frequency, or output over input level
 *
 * The filters are designed by the Biquad class itself, so the curve is that of the effect. Only the arithmetic is another one: with
 * the state-variable coefficients there is no difference of large numbers at low frequencies, float is enough.
 */
#ifndef MENU_CURVE_H
#define MENU_CURVE_H

#include "dsp_types.h"
#include "menu_params.h"

class MenuCurve {
public:
    static constexpr int   POINTS = 161;                    // 20 Hz to 20 kHz: 2 px each
    static constexpr int   LEVELS = 101;                    // -60 to 0 dB
    static constexpr float MIN_LEVEL = -60.0f;
    static float freqAt(int i);                             // Hz
    static float levelAt(int i) { return MIN_LEVEL * (1.0f - (float)i / (LEVELS - 1)); }

    /** Before the first curve, and after every change. */
    void setRate(float sampleRate);

    /** The effect or a part of it over the frequency. live: a dynamic one as it is this moment, else as it is without a signal.
     *  false: it has no such curve. */
    bool response(DspPipeline& pl, Place at, bool live, float* db);
    /** Output level at levelAt(i) of an effect that works on the level, or of one band of the DRC. false: it has no such curve. */
    static bool overLevel(DspPipeline& pl, Place at, float* db);
    /** Input level from which on its gain changes. NAN: nowhere. */
    static float threshold(DspPipeline& pl, Place at);
    /** Of an effect or a band with such a curve, while it runs: the input level it sees now, and by how much it turns down (>= 0). */
    static bool now(DspPipeline& pl, Place at, float& level, float& reduction);

private:
    struct Response { float re[POINTS], im[POINTS]; };
    void one(Response& r) const;
    void filter(Response& r, EQFilterType type, float f0, float q, float db) const;
    void eq(Response& r, DspPipeline& pl, Place at) const;              // with its pregain
    static void toDb(const Response& r, float* db);

    float    _rate = 0.0f;
    float    _tan[POINTS] = {};
    Response _r[2];
};

#endif // MENU_CURVE_H

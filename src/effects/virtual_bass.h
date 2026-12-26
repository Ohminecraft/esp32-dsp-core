/**
 * @file virtual_bass.h
 * @brief Virtual Bass — psychoacoustic bass extension (missing-fundamental), ESP32 Float32
 *
 * Idea: a small driver cannot reproduce 30-90 Hz, but the ear infers the pitch of a low note from
 * its harmonics (2f, 3f, 4f...) even when the fundamental is absent. So we synthesise those
 * harmonics from the sub-bass and add them to the signal.
 *
 * Signal flow (bass bus is MONO: (L+R)/2, harmonics are added equally to both channels):
 *
 *   in --+--------------------------------------------[optional HPF "fundamental cut"]--+
 *        |                                                                              (+)--> guard --> out
 *        +--> mono --> LP4(xover) --+--> AGC (x / env) --> NLD --> HP4(xover) --> LP2 --> * env * gain --+
 *                                   |                      |
 *                                   +--> RMS -> env         +-- odd : cubic soft-clip(drive*x)      (3f,5f)
 *                                                           +-- even: cubic soft-clip(|drive*x|)    (2f,4f)
 *
 *   - AGC ("bass leveler"): the non-linearity always sees a signal of ~unit amplitude, so the harmonic
 *     content relative to the fundamental does not depend on how loud the bass is. The result is
 *     scaled back by env, so loud bass still gives louder harmonics.
 *   - HP4 at the crossover removes the fundamental and the DC of the even path; LP2 limits the
 *     harmonic series to ~4x the crossover to avoid a harsh top end.
 *   - HeadroomGuard scales only the added signal so in + harmonics never exceeds full scale.
 *
 * Parameters
 *   crossover  40..250 Hz    sub-bass source band / lower edge of the harmonics
 *   intensity  0..100 %      non-linearity drive (harmonic richness)
 *   even mix   0..100 %      0 = odd harmonics (tight), 100 = even harmonics (warm)
 *   gain       -12..+12 dB   level of the synthesised harmonics
 *   fund. cut  0 / 20..200 Hz high-pass on the original signal (0 = off) for drivers that cannot
 *                             move that much air; harmonics keep the bass audible
 *
 * Inspired by the structure of ADI SigmaStudio "SuperBass" (crossover / intensity / bass gain). ADI
 * does not publish that algorithm; this is an independent implementation from the generic
 * non-linear-device virtual-bass technique, not a copy of the ADI block.
 */

#pragma once

#include "dsp_module.h"
#include "helper/biquad.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"
#include "config.h"

#define VBASS_MIN_XOVER_HZ   40
#define VBASS_MAX_XOVER_HZ   250
#define VBASS_MAX_FUNDCUT_HZ 200

class VirtualBass : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend class Display;

public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName()     const override { return "VirtualBass"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }   // second instance (sub-out chain)
    static constexpr uint8_t BLOCK_TYPE = BLOCK_VIRTUAL_BASS;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    /** Restore factory defaults (used by presets that predate this module). */
    void setDefaults();

    bool setCrossoverFreq(int32_t hz);          // 40..250, false if out of range
    void setIntensity(int32_t pct);             // 0..100
    void setEvenMix(int32_t pct);               // 0..100
    void setHarmonicGain(int32_t gainDb_x100);  // 0.01 dB, clamped -12..+12 dB
    void setFundamentalCut(int32_t hz);         // 0 = off, else clamped 20..200

    int32_t getCrossoverFreq() const { return _xoverHz;     }
    int32_t getIntensity()     const { return _intensity;   }
    int32_t getEvenMix()       const { return _evenMix;     }
    int32_t getHarmonicGain()  const { return _gainDb100;   }
    int32_t getFundamentalCut()const { return _fundCutHz;   }
    float   getBassLevelDb()   const { return _levelDb;     }  // RMS of the sub-bass bus, dBFS (meter)
    float   getGuardGain()     const { return _guardGain;   }

private:
    uint8_t _moduleId = MODULE_ID_VIRTUAL_BASS;

    // ---- Filters ----
    Biquad _lpA, _lpB;       // mono bus LP, 4th order Butterworth (Q 0.5412 / 1.3066)
    Biquad _hpA, _hpB;       // harmonic HP, same corner
    Biquad _hCeil;           // harmonic LP (limits the series)
    Biquad _dryHpf;          // optional fundamental cut on the dry path (per channel state)

    // ---- Parameters (what presets store) ----
    int32_t _xoverHz   = 90;
    int32_t _intensity = 60;     // %
    int32_t _evenMix   = 50;     // %
    int32_t _gainDb100 = 0;      // 0.01 dB
    int32_t _fundCutHz = 0;      // Hz, 0 = off

    // ---- Derived ----
    float _drive    = 2.8f;
    float _mixEven  = 0.5f;
    float _gainTgt  = 1.0f;      // linear, target
    float _gainSm   = 1.0f;      // linear, smoothed per sample
    float _gainCoef = 0.0f;
    bool  _fundOn   = false;

    // ---- AGC / level ----
    float _ms     = 0.0f;        // mean square of the sub-bass bus
    float _msCoef = 0.0f;
    float _invEnv = 1.0f;        // 1/env, refreshed every DECIM samples
    float _env    = 1.0f;
    float _levelDb = -96.0f;

    // ---- Guard ----
    float _guardGain = 1.0f;
    float _guardRel  = 0.0f;

    static constexpr int   DECIM          = 16;      // env / 1/env refresh interval (samples)
    static constexpr int   kRmsTimeMs     = 40;      // AGC window (>> period of the lowest bass note)
    static constexpr int   kGainSmoothMs  = 10;      // gain-change smoothing, avoids zipper noise
    static constexpr int   kGuardRelMs    = 40;
    static constexpr float kFloorSq       = 2.0e-8f; // 2*ms floor => env floor ~1.4e-4 (-77 dBFS)
    static constexpr float kHarmCal       = 1.0f;    // 0 dB setting = unscaled NLD output (host test: harmonics ~-12..-23 dB re input)
    static constexpr float kCeilMult      = 4.0f;    // harmonic series limited to 4 x crossover

    // Block work buffers (members, so nothing big goes on the audio task's stack)
    static constexpr int BLK = 32;          // frames filtered per block
    float _inL[BLK],  _inR[BLK];            // input
    float _dryL[BLK], _dryR[BLK];           // input after the optional fundamental cut
    float _hBuf[BLK], _envBuf[BLK];         // mono bass / harmonic bus, and env per sample

    void recalcFilters();
    void recalcDerived();
};

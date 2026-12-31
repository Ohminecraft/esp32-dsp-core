/**
 * @file dynamic_bass.h
 * @brief Dynamic Bass — level-dependent bass boost (3-zone), ESP32 Float32
 *
 * What it does
 *   Boosts the bass by a configurable amount, boosts MORE when the bass is quiet (equal-loudness
 *   style compensation) and backs the sub-bass off when the bass is already loud (excursion /
 *   headroom protection). A level detector on the bass band drives a blend between three target
 *   curves, so the "dynamics" are only a few multiplies per sample.
 *
 * Signal flow (per channel, all filters are minimum-phase biquads in SERIES on the audio path):
 *
 *                         +--> [LP fc+10] -> RMS -> dB -> zone -> alpha   (detector, current input)
 *    in --+--(delay N ms)--+
 *                         +--> [low shelf fc,+G] --> [enhanced] --+--> T_neutral
 *                                                                 +--> [peak 0.6fc,+extra] -> T_quiet
 *                                                                 +--> [peak 35Hz,-G]      -> T_protect
 *    y = T_neutral + wQuiet*(T_quiet - T_neutral) + wProtect*(T_protect - T_neutral)
 *    out = in_delayed + guard * (y - in_delayed)          guard: peak-safe scaling of the boost only
 *
 *   alpha in [-1,+1] -> wQuiet = max(alpha,0), wProtect = max(-alpha,0)  (convex blend, no gain dips)
 *
 * Zones (detector level = RMS of the bass band in dBFS; a full-scale sine reads -3 dBFS):
 *
 *   [QUIET: alpha=+1] --ramp-- [NEUTRAL: alpha=0] --ramp-- [PROTECT: alpha=-1]
 *        <= boostFull              neutral                      >= clipFull
 *
 *   Constraint boostFull < neutral < clipFull (enforced with a 0.5 dB minimum gap when applied).
 *
 * Differences from the previous version (all measured on a host build of both versions):
 *   - Boost is a SERIES shelf, not "input + shelf(LP(input))". The old parallel-add structure
 *     delivered ~+3.5 dB more than the Gain Boost setting (1+10^(G/20) instead of 10^(G/20)) and
 *     cancelled the 150-250 Hz region by up to -5 dB because the LP branch is phase-shifted.
 *   - Attack/Release now mean what they say: attack = how fast PROTECT engages when the level
 *     rises, release = how fast the boost recovers. Before, they were applied the other way round.
 *   - Lookahead is a true lookahead (audio delayed, detector sees the undelayed signal), the same
 *     as Compander. It used to delay the detector, which made protection later instead of earlier.
 *   - HeadroomGuard: the added boost is scaled so that in + boost never exceeds full scale, instead
 *     of hard-clipping the whole signal.
 *   - Gain Boost is clamped (0..24 dB) and the quiet-zone extra boost is capped at 9 dB.
 *
 * Units: thresholds 0.01 dBFS (e.g. -2400 = -24.00 dBFS), gain 0.01 dB, times in ms.
 */

#pragma once

#include "dsp_module.h"
#include "helper/biquad.h"
#include "helper/headroom_guard.h"
#include "../utils/fixed_math.h"
#include "../utils/psram.h"
#include "config.h"

#define VB_MIN_CUTOFF_FREQ  30
#define VB_MAX_CUTOFF_FREQ  300

class DynamicBass : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend struct MenuTable;
    friend class MenuCurve;
    friend struct BlockParams;

public:
    ~DynamicBass() override { PSRAM_FREE(_laDelayBuf); }
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName()     const override { return "DynamicBass"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id)       { _moduleId = id; }   // sub-out instance uses MODULE_ID_SUB_DYNAMIC_BASS
    static constexpr uint8_t BLOCK_TYPE = BLOCK_DYNAMIC_BASS;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    // -------------------------------------------------------------------------
    // Filter / sound parameters
    // -------------------------------------------------------------------------
    bool setCutoffFreq(int32_t fCut);
    void setGainBoost(int32_t gainDb_x100); // boost in 0.01 dB (600 = +6.00 dB), clamped 0..+24 dB
    void setEnhanced(bool enhanced);

    // -------------------------------------------------------------------------
    // Thresholds — unit: 0.01 dBFS (RMS of the bass band)
    // -------------------------------------------------------------------------
    void setBoostFullThreshold(int32_t db_001);
    void setNeutralThreshold  (int32_t db_001);
    void setClipFullThreshold (int32_t db_001);

    // -------------------------------------------------------------------------
    // Attack / Release (ms)
    //   Attack  : time for PROTECT to engage when the bass level rises.
    //   Release : time for the boost to come back when the level falls.
    // -------------------------------------------------------------------------
    void setClipAttack (int32_t ms);
    void setClipRelease(int32_t ms);

    // Lookahead: the audio is delayed by N ms while the detector sees the undelayed signal, so the
    // gain is already in place when a transient reaches the output. Adds N ms of latency.
    // 0 = disabled (no latency). Max = DYNBASS_LOOKAHEAD_MAX samples (10 ms @ 96 kHz).
    void setLookahead(float ms);
    int  latencySamples() const override { return _laDelayBuf ? _lookaheadSamples : 0; }

    // -------------------------------------------------------------------------
    // Getters
    // -------------------------------------------------------------------------
    int32_t getCutoffFreq()       const { return _fCut;         }
    int32_t getGainBoost()        const { return _gainBoostDb;  }
    bool    getEnhanced()         const { return _enhanced;     }
    int32_t getBoostFullThresh()  const { return _boostFullDb;  }
    int32_t getNeutralThresh()    const { return _neutralDb;    }
    int32_t getClipFullThresh()   const { return _clipFullDb;   }
    int32_t getClipAttack()       const { return _clipattack;   }
    int32_t getClipRelease()      const { return _cliprelease;  }

    float   getAlpha()       const { return _alpha;       }  // -1..+1 (+1 quiet/boost, -1 protect)
    float   getEnergyDb()    const { return _energyDb;    }  // dBFS (RMS of the bass band)
    float   getGuardGain()   const { return _guardGain;   }  // 1.0 = boost untouched, <1 = headroom-limited

    bool    hasFilters() const override { return true; }

protected:
    void    useFilterForm() override;

private:
    uint8_t _moduleId = MODULE_ID_DYNAMIC_BASS;
    // ---- Filters ----
    Biquad  _flp1;          // detector:  LP @ f_cut+10
    Biquad  _fshelf;        // low-shelf  @ f_cut, +G                (neutral target)
    Biquad  _fenh;          // peaking    @ f_cut, +G*0.35 dB        (enhanced punch, optional)
    Biquad  _fextra;        // peaking    @ f_cut*0.6, +extra        (quiet-zone target)
    Biquad  _fsub;          // peaking    @ 35 Hz, -G                (protect-zone target)

    // ---- Sound parameters ----
    int32_t _fCut          = 80;
    int32_t _gainBoostDb   = 600;       // boost in 0.01 dB (default +6.00 dB)
    float   _gainBoostDbF  = 6.0f;      // cached float dB
    bool    _enhanced      = false;

    // ---- Thresholds (0.01 dBFS), as set by the user ----
    int32_t _boostFullDb = -2400;    // -24.00 dBFS
    int32_t _neutralDb   = -1600;    // -16.00 dBFS
    int32_t _clipFullDb  =  -800;    //  -8.00 dBFS
    // ---- Thresholds in dB, ordered and gap-enforced (what the detector really compares with) ----
    float   _thrB = -24.0f, _thrN = -16.0f, _thrC = -8.0f;

    // ---- Timing ----
    int32_t _clipattack  = 5;        // ms
    int32_t _cliprelease = 200;      // ms

    // ---- Energy follower ----
    float   _rmsEnergySq = 0.0f;
    float   _energyDb    = -96.0f;
    float   _rmsCoeff    = 0.0f;

    // ---- Lookahead: stereo delay line on the AUDIO path (PSRAM) ----
    static constexpr int DYNBASS_LOOKAHEAD_MAX = 960; // 10 ms @ 96 kHz
    float   _lookaheadMs      = 0.0f;
    int     _lookaheadSamples = 0;
    int     _laWriteIdx       = 0;
    float*  _laDelayBuf       = nullptr; // (DYNBASS_LOOKAHEAD_MAX+1) frames * 2 ch

    // ---- Blend alpha ----
    float   _alpha       = 0.0f;     // [-1, +1]

    // ---- Envelope smoothing coefficients ----
    float   _envAttack   = 0.0f;     // alpha falling (level rising -> protect engages)
    float   _envRelease  = 0.0f;     // alpha rising  (level falling -> boost returns)

    // ---- Headroom guard ----
    float   _guardGain   = 1.0f;
    float   _guardRel    = 0.0f;
    float   _ceiling     = HEADROOM_CEIL;

    // ---- Hidden parameters (dsp_blocks.h) ----
    float   _extraPercent = 90.0f;   // quiet-zone extra boost = 90 % of G ...
    float   _extraMaxDb   = 9.0f;    // ... but never more than +9 dB
    float   _punchPercent = 35.0f;   // enhanced peaking = 35 % of G, in dB
    float   _protectFreq  = 35.0f;   // Hz: protect zone cuts the sub-bass around it
    // Slope parameter of the low shelf (RBJ "S", passed through Biquad::design's Q argument).
    // 1.0 is the steepest shelf without overshoot. Host sweep (fc=80 Hz, +6 dB): S=1.0 leaves +0.84 dB
    // at 250 Hz and a protect-zone dip of at most -0.43 dB; S=0.6 leaves +1.21 dB / +0.37 dB.
    float   _shelfSlope   = 1.0f;
    float   _rmsMs        = 20.0f;   // bass-band RMS window
    float   _guardMs      = 40.0f;   // headroom guard recovery
    float   _ceilingDb    = 0.0f;    // level that the boost never takes the sum above, re HEADROOM_CEIL

    // Decimation factor: compute expensive dB/alpha every N samples
    static constexpr int DECIM_FACTOR = 16;

    // ---- Block work buffers (members, so nothing big goes on the audio task's stack) ----
    static constexpr int BLK = 32;   // frames filtered per block
    float _inL[BLK], _inR[BLK];      // audio-path input (delayed when lookahead is on)
    float _t0L[BLK], _t0R[BLK];      // detector band, then neutral curve
    float _t1L[BLK], _t1R[BLK];      // quiet curve
    float _t2L[BLK], _t2R[BLK];      // protect curve
    float _wQ[BLK],  _wP[BLK];       // per-sample blend weights

    // ---- Tuning constants ------------------------------------------------------
    static constexpr int32_t kMaxGainX100  = 2400;   // +24 dB
    static constexpr float kMinThreshGapDb = 0.5f;   // minimum spacing between the three thresholds
    
    // ---- Helpers ----
    void  recalcFilters();
    void  updateThresholds();
    void  allocLookahead();
    void  flushLookahead();
    void  updateLookaheadSamples();
    float computeTargetAlpha(float energyDb) const;
};

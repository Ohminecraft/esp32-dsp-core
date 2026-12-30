/**
 * @file exciter.h
 * @brief Harmonic Exciter — adds high-frequency sparkle
 *
 * Oversampling: a harmonic above half the sample rate folds back to a lower tone that is not in the music. With it the soft clipper
 * runs at twice the rate, at 44.1 and 48 kHz; at 96 kHz its harmonics have room as it is. Both filters for that are the same
 * half-band FIR with 23 taps. Every other output sample of such a filter is an input sample, 11 later, so there are two short sums
 * for each channel and sample. Everything else waits for those 11 samples.
 */

#ifndef EXCITER_H
#define EXCITER_H

#include "dsp_module.h"
#include "helper/biquad.h"
#include "../utils/fixed_math.h"

class Exciter : public DspModule {
    friend class PresetManager;
    friend class ParamController;
    friend struct MenuTable;
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Exciter"; }
    uint8_t getModuleId() const override { return _moduleId; }
    void    setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_EXCITER;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    // ---- Parameter API ----
    void setCutoffFreq(int32_t freq);
    void setDry(int32_t dry_percent);
    void setWet(int32_t wet_percent);
    void setOversampling(bool on) { _over = on; }       // goes through silence for two blocks if it plays
    bool getOversampling() const { return _over; }

    int latencySamples() const override { return _doubled ? LATE : 0; }

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    uint8_t _moduleId = MODULE_ID_EXCITER;
    // 3-band crossover filters
    Biquad _bassLpf;    // LP at _bassFreq (250 Hz) → bass band (always 100%)
    Biquad _midLpf;     // LP at fCut → bass+mid band (subtract bass to get mid only)
    Biquad _trebleHpf;  // HP at fCut → treble band (wet/harmonic path)
    float _dryGain;
    float _wetGain;
    int32_t _fCut;
    int32_t _dry;
    int32_t _wet;
    int32_t _midWarm = 0;   // samples the mid filters still have to run before their output is used
    float   _bassFreq = 250.0f, _drivePercent = 90.0f;      // hidden (dsp_blocks.h)
    float   _drive    = 0.9f;                               // what goes into the soft clipper, from _drivePercent

    // Block work buffers (members, so nothing big goes on the audio task's stack)
    static constexpr int BLK = 32;      // frames filtered per block
    float _inL[BLK],   _inR[BLK];
    float _midL[BLK],  _midR[BLK];      // LP at fCut
    float _bassL[BLK], _bassR[BLK];     // LP at _bassFreq
    float _trbL[BLK],  _trbR[BLK];      // HP at fCut

    static constexpr int LATE = 11, TAPS = 12;          // of the half-band FIR: middle, and taps beside it
    bool  _over = false, _doubled = false;              // wanted, and in use
    bool  _fadeIn = false, _plays = false;              // _plays: something went through since the last reset
    struct Late { float in[LATE + BLK], drive[LATE + BLK], rest[LATE + BLK]; } _late[2];     // the last LATE samples, then this chunk

    bool wanted() const { return _over && _sampleRate < 88000; }
    void addDoubled(float* __restrict io, int step, int n, float wetGain);
    void recalcCoeffs();
};

#endif // EXCITER_H

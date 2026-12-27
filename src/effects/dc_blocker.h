/**
 * @file dc_blocker.h
 * @brief Takes out DC: a high-pass of 1st order far below the music
 */

#ifndef DC_BLOCKER_H
#define DC_BLOCKER_H

#include "dsp_module.h"
#include <math.h>

class DcBlocker : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override { _dc[0] = _dc[1] = 0.0f; }

    const char* getName() const override { return "DcBlocker"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_DC_BLOCKER;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    /** Corner (-3 dB) in Hz, 1 to 20. */
    void  setFreq(float hz);
    float getFreq() const { return _freq; }

private:
    uint8_t _moduleId = 0;
    float   _freq  = 5.0f;
    float   _k     = 0.0f;                  // how fast _dc follows the signal, from _freq
    float   _dc[2] = { 0.0f, 0.0f };        // the slow part of each channel, which is taken away
};

#endif // DC_BLOCKER_H

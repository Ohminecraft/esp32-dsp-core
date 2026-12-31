/**
 * @file delay.h
 * @brief Delay of each channel, to bring speakers in time with each other
 *
 * It is wanted, so latencySamples() does not tell it: the graph would make every other branch and the sub wait for it.
 */

#ifndef DELAY_H
#define DELAY_H

#include "dsp_module.h"
#include "../utils/psram.h"

class Delay : public DspModule {
    friend struct BlockParams;
public:
    ~Delay() override { PSRAM_FREE(_ring); }

    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override { _valid = 0; }

    const char* getName() const override { return "Delay"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_DELAY;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    /** 0 to 20 ms, to the next sample. ch: 0 left, 1 right. A new time is faded in over one block. */
    void  setDelay(int ch, float ms);
    float getDelay(int ch) const { return _ms[ch]; }

private:
    static const int LONGEST = 1920;                    // 20 ms at 96 kHz
    static const int SIZE    = LONGEST + DSP_FRAME_SIZE;

    uint8_t _moduleId = 0;
    float   _ms[2]  = { 0.0f, 0.0f };
    int     _to[2]  = { 0, 0 };                         // samples
    int     _now[2] = { 0, 0 };                         // as the last block had it
    float*  _ring   = nullptr;                          // PSRAM: SIZE stereo frames
    int     _write  = 0;
    int     _valid  = 0;                                // frames in the ring since the last reset

    void read(float* out, int ch, int from, int delay, int had, size_t n, float gain, float step) const;
};

#endif // DELAY_H

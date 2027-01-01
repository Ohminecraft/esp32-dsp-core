/**
 * @file stereo_width.h
 * @brief Stereo Width: how far left and right are apart, and mono bass
 *
 * M = (L+R)/2 stays as it is, only S = (L-R)/2 is changed:  L = M + w HP(S), R = M - w HP(S). So the sum of both channels is the same with
 * every setting, and mono music passes unchanged. HP is a high-pass of 2nd order: below its corner both channels get the same bass.
 */

#ifndef STEREO_WIDTH_H
#define STEREO_WIDTH_H

#include "dsp_module.h"
#include "helper/biquad.h"

class StereoWidth : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Stereo Width"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_STEREO_WIDTH;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    void setWidth   (int32_t percent);          // 0 mono, 100 as it is, 200 twice the difference
    void setMonoBass(int32_t hz);               // 0 off, up to 500; below 20 it works like 20
    int32_t getWidth()    const { return _width; }
    int32_t getMonoBass() const { return _monoBass; }

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    void design();

    uint8_t _moduleId = 0;
    int32_t _width = 100, _monoBass = 0;
    float   _q = 0.70711f;                              // hidden (dsp_blocks.h)

    Biquad  _highPass;                                  // left channel: S
    int32_t _corner = 0;                                // of the filter; stays while the mono bass fades out
    float   _side = 1.0f, _filtered = 0.0f;             // gains of S and HP(S), gliding
    float   _glide = 0.0f;
    float   _guard = 1.0f, _guardCoef = 0.0f;
};

#endif // STEREO_WIDTH_H

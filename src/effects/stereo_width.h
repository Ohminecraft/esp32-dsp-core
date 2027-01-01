/**
 * @file stereo_width.h
 * @brief Stereo Width: how far left and right are apart, and mono bass
 *
 * M = (L+R)/2 stays as it is, only S = (L-R)/2 is changed:  L = M + w HP(S), R = M - w HP(S). So the sum of both channels is the same with
 * every setting, and mono music passes unchanged. HP is a high-pass of 2nd order: below its corner both channels get the same bass.
 *
 * 3D, for two loudspeakers close together: each ear hears both of them nearly alike, so little is left of the stereo picture. If Hi is the
 * way from a loudspeaker to the ear on its side and Hc the one to the other ear, M arrives as Hi + Hc and S as Hi - Hc. S is multiplied by
 *     (Hi + Hc) / (Hi - Hc) = 1 + 2K / (1 - K),  K = Hc / Hi
 * (Cooper and Bauck, "Prospects for Transaural Recording", 1989), so both arrive alike and each ear gets its own channel. K is a delay and a
 * low-pass, together the time that sound needs around a spherical head: 1.5 ITD at low and 1.0 ITD at high tones, ITD = a/c (sin p + p), p =
 * half the angle between the loudspeakers. K is made smaller than it is, or S would get far too loud. As a loop:
 *     u = HP1(S) + K u,  S' = S + 2 K u
 * It fits one place, in the middle in front of the loudspeakers. No latency.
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

    void setStrength(int32_t percent);          // 3D: 0 off .. 100
    void setSpacing (int32_t cm);               // between the two loudspeakers, 5 to 100
    void setDistance(int32_t cm);               // from them to the listener, 30 to 500
    int32_t getStrength() const { return _strength; }
    int32_t getSpacing()  const { return _spacing; }
    int32_t getDistance() const { return _distance; }

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    void design();
    void aim();
    template <bool LOOP> void run(float* samples, const float* s, const float* h, int n);

    uint8_t _moduleId = 0;
    int32_t _width = 100, _monoBass = 0;
    float   _q = 0.70711f;                              // hidden (dsp_blocks.h)

    Biquad  _highPass;                                  // left channel: S
    int32_t _corner = 0;                                // of the filter; stays while the mono bass fades out
    float   _side = 1.0f, _filtered = 0.0f;             // gains of S and HP(S), gliding
    float   _glide = 0.0f;
    float   _guard = 1.0f, _guardCoef = 0.0f;

    // 3D
    static constexpr int LINE = 64;                     // samples, a power of 2; the longest delay is 37 (1 m apart, 30 cm away, 96 kHz)
    int32_t _strength = 0, _spacing = 30, _distance = 150;
    float   _most = 75.0f, _lowHz = 200.0f, _headCm = 8.75f;       // hidden: K at 100 %, corner of HP1, radius of the head
    float   _cross = 0.0f;                              // K, gliding
    float   _delay = 1.0f, _toDelay = 1.0f;             // samples
    float   _damp  = 1.0f, _toDamp  = 1.0f;             // coefficient of the low-pass
    float   _lowCoef = 0.0f, _low = 0.0f, _damped = 0.0f;
    float   _line[LINE] = {};
    int     _at = 0;
};

#endif // STEREO_WIDTH_H

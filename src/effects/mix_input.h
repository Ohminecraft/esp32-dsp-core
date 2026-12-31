/**
 * @file mix_input.h
 * @brief One input of a mixer while it runs: its gain, which glides to a new value, and the delay line that makes it wait for
 *        branches with a lookahead (see graphPlanDelays()).
 *
 * A DspModule only for the lists of blocks and the load per core: the pipeline calls mix(), not process().
 */
#ifndef MIX_INPUT_H
#define MIX_INPUT_H

#include "dsp_module.h"

// Parameters of command 01 with the ID of a mixer: one of these + the number of the input
#define MIX_GAIN    0x00        // dB, MIX_GAIN_MIN..GRAPH_MAX_GAIN_DB
#define MIX_INVERT  0x10        // 0 or 1
#define MIX_ON      0x20        // 0 or 1
#define MIX_SYNC    0x30        // 0 or 1: wait for the inputs that come later because of a lookahead
#define MIX_GAIN_MIN (-60.0f)

#define MIX_LATE_MAX 960        // frames one block can add: a lookahead of 10 ms at 96 kHz

class MixInput : public DspModule {
public:
    /** Not for the audio task. `late`: see GraphStep. false: no memory. */
    bool begin(uint8_t mixer, uint8_t late, float gain, bool sync);
    ~MixInput() override;

    void setGain(float g) { _target = g; }
    void setSync(bool on) { _syncTo = on; }     // fades out within one block and in again within the next
    /** dst = gain * src, or with `add` dst += gain * src; src is `delay` frames old, without sync 0. dst == src is allowed. */
    void mix(float* dst, const float* src, size_t n, bool add, size_t delay);

    void process(float* __restrict, size_t) override {}
    void reset() override { _valid = 0; }
    const char* getName() const override { return "Mixer"; }
    uint8_t getModuleId() const override { return _mixer; }

private:
    uint8_t _mixer = 0;
    float   _gain = 0.0f, _target = 0.0f;
    bool    _sync = true, _syncTo = true;
    float*  _ring = nullptr;    // PSRAM, _size stereo frames
    size_t  _size = 0, _w = 0;
    size_t  _valid = 0;         // frames in the ring that are not older than the last reset
};

#endif // MIX_INPUT_H

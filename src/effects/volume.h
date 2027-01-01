/**
 * @file volume.h
 * @brief Master volume control with smooth gain ramping
 */

#ifndef VOLUME_H
#define VOLUME_H

#include "dsp_module.h"
#include "../utils/fixed_math.h"

class VolumeControl : public DspModule {
    friend class PresetManager;
    friend class ParamController;
public:
    VolumeControl() : _gainLinear(1.0f), _targetGain(1.0f),
                      _currentGain(1.0f), _muted(false), _mono(false), _gainDb(0), _moduleId(MODULE_ID_POST_GAIN) {}

    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Volume"; }
    uint8_t getModuleId() const override { return _moduleId; }
    void setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_VOLUME;
    uint8_t getBlockType() const override { return BLOCK_TYPE; }

    // ---- Parameter API ----

    /**
     * Set gain in dB (Q8.8 format).
     * @param gain_db Q8.8: -9600 = -96dB (off), 0 = 0dB, 1800 = +18dB
     */
    void setGainDb(int16_t gain_db);

    /**
     * Set mute state.
     * @param mute true = fade to silence, false = restore gain
     */
    void setMute(bool mute);

    /** Polarity invert (180 degrees). Ramps through zero over one block, so switching does not click. */
    void setInvert(bool invert);
    bool isInverted() const { return _invert; }

    /**
     * Set mono state.
     */
    void setMono(bool mono) { _mono = mono; }

    /** What is left of the signal while muted, 0 = nothing. The menu volume keeps a little, see DspPipeline::DspPipeline(). */
    void setMuteGain(float gain) { _muteGain = gain; updateTargetGain(); }

    int16_t getGainDb() const { return _gainDb; }
    /** What the level is multiplied by, or is about to be. */
    float   gain() const { return _enabled ? fabsf(_targetGain) : 1.0f; }
    bool isMuted() const { return _muted; }
    bool isMono() const { return _mono; }

private:
    float   _gainLinear;    // Target linear gain
    float   _targetGain;    // Target gain (considering mute)
    float   _currentGain;   // Current ramped gain (smoothed)
    float   _muteGain = 0.0f;
    bool    _muted;
    bool    _invert = false;
    bool    _mono;
    int16_t _gainDb;        // Stored dB value
    uint8_t _moduleId;

    void updateTargetGain();
};

#endif // VOLUME_H

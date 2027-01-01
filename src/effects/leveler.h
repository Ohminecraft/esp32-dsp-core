/**
 * @file leveler.h
 * @brief Leveler: quiet and loud music come out equally loud
 *
 * - Level: K-weighted (ITU-R BS.1770, LUFS), averaged as a power over the response time. So a louder part counts at once and a quiet
 *   passage only slowly. What is louder than the average by more than `jump` within 3 s counts in full.
 * - What is below the gate does not count: the gain stands still in a pause. After a pause of `gap` most likely another piece begins:
 *   the average begins again, and the gain does not go up before there are 3 s of it.
 * - Gain: target minus level, within the two limits, gliding. It is raised only as far as the peaks of the last seconds leave room below
 *   full scale.
 * - The volume of the device is the first block of every graph. Its gain is taken off the level, or the Leveler would turn the volume
 *   back again: the pipeline says whether the block is behind it (followVolume()).
 */

#ifndef LEVELER_H
#define LEVELER_H

#include "dsp_module.h"
#include "helper/k_meter.h"

class VolumeControl;

class Leveler : public DspModule {
    friend struct BlockParams;
public:
    void init(int32_t sampleRate, int32_t numChannels) override;
    void process(float* __restrict samples, size_t numSamples) override;
    void reset() override;

    const char* getName() const override { return "Leveler"; }
    uint8_t     getModuleId() const override { return _moduleId; }
    void        setModuleId(uint8_t id) { _moduleId = id; }
    static constexpr uint8_t BLOCK_TYPE = BLOCK_LEVELER;
    uint8_t     getBlockType() const override { return BLOCK_TYPE; }

    void setTarget  (float lufs);               // -40..-8
    void setMaxBoost(float db);                 // 0..20
    void setMaxCut  (float db);                 // 0..24
    void setTime    (float seconds);            // 1..60
    float getTarget()   const { return _target; }
    float getMaxBoost() const { return _maxBoost; }
    float getMaxCut()   const { return _maxCut; }
    float getTime()     const { return _time; }

    float getLevel()  const { return _meter.shortTerm > 3e-10f ? KMeter::OFFSET + 10.0f * log10f(_meter.shortTerm) : -96.0f; }     // LUFS of the last 3 s at volume 0 dB
    float getGainDb() const { return _gainDb; }

    /** The volume this block is behind, or nullptr. Audio task. */
    void followVolume(const VolumeControl* v) { _volume = v; }
    bool followsVolume() const { return _volume != nullptr; }

    bool hasFilters() const override { return true; }

protected:
    void useFilterForm() override;

private:
    void step(float power);

    uint8_t _moduleId = 0;
    float   _target = -16.0f, _maxBoost = 6.0f, _maxCut = 12.0f, _time = 15.0f;
    // Hidden (dsp_blocks.h)
    float   _gateDb = -50.0f;                           // LUFS
    float   _jump   = 4.0f;                             // dB
    float   _gap    = 2.0f;                             // s
    float   _rise = 3.0f, _fall = 12.0f, _peakFall = 0.5f;      // dB/s: the gain up and down, and the peak it leaves room for

    const VolumeControl* _volume = nullptr;
    KMeter  _meter;
    float   _loudest = 0.0f, _before = 0.0f;            // gain of the volume: the largest in this step of 100 ms and in the one before
    float   _power = 0.0f;                              // the average
    int     _count = 0;                                 // steps in it, at most those of the response time; 0: no music yet
    bool    _known = false;                             // enough of them to raise the gain
    int     _quiet = 0;                                 // steps below the gate
    float   _peak  = 0.0f;
    float   _gainDb = 0.0f, _gain = 1.0f;
};

#endif // LEVELER_H

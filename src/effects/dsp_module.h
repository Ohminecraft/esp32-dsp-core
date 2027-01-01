/**
 * @file dsp_module.h
 * @brief Base class for all DSP processing modules
 *
 * Every module in the pipeline extends DspModule and implements:
 *   - process(): in-place audio processing (Q31 stereo interleaved)
 *   - reset(): clear internal state (delay lines, envelopes)
 *   - getName(), getModuleId(): identification
 *
 * Key features:
 *   - Runtime enable/disable with zero-cost bypass
 *   - State reset on disable (prevents artifacts when re-enabling)
 *   - No virtual dispatch overhead when disabled (just a bool check)
 */

#ifndef DSP_MODULE_H
#define DSP_MODULE_H

#include <stdint.h>
#include <stddef.h>
#include <atomic>
#include "config.h"
#include "dsp_types.h"
#include "dsp_graph.h"        // BlockType
#include "../utils/debug_log.h"

struct SharedScratchpad;

class DspModule {
public:
    virtual ~DspModule() = default;

    // Running average of the cycles process() takes per frame. Used to place the core split (dsp_split.h).
    // Written by whichever task runs the module, read only while that task is idle.
    uint32_t loadCyc = 0;

    SharedScratchpad* _scratchpad = nullptr;
    void setScratchpad(SharedScratchpad* pad) { _scratchpad = pad; }

    /**
     * Initialize the module with sample rate and channel count.
     * Called once at startup and on reconfiguration.
     */
    virtual void init(int32_t sampleRate, int32_t numChannels) {
        _sampleRate = sampleRate;
        _numChannels = numChannels;
    }

    /**
     * Process a frame of audio in-place.
     * @param samples Stereo interleaved float buffer: L0,R0,L1,R1,...
     * @param numSamples Number of sample PAIRS (frames), NOT total samples.
     *                   Total buffer length = numSamples * numChannels.
     *
     * MUST NOT block. MUST NOT allocate memory. MUST complete within frame budget.
     */
    virtual void process(float* __restrict samples, size_t numSamples) = 0;

    /**
     * Enable the module for processing.
     */
    void enable() { _enabled = true; }

    /**
     * Disable the module (bypass).
     * Resets internal state to prevent artifacts on re-enable.
     */
    void disable() {
        if (_enabled) {
            reset();
        }
        _enabled = false;
    }

    /**
     * Set enabled/disabled state.
     */
    void setEnabled(bool en) {
        if (en) enable();
        else disable();
    }

    /**
     * Check if module is currently enabled.
     */
    bool isEnabled() const { return _enabled; }

    // CPU profile (Debug tab): cycles spent in process(), written by the audio task, read and cleared by the control task
    volatile uint32_t profSum = 0, profMax = 0, profN = 0;
    void profAdd(uint32_t cycles) {
        profSum = profSum + cycles;
        if (cycles > profMax) profMax = cycles;
        profN = profN + 1;
    }

    /**
     * Reset all internal state (delay lines, envelope followers, etc.).
     * Called automatically when module is disabled.
     * Can also be called manually to clear state.
     */
    virtual void reset() = 0;

    /** What the pipeline runs for an output of the block (GraphStep::pin). Only a block with several outputs, the crossover, has
     *  more than itself. */
    virtual DspModule* part(uint8_t pin) { (void)pin; return this; }

    /**
     * Delay (in frames) this module currently adds to the audio, e.g. by lookahead.
     * The pipeline uses it to keep the sub output time-aligned with the mains.
     */
    virtual int latencySamples() const { return 0; }

    /**
     * Get human-readable module name for debug/logging.
     */
    virtual const char* getName() const = 0;

    /**
     * Get UART protocol module ID.
     */
    virtual uint8_t getModuleId() const = 0;

    /** What kind of block this is (BlockType). Each effect also has it as the constant BLOCK_TYPE. */
    virtual uint8_t getBlockType() const { return 0; }

    /** Form its filters are calculated in (FilterForm). The curve stays the same and a change is not heard; only between
     *  blocks, as it designs all filters again. Kept by init(). Blocks without filters: always FILTER_BIQUAD. */
    virtual bool hasFilters() const { return false; }
    uint8_t filterForm() const { return _filterForm; }
    void setFilterForm(uint8_t form) {
        if (!hasFilters() || form == _filterForm) return;
        _filterForm = form;
        useFilterForm();
    }

    DspModule* nextBlock = nullptr;     // list of blocks the user added (DspPipeline)

protected:
    /** Hand _filterForm to every Biquad (setForm) and design those in use again. */
    virtual void useFilterForm() {}

    std::atomic<bool> _enabled = false;     // Default: disabled
    uint8_t _filterForm  = FILTER_BIQUAD;
    int32_t _sampleRate  = DSP_SAMPLE_RATE_DEFAULT;
    int32_t _numChannels = DSP_NUM_CHANNELS;
};

#endif // DSP_MODULE_H

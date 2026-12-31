/**
 * @file dsp_split.h
 * @brief Runs the main chain on both cores as a two-stage pipeline.
 *
 *   loop n:  core 0: stage A (first part of the main chain + first part of the sub chain) on frame n
 *            core 1: stage B (rest of both chains) on frame n-1   -> output
 *
 *   Cost: one extra frame of latency. Gain: each core has a whole frame period for its part.
 *   It also runs without the second core (process(n, false)): all of the graph on the block that has just come, no extra latency.
 *
 * Rules that keep the two cores apart:
 *   - stage A and stage B never run the same module at the same time (checked every frame: when the split
 *     or the chain order moves a module from B to A, that one frame is run one stage after the other);
 *   - each stage has its own scratchpad and each frame its own audio buffers;
 *   - parameters, pipeline init and resets are touched only while stage A is idle (waitIdle()).
 *
 * All methods are called by the audio task only; the worker task is internal.
 */
#ifndef DSP_SPLIT_H
#define DSP_SPLIT_H

#include "dsp_pipeline.h"

#if DSP_DUAL_CORE

#ifdef DSP_SPLIT_HOST          // host tests: real threads instead of FreeRTOS
  #include <condition_variable>
  #include <mutex>
  #include <thread>
#else
  #include "freertos/FreeRTOS.h"
  #include "freertos/semphr.h"
  #include "freertos/task.h"
#endif

class DspSplit {
public:
    struct Out {
        float*       main;      // interleaved stereo block to play, free to be changed
        float*       sub;       // sub block (interleaved stereo) or nullptr while the sub output is off
        size_t       n;         // frames in both
        uint32_t     busyUs;    // time of the busier core for one frame
    };

    /** Create the worker task. false: not enough memory, only process(n, false) is possible. */
    bool begin(DspPipeline* pipeline);
    bool active() const { return _active; }

    void   waitIdle();                          // until the worker has finished its block
    void   flush();                             // drop the block in flight (call after waitIdle())
    float* inputBuffer() { return _frame[_w].buf(0); }
#ifdef USING_AUX_IN
    float* auxBuffer()   { return _frame[_w].aux(); }       // second input, or nullptr
#else
    float* auxBuffer()   { return nullptr; }
#endif
    Out    process(size_t numSamples, bool parallel = true);    // after waitIdle() and reading into the buffers above

    // Telemetry (read from core 0)
    uint32_t stageAUs() const { return _usA; }
    uint32_t stageBUs() const { return _usB; }
    uint32_t takeMaxAUs()     { uint32_t v = _maxA; _maxA = 0; return v; }
    uint32_t takeMaxBUs()     { uint32_t v = _maxB; _maxB = 0; return v; }
    uint32_t serialFrames() const { return _serial; }   // frames that could not run in parallel

#ifdef DSP_SPLIT_HOST
    ~DspSplit();                                // stops the worker thread
#endif

private:
    static const uint32_t REBALANCE_EVERY = 64;   // frames (about 0.2 s at 96 kHz)

    void use(DspPipeline* pipeline);
    void kick(DspFrame& f);
    Out  processAlone(size_t numSamples);
    void workerLoop();

    DspPipeline* _p = nullptr;
    DspFrame     _frame[2];
    int          _w = 0;                        // slot of the block being read / in stage A
    bool         _havePrev = false;             // the other slot holds a block that waits for stage B
    bool         _busy = false;                 // worker has a block
    bool         _active = false;
    uint32_t     _count = 0;
    DspFrame*    _job = nullptr;
    volatile uint32_t _usA = 0, _usB = 0, _maxA = 0, _maxB = 0, _serial = 0;

#ifdef DSP_SPLIT_HOST
    struct Sem {
        std::mutex m; std::condition_variable cv; bool set = false;
        void give() { { std::lock_guard<std::mutex> l(m); set = true; } cv.notify_one(); }
        void take() { std::unique_lock<std::mutex> l(m); cv.wait(l, [this] { return set; }); set = false; }
    };
    Sem         _kick, _done;
    std::thread _thread;
    bool        _stop = false;
#else
    SemaphoreHandle_t _kick = nullptr, _done = nullptr;
    TaskHandle_t      _task = nullptr;
    static void taskEntry(void* self);
#endif
};

#endif // DSP_DUAL_CORE
#endif // DSP_SPLIT_H

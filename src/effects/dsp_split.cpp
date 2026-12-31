/** @file dsp_split.cpp — see dsp_split.h */
#include "dsp_split.h"

#if DSP_DUAL_CORE

#include <Arduino.h>
#include <string.h>

#ifdef DSP_SPLIT_HOST
  #define SEM_GIVE(s) (s).give()
  #define SEM_TAKE(s) (s).take()

bool DspSplit::begin(DspPipeline* pipeline) {
    use(pipeline);
    _thread = std::thread([this] { workerLoop(); });
    _active = true;
    return true;
}

DspSplit::~DspSplit() {
    if (!_active) return;
    waitIdle();
    _stop = true;
    SEM_GIVE(_kick);
    _thread.join();
}
#else
  #define SEM_GIVE(s) xSemaphoreGive(s)
  #define SEM_TAKE(s) xSemaphoreTake(s, portMAX_DELAY)

static_assert(DSP_WORKER_PRIORITY > configMAX_PRIORITIES - 2, "the task of the Wi-Fi driver would hold up the audio");

bool DspSplit::begin(DspPipeline* pipeline) {
    use(pipeline);
    _kick = xSemaphoreCreateBinary();
    _done = xSemaphoreCreateBinary();
    if (!_kick || !_done) return false;
    if (xTaskCreatePinnedToCore(taskEntry, "DspWorker", DSP_WORKER_STACK_SIZE, this,
                                DSP_WORKER_PRIORITY, &_task, DSP_WORKER_CORE) != pdPASS) return false;
    _active = true;
    return true;
}

void IRAM_ATTR DspSplit::taskEntry(void* self) { static_cast<DspSplit*>(self)->workerLoop(); }
#endif

void DspSplit::use(DspPipeline* pipeline) {
    _p = pipeline;
    for (size_t k = 0; k < 2; k++) _frame[k].more = pipeline->moreBuffers(k);
}

void IRAM_ATTR DspSplit::workerLoop() {
    for (;;) {
        SEM_TAKE(_kick);
#ifdef DSP_SPLIT_HOST
        if (_stop) return;
#endif
        const uint32_t t0 = micros();
        _p->runStageA(*_job);
        const uint32_t dt = micros() - t0;
        _usA = dt;
        if (dt > _maxA) _maxA = dt;
        SEM_GIVE(_done);
    }
}

void IRAM_ATTR DspSplit::kick(DspFrame& f) {
    _job  = &f;
    _busy = true;
    SEM_GIVE(_kick);
}

void IRAM_ATTR DspSplit::waitIdle() {
    if (!_busy) return;
    SEM_TAKE(_done);
    _busy = false;
}

void DspSplit::flush() {
    waitIdle();
    _havePrev = false;
}

// Everything on this core. A block that waited for stage B is dropped.
DspSplit::Out IRAM_ATTR DspSplit::processAlone(size_t numSamples) {
    flush();
    DspFrame& f = _frame[_w];
    _p->takeGuardReset();
    _p->planStages(f, numSamples, true);
    const uint32_t t0 = micros();
    _p->runStageB(f);
    Out out;
    out.main = f.buf(f.prog->mainBuf);
    out.sub  = nullptr;
#ifdef USING_SUB_OUT
    out.sub  = _p->processSubFrame(f);
#endif
    out.n = numSamples;
    out.busyUs = micros() - t0;
    _usA = 0;
    _usB = out.busyUs;
    if (out.busyUs > _maxB) _maxB = out.busyUs;
    return out;
}

DspSplit::Out IRAM_ATTR DspSplit::process(size_t numSamples, bool parallel) {
    if (!parallel) return processAlone(numSamples);
    DspFrame& cur  = _frame[_w];
    DspFrame& prev = _frame[_w ^ 1];
    const uint32_t lastA = _usA;                   // the worker is idle here

    if (_p->takeGuardReset() && _havePrev) {       // NaN in the last block: the pending one is tainted too
        for (size_t i = 0; i < GRAPH_MAX_BUFFERS; i++)
            if (float* b = prev.buf(i)) memset(b, 0, DSP_FRAME_SAMPLES * sizeof(float));
    }
    if (++_count % REBALANCE_EVERY == 0) _p->rebalance(numSamples);
    _p->planStages(cur, numSamples);

    const bool serial = _havePrev && DspPipeline::stagesShareModule(cur, prev);
    if (!serial) kick(cur);

    Out out;
    out.sub = nullptr;
    const uint32_t t0 = micros();
    if (_havePrev) {
        _p->runStageB(prev);
#ifdef USING_SUB_OUT
        out.sub = _p->processSubFrame(prev);
#endif
        out.main = prev.buf(prev.prog->mainBuf);
        out.n = prev.n;
    } else {
        // First block after start/flush: nothing to play yet. Write silence so that the TX queues
        // are filled exactly as with one core (one block per block read, main and sub alike).
        memset(prev.buf(0), 0, numSamples * DSP_NUM_CHANNELS * sizeof(float));
        out.main = prev.buf(0);
#ifdef USING_SUB_OUT
        out.sub = _p->silentSub(prev.buf(1), numSamples);
#endif
        out.n = numSamples;
    }
    const uint32_t dt = micros() - t0;
    _usB = dt;
    if (dt > _maxB) _maxB = dt;

    if (serial) { _serial = _serial + 1; kick(cur); }

    out.busyUs = serial ? dt + lastA : (dt > lastA ? dt : lastA);
    _havePrev = true;
    _w ^= 1;
    return out;
}

#endif // DSP_DUAL_CORE

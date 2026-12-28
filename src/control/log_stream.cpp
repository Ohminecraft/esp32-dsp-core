/** @file log_stream.cpp */
#include "log_stream.h"
#include "uart_protocol.h"
#include "../effects/dsp_pipeline.h"
#include "../utils/log_buffer.h"
#include <Arduino.h>
#include <mutex>
#include <stdarg.h>
#include <stdio.h>

static constexpr uint32_t LOG_EXPIRE_MS = 10000;   // app stopped asking (closed / unplugged)
static constexpr uint32_t LOG_SEND_MS   = 15;      // one 64-byte frame per period: ~4 KB/s, well inside 115200 baud
static constexpr uint32_t PROF_MS       = 2000;

static volatile bool     s_stream = false, s_profile = false;
static volatile uint32_t s_lastCtrlMs = 0;

void logStreamControl(const uint8_t* data, uint16_t len) {
    s_stream     = (len >= 1) && data[0] != 0;
    s_profile    = s_stream && (len >= 2) && data[1] != 0;
    s_lastCtrlMs = millis();
}

bool logStreamProfiling() { return s_profile; }

void logStreamReportCapability(UartProtocol& uart) {
    uart.sendFrame(CMD_LOG_DATA, MODULE_ID_SYSTEM, nullptr, 0);
}

static void profLine(const char* fmt, ...) {
    char b[128];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n > 0) logPush(b, ((size_t)n < sizeof(b)) ? (size_t)n : sizeof(b) - 1);
}

/** `num`: the 3 of "EQ 3", 0 = none (bits 0 to 5 of that of the node). `input`: of a mixer, 0 = none. */
static void profModule(const char* tag, DspModule& m, float budget, uint32_t frameLen, int num = 0, int input = 0) {
    const uint32_t n = m.profN, sum = m.profSum, mx = m.profMax;
    m.profN = 0; m.profSum = 0; m.profMax = 0;       // the audio task may add in between: one sample of error
    if (n == 0 || frameLen == 0) return;
    const float avg = (float)sum / (float)n;
    char name[24];
    snprintf(name, sizeof(name), input ? "%s %d input %d" : num ? "%s %d" : "%s", m.getName(), num, input);
    profLine("[PROF] %-4s %-18.18s 0x%02X  avg %5.1f%%  max %5.1f%%  %5.0f cyc/smp\n", tag, name, m.getModuleId(),
             100.0f * avg / budget, 100.0f * (float)mx / budget, avg / (float)frameLen);
}

static const char* profTag(bool sub, bool two, bool core0) {
    return !two ? " -" : core0 ? (sub ? "sc0" : " c0") : (sub ? "sc1" : " c1");
}

/** The blocks of one lane; the first `core0` of them run on core 0. */
static void profLane(DspPipeline& pl, bool sub, bool two, size_t core0, float budget, uint32_t frameLen) {
    DspModule* m[GRAPH_MAX_MODULES];
    const size_t n = pl.getLane(sub, m);
    for (size_t i = 0; i < n; i++) {
        const GraphNode* node = pl.getGraph() ? graphFindNode(*pl.getGraph(), m[i]->getModuleId()) : nullptr;
        profModule(profTag(sub, two, i < core0), *m[i], budget, frameLen, node ? node->num & 0x3F : 0);
    }
}

/** The inputs of the mixers. They are in no lane: the split puts them on the core where the sound is needed. */
static void profMixers(DspPipeline& pl, bool two, size_t mainK, size_t subK, float budget, uint32_t frameLen) {
    const GraphProgram& p = pl.getProgram();
    graphClampCut(p, mainK, subK);
    const uint64_t core0 = p.cutMain[mainK] | p.cutSub[subK];
    for (size_t i = 0; i < p.nSteps; i++) {
        const GraphStep& s = p.step[i];
        if (s.op != GRAPH_OP_GAIN && s.op != GRAPH_OP_ADD) continue;
        const uint64_t   bit  = (uint64_t)1 << i;
        const GraphNode* node = pl.getGraph() ? graphFindNode(*pl.getGraph(), s.block) : nullptr;
        profModule(profTag(!(p.mainMask & bit), two, core0 & bit), *s.m, budget, frameLen, node ? node->num & 0x3F : 0, s.pin + 1);
    }
}

// Holding graphLock(): added blocks must not go away meanwhile
static void profReport(DspPipeline& pl, uint32_t fs) {
    const uint32_t frameLen = pl.getProfFrameLen();
    if (fs == 0 || frameLen == 0) { profLine("[PROF] no audio running\n"); return; }
    const uint32_t mhz    = ESP.getCpuFreqMHz();
    const float    budget = (float)frameLen / (float)fs * (float)mhz * 1.0e6f;   // cycles per frame

    profLine("[PROF] fs=%lu frame=%lu cpu=%luMHz budget=%.0fus (%.0f cyc/smp)\n", (unsigned long)fs,
             (unsigned long)frameLen, (unsigned long)mhz, (double)(budget / (float)mhz), (double)(budget / (float)frameLen));
    // Split pipeline: "c0" = stage A on core 0, "c1" = stage B on core 1 (each total includes its part of the
    // sub chain). A block line shows the core it is on: c0/c1 main path, sc0/sc1 blocks that only the sub needs.
    // If the worker could not be started everything runs as one stage: the c0 total stays empty.
#if DSP_DUAL_CORE
    const bool   two   = pl.profStageATotal().profN != 0;
    const size_t mainK = pl.getSplit(), subK = pl.getSubSplit();
    profModule("c0", pl.profStageATotal(), budget, frameLen);
#else
    const bool   two   = false;
    const size_t mainK = 0, subK = 0;
#endif
    profModule(two ? "c1" : "main", pl.profMainTotal(), budget, frameLen);       // dual core off: one total
    profLane(pl, false, two, mainK, budget, frameLen);
#ifdef USING_SUB_OUT
    profModule("sub", pl.profSubTotal(), budget, frameLen);      // one-core path only (empty when split)
    profLane(pl, true, two, subK, budget, frameLen);
#endif
    profMixers(pl, two, mainK, subK, budget, frameLen);
}

void logStreamPoll(UartProtocol& uart, DspPipeline& pipeline, uint32_t sampleRate) {
    const uint32_t now = millis();
    if (s_stream && (uint32_t)(now - s_lastCtrlMs) > LOG_EXPIRE_MS) { s_stream = false; s_profile = false; }
    pipeline.setProfiling(s_profile);
    if (!s_stream) return;

    static uint32_t lastSend = 0, lastProf = 0;
    if (s_profile && now - lastProf >= PROF_MS) {
        std::unique_lock<std::recursive_mutex> lock(pipeline.graphLock(), std::try_to_lock);     // busy: next time
        if (lock) { lastProf = now; profReport(pipeline, sampleRate); }
    }
    if (now - lastSend >= LOG_SEND_MS && uart.txReady()) {   // Wi-Fi slower than the log: keep it in the ring
        lastSend = now;
        const uint32_t dropped = logTakeDropped();
        if (dropped) {
            char b[64];
            const int n = snprintf(b, sizeof(b), "\n[LOG] ... %lu bytes dropped\n", (unsigned long)dropped);
            uart.sendFrame(CMD_LOG_DATA, MODULE_ID_SYSTEM, (const uint8_t*)b, (uint16_t)n);
        }
        uint8_t chunk[UART_MAX_DATA_LEN];
        const size_t n = logPop(chunk, sizeof(chunk));
        if (n) uart.sendFrame(CMD_LOG_DATA, MODULE_ID_SYSTEM, chunk, (uint16_t)n);
    }
}

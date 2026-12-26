/**
 * @file dsp_pipeline.cpp
 * @brief DSP Pipeline implementation
 */

#include "dsp_pipeline.h"
#include <Arduino.h>
#include "../utils/fixed_math.h"
#include "../utils/psram.h"
#include <math.h>
#include <string.h>
#include <esp_cpu.h>      // esp_cpu_get_cycle_count() for the CPU profile

void DspPipeline::init(int32_t sampleRate, int32_t numChannels) {
    uint8_t keepOrder[CHAIN_LENGTH];
    const size_t keepN = _chainBuilt ? getChainOrder(keepOrder, CHAIN_LENGTH) : 0;
#ifdef USING_SUB_OUT
    uint8_t keepSub[SUB_CHAIN_LENGTH];
    const size_t keepSubN = _subChainBuilt ? getSubChainOrder(keepSub, SUB_CHAIN_LENGTH) : 0;
#endif

    _chain[0]  = &_mmparamGain;
    _chain[1]  = &_preeq;
    _chain[2]  = &_preGain;
    _chain[3]  = &_compander;
    _chain[4]  = &_exciter;
    _chain[5]  = &_dynamicBass;
    _chain[6]  = &_virtualBass;
    _chain[7]  = &_dynamicEq;
    _chain[8]  = &_isf1;
#ifdef USING_SUB_OUT
    // ISF 2 is run by the sub chain (see below); the rest of the main chain shifts up by one
    _chain[9]  = &_eqDsp_1;
    _chain[10] = &_eqDsp_2;
    _chain[11] = &_leftRightEq;
    _chain[12] = &_drc;
    _chain[13] = &_postGain;
#else
    _chain[9]  = &_isf2;
    _chain[10] = &_eqDsp_1;
    _chain[11] = &_eqDsp_2;
    _chain[12] = &_leftRightEq;
    _chain[13] = &_drc;
    _chain[14] = &_postGain;
#endif

    // Assign module IDs for instances that share a class
    _mmparamGain.setModuleId(MODULE_ID_MMPARAM_GAIN);
    _preGain.setModuleId(MODULE_ID_PRE_GAIN);
    _postGain.setModuleId(MODULE_ID_POST_GAIN);

    _preeq.setModuleId(MODULE_ID_PRE_EQ);
    _eqDsp_1.setModuleId(MODULE_ID_EQ_DSP_1);
    _eqDsp_2.setModuleId(MODULE_ID_EQ_DSP_2);

    _isf1.setModuleId(MODULE_ID_ISF_1);
    _isf2.setModuleId(MODULE_ID_ISF_2);

    memcpy(_defaultChain, _chain, sizeof(_chain));
    if (keepN) setChainOrder(keepOrder, keepN);   // re-init (sample-rate change) keeps the order set from the app
    _chainBuilt = true;

#if DSP_DUAL_CORE
    _cycPerSample = sampleRate > 0 ? (float)ESP.getCpuFreqMHz() * 1.0e6f / (float)sampleRate : 0.0f;
    _guardPending = false;
#endif

    // Initialize all modules and distribute scratchpad
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        _chain[i]->setScratchpad(&scratchpad);
        _chain[i]->init(sampleRate, numChannels);
    }

    // Default enabled: mmparam/pre/post gain + pre eq
    _mmparamGain.enable();
    _preGain.enable();
    _preeq.enable();
    _preeq.setNumBand(3);
    _postGain.enable();

    #if !defined(USING_DISPLAY) 
    _mmparamGain.setGainDb(0);
    #endif

#ifdef USING_SUB_OUT
    _subChain[0] = &_subDynBass;
    _subChain[1] = &_subVBass;
    _subChain[2] = &_subEq;
    _subChain[3] = &_subDynEq;
    _subChain[4] = &_isf2;       // ISF 2 (moved from the main chain; module ID unchanged)
    _subChain[5] = &_subDrc;
    _subChain[6] = &_subGain;

    _subDynBass.setModuleId(MODULE_ID_SUB_DYNAMIC_BASS);
    _subVBass.setModuleId(MODULE_ID_SUB_VIRTUAL_BASS);
    _subEq.setModuleId(MODULE_ID_SUB_EQ);
    _subDynEq.setModuleId(MODULE_ID_SUB_DYNAMIC_EQ);
    _subDrc.setModuleId(MODULE_ID_SUB_DRC);
    _subGain.setModuleId(MODULE_ID_SUB_GAIN);

    memcpy(_subDefaultChain, _subChain, sizeof(_subChain));
    if (keepSubN) setSubChainOrder(keepSub, keepSubN);    // re-init keeps the order set from the app
    _subChainBuilt = true;

    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) {
        _subChain[i]->setScratchpad(&scratchpad);   // shared scratchpad: the sub chain runs after the main chain, same task
        _subChain[i]->init(sampleRate, numChannels);
    }

    // Defaults (a loaded preset overrides all of this): sub output OFF, EQ ON with a 4th-order
    // Butterworth low-pass at 80 Hz (two biquads, Q = 0.541 and 1.307) so that enabling the sub
    // never sends full-range audio to the subwoofer.
    EQFilterParams lp = {};
    lp.enabled = 1;
    lp.type    = EQ_FILTER_TYPE_LOW_PASS;
    lp.f0      = 80;
    lp.gain    = 0;
    lp.Q       = FLOAT_TO_Q_Q610(0.5412f);
    _subEq.setBand(0, lp);
    lp.Q       = FLOAT_TO_Q_Q610(1.3066f);
    _subEq.setBand(1, lp);
    _subEq.enable();
    _subGain.setGainDb(0);
    _subGain.disable();
    _subWasActive = false;
    if (_subDelay == nullptr)
        _subDelay = (float*)PSRAM_MALLOC((SUB_ALIGN_MAX + 1) * sizeof(float));
#endif

    if (!buildProgram()) LOG_ERROR("DSP", "Effect graph refused, audio passes unprocessed");
}

// Two permuted chains always compile (test/host/test_graph.cpp). On an error the program in use stays.
bool DspPipeline::buildProgram() {
    _orderDirty = false;
    uint8_t mainIds[CHAIN_LENGTH];
    uint32_t have = 0;
    for (size_t i = 0; i < CHAIN_LENGTH; i++) { mainIds[i] = _chain[i]->getModuleId(); have |= 1u << mainIds[i]; }
    DspGraph g;
#ifdef USING_SUB_OUT
    uint8_t subIds[SUB_CHAIN_LENGTH];
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) { subIds[i] = _subChain[i]->getModuleId(); have |= 1u << subIds[i]; }
    graphFromChains(mainIds, CHAIN_LENGTH, subIds, SUB_CHAIN_LENGTH, g);
    const GraphLimits lim = { have, GRAPH_MAX_BUFFERS, true };
#else
    graphFromChains(mainIds, CHAIN_LENGTH, nullptr, 0, g);
    const GraphLimits lim = { have, GRAPH_MAX_BUFFERS, false };
#endif
    GraphProgram& next = _prog[_active ^ 1];
    if (compileGraph(g, lim, next).err != GRAPH_OK) return false;
    for (size_t i = 0; i < next.nSteps; i++)
        if (next.step[i].op == GRAPH_OP_MODULE) next.step[i].m = getModuleById(next.step[i].module);
    _active ^= 1;
    return true;
}

// Run the steps in `mask` in order. `subDelay`: alignment delay of the sub tap.
void IRAM_ATTR DspPipeline::runSteps(const GraphProgram& p, uint64_t mask, float* const* buf, size_t numSamples,
                                     SharedScratchpad* pad, int subDelay)
{
    const bool prof = _profiling;
    for (size_t i = 0; i < p.nSteps; i++) {
        if (!(mask & ((uint64_t)1 << i))) continue;
        const GraphStep& s = p.step[i];
        if (s.op != GRAPH_OP_MODULE) {
#ifdef USING_SUB_OUT
            if (s.align) { tapSub(buf[s.src], numSamples, subDelay, buf[s.dst]); continue; }
#endif
            graphRunUtility(s, buf, numSamples);
            continue;
        }
        DspModule* m = s.m;
        if (!m->isEnabled()) continue;
        m->setScratchpad(pad);          // a module may change core between frames: use that core's buffers
        const uint32_t c0 = esp_cpu_get_cycle_count();
        m->process(buf[s.dst], numSamples);
        const uint32_t c = esp_cpu_get_cycle_count() - c0;
        m->loadCyc = m->loadCyc ? m->loadCyc + (uint32_t)((int32_t)(c - m->loadCyc) >> 3) : c;
        if (prof) m->profAdd(c);
    }
#ifndef USING_SUB_OUT
    (void)subDelay;
#endif
}

// One cheap pass: track the peak and catch NaN/Inf/runaway values.
bool IRAM_ATTR DspPipeline::outputIsBad(const float* samples, size_t total) {
    float peak = _peak;
    for (size_t i = 0; i < total; i++) {
        const float a = fabsf(samples[i]);
        if (!(a <= 1.0e6f)) return true;            // false for NaN, Inf and absurd values
        if (a > peak) peak = a;
    }
    _peak = peak;
    return false;
}

float* IRAM_ATTR DspPipeline::processFrame(float* samples, size_t numSamples)
{
    const bool     prof  = _profiling;
    const uint32_t profT0 = prof ? esp_cpu_get_cycle_count() : 0;
    _profFrameLen = (uint32_t)numSamples;

    const GraphProgram& p = program();
    float* buf[GRAPH_MAX_BUFFERS] = { samples };
#if GRAPH_MAX_BUFFERS > 1
    for (size_t i = 1; i < GRAPH_MAX_BUFFERS; i++) buf[i] = _buf[i - 1];
#endif
#ifdef USING_SUB_OUT
    // The main lane, including the sub tap; processSub() runs the rest
    const bool subOn = _subGain.isEnabled() && numSamples <= DSP_FRAME_SIZE;
    if (subOn && !_subWasActive) resetSubState();
    _subWasActive = subOn;
    _mainIn  = samples;
    _subTapN = subOn ? numSamples : 0;
    runSteps(p, p.cutMain[p.nMain] & (subOn ? p.allMask : p.mainMask), buf, numSamples, &scratchpad, subOn ? subAlignDelay(p) : 0);
#else
    runSteps(p, p.mainMask, buf, numSamples, &scratchpad, 0);
#endif
    samples = buf[p.mainBuf];

    // ── Output guard ────────────────────────────────────────────────────────
    // IIR/envelope state never recovers from a NaN by itself, so on detection the
    // frame is muted and every module state is cleared (parameters are untouched)
    // May decrease performance slightly, but it is better than a runaway DAC output.
    const size_t total = numSamples * DSP_NUM_CHANNELS;
    if (_guardOn && outputIsBad(samples, total)) {
        memset(samples, 0, total * sizeof(float));
        for (size_t i = 0; i < CHAIN_LENGTH; i++) _chain[i]->reset();
        _nanResets = _nanResets + 1;
    }
    if (prof) _profMain.profAdd(esp_cpu_get_cycle_count() - profT0);
    return samples;
}

#if DSP_DUAL_CORE
// ── Split pipeline ──────────────────────────────────────────────────────────

void IRAM_ATTR DspPipeline::planStages(DspFrame& f, size_t numSamples) {
    const GraphProgram& p = program();
    size_t k = _split, j = _subSplit;
    graphClampCut(p, k, j);
    f.prog = &p;
    f.n    = numSamples;
    uint64_t run = p.mainMask;
#ifdef USING_SUB_OUT
    f.subOn = _subGain.isEnabled() && numSamples <= DSP_FRAME_SIZE;
    // Reset here: stage A is idle and the pending block cannot hold sub audio (the sub was off for it).
    if (f.subOn && !_subWasActive) resetSubState();
    _subWasActive = f.subOn;
    f.subDelay = f.subOn ? subAlignDelay(p) : 0;
    if (f.subOn) run = p.allMask;
#endif
    f.maskA = run & (p.cutMain[k] | p.cutSub[j]);
    f.maskB = run & ~f.maskA;
    f.resA = f.resB = 0;
    for (size_t i = 0; i < p.nSteps; i++) {
        const GraphStep& s = p.step[i];
        const uint32_t res = s.op == GRAPH_OP_MODULE ? 1u << s.module : (s.align ? 1u : 0u);
        const uint64_t bit = (uint64_t)1 << i;
        if (f.maskA & bit) f.resA |= res;
        else if (f.maskB & bit) f.resB |= res;
    }
    _profFrameLen = (uint32_t)numSamples;
}

static inline void frameBuffers(DspFrame& f, float** buf) {
    for (size_t i = 0; i < GRAPH_MAX_BUFFERS; i++) buf[i] = f.buf[i];
}

void IRAM_ATTR DspPipeline::runStageA(DspFrame& f) {
    const bool     prof = _profiling;
    const uint32_t t0   = prof ? esp_cpu_get_cycle_count() : 0;
    float* buf[GRAPH_MAX_BUFFERS];
    frameBuffers(f, buf);
#ifdef USING_SUB_OUT
    runSteps(*f.prog, f.maskA, buf, f.n, &_padA, f.subDelay);
#else
    runSteps(*f.prog, f.maskA, buf, f.n, &_padA, 0);
#endif
    if (prof) _profStageA.profAdd(esp_cpu_get_cycle_count() - t0);
}

void IRAM_ATTR DspPipeline::runStageB(DspFrame& f) {
    const bool     prof = _profiling;
    const uint32_t t0   = prof ? esp_cpu_get_cycle_count() : 0;
    float* buf[GRAPH_MAX_BUFFERS];
    frameBuffers(f, buf);
#ifdef USING_SUB_OUT
    runSteps(*f.prog, f.maskB, buf, f.n, &scratchpad, f.subDelay);
#else
    runSteps(*f.prog, f.maskB, buf, f.n, &scratchpad, 0);
#endif
    float* out = buf[f.prog->mainBuf];
    const size_t total = f.n * DSP_NUM_CHANNELS;
    if (_guardOn && outputIsBad(out, total)) {
        memset(out, 0, total * sizeof(float));
        _guardPending = true;               // stage A may be running now: states are cleared later
        _nanResets = _nanResets + 1;
    }
#ifdef USING_SUB_OUT
    if (f.subOn && guardSub(buf[f.prog->subBuf], f.n)) _guardPending = true;
#endif
    if (prof) _profMain.profAdd(esp_cpu_get_cycle_count() - t0);
}

bool DspPipeline::takeGuardReset() {
    if (!_guardPending) return false;
    _guardPending = false;
    for (size_t i = 0; i < CHAIN_LENGTH; i++) _chain[i]->reset();
#ifdef USING_SUB_OUT
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) _subChain[i]->reset();
#endif
    return true;
}

// Stage A = the first k modules of the main lane + the first j of the sub lane on core 0, everything else on
// core 1. Pick k and j so that the busier core is as idle as possible. Core 0 also runs Wi-Fi, UART, display and
// clock monitor, so its load is weighted up and capped at DSP_CORE0_CAP_PCT of the frame period.
void DspPipeline::rebalance(size_t numSamples) {
    if (_fixedSplit) { _split = _fixedSplit; _subSplit = _fixedSubSplit; return; }

    const GraphProgram& p = program();
#ifdef USING_SUB_OUT
    const bool subOn = _subGain.isEnabled();
#else
    const bool subOn = false;
#endif
    // Load of the first k modules of a lane
    uint32_t mainUpTo[GRAPH_MAX_MODULES + 1], subUpTo[GRAPH_MAX_MODULES + 1];
    auto sumUp = [&](const uint8_t* lane, size_t count, uint32_t* upTo) {
        upTo[0] = 0;
        for (size_t i = 0; i < count; i++) {
            const GraphStep& s = p.step[lane[i]];
            const bool runs = s.m->isEnabled() && (subOn || (s.use & GRAPH_USE_MAIN));
            upTo[i + 1] = upTo[i] + (runs ? s.m->loadCyc : 0);
        }
    };
    sumUp(p.laneMain, p.nMain, mainUpTo);
    sumUp(p.laneSub, p.nSub, subUpTo);
    const uint32_t total = mainUpTo[p.nMain] + subUpTo[p.nSub];
    const uint32_t cap   = (uint32_t)(_cycPerSample * (float)numSamples * (DSP_CORE0_CAP_PCT / 100.0f));

    auto score = [&](uint32_t onA) -> uint32_t {
        const uint32_t c0 = (uint32_t)((uint64_t)onA * DSP_CORE0_WEIGHT_PCT / 100u);
        const uint32_t c1 = total - onA;
        return c0 > c1 ? c0 : c1;
    };

    size_t   bestK = 2, bestJ = 0;
    uint32_t bestScore = 0, bestOnA = 0;
    bool     have = false;
    for (size_t k = 2; k <= p.nMain; k++) {
        for (size_t j = 0; j <= p.nSub && p.subNeeds[j] <= k; j++) {
            const uint32_t onA = mainUpTo[k] + subUpTo[j];
            if (cap && (k > 2 || j > 0) && onA > cap) continue;
            const uint32_t s = score(onA);
            // equal score: keep the work on core 1
            if (!have || s < bestScore || (s == bestScore && onA < bestOnA)) {
                bestK = k; bestJ = j; bestScore = s; bestOnA = onA; have = true;
            }
        }
    }

    size_t curK = _split, curJ = _subSplit;
    graphClampCut(p, curK, curJ);
    const uint32_t curA = mainUpTo[curK] + subUpTo[curJ];
    const bool     curOver = cap && (curK > 2 || curJ > 0) && curA > cap;
    // Move only for a real gain: moving modules to core 0 costs one non-parallel frame.
    if (have && (curOver || (uint64_t)bestScore * 100u < (uint64_t)score(curA) * 93u)) {
        _split = bestK;
        _subSplit = bestJ;
    }
}
#endif // DSP_DUAL_CORE

// Enable-mask bit of each module, keyed by module ID (NOT by chain position: the chain can be reordered).
// Same layout as before: modules that existed before Virtual Bass keep their original bit (older presets and the
// control app rely on it); Virtual Bass has bit 14. USING_SUB_OUT: ISF 2 runs in the sub chain, bit 8 is never set.
static int maskBitOf(uint8_t id) {
    switch (id) {
        case MODULE_ID_MMPARAM_GAIN: return 0;
        case MODULE_ID_PRE_EQ:       return 1;
        case MODULE_ID_PRE_GAIN:     return 2;
        case MODULE_ID_COMPANDER:    return 3;
        case MODULE_ID_EXCITER:      return 4;
        case MODULE_ID_DYNAMIC_BASS: return 5;
        case MODULE_ID_DYNAMIC_EQ:   return 6;
        case MODULE_ID_ISF_1:        return 7;
        case MODULE_ID_ISF_2:        return 8;
        case MODULE_ID_EQ_DSP_1:     return 9;
        case MODULE_ID_EQ_DSP_2:     return 10;
        case MODULE_ID_LEFTRIGHT_EQ: return 11;
        case MODULE_ID_DRC:          return 12;
        case MODULE_ID_POST_GAIN:    return 13;
        case MODULE_ID_VIRTUAL_BASS: return 14;
        default:                     return -1;
    }
}

uint16_t DspPipeline::getEnableMask() const {
    uint16_t mask = 0;
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        const int b = maskBitOf(_chain[i]->getModuleId());
        if (b >= 0 && _chain[i]->isEnabled()) mask |= (uint16_t)(1u << b);
    }
    return mask;
}

void DspPipeline::applyEnableMask(uint16_t mask) {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        const int b = maskBitOf(_chain[i]->getModuleId());
        if (b >= 0) _chain[i]->setEnabled((mask >> b) & 1);
    }
}

// ── Chain order ─────────────────────────────────────────────────────────────

size_t DspPipeline::getChainOrder(uint8_t* ids, size_t cap) const {
    size_t n = 0;
    for (size_t i = CHAIN_FIXED_HEAD; i + 1 < CHAIN_LENGTH && n < cap; i++) ids[n++] = _chain[i]->getModuleId();
    return n;
}

bool DspPipeline::setChainOrder(const uint8_t* ids, size_t n) {
    const size_t M = getMovableCount();
    if (!ids || n != M) return false;
    DspModule* next[CHAIN_LENGTH];
    bool used[CHAIN_LENGTH] = {};
    for (size_t k = 0; k < M; k++) {
        size_t found = CHAIN_LENGTH;
        for (size_t i = CHAIN_FIXED_HEAD; i + 1 < CHAIN_LENGTH; i++) {
            if (!used[i] && _chain[i]->getModuleId() == ids[k]) { found = i; break; }
        }
        if (found == CHAIN_LENGTH) return false;          // unknown, locked or duplicated ID
        used[found] = true;
        next[k] = _chain[found];
    }
    _orderVer = _orderVer + 1;                             // odd: reorder in progress
    for (size_t k = 0; k < M; k++) _chain[CHAIN_FIXED_HEAD + k] = next[k];
    _orderVer = _orderVer + 1;                             // even: stable
    _orderDirty = true;
    return true;
}

void DspPipeline::resetChainOrder() {
    _orderVer = _orderVer + 1;
    for (size_t i = CHAIN_FIXED_HEAD; i + 1 < CHAIN_LENGTH; i++) _chain[i] = _defaultChain[i];
    _orderVer = _orderVer + 1;
    _orderDirty = true;
}

int DspPipeline::getChainPos(uint8_t moduleId) const {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) if (_chain[i]->getModuleId() == moduleId) return (int)i;
    return -1;
}

DspModule* DspPipeline::getModuleById(uint8_t moduleId) {
    for (size_t i = 0; i < CHAIN_LENGTH; i++) {
        if (_chain[i]->getModuleId() == moduleId) {
            return _chain[i];
        }
    }
#ifdef USING_SUB_OUT
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) {
        if (_subChain[i] && _subChain[i]->getModuleId() == moduleId) {
            return _subChain[i];
        }
    }
#endif
    return nullptr;
}

#ifdef USING_SUB_OUT
size_t DspPipeline::getSubChainOrder(uint8_t* ids, size_t cap) const {
    size_t n = 0;
    for (size_t i = 0; i + 1 < SUB_CHAIN_LENGTH && n < cap; i++) ids[n++] = _subChain[i]->getModuleId();
    return n;
}

bool DspPipeline::setSubChainOrder(const uint8_t* ids, size_t n) {
    const size_t M = SUB_CHAIN_LENGTH - 1;
    if (!ids || n != M) return false;
    DspModule* next[SUB_CHAIN_LENGTH];
    bool used[SUB_CHAIN_LENGTH] = {};
    for (size_t k = 0; k < M; k++) {
        size_t found = SUB_CHAIN_LENGTH;
        for (size_t i = 0; i < M; i++) {
            if (!used[i] && _subChain[i]->getModuleId() == ids[k]) { found = i; break; }
        }
        if (found == SUB_CHAIN_LENGTH) return false;       // unknown, locked (SubGain) or duplicated ID
        used[found] = true;
        next[k] = _subChain[found];
    }
    for (size_t k = 0; k < M; k++) _subChain[k] = next[k];
    _orderDirty = true;
    return true;
}

void DspPipeline::resetSubChainOrder() {
    for (size_t i = 0; i + 1 < SUB_CHAIN_LENGTH; i++) _subChain[i] = _subDefaultChain[i];
    _orderDirty = true;
}

uint8_t DspPipeline::getSubEnableMask() const {
    uint8_t m = 0;
    if (_subGain.isEnabled())    m |= 0x01;
    if (_subDynBass.isEnabled()) m |= 0x02;
    if (_subEq.isEnabled())      m |= 0x04;
    if (_subDynEq.isEnabled())   m |= 0x08;
    if (_subDrc.isEnabled())     m |= 0x10;
    if (_subVBass.isEnabled())   m |= 0x20;
    if (_isf2.isEnabled())       m |= 0x40;
    return m;
}

void DspPipeline::applySubEnableMask(uint8_t m) {
    _subDynBass.setEnabled((m & 0x02) != 0);
    _subEq.setEnabled((m & 0x04) != 0);
    _subDynEq.setEnabled((m & 0x08) != 0);
    _subDrc.setEnabled((m & 0x10) != 0);
    _subVBass.setEnabled((m & 0x20) != 0);
    _isf2.setEnabled((m & 0x40) != 0);
    _subGain.setEnabled((m & 0x01) != 0);   // output switch last
}

// Lookahead on the main path delays the mains: delay the sub by the same amount, minus what the lookaheads on its own
// path already add. Blocks both paths share cancel out. Holds as long as neither path has parallel branches.
int IRAM_ATTR DspPipeline::subAlignDelay(const GraphProgram& p) const {
    int d = 0;
    for (size_t i = 0; i < p.nSteps; i++) {
        const GraphStep& s = p.step[i];
        if (s.op != GRAPH_OP_MODULE || !s.m->isEnabled()) continue;
        if (s.use == GRAPH_USE_MAIN)     d += s.m->latencySamples();
        else if (s.use == GRAPH_USE_SUB) d -= s.m->latencySamples();
    }
    if (d < 0) d = 0;
    if (d > SUB_ALIGN_MAX) d = SUB_ALIGN_MAX;
    return d;
}

void DspPipeline::resetSubState() {
    // Modules are not run while the sub is off, so their state is stale: start from a clean state.
    const GraphProgram& p = _prog[_active];
    for (size_t i = 0; i < p.nSteps; i++)
        if (p.step[i].op == GRAPH_OP_MODULE && p.step[i].use == GRAPH_USE_SUB) p.step[i].m->reset();
    if (_subDelay) memset(_subDelay, 0, (SUB_ALIGN_MAX + 1) * sizeof(float));
    _subDelayW = 0;
}

void IRAM_ATTR DspPipeline::tapSub(const float* in, size_t numSamples, int delay, float* out) {
    // The ring is fed even when the delay is 0, so that a new delay reads real history.
    int w = _subDelayW;
    for (size_t i = 0; i < numSamples; i++) {
        float m = 0.5f * (in[2 * i] + in[2 * i + 1]);
        if (_subDelay) {
            _subDelay[w] = m;
            int r = w - delay;
            if (r < 0) r += SUB_ALIGN_MAX + 1;
            m = _subDelay[r];
            if (++w > SUB_ALIGN_MAX) w = 0;
        }
        out[2 * i]     = m;
        out[2 * i + 1] = m;
    }
    _subDelayW = w;
}

// Same guard as the main chain: NaN/Inf never recover by themselves in IIR/envelope state.
bool IRAM_ATTR DspPipeline::guardSub(float* buf, size_t numSamples) {
    if (!_guardOn) return false;
    const size_t total = numSamples * 2;
    for (size_t i = 0; i < total; i++) {
        if (!(fabsf(buf[i]) <= 1.0e6f)) {
            memset(buf, 0, total * sizeof(float));
            _subNanResets = _subNanResets + 1;
            return true;
        }
    }
    return false;
}

#if DSP_DUAL_CORE
const float* IRAM_ATTR DspPipeline::processSubFrame(DspFrame& f) {
    if (!_subGain.isEnabled() || f.n > DSP_FRAME_SIZE) return nullptr;
    return f.subOn ? f.buf[f.prog->subBuf] : silentSub(f.n);   // !subOn: switched on after this block entered
}

const float* DspPipeline::silentSub(size_t numSamples) {
    if (!_subGain.isEnabled() || numSamples > DSP_FRAME_SIZE) return nullptr;
    memset(_buf[0], 0, numSamples * 2 * sizeof(float));
    return _buf[0];
}
#endif

const float* IRAM_ATTR DspPipeline::processSub(size_t numSamples) {
    if (_subTapN == 0 || numSamples != _subTapN) return nullptr;    // sub off, or not the block of the last processFrame()
    _subTapN = 0;

    const bool     prof   = _profiling;
    const uint32_t profT0 = prof ? esp_cpu_get_cycle_count() : 0;

    const GraphProgram& p = _prog[_active];
    float* buf[GRAPH_MAX_BUFFERS] = { _mainIn };
    for (size_t i = 1; i < GRAPH_MAX_BUFFERS; i++) buf[i] = _buf[i - 1];
    runSteps(p, p.allMask & ~p.cutMain[p.nMain], buf, numSamples, &scratchpad, 0);
    float* out = buf[p.subBuf];
    if (guardSub(out, numSamples))
        for (size_t k = 0; k < SUB_CHAIN_LENGTH; k++) _subChain[k]->reset();
    if (prof) _profSub.profAdd(esp_cpu_get_cycle_count() - profT0);
    return out;
}
#endif

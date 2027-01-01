/**
 * @file dsp_pipeline.cpp
 * @brief DSP Pipeline implementation
 */

#include "dsp_pipeline.h"
#include "dsp_blocks.h"
#include <Arduino.h>
#include "../utils/fixed_math.h"
#include "../utils/psram.h"
#include <math.h>
#include <new>
#include <string.h>
#include <esp_cpu.h>      // esp_cpu_get_cycle_count() for the CPU profile
#include <esp_heap_caps.h>

void DspPipeline::init(int32_t sampleRate, int32_t numChannels) {
    std::lock_guard<std::recursive_mutex> hold(_graphLock);
    _rate = sampleRate;
    _chain[0]  = &_mmparamGain;
    _chain[1]  = &_preeq;
    _chain[2]  = &_preGain;
    _chain[3]  = &_compander;
    _chain[4]  = &_exciter;
    _chain[5]  = &_dynamicBass;
    _chain[6]  = &_dynamicEq;
    _chain[7]  = &_isf1;
#ifdef USING_SUB_OUT
    // ISF 2 is run by the sub chain (see below); the rest of the main chain shifts up by one
    _chain[8]  = &_eqDsp_1;
    _chain[9]  = &_eqDsp_2;
    _chain[10] = &_leftRightEq;
    _chain[11] = &_drc;
    _chain[12] = &_postGain;
#else
    _chain[8]  = &_isf2;
    _chain[9]  = &_eqDsp_1;
    _chain[10] = &_eqDsp_2;
    _chain[11] = &_leftRightEq;
    _chain[12] = &_drc;
    _chain[13] = &_postGain;
#endif

    // Assign module IDs for instances that share a class
    _mmparamGain.setModuleId(MODULE_ID_MMPARAM_GAIN);
    // Silent = -100 dB: nobody hears it, but with nothing but zeros a PCM5102A switches its output off after 1024 frames,
    // and that is a small click each time the volume goes to Silent while music plays
    _mmparamGain.setMuteGain(1e-5f);
    _preGain.setModuleId(MODULE_ID_PRE_GAIN);
    _postGain.setModuleId(MODULE_ID_POST_GAIN);

    _preeq.setModuleId(MODULE_ID_PRE_EQ);
    _eqDsp_1.setModuleId(MODULE_ID_EQ_DSP_1);
    _eqDsp_2.setModuleId(MODULE_ID_EQ_DSP_2);

    _isf1.setModuleId(MODULE_ID_ISF_1);
    _isf2.setModuleId(MODULE_ID_ISF_2);

    memcpy(_defaultChain, _chain, sizeof(_chain));

    _cycPerSample = sampleRate > 0 ? (float)ESP.getCpuFreqMHz() * 1.0e6f / (float)sampleRate : 0.0f;
#if DSP_DUAL_CORE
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
    _subChain[1] = &_subEq;
    _subChain[2] = &_subDynEq;
    _subChain[3] = &_isf2;       // ISF 2 (moved from the main chain; module ID unchanged)
    _subChain[4] = &_subDrc;
    _subChain[5] = &_subGain;

    _subDynBass.setModuleId(MODULE_ID_SUB_DYNAMIC_BASS);
    _subEq.setModuleId(MODULE_ID_SUB_EQ);
    _subDynEq.setModuleId(MODULE_ID_SUB_DYNAMIC_EQ);
    _subDrc.setModuleId(MODULE_ID_SUB_DRC);
    _subGain.setModuleId(MODULE_ID_SUB_GAIN);

    memcpy(_subDefaultChain, _subChain, sizeof(_subChain));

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
        _subDelay = (float*)PSRAM_MALLOC((SUB_ALIGN_MAX + 1) * SUB_OUT_CHANNELS * sizeof(float));
#endif

#if DSP_DUAL_CORE
    if (!_more) {
        const size_t bytes = 2 * FRAME_MORE_BUFFERS * DSP_FRAME_SAMPLES * sizeof(float);
        _more = (float*)psramOrInternal(bytes);
        if (_more) memset(_more, 0, bytes);
        else       LOG_ERROR("DSP", "No memory for the buffers of mixers");
    }
#endif

    // A re-init (sample-rate change) keeps the graph and its blocks
    for (DspModule* m = _added; m; m = m->nextBlock) m->init(sampleRate, numChannels);
    if (!_graph && (_graph = new (std::nothrow) DspGraph)) factoryGraph(*_graph);
    GraphUpdate* u = new (std::nothrow) GraphUpdate;
    if (u && _graph) u->graph = *_graph;
    if (u && _graph && prepareGraph(*u).err == GRAPH_OK) {
        _next = _active ^ 1;
        retireMixers(_prog[_next]);
        _prog[_next] = u->prog;
        u->freshMix = nullptr;
        swapGraph();
    } else {
        LOG_ERROR("DSP", "No effect graph, audio passes unprocessed");
    }
    delete u;
    noteInputs();
    _settle = 0;                    // the output starts from silence anyway
    _wantSilence = false;
    freeRetired();
}

// ── Effect graph ────────────────────────────────────────────────────────────

// A step that brings one input into a mixer; its module is a MixInput
static inline bool isMix(const GraphStep& s) { return s.op == GRAPH_OP_GAIN || s.op == GRAPH_OP_ADD; }

// Does this step run block m, or one of its outputs?
static inline bool isStepOf(const GraphStep& s, const DspModule& m) { return s.m && s.m == const_cast<DspModule&>(m).part(s.pin); }

static DspModule* findBlock(DspModule* list, uint8_t id) {
    while (list && list->getModuleId() != id) list = list->nextBlock;
    return list;
}

void DspPipeline::GraphUpdate::dropFresh() {
    for (DspModule** list : { &fresh, &freshMix })
        while (*list) { DspModule* m = *list; *list = m->nextBlock; destroyBlock(m); }
}

GraphResult DspPipeline::prepareGraph(GraphUpdate& u) const {
    u.dropFresh();
#ifdef USING_SUB_OUT
    GraphLimits lim = { GRAPH_MAX_BUFFERS, true, SUB_OUT_CHANNELS == 1, GRAPH_MAX_LINES };
#else
    GraphLimits lim = { GRAPH_MAX_BUFFERS, false, false, GRAPH_MAX_LINES };
#endif
#ifdef USING_AUX_IN
    lim.aux = true;
#endif
#if DSP_DUAL_CORE
    if (!_more) { lim.buffers = FRAME_OWN_BUFFERS; lim.aux = false; }
#endif
    const GraphResult r = compileGraph(u.graph, lim, u.prog);
    if (r.err != GRAPH_OK) return r;
    // Also the blocks that are not wired yet: they can be set up before they are used
    for (size_t i = 0; i < u.graph.nNodes; i++) {
        const GraphNode& n = u.graph.node[i];
        if (n.id < BLOCK_ID_ADDED || n.id >= BLOCK_ID_PORT) continue;
        const DspModule* have = findBlock(_added, n.id);
        if (have && have->getBlockType() == n.kind) continue;
        DspModule* m = createBlock(n.kind, n.id, _rate);
        if (!m) { u.dropFresh(); return { GRAPH_ERR_MEMORY, n.id }; }
        m->nextBlock = u.fresh;
        u.fresh = m;
    }
    for (size_t i = 0; i < u.prog.nSteps; i++) {
        GraphStep& s = u.prog.step[i];
        if (isMix(s)) {
            s.m = createMixInput(s);
            if (!s.m) { u.dropFresh(); return { GRAPH_ERR_MEMORY, s.block }; }
            s.m->nextBlock = u.freshMix;
            u.freshMix = s.m;
        }
        if (s.op != GRAPH_OP_MODULE) continue;
        DspModule* m = findBlock(u.fresh, s.block);
        s.m = (m ? m : getModuleById(s.block))->part(s.pin);
    }
    for (size_t i = 0; !_hasAux && i < u.graph.nNodes; i++) {           // the port of the second input is opened when the graph is in use
        const GraphNode& n = u.graph.node[i];
        if (n.kind != GRAPH_KIND_IN_AUX || heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= blockHeapReserve() + AUX_PORT_BYTES) continue;
        u.dropFresh();
        return { GRAPH_ERR_MEMORY, n.id };
    }
    return r;
}

void DspPipeline::noteInputs() {
    if (!_graph) return;
    bool aux = false;
    for (size_t i = 0; i < _graph->nNodes; i++) aux |= _graph->node[i].kind == GRAPH_KIND_IN_AUX;
    _hasAux = aux;
    _heard  = graphInputs(*_graph);
    for (DspModule* m = _added; m; m = m->nextBlock)
        if (m->getBlockType() == BLOCK_LEVELER) static_cast<Leveler*>(m)->followVolume(graphFeeds(*_graph, MODULE_ID_MMPARAM_GAIN, m->getModuleId()) ? &_mmparamGain : nullptr);
}

void DspPipeline::useGraph(GraphUpdate& u) {
    if (_graph)
        for (size_t i = 0; i < u.graph.nNodes; i++) {
            const uint8_t id = u.graph.node[i].id;
            if (id < BLOCK_ID_ADDED && !graphFindNode(*_graph, id)) resetBlock(*getModuleById(id));
        }
    // Added blocks without a place in the new graph
    for (DspModule** at = &_added; *at;) {
        DspModule* m = *at;
        const GraphNode* n = graphFindNode(u.graph, m->getModuleId());
        if (n && n->kind == m->getBlockType()) { at = &m->nextBlock; continue; }
        *at = m->nextBlock;
        m->nextBlock = _retired;
        _retired = m;
    }
    while (u.fresh) { DspModule* m = u.fresh; u.fresh = m->nextBlock; m->nextBlock = _added; _added = m; }

    if (_graph) *_graph = u.graph;
    noteInputs();
    if (isRunning(u)) {                             // blocks only moved in the drawing, or gains of mixers changed: nothing to switch
        _next = _active;
        const GraphProgram& p = _prog[_active];
        for (size_t i = 0; i < p.nSteps; i++) {
            if (!isMix(p.step[i])) continue;
            MixInput& m = *static_cast<MixInput*>(p.step[i].m);
            m.setGain(u.prog.step[i].gain);
            m.setSync(!u.prog.step[i].early);
        }
        while (u.freshMix) { DspModule* m = u.freshMix; u.freshMix = m->nextBlock; m->nextBlock = _retired; _retired = m; }
    } else {
        retireMixers(_prog[_active ^ 1]);
        _prog[_active ^ 1] = u.prog;                // free: at most one switch per block (after a clock gap a silent block may still use it)
        u.freshMix = nullptr;
        _next = _active ^ 1;
    }
    _wantSilence = false;
}

bool DspPipeline::isRunning(const GraphUpdate& u) const {
    const GraphProgram &a = u.prog, &b = _prog[_active];
    const size_t steps = offsetof(GraphProgram, step), behind = offsetof(GraphProgram, laneMain);
    if (memcmp(&a, &b, steps) || memcmp((const uint8_t*)&a + behind, (const uint8_t*)&b + behind, sizeof(a) - behind)) return false;
    for (size_t i = 0; i < a.nSteps; i++) {
        if (memcmp(&a.step[i], &b.step[i], offsetof(GraphStep, gain))) return false;
        if (!isMix(a.step[i]) && a.step[i].m != b.step[i].m) return false;
    }
    return true;
}

void DspPipeline::retireMixers(GraphProgram& p) {
    for (size_t i = 0; i < p.nSteps; i++) {
        GraphStep& s = p.step[i];
        if (!isMix(s) || !s.m) continue;
        s.m->nextBlock = _retired;
        _retired = s.m;
        s.m = nullptr;
    }
}

bool DspPipeline::setMixerInput(uint8_t mixer, uint8_t pin, uint8_t what, float value) {
    const bool dB = what == MIX_GAIN;
    if (!_graph || !(dB ? value >= MIX_GAIN_MIN && value <= GRAPH_MAX_GAIN_DB : value == 0.0f || value == 1.0f)) return false;
    const GraphNode* n = graphFindNode(*_graph, mixer);
    if (!n || n->kind != GRAPH_KIND_MIXER) return false;
    for (size_t i = 0; i < _graph->nWires; i++) {
        GraphWire& w = _graph->wire[i];
        if (w.dst != mixer || w.pin != pin) continue;
        const uint8_t bit = what == MIX_INVERT ? GRAPH_WIRE_INVERT : what == MIX_ON ? GRAPH_WIRE_OFF : GRAPH_WIRE_EARLY;
        if (dB) w.gainQ88 = (int16_t)lroundf(value * 256.0f);
        else if (what == MIX_INVERT || what == MIX_ON || what == MIX_SYNC) w.flags = (value != 0.0f) == (what == MIX_INVERT) ? w.flags | bit : w.flags & ~bit;
        else return false;
        if (what == MIX_ON) noteInputs();
        // Also in a graph that still waits for silence
        for (const GraphProgram& p : _prog)
            for (size_t k = 0; k < p.nSteps; k++) {
                const GraphStep& s = p.step[k];
                if (!isMix(s) || !s.m || s.block != mixer || s.pin != pin) continue;
                static_cast<MixInput*>(s.m)->setGain(graphWireGain(w));
                static_cast<MixInput*>(s.m)->setSync(!(w.flags & GRAPH_WIRE_EARLY));
            }
        return true;
    }
    return false;
}

static bool usesBlock(const GraphProgram& p, const DspModule* m) {
    for (size_t i = 0; i < p.nSteps; i++) if (isStepOf(p.step[i], *m)) return true;
    return false;
}

void DspPipeline::freeRetired() {
    // A block in flight points to one of the two programs. Two frames after a switch, when graphBusy() ends, the old one
    // is out of use; before that, only a block that is in neither of them can go.
    const bool busy = graphBusy();
    if (!busy) retireMixers(_prog[_active ^ 1]);
    for (DspModule** at = &_retired; *at;) {
        DspModule* m = *at;
        if (busy && (usesBlock(_prog[0], m) || usesBlock(_prog[1], m))) { at = &m->nextBlock; continue; }
        *at = m->nextBlock;
        destroyBlock(m);
    }
}

void IRAM_ATTR DspPipeline::serviceGraph(bool silent) {
    _isSilent = silent;
    if (!silent) return;
    if (_next != _active) swapGraph();
    else if (_settle > 0) _settle = _settle - DSP_FRAME_SIZE;
}

void DspPipeline::swapGraph() {
    const GraphProgram& old  = _prog[_active];
    const GraphProgram& next = _prog[_next];
#ifdef USING_SUB_OUT
    const bool subRuns = _subWasActive;
#else
    const bool subRuns = false;
#endif
    auto ran = [&](const DspModule* m) {
        for (size_t i = 0; i < old.nSteps; i++) if (old.step[i].m == m) return subRuns || (old.step[i].use & GRAPH_USE_MAIN);
        return false;
    };
    for (size_t i = 0; i < next.nSteps; i++) {
        const GraphStep& s = next.step[i];
        if (s.op == GRAPH_OP_MODULE && !ran(s.m)) s.m->reset();                // holds old audio
    }
    GraphDelays d;
    planDelays(next, d);
    _settle = d.total + 2 * DSP_FRAME_SIZE;

    _active = _next;
    _orderVer = _orderVer + 1;
}

bool DspPipeline::runs(const DspModule& m) const {
    if (!m.isEnabled()) return false;
#ifdef USING_SUB_OUT
    const uint8_t on = _subGain.isEnabled() ? GRAPH_USE_MAIN | GRAPH_USE_SUB : GRAPH_USE_MAIN;
#else
    const uint8_t on = GRAPH_USE_MAIN;
#endif
    const GraphProgram& p = _prog[_next];
    for (size_t i = 0; i < p.nSteps; i++) if (isStepOf(p.step[i], m) && (p.step[i].use & on)) return true;
    return false;
}

uint16_t DspPipeline::getLoad(const DspModule& m) const {
    uint32_t cycles = m.loadCyc;
    const GraphProgram& p = _prog[_next];
    for (size_t i = 0; i < p.nSteps; i++) if (p.step[i].m != &m && isStepOf(p.step[i], m)) cycles += p.step[i].m->loadCyc;      // its outputs
    const float load = _cycPerSample > 0.0f ? 1000.0f * (float)cycles / (_cycPerSample * DSP_FRAME_SIZE) : 0.0f;
    return load < 65535.0f ? (uint16_t)(load + 0.5f) : 65535;
}

size_t DspPipeline::getLane(bool sub, DspModule** m) const {
    const GraphProgram& p = _prog[_active];
    const size_t n = sub ? p.nSub : p.nMain;
    for (size_t i = 0; i < n; i++) m[i] = p.step[sub ? p.laneSub[i] : p.laneMain[i]].m;
    return n;
}

void DspPipeline::resetModules(uint8_t use) {
    const GraphProgram& p = _prog[_active];
    for (size_t i = 0; i < p.nSteps; i++) {
        const GraphStep& s = p.step[i];
        if (s.m && ((s.use & GRAPH_USE_MAIN) ? GRAPH_USE_MAIN : GRAPH_USE_SUB) == use) s.m->reset();
    }
}

void DspPipeline::factoryGraph(DspGraph& g, size_t tap) const {
    uint8_t mainIds[CHAIN_LENGTH];
    for (size_t i = 0; i < CHAIN_LENGTH; i++) mainIds[i] = _defaultChain[i]->getModuleId();
#ifdef USING_SUB_OUT
    uint8_t subIds[SUB_CHAIN_LENGTH];
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) subIds[i] = _subDefaultChain[i]->getModuleId();
    graphFromChains(mainIds, CHAIN_LENGTH, subIds, SUB_CHAIN_LENGTH, tap, g);
#else
    graphFromChains(mainIds, CHAIN_LENGTH, nullptr, 0, tap, g);
#endif
}

// Every module of `chain` once, the first `head` and the last one in their place?
static bool isOrderOf(const uint8_t* ids, DspModule* const* chain, size_t n, size_t head) {
    uint32_t want = 0, got = 0;
    for (size_t i = 0; i < n; i++) {
        const uint8_t id = chain[i]->getModuleId();
        if (ids[i] >= 32 || ((i < head || i + 1 == n) && ids[i] != id)) return false;
        want |= 1u << id;
        got  |= 1u << ids[i];
    }
    return want == got;
}

bool DspPipeline::getChains(const DspGraph& g, uint8_t* mainIds, uint8_t* subIds) const {
    size_t tap;
    return readChains(g, mainIds, subIds, tap);
}

bool DspPipeline::readChains(const DspGraph& g, uint8_t* mainIds, uint8_t* subIds, size_t& tap) const {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES];
    size_t  nMain, nSub;
    if (!graphToChains(g, m, nMain, s, nSub, tap) || nMain != CHAIN_LENGTH || !isOrderOf(m, _defaultChain, CHAIN_LENGTH, CHAIN_FIXED_HEAD)) return false;
#ifdef USING_SUB_OUT
    if (nSub != SUB_CHAIN_LENGTH || !isOrderOf(s, _subDefaultChain, SUB_CHAIN_LENGTH, 0)) return false;
#else
    if (nSub != 0) return false;
#endif
    memcpy(mainIds, m, nMain);
    memcpy(subIds, s, nSub);
    return true;
}

size_t DspPipeline::getOrder(const DspGraph& g, bool sub, uint8_t* ids) const {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES];
    if (!getChains(g, m, s)) return 0;
#ifdef USING_SUB_OUT
    if (sub) { memcpy(ids, s, SUB_CHAIN_LENGTH - 1); return SUB_CHAIN_LENGTH - 1; }
#endif
    if (sub) return 0;
    memcpy(ids, m + CHAIN_FIXED_HEAD, CHAIN_LENGTH - CHAIN_FIXED_HEAD - 1);
    return CHAIN_LENGTH - CHAIN_FIXED_HEAD - 1;
}

bool DspPipeline::setOrder(DspGraph& g, bool sub, const uint8_t* ids, size_t n) const {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES];
    size_t  tap;
    if (!readChains(g, m, s, tap)) return false;
#ifdef USING_SUB_OUT
    if (sub) {
        if (n != SUB_CHAIN_LENGTH - 1) return false;
        memcpy(s, ids, n);
        if (!isOrderOf(s, _subDefaultChain, SUB_CHAIN_LENGTH, 0)) return false;
    }
    const size_t nSub = SUB_CHAIN_LENGTH;
#else
    if (sub) return false;
    const size_t nSub = 0;
#endif
    if (!sub) {
        if (n != CHAIN_LENGTH - CHAIN_FIXED_HEAD - 1) return false;
        memcpy(m + CHAIN_FIXED_HEAD, ids, n);
        if (!isOrderOf(m, _defaultChain, CHAIN_LENGTH, CHAIN_FIXED_HEAD)) return false;
    }
    graphFromChains(m, CHAIN_LENGTH, s, nSub, tap, g);
    return true;
}

// How long each input of a mixer and the sub have to wait. All of it is fixed when a block enters the pipeline.
void IRAM_ATTR DspPipeline::planDelays(const GraphProgram& p, GraphDelays& d) const {
    uint16_t lat[GRAPH_MAX_STEPS];
    for (size_t i = 0; i < p.nSteps; i++) {
        const GraphStep& s = p.step[i];
        lat[i] = s.op == GRAPH_OP_MODULE && s.m->isEnabled() ? (uint16_t)s.m->latencySamples() : 0;
    }
    graphPlanDelays(p, lat, d);
#ifdef USING_SUB_OUT
    if (d.sub < 0) d.sub = 0;
    if (d.sub > SUB_ALIGN_MAX) d.sub = SUB_ALIGN_MAX;
#endif
}

static inline void addLoad(DspModule& m, uint32_t cycles) {
    m.loadCyc = m.loadCyc ? m.loadCyc + (uint32_t)((int32_t)(cycles - m.loadCyc) >> 3) : cycles;
}

// Run the steps in `mask` in order.
void IRAM_ATTR DspPipeline::runSteps(const GraphProgram& p, uint64_t mask, float* const* buf, size_t numSamples,
                                     SharedScratchpad* pad, const GraphDelays& delay)
{
    const bool prof = _profiling;
    for (size_t i = 0; i < p.nSteps; i++) {
        if (!(mask & ((uint64_t)1 << i))) continue;
        const GraphStep& s = p.step[i];
        if (isMix(s)) {
            MixInput* m = static_cast<MixInput*>(s.m);
            const uint32_t c0 = esp_cpu_get_cycle_count();
            m->mix(buf[s.dst], buf[s.src], numSamples, s.op == GRAPH_OP_ADD, s.late ? delay.line[s.line] : 0);
            const uint32_t c = esp_cpu_get_cycle_count() - c0;
            addLoad(*m, c);
            if (prof) m->profAdd(c);
            continue;
        }
        if (s.op != GRAPH_OP_MODULE) {
#ifdef USING_SUB_OUT
            if (s.align) { tapSub(s, buf, numSamples, delay.sub); continue; }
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
        addLoad(*m, c);
        if (prof) m->profAdd(c);
    }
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

#if DSP_PLAIN_PATH
float* IRAM_ATTR DspPipeline::processFrame(float* samples, size_t numSamples, float* aux)
{
    const bool     prof  = _profiling;
    const uint32_t profT0 = prof ? esp_cpu_get_cycle_count() : 0;
    _profFrameLen = (uint32_t)numSamples;

    const GraphProgram& p = _prog[_active];
    float* buf[GRAPH_SLOTS] = { samples };
    buf[GRAPH_AUX_BUFFER] = aux;
#if GRAPH_MAX_BUFFERS > 1
    for (size_t i = 1; i < GRAPH_MAX_BUFFERS; i++) buf[i] = _buf[i - 1];
#endif
#ifdef USING_SUB_OUT
    // The main lane, including the sub tap; processSub() runs the rest
    const bool subOn = _subGain.isEnabled() && numSamples <= DSP_FRAME_SIZE;
    if (subOn && !_subWasActive) resetSubState();
    _subWasActive = subOn;
    _mainIn  = samples;
    _auxIn   = aux;
    _subTapN = subOn ? numSamples : 0;
    planDelays(p, _delays);
    runSteps(p, p.cutMain[p.nMain] & (subOn ? p.allMask : p.mainMask), buf, numSamples, &scratchpad, _delays);
#else
    GraphDelays delay;
    planDelays(p, delay);
    runSteps(p, p.mainMask, buf, numSamples, &scratchpad, delay);
#endif
    samples = buf[p.mainBuf];

    // ── Output guard ────────────────────────────────────────────────────────
    // IIR/envelope state never recovers from a NaN by itself, so on detection the
    // frame is muted and every module state is cleared (parameters are untouched)
    // May decrease performance slightly, but it is better than a runaway DAC output.
    const size_t total = numSamples * DSP_NUM_CHANNELS;
    if (_guardOn && outputIsBad(samples, total)) {
        memset(samples, 0, total * sizeof(float));
        resetModules(GRAPH_USE_MAIN);
        _nanResets = _nanResets + 1;
    }
    if (prof) _profMain.profAdd(esp_cpu_get_cycle_count() - profT0);
    return samples;
}
#endif // DSP_PLAIN_PATH

#if DSP_DUAL_CORE
// ── Split pipeline ──────────────────────────────────────────────────────────

void IRAM_ATTR DspPipeline::planStages(DspFrame& f, size_t numSamples, bool alone) {
    const GraphProgram& p = _prog[_active];
    size_t k = _split, j = _subSplit;
    graphClampCut(p, k, j);
    f.prog = &p;
    f.n    = numSamples;
    planDelays(p, f.delay);
    uint64_t run = p.mainMask;
#ifdef USING_SUB_OUT
    f.subOn = _subGain.isEnabled() && numSamples <= DSP_FRAME_SIZE;
    // Reset here: stage A is idle and the pending block cannot hold sub audio (the sub was off for it).
    if (f.subOn && !_subWasActive) resetSubState();
    _subWasActive = f.subOn;
    if (f.subOn) run = p.allMask;
#endif
    f.maskA = alone ? 0 : run & (p.cutMain[k] | p.cutSub[j]);
    f.maskB = run & ~f.maskA;
    _profFrameLen = (uint32_t)numSamples;
}

// Would stage A of `next` and stage B of `pending` touch the same block, or both the sub delay line?
bool IRAM_ATTR DspPipeline::stagesShareModule(const DspFrame& next, const DspFrame& pending) {
    if (next.prog == pending.prog) return (next.maskA & pending.maskB) != 0;
    // Only the block in which the graph changes
    for (size_t i = 0; i < next.prog->nSteps; i++) {
        const GraphStep& a = next.prog->step[i];
        if (!(next.maskA & ((uint64_t)1 << i)) || (a.op != GRAPH_OP_MODULE && !a.align)) continue;
        for (size_t k = 0; k < pending.prog->nSteps; k++) {
            const GraphStep& b = pending.prog->step[k];
            if ((pending.maskB & ((uint64_t)1 << k)) && a.m == b.m && a.align == b.align) return true;
        }
    }
    return false;
}

static inline void frameBuffers(DspFrame& f, float** buf) {
    for (size_t i = 0; i < GRAPH_MAX_BUFFERS; i++) buf[i] = f.buf(i);
#ifdef USING_AUX_IN
    buf[GRAPH_AUX_BUFFER] = f.aux();
#endif
}

void IRAM_ATTR DspPipeline::runStageA(DspFrame& f) {
    const bool     prof = _profiling;
    const uint32_t t0   = prof ? esp_cpu_get_cycle_count() : 0;
    float* buf[GRAPH_SLOTS];
    frameBuffers(f, buf);
    runSteps(*f.prog, f.maskA, buf, f.n, &_padA, f.delay);
    if (prof) _profStageA.profAdd(esp_cpu_get_cycle_count() - t0);
}

void IRAM_ATTR DspPipeline::runStageB(DspFrame& f) {
    const bool     prof = _profiling;
    const uint32_t t0   = prof ? esp_cpu_get_cycle_count() : 0;
    float* buf[GRAPH_SLOTS];
    frameBuffers(f, buf);
    runSteps(*f.prog, f.maskB, buf, f.n, &scratchpad, f.delay);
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
    resetModules(GRAPH_USE_MAIN);
    resetModules(GRAPH_USE_SUB);
    return true;
}

// Stage A = the first k modules of the main lane + the first j of the sub lane on core 0, everything else on
// core 1. Pick k and j so that the busier core is as idle as possible. Core 0 also runs Wi-Fi, UART, display and
// clock monitor, so its load is weighted up and capped at DSP_CORE0_CAP_PCT of the frame period.
void DspPipeline::rebalance(size_t numSamples) {
    if (_fixedSplit) { _split = _fixedSplit; _subSplit = _fixedSubSplit; return; }

    const GraphProgram& p = _prog[_active];
#ifdef USING_SUB_OUT
    const bool subOn = _subGain.isEnabled();
#else
    const bool subOn = false;
#endif
    // Load of the first k modules of a lane, with the mixer inputs that go with them
    uint32_t mainUpTo[GRAPH_MAX_MODULES + 1], subUpTo[GRAPH_MAX_MODULES + 1];
    auto sumUp = [&](const uint64_t* cut, size_t count, uint32_t* upTo) {
        upTo[0] = 0;
        for (size_t k = 1; k <= count; k++) {
            upTo[k] = upTo[k - 1];
            for (uint64_t more = cut[k] & ~cut[k - 1]; more; more &= more - 1) {
                const GraphStep& s = p.step[__builtin_ctzll(more)];
                if (s.m && (isMix(s) || s.m->isEnabled()) && (subOn || (s.use & GRAPH_USE_MAIN))) upTo[k] += s.m->loadCyc;
            }
        }
    };
    sumUp(p.cutMain, p.nMain, mainUpTo);
    sumUp(p.cutSub, p.nSub, subUpTo);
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
// The layout never changes: older presets and the control app rely on it. Bit 14 was Virtual Bass.
// USING_SUB_OUT: ISF 2 runs in the sub chain, bit 8 is never set.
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

DspModule* DspPipeline::getModuleById(uint8_t moduleId) const {
    // The lists of built-in blocks never change after init(): safe on every task
    for (size_t i = 0; i < CHAIN_LENGTH; i++) if (_defaultChain[i]->getModuleId() == moduleId) return _defaultChain[i];
#ifdef USING_SUB_OUT
    for (size_t i = 0; i < SUB_CHAIN_LENGTH; i++) if (_subDefaultChain[i]->getModuleId() == moduleId) return _subDefaultChain[i];
#endif
    return findBlock(_added, moduleId);
}

#ifdef USING_SUB_OUT
uint8_t DspPipeline::getSubEnableMask() const {
    uint8_t m = 0;
    if (_subGain.isEnabled())    m |= 0x01;
    if (_subDynBass.isEnabled()) m |= 0x02;
    if (_subEq.isEnabled())      m |= 0x04;
    if (_subDynEq.isEnabled())   m |= 0x08;
    if (_subDrc.isEnabled())     m |= 0x10;
    if (_isf2.isEnabled())       m |= 0x40;
    return m;
}

void DspPipeline::applySubEnableMask(uint8_t m) {
    _subDynBass.setEnabled((m & 0x02) != 0);
    _subEq.setEnabled((m & 0x04) != 0);
    _subDynEq.setEnabled((m & 0x08) != 0);
    _subDrc.setEnabled((m & 0x10) != 0);
    _isf2.setEnabled((m & 0x40) != 0);
    _subGain.setEnabled((m & 0x01) != 0);   // output switch last
}

void DspPipeline::resetSubState() {
    // Modules are not run while the sub is off, so their state is stale: start from a clean state.
    resetModules(GRAPH_USE_SUB);
    if (_subDelay) memset(_subDelay, 0, (SUB_ALIGN_MAX + 1) * SUB_OUT_CHANNELS * sizeof(float));
    _subDelayW = 0;
}

void IRAM_ATTR DspPipeline::tapSub(const GraphStep& s, float* const* buf, size_t numSamples, int delay) {
    // The ring is fed even when the delay is 0, so that a new delay reads real history.
    static const int CH = SUB_OUT_CHANNELS;         // 1: the compiler has seen to it that the tap is a MONO step
    const float* in  = buf[s.src];
    float*       out = buf[s.dst];                  // may be the same buffer
    const bool   mono = s.op == GRAPH_OP_MONO;
    int w = _subDelayW;
    for (size_t i = 0; i < numSamples; i++) {
        float l = in[2 * i], r = in[2 * i + 1];
        if (mono) l = r = 0.5f * (l + r);
        if (_subDelay) {
            _subDelay[CH * w]          = l;
            _subDelay[CH * w + CH - 1] = r;
            int at = w - delay;
            if (at < 0) at += SUB_ALIGN_MAX + 1;
            l = _subDelay[CH * at];
            r = _subDelay[CH * at + CH - 1];
            if (++w > SUB_ALIGN_MAX) w = 0;
        }
        out[2 * i]     = l;
        out[2 * i + 1] = r;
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
float* IRAM_ATTR DspPipeline::processSubFrame(DspFrame& f) {
    if (!_subGain.isEnabled() || f.n > DSP_FRAME_SIZE) return nullptr;
    return f.subOn ? f.buf(f.prog->subBuf) : silentSub(f.buf(f.prog->mainBuf ? 0 : 1), f.n);   // !subOn: switched on after this block entered
}

float* DspPipeline::silentSub(float* buf, size_t numSamples) {
    if (!_subGain.isEnabled() || numSamples > DSP_FRAME_SIZE) return nullptr;
    memset(buf, 0, numSamples * 2 * sizeof(float));
    return buf;
}
#endif

#if DSP_PLAIN_PATH
float* IRAM_ATTR DspPipeline::processSub(size_t numSamples) {
    if (_subTapN == 0 || numSamples != _subTapN) return nullptr;    // sub off, or not the block of the last processFrame()
    _subTapN = 0;

    const bool     prof   = _profiling;
    const uint32_t profT0 = prof ? esp_cpu_get_cycle_count() : 0;

    const GraphProgram& p = _prog[_active];
    float* buf[GRAPH_SLOTS] = { _mainIn };
    buf[GRAPH_AUX_BUFFER] = _auxIn;
    for (size_t i = 1; i < GRAPH_MAX_BUFFERS; i++) buf[i] = _buf[i - 1];
    runSteps(p, p.allMask & ~p.cutMain[p.nMain], buf, numSamples, &scratchpad, _delays);
    float* out = buf[p.subBuf];
    if (guardSub(out, numSamples)) resetModules(GRAPH_USE_SUB);
    if (prof) _profSub.profAdd(esp_cpu_get_cycle_count() - profT0);
    return out;
}
#endif // DSP_PLAIN_PATH
#endif

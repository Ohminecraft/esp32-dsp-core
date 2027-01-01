/**
 * @file dsp_pipeline.h
 * @brief DSP Pipeline orchestrator — manages all modules in processing order
 *
 * What runs is an effect graph (dsp_graph.h) of built-in blocks, which are members of this class, and of blocks the user
 * added, which live on the heap (dsp_blocks.h).
 *
 * Built-in main blocks in factory order ([mask bit] = bit in the persisted/reported enable mask):
 *  [00] MM Param Gain      [bit 0]
 *  [01] Pre EQ             [bit 1]
 *  [02] Pre Gain           [bit 2]
 *  [03] Compander          [bit 3]
 *  [04] Exciter            [bit 4]
 *  [05] Dynamic Bass       [bit 5]
 *  [06] Dynamic EQ         [bit 6]
 *  [07] ISF 1              [bit 7]
 *  [08] ISF 2              [bit 8]   (USING_SUB_OUT: NOT in this chain, it runs in the sub chain; bit 8 stays unused)
 *  [09] EQ DSP 1           [bit 9]
 *  [10] EQ DSP 2           [bit 10]
 *  [11] Left Right EQ      [bit 11]
 *  [12] DRC                [bit 12]
 *  [13] Post Gain          [bit 13]
 * Bit 14 was Virtual Bass, which older presets may have set: it stays unused.
 *
 * The enable mask is stored in NVS presets and sent to the control app, so its bit layout must not
 * change when a module is inserted into the chain: use getEnableMask()/applyEnableMask(), never
 * "1 << chainIndex".
 */

#ifndef DSP_PIPELINE_H
#define DSP_PIPELINE_H

#include "dsp_module.h"
#include "compander.h"
#include "exciter.h"
#include "dynamic_bass.h"
#include "bass_enhancer.h"
#include "dc_blocker.h"
#include "limiter.h"
#include "delay.h"
#include "crossover.h"
#include "loudness.h"
#include "leveler.h"
#include "stereo_width.h"
#include "eq.h"
#include "dynamic_eq.h"
#include "isf.h"          // replaces auto_eq.h
#include "drc.h"
#include "volume.h"
#include "leftrighteq.h"
#include "dsp_split_cfg.h"
#include "dsp_graph.h"
#include "mix_input.h"
#include <mutex>
#include <string.h>

struct SharedScratchpad {
    float __attribute__((aligned(16))) buf1[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf2[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf3[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf4[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf5[DSP_FRAME_SAMPLES];
};

// Number of modules in _chain[]: with USING_SUB_OUT ISF 2 lives in the sub chain, so the main chain has one less.
#ifdef USING_SUB_OUT
#define PIPELINE_MAIN_COUNT (DSP_MODULE_COUNT - 1)
#else
#define PIPELINE_MAIN_COUNT DSP_MODULE_COUNT
#endif

#define PIPELINE_SUB_COUNT 6      // modules in the sub chain
static_assert(DSP_MODULE_COUNT == 14, "config.h is from a firmware with other built-in blocks: take over its new list of modules");

#if DSP_DUAL_CORE
// One block travelling through the two stages of the split pipeline (see dsp_split.h).
// Every graph needs a buffer for the main path and one for the sub. The others, for mixers and the second input, are in the PSRAM
// (DspPipeline::_more): 12 KB of internal RAM that WiFi needs more.
#define FRAME_OWN_BUFFERS (GRAPH_MAX_BUFFERS < 2 ? GRAPH_MAX_BUFFERS : 2)
#ifdef USING_AUX_IN
#define FRAME_MORE_BUFFERS (GRAPH_MAX_BUFFERS - FRAME_OWN_BUFFERS + 1)      // the last one: second input
#else
#define FRAME_MORE_BUFFERS (GRAPH_MAX_BUFFERS - FRAME_OWN_BUFFERS)
#endif
struct DspFrame {
    float __attribute__((aligned(16))) own[FRAME_OWN_BUFFERS][DSP_FRAME_SAMPLES];   // buffer 0: input
    float* more = nullptr;                  // FRAME_MORE_BUFFERS, or nullptr: no graph that needs them is accepted then
    float* buf(size_t i) { return i < FRAME_OWN_BUFFERS ? own[i] : more ? more + (i - FRAME_OWN_BUFFERS) * DSP_FRAME_SAMPLES : nullptr; }
#ifdef USING_AUX_IN
    float* aux() { return buf(GRAPH_MAX_BUFFERS); }
#endif
    // Fixed when the block enters: a later reorder does not touch a block in flight
    const GraphProgram* prog = nullptr;
    uint64_t maskA = 0, maskB = 0;          // steps of stage A (core 0) and stage B (core 1, one frame later)
    size_t   n = 0;
    GraphDelays delay = {};
#ifdef USING_SUB_OUT
    bool     subOn = false;
#endif
};
#endif

class DspPipeline {
public:
    SharedScratchpad scratchpad;

    void init(int32_t sampleRate, int32_t numChannels);
    int32_t getSampleRate() const { return _rate; }

#if DSP_PLAIN_PATH
    /** One core: run the graph on one block. Returns the buffer that holds the main output (`samples` itself for two
     *  plain chains). aux: the block of the second input, for a graph that has one; it is only read. Both must stay valid until
     *  processSub() has returned. */
    float* processFrame(float* samples, size_t numSamples, float* aux = nullptr);
#endif

#if DSP_DUAL_CORE
    // ── Split pipeline (used by DspSplit). planStages/rebalance/serviceGuard: only while stage A is idle. ──
    void planStages(DspFrame& f, size_t numSamples, bool alone = false);     // alone: nothing for stage A
    void runStageA(DspFrame& f);            // core 0
    void runStageB(DspFrame& f);            // core 1
    static bool stagesShareModule(const DspFrame& next, const DspFrame& pending);
    float* moreBuffers(size_t frame) const { return _more ? _more + frame * FRAME_MORE_BUFFERS * DSP_FRAME_SAMPLES : nullptr; }      // of frame 0 or 1, after init()
    void rebalance(size_t numSamples);      // move the split so both cores get a similar load
    bool takeGuardReset();                  // true: stage B saw NaN/Inf, state has now been cleared
    // k = main modules on core 0, j = sub modules on core 0. k = 0: both automatic (default).
    void setFixedSplit(size_t k, size_t j = 0) { _fixedSplit = k; _fixedSubSplit = j; if (k) { _split = k; _subSplit = j; } }
    size_t getSplit() const      { return _split; }
    size_t getSubSplit() const   { return _subSplit; }
    DspModule& profStageATotal() { return _profStageA; }
#ifdef USING_SUB_OUT
    float*       processSubFrame(DspFrame& f);     // nullptr while the sub output is off
    float*       silentSub(float* buf, size_t numSamples);     // same, but silence instead of audio, in `buf`
#endif
#endif

    // ── Module Accessors ──────────────────────────────────────────────────────

    Compander&               getCompander()   { return _compander; }
    ParametricEQ&            getPreEq()       { return _preeq; }
    Exciter&                 getExciter()     { return _exciter; }
    DynamicBass&             getDynamicBass() { return _dynamicBass; }
    DynamicEQ&               getDynamicEq()   { return _dynamicEq; }
    IndexSelectableFilter&   getIsf1()        { return _isf1; }
    IndexSelectableFilter&   getIsf2()        { return _isf2; }   // USING_SUB_OUT: the sub chain's ISF (module ID is still MODULE_ID_ISF_2)
    ParametricEQ&            getEqDsp_1()     { return _eqDsp_1; }
    ParametricEQ&            getEqDsp_2()     { return _eqDsp_2; }
    LeftRightEQ&             getLeftRightEq() { return _leftRightEq; }
    DRC&                     getDrc()         { return _drc; }
    VolumeControl&           getPostGain()    { return _postGain; }
    VolumeControl&           getPreGain()     { return _preGain; }
    VolumeControl&           getMMParamGain() { return _mmparamGain; }

    // ── Output health telemetry (read from Core 0, written by the audio task) ──
    uint32_t getNanResets() const { return _nanResets; }
    // Output guard (NaN/Inf mute + state reset, peak tracking). Switchable at run time from the CLI.
    void setOutputGuard(bool on) { _guardOn = on; }
    bool getOutputGuard() const  { return _guardOn; }

    // CPU profile (Debug tab). Off by default; when on, every module and both chains are timed with the cycle counter.
    void       setProfiling(bool on)      { _profiling = on; }
    DspModule& profMainTotal()            { return _profMain; }
    uint32_t   getProfFrameLen() const    { return _profFrameLen; }
#ifdef USING_SUB_OUT
    DspModule& profSubTotal()             { return _profSub; }
#endif
    // Peak |sample| seen since the last call (post-chain, pre-DAC). Values > 1.0 will be hard-clipped.
    float    takePeak()           { float p = _peak; _peak = 0.0f; return p; }

    /** Built-in or added block; nullptr: there is none with this ID. An added block can be removed at any time: see graphLock(). */
    DspModule* getModuleById(uint8_t moduleId) const;

#ifdef USING_SUB_OUT
    // ── Sub-out chain ─────────────────────────────────────────────────────────
    // Independent of _chain[] (so DSP_MODULE_COUNT and the preset enable mask are unchanged).
    // Signal flow of the factory graph:  mono tap (L+R)/2 after MM Param Gain, Pre EQ and Pre Gain
    //               -> SubDynamicBass -> SubEQ (holds the low-pass) -> SubDynamicEQ -> ISF 2 -> SubDRC -> SubGain
    // ISF 2 moved here from the main chain (same class, same MODULE_ID_ISF_2, same ISF commands; its presets
    // are still stored in PresetData::isf2). Its enable flag is bit 6 of the sub mask.
    // The tap is delayed by the lookahead latency of the main chain so that sub and mains stay aligned.
    // All of it is stereo; with the Mono block of the factory graph both channels are the same.
    // SubGain's enable flag is the "sub output active" switch: while it is off the
    // whole chain is skipped (no CPU) and all sub modules are reset when it is switched on again.
    VolumeControl& getSubGain()        { return _subGain; }
    DynamicBass&   getSubDynamicBass() { return _subDynBass; }
    ParametricEQ&  getSubEq()          { return _subEq; }
    DynamicEQ&     getSubDynamicEq()   { return _subDynEq; }
    DRC&           getSubDrc()         { return _subDrc; }
    DspModule**    getSubChain()       { return _subChain; }
    size_t         getSubChainLength() const { return SUB_CHAIN_LENGTH; }

#if DSP_PLAIN_PATH
    /**
     * Run the sub chain on the tap captured by the last processFrame() call (call it right after
     * processFrame(), with the same frame length).
     * @return interleaved stereo buffer or nullptr when the sub output is off.
     * The returned buffer stays valid until the next call.
     */
    float*       processSub(size_t numSamples);
#endif
    uint32_t getSubNanResets() const { return _subNanResets; }

    /** Sub enable bits in a FIXED layout (used by presets and the control app, never "1 << chainIndex"):
     *  bit0 SubGain (output on), bit1 DynBass, bit2 EQ, bit3 DynEQ, bit4 DRC, bit6 ISF 2. Bit 5 was Virtual Bass. */
    uint8_t getSubEnableMask() const;
    void    applySubEnableMask(uint8_t mask);   // modules first, the output switch (bit0) last

#endif

    // ── Effect graph (dsp_graph.h) ───────────────────────────────────────────────
    // What runs is a drawing of blocks and wires. Core 0 checks and compiles a new one, the audio task takes it over:
    //   prepareGraph() (any task) -> useGraph() (audio task) -> serviceGraph() switches once the output is silent.
    // While graphBusy() the audio task keeps the output faded out, so a change is not heard as a click.
    // Blocks that a graph adds are created by prepareGraph(). Blocks it no longer has are put aside by useGraph() and
    // deleted by freeRetired() when no frame can use them any more: the audio task never allocates and never frees.

    /** Held by the tasks of core 0 from prepareGraph() to useGraph(), and while they use added blocks (state report,
     *  meters, presets). A queued command does not need it: it looks its block up when it runs. The audio task never takes it. */
    std::recursive_mutex& graphLock() { return _graphLock; }

    struct GraphUpdate {                                            // about 4 KB: allocate it on the heap
        DspGraph     graph;
        GraphProgram prog;
        DspModule*   fresh = nullptr;                               // blocks made by prepareGraph() that useGraph() has not taken yet
        DspModule*   freshMix = nullptr;                            // the same for the mixer inputs `prog` points to
        GraphUpdate() = default;
        GraphUpdate(const GraphUpdate&) = delete;
        GraphUpdate& operator=(const GraphUpdate&) = delete;
        ~GraphUpdate() { dropFresh(); }
        void dropFresh();
    };
    /** Compile u.graph into u.prog and create the blocks that do not exist yet. Touches nothing that is running. */
    GraphResult prepareGraph(GraphUpdate& u) const;
    /** Audio task, between blocks. `u` must have been accepted by prepareGraph(), with no other graph in between. A built-in
     *  block that was not in the last graph gets its factory values, like a new one. */
    void     useGraph(GraphUpdate& u);
    /** Core 0, holding graphLock(): delete the blocks that were removed, as far as they are no longer in use. */
    void     freeRetired();
    /** Audio task, every block before processing, stage A idle. `silent`: the block written next is silent. */
    void     serviceGraph(bool silent);
    bool     graphBusy() const { return _next != _active || _settle > 0 || _wantSilence; }
    /** Any task: fade out ahead of a useGraph() that comes together with other changes (preset load). useGraph() ends it. */
    void     requestSilence()  { _isSilent = false; _wantSilence = true; }
    bool     isSilent() const  { return _isSilent; }
    /** Only the gains of mixers can be different: useGraph() does not interrupt the sound. */
    bool     isRunning(const GraphUpdate& u) const;
    /** Audio task: set one input of a mixer in the graph and in what runs. `what`: MIX_GAIN, MIX_INVERT, MIX_ON or MIX_SYNC. false: no such
     *  mixer, nothing connected there, or a value out of range. */
    bool     setMixerInput(uint8_t mixer, uint8_t pin, uint8_t what, float value);
    /** The graph asked for last (the switch may still be waiting for silence). nullptr: no memory for it at start.
     *  Other tasks than the audio task: hold graphLock(). */
    const DspGraph* getGraph() const { return _graph; }
    /** Any task: is there an AUX IN in the graph asked for last, wired or not? Its port is open then (AudioIO). */
    bool     hasAux() const { return _hasAux; }
    /** Any task: which inputs that graph lets through to an output, GRAPH_INPUT_*. */
    uint8_t  heardInputs() const { return _heard; }
    /** Does the block work on the sound: switched on, connected, and not on the way to a sub output that is off?
     *  In the graph asked for last. Core 0, holding graphLock(). */
    bool     runs(const DspModule& m) const;
    /** What the block needed when it ran last, in 0.1 % of one core. */
    uint16_t getLoad(const DspModule& m) const;
    /** The blocks that are wired up, in the order they run (at most GRAPH_MAX_MODULES); sub: those that only the sub needs.
     *  Core 0, holding graphLock(). */
    size_t   getLane(bool sub, DspModule** m) const;
    /** What runs, for the CPU profile. Core 0, holding graphLock(). */
    const GraphProgram& getProgram() const { return _prog[_active]; }
    // Chain order: only for a graph that is still two plain chains with every built-in block in them. MM Param Gain, Pre EQ
    // and Pre Gain at the head, Post Gain and Sub Gain at the end are locked; `ids` are the modules in between.
    static const size_t CHAIN_FIXED_HEAD = 3;
    /** `tap`: after how many main blocks the sub leaves the main path. */
    void     factoryGraph(DspGraph& g, size_t tap = CHAIN_FIXED_HEAD) const;
    /** All module IDs in processing order (CHAIN_LENGTH and SUB_CHAIN_LENGTH entries). false: not two plain chains. */
    bool     getChains(const DspGraph& g, uint8_t* mainIds, uint8_t* subIds) const;
    /** IDs of the movable modules; returns how many, 0 = not two plain chains. */
    size_t   getOrder(const DspGraph& g, bool sub, uint8_t* ids) const;
    /** false (graph untouched) when `ids` is not a permutation of the movable modules. */
    bool     setOrder(DspGraph& g, bool sub, const uint8_t* ids, size_t n) const;

    /** Another number whenever another graph has taken over. The display polls it. */
    uint32_t getChainOrderVersion() const { return _orderVer; }

    /** Enable bits in the stable (legacy-compatible) layout described above. */
    uint16_t getEnableMask() const;
    void     applyEnableMask(uint16_t mask);
    DspModule** getChain()         { return _chain; }
    size_t getChainLength()  const { return CHAIN_LENGTH; }

private:
    // DSP_MODULE_COUNT (config.h) counts all modules; with USING_SUB_OUT ISF 2 runs in the sub chain instead.
    static const size_t CHAIN_LENGTH = PIPELINE_MAIN_COUNT;

    bool readChains(const DspGraph& g, uint8_t* mainIds, uint8_t* subIds, size_t& tap) const;
    void swapGraph();                                        // the prepared program takes over
    void resetModules(uint8_t use);                          // GRAPH_USE_MAIN: all on the main path, GRAPH_USE_SUB: sub only
    void runSteps(const GraphProgram& p, uint64_t mask, float* const* buf, size_t numSamples, SharedScratchpad* pad, const GraphDelays& delay);
    void planDelays(const GraphProgram& p, GraphDelays& d) const;        // from the lookaheads that are on now
    void retireMixers(GraphProgram& p);                      // the mixer inputs of a program that is not used any more
    void noteInputs();                                       // after every change of _graph
    bool outputIsBad(const float* samples, size_t total);   // output guard scan, tracks the peak
#ifdef USING_SUB_OUT
    void resetSubState();                                    // before the sub runs again after being off
    void tapSub(const GraphStep& s, float* const* buf, size_t numSamples, int delay);       // MONO or COPY step, delayed
    bool guardSub(float* buf, size_t numSamples);            // true: NaN/Inf found, buffer muted
#endif

#if DSP_DUAL_CORE
    float*   _more = nullptr;               // PSRAM: the buffers 2 and up of both frames, see DspFrame
    SharedScratchpad _padA;                 // stage A runs at the same time as stage B + sub: own buffers
    size_t   _split      = 2;               // main modules on core 0
    size_t   _fixedSplit = 0;
    size_t   _subSplit      = 0;            // sub modules on core 0
    size_t   _fixedSubSplit = 0;
    bool     _guardPending = false;
#endif
    float    _cycPerSample = 0.0f;          // CPU cycles one core has per sample frame

    VolumeControl           _mmparamGain;   // [00]
    VolumeControl           _preGain;       // [01]
    ParametricEQ            _preeq;         // [02]
    Compander               _compander;     // [03]
    Exciter                 _exciter;       // [04]
    DynamicBass             _dynamicBass;   // [05]
    DynamicEQ               _dynamicEq;     // [06]
    IndexSelectableFilter   _isf1;          // [07] ISF instance 1
    IndexSelectableFilter   _isf2;          // [08] ISF instance 2 (USING_SUB_OUT: owned here but run by the sub chain)
    ParametricEQ            _eqDsp_1;       // [09]
    ParametricEQ            _eqDsp_2;       // [10]
    LeftRightEQ             _leftRightEq;   // [11]
    DRC                     _drc;           // [12]
    VolumeControl           _postGain;      // [13]

    DspModule* _chain[CHAIN_LENGTH];        // built-in blocks, whatever the graph
    DspModule* _defaultChain[CHAIN_LENGTH]; // factory order
    volatile uint32_t _orderVer = 0;
    DspGraph*    _graph = nullptr;          // allocated by init(): static RAM is nearly full on the classic ESP32
    GraphProgram _prog[2] = {};             // [_active] is in use, the other one is free once the block in flight is out
    volatile uint8_t _active = 0;
    volatile uint8_t _next = 0;             // program of the graph asked for last; not _active: it waits for silence
    volatile int  _settle = 0;              // frames to stay silent after a switch: old audio in delay lines and core 1's block
    volatile bool _wantSilence = false, _isSilent = false;
    volatile bool _hasAux = false;
    volatile uint8_t _heard = GRAPH_INPUT_MAIN;
    DspModule*   _added = nullptr;          // blocks the user added, changed by useGraph() only
    DspModule*   _retired = nullptr;        // removed ones, and mixer inputs, that wait for freeRetired()
    int32_t      _rate = DSP_SAMPLE_RATE_DEFAULT;
    std::recursive_mutex _graphLock;
#if DSP_PLAIN_PATH && GRAPH_MAX_BUFFERS > 1
    float __attribute__((aligned(16))) _buf[GRAPH_MAX_BUFFERS - 1][DSP_FRAME_SAMPLES];   // one core: buffers after `samples`
#endif

#ifdef USING_SUB_OUT
    static const size_t SUB_CHAIN_LENGTH = PIPELINE_SUB_COUNT;
    DynamicBass   _subDynBass;   // [0] MODULE_ID_SUB_DYNAMIC_BASS
    ParametricEQ  _subEq;        // [1] MODULE_ID_SUB_EQ (default: 4th-order Butterworth LP @ 80 Hz)
    DynamicEQ     _subDynEq;     // [2] MODULE_ID_SUB_DYNAMIC_EQ
                                 // [3] _isf2 (MODULE_ID_ISF_2)
    DRC           _subDrc;       // [4] MODULE_ID_SUB_DRC
    VolumeControl _subGain;      // [5] MODULE_ID_SUB_GAIN (also the sub master switch)
    DspModule*    _subChain[SUB_CHAIN_LENGTH];
    DspModule*    _subDefaultChain[SUB_CHAIN_LENGTH];
#if DSP_PLAIN_PATH
    float*        _mainIn  = nullptr;           // one core: blocks of the last processFrame()
    float*        _auxIn   = nullptr;
    size_t        _subTapN = 0;                 // one core: frames waiting for processSub(), 0 = none
    GraphDelays   _delays = {};                 // one core: those of the same block
#endif
    static const int SUB_ALIGN_MAX = 5 * MIX_LATE_MAX;   // compander, dyn bass, dyn EQ, ISF, DRC: 10 ms each @ 96 kHz
    float*        _subDelay  = nullptr;         // PSRAM ring, SUB_ALIGN_MAX + 1 frames of SUB_OUT_CHANNELS floats
    int           _subDelayW = 0;
    bool          _subWasActive = false;
    volatile uint32_t _subNanResets = 0;
#endif

    volatile uint32_t _nanResets = 0;
#ifdef USING_OUTPUT_GUARD
    volatile bool _guardOn = true;
#else
    volatile bool _guardOn = false;
#endif

    struct ProfTotal : public DspModule {          // carries the counters of a whole chain
        void process(float* __restrict, size_t) override {}
        void reset() override {}
        const char* getName() const override { return "TOTAL chain"; }
        uint8_t getModuleId() const override { return 0; }
    };
    ProfTotal         _profMain;            // split pipeline: stage B (core 1) only
#if DSP_DUAL_CORE
    ProfTotal         _profStageA;          // split pipeline: stage A (core 0)
#endif
#ifdef USING_SUB_OUT
    ProfTotal         _profSub;
#endif
    volatile bool     _profiling = false;
    volatile uint32_t _profFrameLen = 0;           // frames per block seen by the audio task
    volatile float    _peak      = 0.0f;
};

#endif // DSP_PIPELINE_H
/**
 * @file dsp_pipeline.h
 * @brief DSP Pipeline orchestrator — manages all modules in processing order
 *
 * Chain order (index = processing order, [mask bit] = bit in the persisted/reported enable mask):
 *  [00] MM Param Gain      [bit 0]
 *  [01] Pre EQ             [bit 1]
 *  [02] Pre Gain           [bit 2]
 *  [03] Compander          [bit 3]
 *  [04] Exciter            [bit 4]
 *  [05] Dynamic Bass       [bit 5]
 *  [06] Virtual Bass       [bit 14]  ← added later: new mask bit, old bits keep their meaning
 *  [07] Dynamic EQ         [bit 6]
 *  [08] ISF 1              [bit 7]
 *  [09] ISF 2              [bit 8]   (USING_SUB_OUT: NOT in this chain, it runs in the sub chain; bit 8 stays unused)
 *  [10] EQ DSP 1           [bit 9]
 *  [11] EQ DSP 2           [bit 10]
 *  [12] Left Right EQ      [bit 11]
 *  [13] DRC                [bit 12]
 *  [14] Post Gain          [bit 13]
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
#include "virtual_bass.h"
#include "eq.h"
#include "dynamic_eq.h"
#include "isf.h"          // replaces auto_eq.h
#include "drc.h"
#include "volume.h"
#include "leftrighteq.h"
#include "dsp_split_cfg.h"
#include "dsp_graph.h"

struct SharedScratchpad {
    float __attribute__((aligned(16))) buf1[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf2[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf3[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf4[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf5[DSP_FRAME_SAMPLES];
    float __attribute__((aligned(16))) buf6[DSP_FRAME_SAMPLES];
};

// Number of modules in _chain[]: with USING_SUB_OUT ISF 2 lives in the sub chain, so the main chain has one less.
#ifdef USING_SUB_OUT
#define PIPELINE_MAIN_COUNT (DSP_MODULE_COUNT - 1)
#else
#define PIPELINE_MAIN_COUNT DSP_MODULE_COUNT
#endif

#define PIPELINE_SUB_COUNT 7      // modules in the sub chain

#if DSP_DUAL_CORE
// One block travelling through the two stages of the split pipeline (see dsp_split.h).
struct DspFrame {
    float __attribute__((aligned(16))) buf[GRAPH_MAX_BUFFERS][DSP_FRAME_SAMPLES];   // buf[0]: input
    // Fixed when the block enters: a later reorder does not touch a block in flight
    const GraphProgram* prog = nullptr;
    uint64_t maskA = 0, maskB = 0;          // steps of stage A (core 0) and stage B (core 1, one frame later)
    uint32_t resA = 0, resB = 0;            // what those steps keep state in: bit n = module ID n, bit 0 = sub delay line
    size_t   n = 0;
#ifdef USING_SUB_OUT
    int      subDelay = 0;
    bool     subOn = false;
#endif
};
#endif

class DspPipeline {
public:
    SharedScratchpad scratchpad;

    void init(int32_t sampleRate, int32_t numChannels);

    /** One core: run the graph on one block. Returns the buffer that holds the main output (`samples` itself for two
     *  plain chains). `samples` must stay valid until processSub() has returned. */
    float* processFrame(float* samples, size_t numSamples);

#if DSP_DUAL_CORE
    // ── Split pipeline (used by DspSplit). planStages/rebalance/serviceGuard: only while stage A is idle. ──
    void planStages(DspFrame& f, size_t numSamples);
    void runStageA(DspFrame& f);            // core 0
    void runStageB(DspFrame& f);            // core 1
    static bool stagesShareModule(const DspFrame& next, const DspFrame& pending) { return (next.resA & pending.resB) != 0; }
    void rebalance(size_t numSamples);      // move the split so both cores get a similar load
    bool takeGuardReset();                  // true: stage B saw NaN/Inf, state has now been cleared
    // k = main modules on core 0, j = sub modules on core 0. k = 0: both automatic (default).
    void setFixedSplit(size_t k, size_t j = 0) { _fixedSplit = k; _fixedSubSplit = j; if (k) { _split = k; _subSplit = j; } }
    size_t getSplit() const      { return _split; }
    size_t getSubSplit() const   { return _subSplit; }
    DspModule& profStageATotal() { return _profStageA; }
#ifdef USING_SUB_OUT
    const float* processSubFrame(DspFrame& f);     // nullptr while the sub output is off
    const float* silentSub(size_t numSamples);     // same, but silence instead of audio
#endif
#endif

    // ── Module Accessors ──────────────────────────────────────────────────────

    Compander&               getCompander()   { return _compander; }
    ParametricEQ&            getPreEq()       { return _preeq; }
    Exciter&                 getExciter()     { return _exciter; }
    DynamicBass&             getDynamicBass() { return _dynamicBass; }
    VirtualBass&             getVirtualBass() { return _virtualBass; }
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

    DspModule* getModuleById(uint8_t moduleId);

#ifdef USING_SUB_OUT
    // ── Sub-out chain ─────────────────────────────────────────────────────────
    // Independent of _chain[] (so DSP_MODULE_COUNT and the preset enable mask are unchanged).
    // Signal flow:  mono tap (L+R)/2 taken in processFrame() after chain slots [0] MM Param Gain and [1] Pre EQ
    //               (tap = mono mix right after MM Param Gain + Pre EQ; independent of the rest of the main chain)
    //               -> SubDynamicBass -> SubVirtualBass -> SubEQ (holds the low-pass) -> SubDynamicEQ -> ISF 2 -> SubDRC -> SubGain
    // ISF 2 moved here from the main chain (same class, same MODULE_ID_ISF_2, same ISF commands; its presets
    // are still stored in PresetData::isf2). Its enable flag is bit 6 of the sub mask.
    // The tap is delayed by the lookahead latency of the main chain so that sub and mains stay aligned.
    // The chain runs as dual-mono (L == R) so the existing stereo modules are reused unchanged;
    // the output is mono. SubGain's enable flag is the "sub output active" switch: while it is off the
    // whole chain is skipped (no CPU) and all sub modules are reset when it is switched on again.
    VolumeControl& getSubGain()        { return _subGain; }
    DynamicBass&   getSubDynamicBass() { return _subDynBass; }
    VirtualBass&   getSubVirtualBass() { return _subVBass; }
    ParametricEQ&  getSubEq()          { return _subEq; }
    DynamicEQ&     getSubDynamicEq()   { return _subDynEq; }
    DRC&           getSubDrc()         { return _subDrc; }
    DspModule**    getSubChain()       { return _subChain; }
    size_t         getSubChainLength() const { return SUB_CHAIN_LENGTH; }

    /**
     * Run the sub chain on the tap captured by the last processFrame() call (call it right after
     * processFrame(), with the same frame length).
     * @return interleaved dual-mono buffer (use every 2nd float) or nullptr when the sub output is off.
     * The returned buffer stays valid until the next call.
     */
    const float* processSub(size_t numSamples);
    uint32_t getSubNanResets() const { return _subNanResets; }

    /** Sub enable bits in a FIXED layout (used by presets and the control app, never "1 << chainIndex"):
     *  bit0 SubGain (output on), bit1 DynBass, bit2 EQ, bit3 DynEQ, bit4 DRC, bit5 VirtualBass, bit6 ISF 2. */
    uint8_t getSubEnableMask() const;
    void    applySubEnableMask(uint8_t mask);   // modules first, the output switch (bit0) last

    /** Sub chain order (edited from the app only): the last slot (SubGain, the output switch) is locked, the six
     *  modules before it can be permuted. Same rules as the main chain: audio task only, permutation by module ID. */
    size_t  getSubMovableCount() const { return SUB_CHAIN_LENGTH - 1; }
    size_t  getSubChainOrder(uint8_t* ids, size_t cap) const;
    bool    setSubChainOrder(const uint8_t* ids, size_t n);
    void    resetSubChainOrder();
#endif

    // ── Chain order (edited from the control app only) ───────────────────────────
    // _chain[0..2] (MM Param Gain, Pre EQ, Pre Gain) and the LAST slot (Post Gain) are locked; the modules in
    // between can be permuted. The enable mask is keyed by module ID, so reordering never changes its bits.
    static const size_t CHAIN_FIXED_HEAD = 3;
    size_t   getMovableCount() const { return CHAIN_LENGTH - CHAIN_FIXED_HEAD - 1; }
    /** Module IDs of the movable slots in processing order; returns how many were written (<= cap). */
    size_t   getChainOrder(uint8_t* ids, size_t cap) const;
    /** Apply a new order: `ids` must be a permutation of the movable modules. Audio task only (between frames).
     *  Returns false (chain untouched) when the list is not such a permutation. */
    bool     setChainOrder(const uint8_t* ids, size_t n);
    void     resetChainOrder();              // factory order (the one init() builds)
    /** Position of a module in _chain[] or -1 (e.g. ISF 2 when it runs in the sub chain). */
    int      getChainPos(uint8_t moduleId) const;
    /** Even = stable. Odd while a reorder is in progress; changes with every reorder (display polls it). */
    uint32_t getChainOrderVersion() const { return _orderVer; }

    /** Enable bits in the stable (legacy-compatible) layout described above. */
    uint16_t getEnableMask() const;
    void     applyEnableMask(uint16_t mask);
    DspModule** getChain()         { return _chain; }
    size_t getChainLength()  const { return CHAIN_LENGTH; }

private:
    // DSP_MODULE_COUNT (config.h) stays 15 = all modules; with USING_SUB_OUT ISF 2 runs in the sub chain instead.
    static const size_t CHAIN_LENGTH = PIPELINE_MAIN_COUNT;

    // The chains below are turned into a graph and compiled into steps (dsp_graph.h) when their order changes.
    const GraphProgram& program() { if (_orderDirty) buildProgram(); return _prog[_active]; }   // between blocks only
    bool buildProgram();
    void runSteps(const GraphProgram& p, uint64_t mask, float* const* buf, size_t numSamples, SharedScratchpad* pad, int subDelay);
    bool outputIsBad(const float* samples, size_t total);   // output guard scan, tracks the peak
#ifdef USING_SUB_OUT
    void resetSubState();                                    // before the sub runs again after being off
    void tapSub(const float* in, size_t numSamples, int delay, float* out);     // stereo -> delayed dual mono
    int  subAlignDelay(const GraphProgram& p) const;         // frames to delay the tap
    bool guardSub(float* buf, size_t numSamples);            // true: NaN/Inf found, buffer muted
#endif

#if DSP_DUAL_CORE
    SharedScratchpad _padA;                 // stage A runs at the same time as stage B + sub: own buffers
    size_t   _split      = 2;               // main modules on core 0
    size_t   _fixedSplit = 0;
    size_t   _subSplit      = 0;            // sub modules on core 0
    size_t   _fixedSubSplit = 0;
    float    _cycPerSample = 0.0f;          // CPU cycles available per sample frame
    bool     _guardPending = false;
#endif

    VolumeControl           _mmparamGain;   // [00]
    VolumeControl           _preGain;       // [01]
    ParametricEQ            _preeq;         // [02]
    Compander               _compander;     // [03]
    Exciter                 _exciter;       // [04]
    DynamicBass             _dynamicBass;   // [05]
    VirtualBass             _virtualBass;   // [06]
    DynamicEQ               _dynamicEq;     // [07]
    IndexSelectableFilter   _isf1;          // [08] ISF instance 1
    IndexSelectableFilter   _isf2;          // [09] ISF instance 2 (USING_SUB_OUT: owned here but run by the sub chain)
    ParametricEQ            _eqDsp_1;       // [10]
    ParametricEQ            _eqDsp_2;       // [11]
    LeftRightEQ             _leftRightEq;   // [12]
    DRC                     _drc;           // [13]
    VolumeControl           _postGain;      // [14]

    DspModule* _chain[CHAIN_LENGTH];
    DspModule* _defaultChain[CHAIN_LENGTH];
    volatile uint32_t _orderVer = 0;
    GraphProgram _prog[2] = {};             // [_active] is in use, the other one is free once the block in flight is out
    uint8_t      _active = 0;
    bool         _orderDirty = false;
#if GRAPH_MAX_BUFFERS > 1
    float __attribute__((aligned(16))) _buf[GRAPH_MAX_BUFFERS - 1][DSP_FRAME_SAMPLES];   // one core: buffers after `samples`
#endif
    bool _chainBuilt = false;               // init() ran before (a sample-rate change re-inits: keep the user's order)

#ifdef USING_SUB_OUT
    static const size_t SUB_CHAIN_LENGTH = PIPELINE_SUB_COUNT;
    DynamicBass   _subDynBass;   // [0] MODULE_ID_SUB_DYNAMIC_BASS
    VirtualBass   _subVBass;     // [1] MODULE_ID_SUB_VIRTUAL_BASS
    ParametricEQ  _subEq;        // [2] MODULE_ID_SUB_EQ (default: 4th-order Butterworth LP @ 80 Hz)
    DynamicEQ     _subDynEq;     // [3] MODULE_ID_SUB_DYNAMIC_EQ
                                 // [4] _isf2 (MODULE_ID_ISF_2)
    DRC           _subDrc;       // [5] MODULE_ID_SUB_DRC
    VolumeControl _subGain;      // [6] MODULE_ID_SUB_GAIN (also the sub master switch)
    DspModule*    _subChain[SUB_CHAIN_LENGTH];
    DspModule*    _subDefaultChain[SUB_CHAIN_LENGTH];
    bool          _subChainBuilt = false;
    float*        _mainIn  = nullptr;           // one core: block of the last processFrame()
    size_t        _subTapN = 0;                 // one core: frames waiting for processSub(), 0 = none
    static const int SUB_ALIGN_MAX = 5 * 960;   // compander, dyn bass, dyn EQ, ISF, DRC: 10 ms each @ 96 kHz
    float*        _subDelay  = nullptr;         // PSRAM ring, SUB_ALIGN_MAX + 1 floats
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
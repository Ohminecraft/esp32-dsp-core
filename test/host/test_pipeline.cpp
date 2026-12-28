/**
 * Runs the whole pipeline through random settings, orders and events and writes one line of hashes per block.
 * run.sh builds this file twice, against firmware v20 and against the working tree: the two outputs must be equal,
 * i.e. every sample of the main and the sub output is bit-identical. v20 has a Virtual Bass, too: it stays off and at the end
 * of both chains, in front of the last gain.
 *
 *   test_pipeline <single|dual> <sampleRate> <seeds>
 */
#include <Arduino.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <new>
#include <type_traits>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>
#define private public
#define protected public
#include "effects/dsp_pipeline.h"
#include "effects/dsp_split.h"
#undef private
#undef protected

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static const int N = DSP_FRAME_SIZE;

struct Rng {
    uint32_t s;
    uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
    int   pick(int n)          { return (int)(next() % (uint32_t)n); }
    bool  chance(int pct)      { return pick(100) < pct; }
    float range(float a, float b) { return a + (b - a) * (float)(next() & 0xFFFF) / 65535.0f; }
};

static EQFilterParams band(int type, int f0, float q, float db) {
    EQFilterParams p{};
    p.enabled = true; p.type = type; p.f0 = f0; p.Q = FLOAT_TO_Q_Q610(q); p.gain = FLOAT_TO_DB_Q8(db);
    return p;
}

static void randomEq(ParametricEQ& e, Rng& r, int bands) {
    for (int i = 0; i < bands; i++)
        e.setBand(i, band(r.chance(50) ? EQ_FILTER_TYPE_PEAKING : EQ_FILTER_TYPE_LOW_SHELF, 40 + r.pick(9000), r.range(0.5f, 3.0f), r.range(-6, 6)));
}

static void randomDrc(DRC& d, Rng& r) {
    d.setMode((DRCMode)(DRC_MODE_FULLBAND + r.pick(DRC_MODE_3BAND - DRC_MODE_FULLBAND + 1)));
    for (int b = 0; b < 4; b++) { d.setThreshold(b, r.range(-40, -6)); d.setRatio(b, 150 + r.pick(800)); }
    if (r.chance(60)) for (int b = 0; b < 4; b++) d.setLookahead(b, 3.0f);
}

static void shuffle(uint8_t* a, size_t n, Rng& r) { for (size_t i = n; i > 1; i--) std::swap(a[i - 1], a[r.pick((int)i)]); }

template <class P> static constexpr bool hasVirtualBass(P&) { return requires(P& p) { p.getVirtualBass(); }; }
static bool isVirtualBass(uint8_t id) { return id == 0x0F || id == 0x15; }

// v20 has setChainOrder() and the like; later versions change the graph. serviceGraph() switches once per block as in
// main.cpp, but the output counts as silent, so there is no fade.
template <class P> static size_t readOrder(P& p, uint8_t* ids, bool sub) {
    if constexpr (requires { p.getChainOrder(ids, 32); }) {
#ifdef USING_SUB_OUT
        if (sub) return p.getSubChainOrder(ids, 32);
#endif
        return p.getChainOrder(ids, 32);
    } else return p.getOrder(*p.getGraph(), sub, ids);
}
template <class P> static size_t getOrder(P& p, uint8_t* ids, bool sub) {
    return (size_t)(std::remove_if(ids, ids + readOrder(p, ids, sub), isVirtualBass) - ids);
}
template <class P> static void useNow(P& p, typename P::GraphUpdate& u) {
    if (p.prepareGraph(u).err) printf("graph refused\n");
    p.useGraph(u);
}
static const size_t V20_TAP = 2;                 // the sub leaves the main chain after Pre EQ
// The effects in the order they run
template <class P> static std::vector<DspModule*> inOrder(P& p, bool sub) {
    if constexpr (requires { p.getLane(sub, nullptr); }) {
        std::vector<DspModule*> m(64);
        m.resize(p.getLane(sub, m.data()));
        return m;
    } else {
#ifdef USING_SUB_OUT
        if (sub) return { p.getSubChain(), p.getSubChain() + p.getSubChainLength() };
#endif
        return { p.getChain(), p.getChain() + p.getChainLength() };
    }
}
template <class P> static void service(P& p) { if constexpr (requires { p.serviceGraph(true); }) p.serviceGraph(true); }
// `ids` has room for one more
template <class P> static void setOrder(P& p, uint8_t* ids, size_t n, bool sub) {
    bool ok;
    if (hasVirtualBass(p)) ids[n++] = sub ? 0x15 : 0x0F;
    if constexpr (requires { p.setChainOrder(ids, n); }) {
        ok = !sub && p.setChainOrder(ids, n);
#ifdef USING_SUB_OUT
        if (sub) ok = p.setSubChainOrder(ids, n);
#endif
    } else {
        typename P::GraphUpdate u;
        u.graph = *p.getGraph();
        ok = p.setOrder(u.graph, sub, ids, n);
        useNow(p, u);
    }
    if (!ok) printf("order refused\n");
}
template <class P> static void factoryOrder(P& p, bool sub) {
    if constexpr (requires { p.resetChainOrder(); }) {
#ifdef USING_SUB_OUT
        if (sub) { p.resetSubChainOrder(); return; }
#endif
        p.resetChainOrder();
    } else {
        typename P::GraphUpdate u;
        uint8_t other[32]; const size_t n = p.getOrder(*p.getGraph(), !sub, other);
        p.factoryGraph(u.graph, V20_TAP);
        if (n) p.setOrder(u.graph, !sub, other, n);
        useNow(p, u);
    }
}

template <class P> static void resetOrder(P& p, bool sub) {
    factoryOrder(p, sub);
    uint8_t ids[32]; const size_t n = getOrder(p, ids, sub);
    if (hasVirtualBass(p) && n) setOrder(p, ids, n, sub);
}
template <class P> static void likeV20(P& p) {
    if constexpr (requires { p.getGraph(); }) { typename P::GraphUpdate u; p.factoryGraph(u.graph, V20_TAP); useNow(p, u); }
    resetOrder(p, false);
#ifdef USING_SUB_OUT
    resetOrder(p, true);
#endif
}
static void setMask(DspPipeline& p, uint32_t bits) { p.applyEnableMask((uint16_t)((bits | 0x2007) & (hasVirtualBass(p) ? ~0x4000u : ~0u))); }       // MM gain, Pre EQ, Pre Gain, Post Gain stay on
#ifdef USING_SUB_OUT
static void setSubMask(DspPipeline& p, uint32_t bits) { p.applySubEnableMask((uint8_t)(bits & (hasVirtualBass(p) ? ~0x20u : ~0u))); }
#endif
// Cores: the number of blocks on core 0, not counting a Virtual Bass. `all`: how many there are, 0 = no sub.
template <class P> static size_t mainBlocks(P& p) { return p.getChainLength() - hasVirtualBass(p); }
template <class P> static size_t subBlocks(P& p) {
#ifdef USING_SUB_OUT
    return p.getSubChainLength() - hasVirtualBass(p);
#else
    return 0;
#endif
}
template <class P> static size_t with(P& p, size_t k, size_t all)    { return hasVirtualBass(p) && all && k >= all ? k + 1 : k; }
template <class P> static size_t without(P& p, size_t k, size_t all) { return hasVirtualBass(p) && all && k >= all ? k - 1 : k; }

static void shuffleChain(DspPipeline& p, Rng& r, bool sub) {
    uint8_t ids[32]; const size_t n = getOrder(p, ids, sub);
    shuffle(ids, n, r);
    setOrder(p, ids, n, sub);
}
static void shuffleMain(DspPipeline& p, Rng& r) { shuffleChain(p, r, false); }
#ifdef USING_SUB_OUT
static void shuffleSub(DspPipeline& p, Rng& r) { shuffleChain(p, r, true); }
#endif

static void lookaheads(DspPipeline& p, Rng& r) {
    p.getCompander().setLookahead(r.chance(50) ? r.range(0.5f, 9.0f) : 0.0f);
    p.getDynamicBass().setLookahead(r.chance(50) ? r.range(0.5f, 9.0f) : 0.0f);
    p.getDynamicEq().setLookahead(r.chance(50) ? r.range(0.5f, 9.0f) : 0.0f);
#ifdef USING_SUB_OUT
    p.getSubDynamicBass().setLookahead(r.chance(30) ? r.range(0.5f, 9.0f) : 0.0f);
    p.getSubDynamicEq().setLookahead(r.chance(30) ? r.range(0.5f, 9.0f) : 0.0f);
#endif
}

static void configure(DspPipeline& p, Rng& r) {
    setMask(p, r.next());
    p.getMMParamGain().setGainDb((int16_t)(-r.pick(6) * 256));
    p.getExciter().setDry(r.chance(50) ? 100 : 60);
    p.getCompander().setThreshold(r.range(-40, -10));
    randomEq(p.getPreEq(), r, 3);
    randomEq(p.getEqDsp_1(), r, 6);
    randomEq(p.getEqDsp_2(), r, 3);
    randomEq(p.getLeftRightEq().getEqLeft(), r, 3);
    randomEq(p.getDynamicEq().getEqLow(), r, 3);
    randomEq(p.getDynamicEq().getEqHigh(), r, 2);
    randomDrc(p.getDrc(), r);
#ifdef USING_SUB_OUT
    { const uint32_t bits = r.next(); setSubMask(p, bits | (r.chance(80) ? 1 : 0)); }
    p.getSubGain().setInvert(r.chance(50));
    randomEq(p.getSubDynamicEq().getEqLow(), r, 2);
    randomDrc(p.getSubDrc(), r);
#endif
    lookaheads(p, r);
    p.setOutputGuard(r.chance(50));
}

static void event(DspPipeline& p, Rng& r) {
    switch (r.pick(9)) {
        case 0: shuffleMain(p, r); break;
        case 1: resetOrder(p, false); break;
        case 2: setMask(p, r.next()); break;
        case 3: lookaheads(p, r); break;
#ifdef USING_SUB_OUT
        case 4: shuffleSub(p, r); shuffleMain(p, r); break;      // several changes between two blocks
        case 5: resetOrder(p, true); break;
        case 6: p.getSubGain().setEnabled(!p.getSubGain().isEnabled()); break;
        case 7: setSubMask(p, r.next()); break;
#endif
        case 8: configure(p, r); shuffleMain(p, r); break;       // like a preset load
        default: break;
    }
}

static void fill(float* b, int n, long& t, float fs, Rng& r, bool nan) {
    for (int i = 0; i < n; i++, t++) {
        const double s = (double)t / fs;
        const float v = 0.4f * (float)sin(2 * M_PI * fmod(55 * s, 1)) + 0.2f * (float)sin(2 * M_PI * fmod(1500 * s, 1));
        b[2 * i]     = v + r.range(-0.1f, 0.1f);
        b[2 * i + 1] = 0.7f * v + r.range(-0.1f, 0.1f);
    }
    if (nan) b[n] = NAN;
}

static uint32_t hash(const float* b, int floats) {
    uint32_t h = 2166136261u;
    const uint8_t* q = (const uint8_t*)b;
    for (size_t i = 0; i < (size_t)floats * sizeof(float); i++) h = (h ^ q[i]) * 16777619u;
    return h;
}

// v20 processes in place and returns nothing; later versions return where the main output is
template <class P> static const float* runMain(P& p, float* b, size_t n) {
    if constexpr (std::is_void_v<decltype(p.processFrame(b, n))>) { p.processFrame(b, n); return b; }
    else return p.processFrame(b, n);
}

int main(int argc, char** argv) {
    const bool dual  = argc > 1 && !strcmp(argv[1], "dual");
    const int  fs    = argc > 2 ? atoi(argv[2]) : 96000;
    const int  seeds = argc > 3 ? atoi(argv[3]) : 10;
    float buf[2 * N];
    for (int seed = 1; seed <= seeds; seed++) {
        // zeroed memory, like the static instance on the board
        DspPipeline* p = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
        DspSplit*    s = new (calloc(1, sizeof(DspSplit))) DspSplit;
        Rng cfg{(uint32_t)seed * 7919u}, sig{(uint32_t)seed * 104729u};
        long t = 0;
        p->init(fs, 2);
        likeV20(*p);
        if (seed > 1) { configure(*p, cfg); if (seed > 2) shuffleMain(*p, cfg); }       // seed 1: factory defaults
#ifdef USING_SUB_OUT
        if (seed == 2) p->getSubGain().enable();
#endif
        // Half of the dual-core runs use a fixed core split. The others let it move with the measured load. Those get no
        // events and no NaN: a change made between two blocks reaches the modules on core 1 one block earlier than those
        // on core 0, so the output would depend on where the split is at that moment.
        const bool fixedSplit = seed % 2 == 0;
        const size_t mains = mainBlocks(*p), subs = subBlocks(*p);
        if (dual) { if (fixedSplit) { const size_t k = 2 + cfg.pick((int)mains - 1), j = cfg.pick((int)subs + 1); p->setFixedSplit(with(*p, k, mains), with(*p, j, subs)); } s->begin(p); }
        for (int f = 0; f < 200; f++) {
            if (dual) s->waitIdle();
            const bool repeatable = !dual || fixedSplit;
            if (seed > 2 && cfg.chance(6) && repeatable) event(*p, cfg);
            if (seed % 5 == 0 && f == 100 && repeatable) { if (dual) s->flush(); p->init(fs, 2); }    // sample-rate change: order is kept
            // The ISF measures its level in another way than v20 (test_isf.cpp): here it is set by hand, up and down
            for (IndexSelectableFilter* i : { &p->getIsf1(), &p->getIsf2() }) i->setOverrideDb(-60.0f + 7.0f * (float)abs((f + seed) / 12 % 14 - 7));
            service(*p);
            const int  n   = cfg.chance(5) ? N / 2 : N;                                 // short read
            const bool nan = cfg.chance(2) && p->getOutputGuard() && repeatable;
            const float *m, *sub = nullptr;
            int outN = n;
            if (dual) {
                fill(s->inputBuffer(), n, t, fs, sig, nan);
                const DspSplit::Out o = s->process(n);
                m = o.main; sub = o.sub; outN = (int)o.n;
            } else {
                fill(buf, n, t, fs, sig, nan);
                m = runMain(*p, buf, n);
#ifdef USING_SUB_OUT
                sub = p->processSub(n);
#endif
            }
            printf("seed %d block %d n %d main %08x sub %08x\n", seed, f, outN, hash(m, 2 * outN), sub ? hash(sub, 2 * outN) : 0u);
        }
        if (dual) s->flush();
        // The same loads must lead to the same core split
        p->setFixedSplit(0);
        p->_split = 2; p->_subSplit = 0;          // where the measured loads left it differs from run to run
        for (int i = 0; dual && i < 50; i++) {
            if (cfg.chance(30)) shuffleMain(*p, cfg);
            service(*p);
            setMask(*p, cfg.next());
            const auto load = [&](DspModule& m) { m.loadCyc = isVirtualBass(m.getModuleId()) ? 0 : cfg.pick(170000); };
            for (DspModule* m : inOrder(*p, false)) load(*m);
#ifdef USING_SUB_OUT
            setSubMask(*p, cfg.next());
            for (DspModule* m : inOrder(*p, true)) load(*m);
#endif
            p->rebalance(N);
            printf("seed %d split %d: %d main %d sub\n", seed, i, (int)without(*p, p->getSplit(), mains), (int)without(*p, p->getSubSplit(), subs));
        }
        printf("seed %d nan main %u peak %.6f mask %04x\n", seed, (unsigned)p->getNanResets(), p->takePeak(), p->getEnableMask());
        s->~DspSplit(); free(s);           // stops the worker thread
        p->~DspPipeline(); free(p);
    }
    return 0;
}

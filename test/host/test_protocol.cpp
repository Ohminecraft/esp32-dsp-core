// The protocol as the app sees it: random commands for the built-in blocks, and every answer, meter and state dump as hex
// lines. Built with the sources of firmware v20 and with these: run.sh compares the two outputs.
//   test_protocol <seeds>
#include <Arduino.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>
#define private public
#include "fake_control.h"
#undef private

static void show(uint8_t cmd, uint8_t module = MODULE_ID_SYSTEM, const Bytes& data = {}) {
    printf("> %02x %02x\n", cmd, module);
    print(send(cmd, module, data));
}

// A shelf with Q > 1 and much gain does not exist. v20 rounds it to a filter that rings for ever, here it lets everything through.
static bool noSuchShelf(const Command& c) {
    const bool isf = c.cmd == CMD_SET_ISF_BAND_PARAMS;
    if (!isf && c.cmd != CMD_SET_EQ_BAND && c.cmd != CMD_SET_DYNEQ_LOW_BAND && c.cmd != CMD_SET_DYNEQ_HIGH_BAND) return false;
    const uint8_t type = c.data[isf ? 3 : 6];
    if (type != EQ_FILTER_TYPE_LOW_SHELF && type != EQ_FILTER_TYPE_HIGH_SHELF) return false;
    float gain, q; memcpy(&gain, &c.data[isf ? 8 : 11], 4); memcpy(&q, &c.data[isf ? 12 : 15], 4);
    const float a = powf(10.0f, gain / 256 / 40);
    return (a + 1 / a) * (1024 / q - 1) + 2 < 0.001f;
}

static Bytes g_movable[2];                                   // factory order of the main and the sub chain without the locked blocks
#ifdef USING_SUB_OUT
static const int SUBS = 2;
#else
static const int SUBS = 1;
#endif

static bool g_vbass = false;                                  // built with v20, which has it: off, and the last one that can be moved

static void command(Rng& r) {
    const uint8_t id = (uint8_t)(1 + r.pick(0x16));          // one more than there are
    if (isVirtualBass(id)) return;
    if (r.pick(16) == 0) {
        const int sub = r.pick(SUBS);
        Bytes ids = g_movable[sub];
        for (size_t i = ids.size(); i > 1; i--) std::swap(ids[i - 1], ids[r.pick((int)i)]);
        if (!r.pick(5)) ids[0] = ids[1];
        if (g_vbass) ids.push_back(sub ? 0x15 : 0x0F);
        show(CMD_SET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM, ids);
        show(CMD_GET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM);
        return;
    }
    // Also commands for another kind of block, except those v20 gets wrong: Dynamic EQ thresholds change the main Dynamic
    // EQ whatever the ID is, ISF presets and settings are not answered
    Command c = randomCommand(r, r.pick(8) ? id : (uint8_t)(1 + r.pick(0x15)));
    if (id == MODULE_ID_EXCITER && c.cmd == CMD_SET_PARAM && c.data[0] == 3) c.data[0] = 9;      // oversampling: v20 has none, neither has a 9
    const bool deq = id == MODULE_ID_DYNAMIC_EQ || (id == MODULE_ID_SUB_DYNAMIC_EQ && SUBS == 2), isf = id == MODULE_ID_ISF_1 || id == MODULE_ID_ISF_2;
    if ((c.cmd == CMD_SET_DYNEQ_THRESH && !deq) || ((c.cmd == CMD_SET_ISF_PRESET || c.cmd == CMD_SET_ISF_CONFIG) && !isf)) return;
    if (noSuchShelf(c)) return;
    if (id == MODULE_ID_COMPANDER && c.cmd == CMD_SET_PARAM) {
        if (c.data[0] >= 0x10) return;                       // its curve and other new parameters
        float ms; memcpy(&ms, &c.data[1], 4);
        if (c.data[0] == 3 || c.data[0] == 4) c.data = Bytes{ c.data[0] } + f32({ std::max(1.0f, truncf(ms)) });      // whole ms in v20
    }
    if (r.pick(20) == 0 && c.data.size()) c.data.resize(r.pick((int)c.data.size()));       // too short
    show(c.cmd, id, c.data);
}

// As in v20: the sub leaves the main chain after Pre EQ. The output counts as silent, so a new graph is used at once.
template <class P> static void likeV20(P& p) {
    if constexpr (requires { p.getGraph(); }) {
        typename P::GraphUpdate u; p.factoryGraph(u.graph, 2);
        if (p.prepareGraph(u).err) printf("graph refused\n");
        p.useGraph(u);
    }
}
/** Here the gain of the Compander glides after a change, in v20 it jumps. */
template <class P> static void noGlide(P& p) { if constexpr (requires { p.getCompander()._glideDb; }) p.getCompander()._glideDb = 0; }
template <class P> static bool hasVirtualBass(P&) { return requires(P& p) { p.getVirtualBass(); }; }
template <class P> static void service(P& p) { if constexpr (requires { p.serviceGraph(true); }) p.serviceGraph(true); }

int main(int argc, char** argv) {
    const int seeds = argc > 1 ? atoi(argv[1]) : 10;
    for (int seed = 1; seed <= seeds; seed++) {
        printf("seed %d\n", seed);
        Rng r{ (uint32_t)seed * 7919u };
        startDevice();
        likeV20(*pl);
        g_vbass = hasVirtualBass(*pl);
        for (Bytes& b : g_movable) b.clear();
        for (size_t i = 3; i + 1 < pl->getChainLength(); i++) g_movable[0].push_back(pl->getChain()[i]->getModuleId());
#ifdef USING_SUB_OUT
        for (size_t i = 0; i + 1 < pl->getSubChainLength(); i++) g_movable[1].push_back(pl->getSubChain()[i]->getModuleId());
#endif
        for (Bytes& b : g_movable) std::erase_if(b, isVirtualBass);
        show(CMD_GET_ALL_STATE);
        for (int i = 0; i < 400; i++) {
            command(r);
            noGlide(*pl);
            if (r.pick(4)) continue;
            float buf[2 * DSP_FRAME_SIZE];
            const float a = r.step(0, 16, 1.0f / 16);
            for (float& x : buf) x = a * r.step(-1000, 1000, 0.001f);
            service(*pl);
            // The ISF measures its level in another way than v20 (test_isf.cpp): it gets one
            IndexSelectableFilter* const isf[] = { &pl->getIsf1(), &pl->getIsf2() };
            const float asked[] = { isf[0]->_overrideDb, isf[1]->_overrideDb };
            for (int k = 0; k < 2; k++) if (asked[k] < -9998) isf[k]->setOverrideDb(-60.0f + 7.0f * (float)abs(i / 25 % 14 - 7));
            pl->processFrame(buf, DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
            pl->processSub(DSP_FRAME_SIZE);
#endif
            for (int k = 0; k < 2; k++) isf[k]->setOverrideDb(asked[k]);
            for (uint8_t id = 1; id <= 0x16; id++) if (!isVirtualBass(id)) show(CMD_GET_MODULE_METER, MODULE_ID_SYSTEM, { id });
            show(CMD_GET_ISF_STATE);
        }
        show(CMD_GET_ALL_STATE);
    }
    return 0;
}

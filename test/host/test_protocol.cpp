// The protocol as the app sees it: random commands for the built-in blocks, and every answer, meter and state dump as hex
// lines. Built with the sources of firmware v20 and with these: run.sh compares the two outputs.
//   test_protocol <seeds>
#include "fake_control.h"

static void show(uint8_t cmd, uint8_t module = MODULE_ID_SYSTEM, const Bytes& data = {}) {
    printf("> %02x %02x\n", cmd, module);
    print(send(cmd, module, data));
}

static Bytes g_movable[2];                                   // factory order of the main and the sub chain without the locked blocks
#ifdef USING_SUB_OUT
static const int SUBS = 2;
#else
static const int SUBS = 1;
#endif

static void command(Rng& r) {
    const uint8_t id = (uint8_t)(1 + r.pick(0x16));          // one more than there are
    if (r.pick(16) == 0) {
        const int sub = r.pick(SUBS);
        Bytes ids = g_movable[sub];
        for (size_t i = ids.size(); i > 1; i--) std::swap(ids[i - 1], ids[r.pick((int)i)]);
        if (!r.pick(5)) ids[0] = ids[1];
        show(CMD_SET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM, ids);
        show(CMD_GET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM);
        return;
    }
    // Also commands for another kind of block, except those v20 gets wrong: Dynamic EQ thresholds change the main Dynamic
    // EQ whatever the ID is, ISF presets and settings are not answered
    Command c = randomCommand(r, r.pick(8) ? id : (uint8_t)(1 + r.pick(0x15)));
    const bool deq = id == MODULE_ID_DYNAMIC_EQ || (id == MODULE_ID_SUB_DYNAMIC_EQ && SUBS == 2), isf = id == MODULE_ID_ISF_1 || id == MODULE_ID_ISF_2;
    if ((c.cmd == CMD_SET_DYNEQ_THRESH && !deq) || ((c.cmd == CMD_SET_ISF_PRESET || c.cmd == CMD_SET_ISF_CONFIG) && !isf)) return;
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
template <class P> static void service(P& p) { if constexpr (requires { p.serviceGraph(true); }) p.serviceGraph(true); }

int main(int argc, char** argv) {
    const int seeds = argc > 1 ? atoi(argv[1]) : 10;
    for (int seed = 1; seed <= seeds; seed++) {
        printf("seed %d\n", seed);
        Rng r{ (uint32_t)seed * 7919u };
        startDevice();
        likeV20(*pl);
        for (Bytes& b : g_movable) b.clear();
        for (size_t i = 3; i + 1 < pl->getChainLength(); i++) g_movable[0].push_back(pl->getChain()[i]->getModuleId());
#ifdef USING_SUB_OUT
        for (size_t i = 0; i + 1 < pl->getSubChainLength(); i++) g_movable[1].push_back(pl->getSubChain()[i]->getModuleId());
#endif
        show(CMD_GET_ALL_STATE);
        for (int i = 0; i < 400; i++) {
            command(r);
            if (r.pick(4)) continue;
            float buf[2 * DSP_FRAME_SIZE];
            const float a = r.step(0, 16, 1.0f / 16);
            for (float& x : buf) x = a * r.step(-1000, 1000, 0.001f);
            service(*pl);
            pl->processFrame(buf, DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
            pl->processSub(DSP_FRAME_SIZE);
#endif
            for (uint8_t id = 1; id <= 0x16; id++) show(CMD_GET_MODULE_METER, MODULE_ID_SYSTEM, { id });
            show(CMD_GET_ISF_STATE);
        }
        show(CMD_GET_ALL_STATE);
    }
    return 0;
}

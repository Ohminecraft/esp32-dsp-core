// Preset slots of firmware v20 in this firmware: same parameters, switches and chain orders as after a load in v20.
//   test_slots write <file> <seeds>   built with v20: saves random settings and writes the slots to the file
//   test_slots read <file>            built with this firmware
// Both load every slot and print the state; run.sh compares. print() leaves out the Virtual Bass, which only v20 has.
#include "fake_control.h"

// Slot 0 is never saved by the user: v20 fills it with factory values at its first start
static void settings(Rng& r) {
#ifdef USING_SUB_OUT
    const int subs = 2;
#else
    const int subs = 1;
#endif
    Bytes movable[2];
    for (size_t i = 3; i + 1 < pl->getChainLength(); i++) movable[0].push_back(pl->getChain()[i]->getModuleId());
#ifdef USING_SUB_OUT
    for (size_t i = 0; i + 1 < pl->getSubChainLength(); i++) movable[1].push_back(pl->getSubChain()[i]->getModuleId());
#endif
    for (int slot = 1; slot < MAX_PRESET_SLOTS; slot++) {
        for (int i = 0; i < 400; i++) { const uint8_t id = (uint8_t)(1 + r.pick(0x15)); const Command c = randomCommand(r, id); send(c.cmd, id, c.data); }
        for (int sub = 0; sub < subs; sub++) {
            Bytes ids = movable[sub];
            for (size_t i = ids.size(); i > 1; i--) std::swap(ids[i - 1], ids[r.pick((int)i)]);
            if (r.pick(3)) send(CMD_SET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM, ids);
        }
        send(CMD_SAVE_PRESET, MODULE_ID_SYSTEM, { (uint8_t)slot });
    }
}

// The sub of a saved slot leaves the main path where it did in v20
static void checkTap(int slot) {
#if defined(USING_SUB_OUT) && __has_include("effects/dsp_blocks.h")
    int src = -1; const DspGraph& g = *pl->getGraph();
    for (int i = 0; i < g.nNodes; i++) if (g.node[i].kind == GRAPH_KIND_MONO) for (int w = 0; w < g.nWires; w++) if (g.wire[w].dst == g.node[i].id) src = g.wire[w].src;
    if (src != (slot ? MODULE_ID_PRE_EQ : MODULE_ID_PRE_GAIN)) printf("WRONG: slot %d, the sub comes from block %02x\n", slot, src);
#endif
}

static void show(int seed) {
    startDevice();                                           // nothing left of what was set before
    for (int slot = 0; slot < MAX_PRESET_SLOTS; slot++) {
        printf("seed %d, slot %d\n", seed, slot);
        pm.loadPreset((uint8_t)slot, *pl);                   // not by command: in v20 that wrote the TFT menu into Pre Gain and Pre EQ
        print(send(CMD_GET_ALL_STATE));
        checkTap(slot);
    }
}

int main(int argc, char** argv) {
    const bool write = argc > 3;
    FILE* f = argc > 2 ? fopen(argv[2], write ? "wb" : "rb") : nullptr;
    if (!f) return 2;
    for (int seed = 1; write ? seed <= atoi(argv[3]) : readSlots(f); seed++) {
        if (write) {
            Rng r{ (uint32_t)seed * 104729u };
            g_nvs.clear();
            startDevice();
            settings(r);
            writeSlots(f);
        }
        show(seed);
    }
    fclose(f);
    return 0;
}

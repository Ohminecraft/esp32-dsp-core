// The command dispatcher of the firmware (ParamController, PresetManager, GraphControl) with the real pipeline: blocks the
// user added take the same commands as the built-in ones, by their ID.
// Built twice: as it is, and with USING_DISPLAY (volume and tone of the TFT menu are laid over every preset).
#include <algorithm>
#include "fake_control.h"
#include "edit_graph.h"
#include "effects/dsp_blocks.h"

static int fails = 0;
static void check(bool ok, const char* name, int value = 0) { printf("%s  control: %s (%d)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static void param(uint8_t module, uint8_t id, float v) { send(CMD_SET_PARAM, module, Bytes{ id } + f32({ v })); }
// As the app sends an EQ band: gain in dB*256, Q in Q*1024
static Bytes eqBand(uint8_t i, uint8_t type, float hz, float db, float q) { return f32({ 0 }) + Bytes{ i, 1, type } + f32({ hz, db * 256, q * 1024 }); }
static void band(uint8_t module, uint8_t i, uint8_t type, float hz, float db, float q) { send(CMD_SET_EQ_BAND, module, eqBand(i, type, hz, db, q)); }

static Frames only(const Frames& all, uint8_t cmd) { Frames v; for (const Frame& f : all) if (f.cmd == cmd) v.push_back(f); return v; }
static Bytes  ackOf(const Frames& all) { const Frames a = only(all, CMD_ACK_RESPONSE); return a.size() == 1 ? a[0].data : Bytes{ 99 }; }
static bool   accepted(const Frames& all) { const Frames a = only(all, CMD_ACK_RESPONSE); for (const Frame& f : a) if (f.data != Bytes{ 0 }) return false; return a.size(); }     // a transfer: one ACK per frame

// A graph as the app sends it, up to the end of the switch. Returns all answers.
static Frames sendGraph(const DspGraph& g) {
    uint8_t b[GRAPH_BLOB_MAX]; const size_t n = graphPack(g, b), count = (n + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA;
    Frames all;
    for (size_t i = 0; i < count; i++) {
        const Frames& a = send(CMD_SET_GRAPH, MODULE_ID_SYSTEM, Bytes{ (uint8_t)i, (uint8_t)count } + Bytes(b + i * GRAPH_FRAME_DATA, b + std::min(n, (i + 1) * GRAPH_FRAME_DATA)));
        all.insert(all.end(), a.begin(), a.end());
    }
    for (int i = 0; i < 100 && pl->graphBusy(); i++) pl->serviceGraph(true);
    return all;
}
static DspGraph now() { return *pl->getGraph(); }
template <class E> static Frames edit(E e) { DspGraph g = now(); e(g); return sendGraph(g); }

// What the device says about the parameters of one block, without the address
static Frames about(const Frames& all, uint8_t id) {
    Frames v;
    for (Frame f : all) {
        const bool isfState = f.cmd == CMD_REPORT_ISF;
        if (isfState && f.module == MODULE_ID_ISF_1 && f.data[0] == 1) f.module = MODULE_ID_ISF_2;      // both built-in ones come as ISF 1
        if (f.module != id || f.cmd == CMD_ACK_RESPONSE || f.cmd == CMD_REPORT_ENABLE_MASK || f.cmd == CMD_REPORT_CHAIN_ORDER) continue;
        if (isfState || f.cmd == CMD_REPORT_ISF_CONFIG) f.data[0] = 0;
        f.module = 0;
        v.push_back(f);
    }
    return v;
}

struct Twin { uint8_t type, builtin; const char* name; };
static const Twin TWINS[] = {
    { BLOCK_VOLUME, MODULE_ID_PRE_GAIN, "volume" },             { BLOCK_EQ, MODULE_ID_EQ_DSP_1, "EQ" },
    { BLOCK_COMPANDER, MODULE_ID_COMPANDER, "compander" },      { BLOCK_EXCITER, MODULE_ID_EXCITER, "exciter" },
    { BLOCK_DYNAMIC_BASS, MODULE_ID_DYNAMIC_BASS, "dynamic bass" }, { BLOCK_VIRTUAL_BASS, MODULE_ID_VIRTUAL_BASS, "virtual bass" },
    { BLOCK_DYNAMIC_EQ, MODULE_ID_DYNAMIC_EQ, "dynamic EQ" },   { BLOCK_ISF, MODULE_ID_ISF_2, "ISF" },
    { BLOCK_LEFTRIGHT_EQ, MODULE_ID_LEFTRIGHT_EQ, "left/right EQ" }, { BLOCK_DRC, MODULE_ID_DRC, "DRC" },
};
static uint8_t added(const Twin& t) { return (uint8_t)(0x20 + t.type); }

// ── Every command for an added block does what it does for the built-in one of its type, and is reported the same way ──
static void twins() {
    const Frames answer = edit([](DspGraph& g) { for (const Twin& t : TWINS) insert(g, added(t), t.type, MODULE_ID_EQ_DSP_2); });
    check(accepted(answer) && only(answer, CMD_REPORT_GRAPH).size() > 1, "a graph with one more block of every type: accepted and reported");
    const Frames dump = send(CMD_GET_ALL_STATE);
    int told = 0;
    for (const Twin& t : TWINS) if (about(answer, added(t)).size() && about(answer, added(t)) == about(dump, added(t))) told++;
    check(told == 10, "the answer brings the values of the new blocks", told);
    check(about(answer, MODULE_ID_EQ_DSP_1).empty() && about(answer, MODULE_ID_DRC).empty(), "but not those of the others");

    for (const Twin& t : TWINS) {
        Rng r{ 1000u + t.type };
        resetBlock(*pl->getModuleById(t.builtin));                          // at start the built-in ones have the values of init()
        for (uint8_t id : { t.builtin, added(t) }) send(CMD_DISABLE_MODULE, id);
        bool same = true; int taken = 0;
        for (int i = 0; i < 600; i++) {
            const Command c = randomCommand(r, t.builtin);
            if (t.type == BLOCK_VOLUME && c.cmd == CMD_SET_PARAM && c.data[0] == 3) continue;       // see below
            Frames a = send(c.cmd, t.builtin, c.data), b = send(c.cmd, added(t), c.data);
            for (Frame& f : b) if (f.module == added(t)) f.module = t.builtin;
            same = same && a.size() == 1 && a == b;
            taken += ackOf(a) == Bytes{ 0 };
        }
        const Frames all = send(CMD_GET_ALL_STATE);
        Frames a = about(all, t.builtin), b = about(all, added(t));
        if (t.type == BLOCK_VOLUME) { check(b.size() == 4 && b[3].data == Bytes{ 3 } + f32({ 0 }), "an added volume has one parameter more: polarity"); if (b.size()) b.pop_back(); }
        check(same && taken > 300 && a.size() && a == b && pl->getModuleById(added(t))->isEnabled() == pl->getModuleById(t.builtin)->isEnabled(), t.name, (int)a.size());
    }
    param(added(TWINS[0]), 3, 1);
    const Frames inv = about(send(CMD_GET_ALL_STATE), added(TWINS[0]));
    check(inv.size() == 4 && inv[3].data == Bytes{ 3 } + f32({ 1 }) && !pl->getPreGain().isInverted(), "polarity of an added volume");
}

// ── Commands without a target ──
static void wrongTargets() {
    param(MODULE_ID_DYNAMIC_EQ, 0, 0);
    const Bytes thresholds = f32({ -70, -35, -5, 20, 200, 0 });
    const Frames before = about(send(CMD_GET_ALL_STATE), MODULE_ID_DYNAMIC_EQ);
    const Bytes isfPreset = Bytes{ 0 } + f32({ -50, 1 }), isfConfig = Bytes{ 2 } + f32({ 300, 500, -9999, 0 }), isfBand = Bytes{ 0, 0, 1, 0 } + f32({ 100, 256, 1024 });
    int refused = 0, n = 0;
    auto no = [&](uint8_t cmd, uint8_t id, const Bytes& d) { n++; const Frames& a = send(cmd, id, d); if (a.size() == 1 && a[0].module == id && ackOf(a) == Bytes{ 1 }) refused++; else printf("  taken: %02x %02x\n", cmd, id); };
    for (uint8_t id : { (uint8_t)0x7F, (uint8_t)MODULE_ID_EXCITER, added(TWINS[3]) }) {                     // unknown, and an exciter
        if (id == 0x7F) { no(CMD_ENABLE_MODULE, id, {}); no(CMD_SET_PARAM, id, Bytes{ 0 } + f32({ 1 })); }
        no(CMD_SET_EQ_BAND, id, eqBand(0, 0, 100, 1, 1)); no(CMD_SET_DYNEQ_LOW_BAND, id, eqBand(0, 0, 100, 1, 1)); no(CMD_SET_DYNEQ_THRESH, id, thresholds);
        no(CMD_SET_ISF_PRESET, id, isfPreset); no(CMD_SET_ISF_BAND_PARAMS, id, isfBand); no(CMD_SET_ISF_CONFIG, id, isfConfig);
    }
    no(CMD_SET_EQ_BAND, added(TWINS[6]), eqBand(0, 0, 100, 1, 1));                                          // dynamic EQ: which of its two?
    no(CMD_SET_PARAM, added(TWINS[1]), Bytes{ 0 } + f32({ 1 }));                                            // an EQ has bands only
    no(CMD_SET_PARAM, MODULE_ID_MMPARAM_GAIN, Bytes{ 0 } + f32({ -6 }));                                    // belongs to the TFT menu
    check(refused == n && about(send(CMD_GET_ALL_STATE), MODULE_ID_DYNAMIC_EQ) == before, "commands without a matching block: refused, nothing changed", refused);
}

// ── List of blocks ──
struct Entry { uint8_t id, type, flags; int load; };
static std::vector<Entry> list(const Frames& all) {
    std::vector<Entry> v; const Frames f = only(all, CMD_REPORT_BLOCKS);
    for (size_t i = 0; i < f.size(); i++) {
        const Bytes& d = f[i].data;
        if (f[i].module != MODULE_ID_SYSTEM || d.size() < 2 || d.size() > 62 || (d.size() - 2) % 5 || d[0] != i || d[1] != f.size()) { printf("  bad frame\n"); return {}; }
        for (size_t k = 2; k < d.size(); k += 5) v.push_back({ d[k], d[k + 1], d[k + 2], d[k + 3] | d[k + 4] << 8 });
    }
    return v;
}
static const Entry* find(const std::vector<Entry>& v, uint8_t id) { for (const Entry& e : v) if (e.id == id) return &e; return nullptr; }

static void blockList() {
    const DspGraph g = now();
    std::vector<Entry> v = list(send(CMD_GET_BLOCKS));
    std::vector<uint8_t> want; for (int i = 0; i < g.nNodes; i++) if (g.node[i].kind < BLOCK_TYPES) want.push_back(g.node[i].id);
    bool ok = v.size() == want.size();
    for (size_t i = 0; ok && i < v.size(); i++) { const DspModule* m = pl->getModuleById(want[i]); ok = v[i].id == want[i] && m && v[i].type == m->getBlockType() && (v[i].flags & 1) == m->isEnabled(); }
    check(ok && v.size() > 24, "list of blocks: every effect of the graph with its type and its switch", (int)v.size());
    const Frames dump = send(CMD_GET_ALL_STATE);
    check(list(dump).size() == v.size(), "the state dump has it too");

    const uint8_t eq = added(TWINS[1]);
    send(CMD_ENABLE_MODULE, eq);
    pl->getModuleById(eq)->loadCyc = 64000;                 // of 240 MHz * 256 / 48000 = 1280000 cycles per block
    v = list(send(CMD_GET_BLOCKS));
    check(find(v, eq) && find(v, eq)->flags == 3 && find(v, eq)->load == 50, "on and in the signal path, 5.0 % of a core", find(v, eq) ? find(v, eq)->load : -1);
    send(CMD_DISABLE_MODULE, eq);
    v = list(send(CMD_GET_BLOCKS));
    check(find(v, eq) && find(v, eq)->flags == 0, "switched off");
    send(CMD_ENABLE_MODULE, eq);
    edit([&](DspGraph& g) { removeNode(g, eq); g.node[g.nNodes++] = { eq, BLOCK_EQ, 0, 0, 3 }; });          // still there, no wires
    v = list(send(CMD_GET_BLOCKS));
    check(find(v, eq) && find(v, eq)->flags == 1, "on, but not connected");
    edit([&](DspGraph& g) { removeNode(g, eq); });
    check(!find(list(send(CMD_GET_BLOCKS)), eq) && ackOf(send(CMD_ENABLE_MODULE, eq)) == Bytes{ 1 }, "removed: gone from the list, commands are refused");
    const Frames back = edit([&](DspGraph& g) { insert(g, eq, BLOCK_EQ, MODULE_ID_EQ_DSP_2); });
    check(find(list(back), eq) && about(back, eq).size() == MAX_EQ_BANDS, "the answer to a new graph has the list too");
    // A built-in block that comes back has factory values: the app must hear about it
    band(MODULE_ID_EQ_DSP_1, 0, EQ_FILTER_TYPE_PEAKING, 440, 6, 1);
    edit([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_1); });
    const Frames b = about(edit([](DspGraph& g) { insert(g, MODULE_ID_EQ_DSP_1, BLOCK_EQ, MODULE_ID_EQ_DSP_2); }), MODULE_ID_EQ_DSP_1);
    check(b.size() == MAX_EQ_BANDS && b == about(send(CMD_GET_ALL_STATE), MODULE_ID_EQ_DSP_1) && pl->getEqDsp_1().getBandParams(0).gain == 0, "a built-in block that is put back is reported with its factory values");
    const Frames f = send(CMD_SET_GRAPH);
    check(ackOf(f) == Bytes{ 0 } && list(f).size() > 10 && !find(list(f), eq), "back to the factory graph: list of its blocks");
}

// ── Meters ──
static Frames meter(uint8_t id) { return send(CMD_GET_MODULE_METER, MODULE_ID_SYSTEM, { id }); }
static Bytes valueOf(DspModule* m) {
    switch (m->getBlockType()) {
        case BLOCK_DYNAMIC_BASS: { auto& b = static_cast<DynamicBass&>(*m); return f32({ b.getEnergyDb(), b.getAlpha() }); }
        case BLOCK_DYNAMIC_EQ:   { auto& b = static_cast<DynamicEQ&>(*m); return f32({ b.getEnergyDb(), b.getAlphaLow(), b.getAlphaHigh() }); }
        case BLOCK_COMPANDER:    { auto& b = static_cast<Compander&>(*m); return f32({ b.getEnvLinear(), b.getGainDb() }); }
        case BLOCK_DRC:          { auto& b = static_cast<DRC&>(*m); return f32({ b.getBandGainDb(0), b.getBandGainDb(1), b.getBandGainDb(2), b.getBandGainDb(3) }); }
    }
    return {};
}
static void sound() {
    for (int i = 0; i < 20; i++) {
        float b[2 * DSP_FRAME_SIZE]; for (int k = 0; k < 2 * DSP_FRAME_SIZE; k++) b[k] = 0.5f * sinf(0.05f * (float)(k / 2));
        pl->processFrame(b, DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
        pl->processSub(DSP_FRAME_SIZE);
#endif
    }
}
static void meters() {
    static const struct { uint8_t type, cmd; } M[] = { { BLOCK_DYNAMIC_BASS, CMD_REPORT_DYNBASS }, { BLOCK_DYNAMIC_EQ, CMD_REPORT_DYNEQ }, { BLOCK_COMPANDER, CMD_REPORT_COMPANDER }, { BLOCK_DRC, CMD_REPORT_DRC } };
    resetBlock(pl->getPreGain()); param(MODULE_ID_PRE_GAIN, 1, 0);
    edit([](DspGraph& g) { for (auto& m : M) insert(g, 0x40 + m.type, m.type, MODULE_ID_EQ_DSP_2); });
    int silent = 0, right = 0, unplugged = 0;
    Bytes idle[4];
    for (int i = 0; i < 4; i++) { silent += meter(0x40 + M[i].type).empty(); idle[i] = valueOf(pl->getModuleById(0x40 + M[i].type)); }
    for (auto& m : M) send(CMD_ENABLE_MODULE, 0x40 + m.type);
    sound();
    for (int i = 0; i < 4; i++) {
        const uint8_t id = 0x40 + M[i].type; const Bytes v = valueOf(pl->getModuleById(id));
        right += v != idle[i] && meter(id) == Frames{ { M[i].cmd, id, v } };
    }
    check(silent == 4 && right == 4, "meters of added blocks: only while they are on", right);
    edit([](DspGraph& g) { for (auto& m : M) { removeNode(g, 0x40 + m.type); g.node[g.nNodes++] = { (uint8_t)(0x40 + m.type), m.type, 0, 0, 2 }; } });
    for (auto& m : M) unplugged += meter(0x40 + m.type).empty() && pl->getModuleById(0x40 + m.type)->isEnabled();
    check(unplugged == 4 && meter(0x7F).empty() && meter(MODULE_ID_EXCITER).empty(), "no meter without a signal", unplugged);
#ifdef USING_SUB_OUT
    edit([](DspGraph& g) { for (auto& m : M) { removeNode(g, 0x40 + m.type); insert(g, 0x40 + m.type, m.type, MODULE_ID_SUB_EQ); } });
    int off = 0, on = 0;
    for (auto& m : M) off += meter(0x40 + m.type).empty();
    send(CMD_ENABLE_MODULE, MODULE_ID_SUB_GAIN); sound();
    for (auto& m : M) on += meter(0x40 + m.type).size() == 1;
    check(off == 4 && on == 4, "blocks on the way to the sub: meters only while the sub output is on", on);
    send(CMD_DISABLE_MODULE, MODULE_ID_SUB_GAIN);
#endif
    const uint8_t isf = 0x50;
    edit([](DspGraph& g) { insert(g, isf, BLOCK_ISF, MODULE_ID_EQ_DSP_2); });
    const Frames both = send(CMD_GET_ISF_STATE, MODULE_ID_ISF_1), one = send(CMD_GET_ISF_STATE, isf);
    check(both.size() == 2 && both[0].data[0] == 0 && both[1].data[0] == 1 && one.size() == 1 && one[0].cmd == CMD_REPORT_ISF && one[0].module == isf && one[0].data[0] == isf && one[0].data.size() == 16,
          "state of an added ISF, asked by its ID", (int)one.size());
    send(CMD_SET_GRAPH);
}

// ── The Pre Gain and the Pre EQ of a preset ──
static void presetHead() {
    param(MODULE_ID_PRE_GAIN, 0, -6);
    for (uint8_t i = 0; i < 3; i++) band(MODULE_ID_PRE_EQ, i, EQ_FILTER_TYPE_PEAKING, 100.0f * (i + 1), 3.0f + i, 1);
    send(CMD_SAVE_PRESET, MODULE_ID_SYSTEM, { 1 });
    param(MODULE_ID_PRE_GAIN, 0, 2);
    for (uint8_t i = 0; i < 3; i++) band(MODULE_ID_PRE_EQ, i, EQ_FILTER_TYPE_PEAKING, 500, 0, 1);
    MainMenuParam menu = { 24, 75, 50, 25 }; pm.saveMainMenuParam(&menu);       // -16 dB, tone +8, 0, -8 dB
    send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { 1 });
    const auto gain = [](int i) { return pl->getPreEq().getBandParams(i).gain / 256.0f; };
    check(pl->getPreGain().getGainDb() == -6 * 256 && !pl->getPreGain().isMuted(), "load preset: Pre Gain of the preset");
    check(pl->getPreEq().getBandParams(2).f0 == 300, "load preset: Pre EQ bands of the preset");
#ifdef USING_DISPLAY
    check(pl->getMMParamGain().getGainDb() == -16 * 256, "load preset, TFT: menu volume on MM Param Gain");
    check(gain(0) == 8 && gain(1) == 0 && gain(2) == -8, "load preset, TFT: menu tone on the Pre EQ");
#else
    check(pl->getMMParamGain().getGainDb() == 0, "load preset: MM Param Gain untouched");
    check(gain(0) == 3 && gain(1) == 4 && gain(2) == 5, "load preset: Pre EQ gains of the preset");
#endif
}

int main() {
    startDevice();
    presetHead();
    twins();
    wrongTargets();
    blockList();
    meters();
    return fails ? 1 : 0;
}

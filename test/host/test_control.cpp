// The command dispatcher of the firmware (ParamController, PresetManager, GraphControl) with the real pipeline: blocks the
// user added take the same commands as the built-in ones, by their ID.
#include <algorithm>
#include "fake_control.h"
#include "edit_graph.h"
#include "effects/dsp_blocks.h"
#include "utils/firmware_info.h"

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
    { BLOCK_DYNAMIC_BASS, MODULE_ID_DYNAMIC_BASS, "dynamic bass" },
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
    check(told == 9, "the answer brings the values of the new blocks", told);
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

// ── Biquad or state-variable form of the filters ──
static void forms() {
    int right = 0, bad = 0, others = 0;
    for (const Twin& t : TWINS) for (uint8_t id : { t.builtin, added(t) }) {
        const bool has = t.type != BLOCK_VOLUME && t.type != BLOCK_COMPANDER;
        const auto set = [&](float v) { return ackOf(send(CMD_SET_PARAM, id, Bytes{ PARAM_FILTER_FORM } + f32({ v }))); };
        const Frames before = about(send(CMD_GET_ALL_STATE), id);
        const Bytes svf = set(1); const Frames after = about(send(CMD_GET_ALL_STATE), id);
        for (float v : { 2.0f, -1.0f, 0.5f, NAN }) bad += set(v) == Bytes{ 1 } && about(send(CMD_GET_ALL_STATE), id) == after;
        const Bytes biquad = set(0); const Frames again = about(send(CMD_GET_ALL_STATE), id);
        if (!has) { right += svf == Bytes{ 1 } && biquad == Bytes{ 1 } && after == before && again == before; continue; }
        // The last thing that is told about the block; the ISF moves on by itself
        right += svf == Bytes{ 0 } && biquad == Bytes{ 0 } && before.back().data == Bytes{ PARAM_FILTER_FORM } + f32({ 0 }) && after.back().data == Bytes{ PARAM_FILTER_FORM } + f32({ 1 }) && again == before;
        others += Frames(before.begin(), before.end() - 1) == Frames(after.begin(), after.end() - 1);
    }
    check(right == 18 && others == 14, "form of the filters: set and reported by every block that has some", right);
    check(bad == 72, "form of the filters: other values are refused", bad);
    check(ackOf(send(CMD_SET_PARAM, MODULE_ID_MMPARAM_GAIN, Bytes{ PARAM_FILTER_FORM } + f32({ 1 }))) == Bytes{ 1 }, "form of the filters: not for MM Param Gain");
}

// ── Parameters that only the CLI shows: PARAM_HIDDEN and the ones after it ──
static void hidden() {
    static const struct { uint8_t type; std::vector<float> usual; } HAVE[] = {
        { BLOCK_COMPANDER, { 36, 96, 20, 0, 25 } }, { BLOCK_DRC, { 0, 25 } }, { BLOCK_EXCITER, { 250, 90 } }, { BLOCK_DYNAMIC_BASS, { 90, 9, 35, 35, 1, 20, 40, 0, 0.5f } }, { BLOCK_DYNAMIC_EQ, { 20 } }, { BLOCK_ISF, { 3 } } };
    int told = 0, set = 0, refused = 0;
    for (const Twin& t : TWINS) for (uint8_t id : { t.builtin, added(t) }) {
        std::vector<float> usual; for (const auto& h : HAVE) if (h.type == t.type) usual = h.usual;
        const auto values = [&] { std::vector<float> v; for (const Frame& f : about(send(CMD_GET_ALL_STATE), id)) if (f.cmd == CMD_SET_PARAM && f.data[0] >= PARAM_HIDDEN) { float x; memcpy(&x, &f.data[1], 4); if (f.data[0] != PARAM_HIDDEN + v.size()) return std::vector<float>{ -1 }; v.push_back(x); } return v; };
        const int n = (int)usual.size();
        const auto to = [&](int i, float v) { return ackOf(send(CMD_SET_PARAM, id, Bytes{ (uint8_t)(PARAM_HIDDEN + i) } + f32({ v }))); };
        told += values() == usual;
        std::vector<float> want = usual; bool ok = true;
        for (int i = 0; i < n; i++) { want[i] = usual[i] * 0.75f + (usual[i] ? 0 : t.type == BLOCK_DYNAMIC_BASS ? -3 : 1); ok = ok && to(i, want[i]) == Bytes{ 0 }; }
        set += ok && values() == want;
        refused += to(n, 1) == Bytes{ 1 } && (!n || to(0, NAN) == Bytes{ 1 }) && ackOf(send(CMD_SET_PARAM, id, Bytes{ 0xFF } + f32({ 1 }))) == Bytes{ 1 } && values() == want;
        for (int i = 0; i < n; i++) to(i, usual[i]);
    }
    check(told == 18, "hidden parameters: reported by every block that has some, in their order", told);
    check(set == 18, "hidden parameters: set", set);
    check(refused == 18, "hidden parameters: others are refused", refused);
}

// ── Bass Enhancer: there is no built-in one to compare with ──
static void bassEnhancer() {
    const uint8_t id = 0x51;
    edit([](DspGraph& g) { insert(g, id, BLOCK_BASS_ENHANCER, MODULE_ID_EQ_DSP_2); });
    const auto told = [] { std::vector<float> v; for (const Frame& f : about(send(CMD_GET_ALL_STATE), id)) { float x; memcpy(&x, &f.data[1], 4); if (f.cmd == CMD_SET_PARAM && f.data[0] >= PARAM_HIDDEN) continue; if (f.cmd != CMD_SET_PARAM || f.data[0] != (v.size() < 7 ? v.size() : PARAM_FILTER_FORM)) return std::vector<float>{}; v.push_back(x); } return v; };
    check(told() == std::vector<float>{ 50, 100, 100, 100, 200, 50, 0, 0 }, "bass enhancer: a new one, as it is reported", (int)told().size());
    int taken = 0; const float to[] = { 72, 140, 45, 60, 120, 35, 2.25f };
    for (uint8_t p = 0; p < 7; p++) taken += ackOf(send(CMD_SET_PARAM, id, Bytes{ p } + f32({ to[p] }))) == Bytes{ 0 };
    check(taken == 7 && told() == std::vector<float>{ 72, 140, 45, 60, 120, 35, 2.25f, 0 }, "bass enhancer: every parameter", taken);
    for (uint8_t p = 0; p < 7; p++) param(id, p, 9999);
    check(told() == std::vector<float>{ 100, 400, 200, 100, 500, 100, 5, 0 }, "bass enhancer: the largest values");
    for (uint8_t p = 0; p < 7; p++) param(id, p, -9999);
    check(told() == std::vector<float>{ 0, 40, 20, 0, 40, 0, 0, 0 }, "bass enhancer: the smallest values");
    send(CMD_SET_GRAPH);
}

// ── DC Blocker: one parameter, as a number with a fraction ──
static void dcBlocker() {
    const uint8_t id = 0x52;
    edit([](DspGraph& g) { insert(g, id, BLOCK_DC_BLOCKER, MODULE_ID_EQ_DSP_2); });
    const auto told = [] { const Frames f = about(send(CMD_GET_ALL_STATE), id); float x = -1; if (f.size() == 1 && f[0].cmd == CMD_SET_PARAM && f[0].data[0] == 0) memcpy(&x, &f[0].data[1], 4); return x; };
    check(told() == 5, "dc blocker: a new one, as it is reported", (int)told());
    const bool taken = ackOf(send(CMD_SET_PARAM, id, Bytes{ 0 } + f32({ 2.5f }))) == Bytes{ 0 };
    check(taken && told() == 2.5f, "dc blocker: its frequency", (int)(told() * 10));
    param(id, 0, 9999); const float most = told(); param(id, 0, -9999);
    check(most == 20 && told() == 1, "dc blocker: the largest and the smallest value", (int)most);
    send(CMD_SET_GRAPH);
}

// ── Limiter: behind Post Gain, where no other effect may be ──
static void limiter() {
    const uint8_t id = 0x53, eq = 0x54;
    const uint8_t out = [] { const DspGraph g = now(); for (int i = 0; i < g.nNodes; i++) if (g.node[i].kind == GRAPH_KIND_OUT) return g.node[i].id; return (uint8_t)0; }();
    const auto told = [] { std::vector<float> v; for (const Frame& f : about(send(CMD_GET_ALL_STATE), id)) { float x; memcpy(&x, &f.data[1], 4); if (f.cmd == CMD_SET_PARAM && f.data[0] == v.size()) v.push_back(x); else v.push_back(-1); } return v; };
    check(!accepted(edit([&](DspGraph& g) { insert(g, eq, BLOCK_EQ, out); })), "limiter: an EQ in its place is refused");
    check(accepted(edit([&](DspGraph& g) { insert(g, id, BLOCK_LIMITER, out); })) && told() == std::vector<float>{ -1, 100, 2, 0 }, "limiter: a new one behind Post Gain, as it is reported");
    int taken = 0; const float to[] = { -3.5f, 45.5f, 1.25f, 6.5f };
    for (uint8_t p = 0; p < 4; p++) taken += ackOf(send(CMD_SET_PARAM, id, Bytes{ p } + f32({ to[p] }))) == Bytes{ 0 };
    check(taken == 4 && told() == std::vector<float>{ -3.5f, 45.5f, 1.25f, 6.5f }, "limiter: every parameter", taken);
    for (uint8_t p = 0; p < 4; p++) param(id, p, 9999);
    const bool most = told() == std::vector<float>{ 0, 2000, 5, 24 };
    for (uint8_t p = 0; p < 4; p++) param(id, p, -9999);
    check(most && told() == std::vector<float>{ -24, 10, 0.5f, 0 }, "limiter: the largest and the smallest values");
    send(CMD_SET_GRAPH);
}

// ── Delay and Crossover ──
static void speakers() {
    const uint8_t d = 0x55, x = 0x56;
    edit([](DspGraph& g) { insert(g, d, BLOCK_DELAY, MODULE_ID_EQ_DSP_2); insert(g, x, BLOCK_CROSSOVER, MODULE_ID_EQ_DSP_2, 2); });
    const auto told = [](uint8_t id) { std::vector<float> v; for (const Frame& f : about(send(CMD_GET_ALL_STATE), id)) { float n; memcpy(&n, &f.data[1], 4); if (f.cmd == CMD_SET_PARAM && f.data[0] < PARAM_HIDDEN) v.push_back(n); } return v; };
    check(told(d) == std::vector<float>{ 0, 0 } && told(x) == std::vector<float>{ 2, 1, 80, 1, 80, 1, 3000, 1, 3000, 1, 0, 0, 0, 0, 0, 0, 0 }, "delay and crossover: new ones, as they are reported");
    int taken = 0; const auto set = [&](uint8_t id, uint8_t p, float v) { taken += ackOf(send(CMD_SET_PARAM, id, Bytes{ p } + f32({ v }))) == Bytes{ 0 }; };
    set(d, 0, 1.25f); set(d, 1, 3.5f); const float one[16] = { 3, 0, 120, 130, 2500, 2600, 2, 3, 4, 7, -3.5f, 1.25f, 6, 1, 0, 1 }; for (uint8_t p = 0; p < 16; p++) set(x, p, one[p]); set(x, PARAM_FILTER_FORM, 1);
    check(taken == 19 && told(d) == std::vector<float>{ 1.25f, 3.5f } && told(x) == std::vector<float>{ 3, 0, 120, 2, 130, 3, 2500, 4, 2600, 7, -3.5f, 1, 1.25f, 0, 6, 1, 1 }, "delay and crossover: every parameter", taken);
    for (uint8_t p = 0; p < 17; p++) { param(d, p, 9999); param(x, p, 99999); }
    const bool most = told(d) == std::vector<float>{ 20, 20 } && told(x) == std::vector<float>{ 3, 1, 20000, 7, 20000, 7, 20000, 7, 20000, 7, 24, 1, 24, 1, 24, 1, 1 };
    for (uint8_t p = 0; p < 17; p++) { param(d, p, -9999); param(x, p, -9999); }
    check(most && told(d) == std::vector<float>{ 0, 0 } && told(x) == std::vector<float>{ 2, 1, 20, 0, 20, 0, 20, 0, 20, 0, -24, 1, -24, 1, -24, 1, 1 }, "delay and crossover: the largest and the smallest values");
    param(x, 1, 0); param(x, 2, 90); param(x, 5, 700); param(x, 1, 1);
    check(told(x) == std::vector<float>{ 2, 1, 90, 0, 90, 0, 20, 0, 20, 0, -24, 1, -24, 1, -24, 1, 1 }, "crossover: linked again, both edges of a point like the lower one");
    send(CMD_SET_GRAPH);
}

// ── Loudness ──
static void loudness() {
    const uint8_t id = 0x57;
    edit([](DspGraph& g) { insert(g, id, BLOCK_LOUDNESS, MODULE_ID_EQ_DSP_2); });
    const auto told = [] { std::vector<float> v; for (const Frame& f : about(send(CMD_GET_ALL_STATE), id)) { float n; memcpy(&n, &f.data[1], 4); if (f.cmd == CMD_SET_PARAM && f.data[0] < PARAM_HIDDEN) v.push_back(n); } return v; };
    check(told() == std::vector<float>{ 100, 100, 80, 12, 0 }, "loudness: a new one, as it is reported");
    int taken = 0; const float to[] = { 45, 92.5f, 77.5f, 7.25f };
    for (uint8_t p = 0; p < 4; p++) taken += ackOf(send(CMD_SET_PARAM, id, Bytes{ p } + f32({ to[p] }))) == Bytes{ 0 };
    check(taken == 4 && told() == std::vector<float>{ 45, 92.5f, 77.5f, 7.25f, 0 }, "loudness: every parameter", taken);
    for (uint8_t p = 0; p < 4; p++) param(id, p, 9999);
    const bool most = told() == std::vector<float>{ 100, 120, 90, 20, 0 };
    for (uint8_t p = 0; p < 4; p++) param(id, p, -9999);
    check(most && told() == std::vector<float>{ 0, 70, 60, 0, 0 }, "loudness: the largest and the smallest values");
    send(CMD_SET_GRAPH);
}

// ── Leveler and Stereo Width ──
static void leveler() {
    const uint8_t l = 0x58, w = 0x59;
    edit([](DspGraph& g) { insert(g, l, BLOCK_LEVELER, MODULE_ID_EQ_DSP_2); insert(g, w, BLOCK_STEREO_WIDTH, MODULE_ID_EQ_DSP_2); });
    const auto told = [](uint8_t id) { std::vector<float> v; for (const Frame& f : about(send(CMD_GET_ALL_STATE), id)) { float n; memcpy(&n, &f.data[1], 4); if (f.cmd == CMD_SET_PARAM && f.data[0] < PARAM_HIDDEN) v.push_back(n); } return v; };
    check(told(l) == std::vector<float>{ -16, 6, 12, 15, 0 } && told(w) == std::vector<float>{ 100, 0, 0, 30, 150, 0 }, "leveler and stereo width: new ones, as they are reported");
    int taken = 0; const auto set = [&](uint8_t id, uint8_t p, float v) { taken += ackOf(send(CMD_SET_PARAM, id, Bytes{ p } + f32({ v }))) == Bytes{ 0 }; };
    set(l, 0, -22.5f); set(l, 1, 9.5f); set(l, 2, 3.5f); set(l, 3, 7.5f); set(w, 0, 130); set(w, 1, 90); set(w, 2, 60); set(w, 3, 24); set(w, 4, 120);
    check(taken == 9 && told(l) == std::vector<float>{ -22.5f, 9.5f, 3.5f, 7.5f, 0 } && told(w) == std::vector<float>{ 130, 90, 60, 24, 120, 0 }, "leveler and stereo width: every parameter", taken);
    for (uint8_t p = 0; p < 5; p++) { if (p < 4) param(l, p, 9999); param(w, p, 9999); }
    const bool most = told(l) == std::vector<float>{ -8, 20, 24, 60, 0 } && told(w) == std::vector<float>{ 200, 500, 100, 100, 500, 0 };
    for (uint8_t p = 0; p < 5; p++) { if (p < 4) param(l, p, -9999); param(w, p, -9999); }
    check(most && told(l) == std::vector<float>{ -40, 0, 0, 1, 0 } && told(w) == std::vector<float>{ 0, 0, 0, 5, 30, 0 }, "leveler and stereo width: the largest and the smallest values");

    // Which volume is in front of it?
    const auto follows = [](uint8_t id) { return static_cast<Leveler*>(pl->getModuleById(id))->followsVolume(); };
    check(follows(l), "leveler: behind the volume of the device it takes that into account");
#if defined(USING_AUX_IN) && defined(USING_SUB_OUT)
    edit([](DspGraph& g) { insertMixer(g, 0x90, MODULE_ID_POST_GAIN, 0x91); g.node[g.nNodes++] = { 0x91, GRAPH_KIND_IN_AUX, 0, 0, 0 }; for (int i = 0; i < g.nWires; i++) if (g.wire[i].src == 0x91) g.wire[i].src = 0x5A;
                             g.node[g.nNodes++] = { 0x5A, BLOCK_LEVELER, 0, 0, 2 }; g.wire[g.nWires++] = { 0x91, 0x5A, 0, 0, 0 }; insert(g, 0x5B, BLOCK_LEVELER, MODULE_ID_POST_GAIN); });
    check(pl->getModuleById(0x5A) && follows(l) && !follows(0x5A) && follows(0x5B), "leveler: not on the way of the second input, but behind the mixer that brings both together");
    param(0x90, 0x20, 0);
    check(!follows(0x5B) && follows(l), "leveler: an input of the mixer that is off does not count");
    param(0x90, 0x20, 1); check(follows(0x5B), "leveler: until it is on again");
#endif
    send(CMD_SET_GRAPH);
}

// ── The rest of the Compander: the times of the level and the gain, and the points of its curve ──
static void curve() {
    struct Value { uint8_t id; float set, is; };
    static const Value ALL[] = {
        { 0, -42.5f, -42.5f }, { 3, 0.25f, 0.25f }, { 4, 33.5f, 33.5f }, { PARAM_COMP_RMS, 1, 1 }, { PARAM_COMP_AVERAGE, 12.5f, 12.5f }, { PARAM_COMP_GAIN_ATTACK, 0.5f, 0.5f },
        { PARAM_COMP_GAIN_RELEASE, 4999, 4999 }, { PARAM_COMP_MAKEUP, 7.25f, 7.25f }, { 0x22, -3, -3 }, { 0x23, 6, 6 }, { 0x24, 1, 1 }, { 0x25, -61, -61 }, { 0x26, -9.5f, -9.5f }, { 0x27, 2, 2 },
        { 0x28, 0, 0 }, { 0x29, -12, -12 }, { 0x2A, 4, 4 }, { 0x2B, 1.5f, 1.5f }, { 0x2C, 1, 1 }, { 0x2D, -7, -7 }, { 0x2E, -8, -8 }, { 0x2F, 24, 24 },
        { 0x30, 1, 1 }, { 0x31, -77, -77 }, { 0x32, -30, -30 }, { 0x33, 3, 3 },
        { 3, NAN, 0.01f }, { PARAM_COMP_GAIN_ATTACK, -1, 0 }, { 0x27, -5, 0 }, { 0x2F, 1000, 48 },
    };
    int right = 0, refused = 0, n = 0;
    for (uint8_t id : { (uint8_t)MODULE_ID_COMPANDER, added(TWINS[2]) }) {
        for (const Value& v : ALL) {
            const Bytes a = ackOf(send(CMD_SET_PARAM, id, Bytes{ v.id } + f32({ v.set })));
            const Frames all = about(send(CMD_GET_ALL_STATE), id);
            n++; right += a == Bytes{ 0 } && std::count(all.begin(), all.end(), Frame{ CMD_SET_PARAM, 0, Bytes{ v.id } + f32({ v.is }) }) == 1;
        }
        const Frames before = about(send(CMD_GET_ALL_STATE), id);
        for (uint8_t p : { 0x20, 0x21 }) refused += ackOf(send(CMD_SET_PARAM, id, Bytes{ p } + f32({ 0 }))) == Bytes{ 1 };
        refused += about(send(CMD_GET_ALL_STATE), id) == before && before.size() == 7 + 5 + 18 + 5;
        resetBlock(*pl->getModuleById(id));
    }
    check(right == n, "compander: every parameter is set and reported", right);
    check(refused == 6, "compander: the first point is always on, its level is parameter 0", refused);
}

// ── Bands with a slope: bits 5 to 7 of the type. Where Q is for the others, a Chebyshev has its ripple in dB ──
static void slopes() {
    auto is = [](uint8_t id, uint8_t cmd, uint8_t band, uint8_t type, float q) {
        for (const Frame& f : only(about(send(CMD_GET_ALL_STATE), id), cmd)) if (f.data[4] == band) { float v; memcpy(&v, &f.data[15], 4); return f.data[6] == type && fabsf(v - q) < 0.001f; }
        return false;
    };
    const uint8_t eq = added(TWINS[1]), lr = added(TWINS[7]), dyn = added(TWINS[5]), isf = added(TWINS[6]);
    auto take = [](uint8_t cmd, uint8_t id, uint8_t i, uint8_t type, float q) { return ackOf(send(cmd, id, eqBand(i, type, 100, 0, q)))[0]; };
    const uint8_t lp48 = EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH | 3 << 5, ch24 = EQ_FILTER_TYPE_HIGH_PASS_CHEBYSHEV | 1 << 5;
    check(take(CMD_SET_EQ_BAND, eq, 2, lp48, 1) == 0 && is(eq, CMD_SET_EQ_BAND, 2, lp48, 1), "a low-pass with 48 dB per octave: taken and reported");
    check(take(CMD_SET_EQ_BAND, lr, 0x83, ch24, 9) == 0 && is(lr, CMD_SET_EQ_BAND, 0x83, ch24, 3), "a Chebyshev in the right EQ: its ripple is limited to 3 dB");
    int refused = 0;
    for (uint8_t type : { 16, 31, 1 << 5, EQ_FILTER_TYPE_ALL_PASS | 1 << 5, EQ_FILTER_TYPE_LOW_PASS_BESSEL | 4 << 5 }) refused += take(CMD_SET_EQ_BAND, eq, 2, type, 1) == 1;
    check(refused == 5 && is(eq, CMD_SET_EQ_BAND, 2, lp48, 1), "no such type, a slope for a type without one, more than 48 dB: refused", refused);
    const uint8_t bessel = EQ_FILTER_TYPE_LOW_PASS_BESSEL;
    check(take(CMD_SET_DYNEQ_LOW_BAND, dyn, 1, bessel, 1) == 0 && take(CMD_SET_DYNEQ_LOW_BAND, dyn, 1, bessel | 1 << 5, 1) == 1 && is(dyn, CMD_SET_DYNEQ_LOW_BAND, 1, bessel, 1), "dynamic EQ: the new types, but only with 12 dB");
    auto isfBand = [&](uint8_t type) { return ackOf(send(CMD_SET_ISF_BAND_PARAMS, isf, Bytes{ 0, 1, 1, type } + f32({ 100, 0, 1024 })))[0]; };
    check(isfBand(bessel) == 0 && isfBand(bessel | 1 << 5) == 1 && isfBand(16) == 1, "ISF: the same");
    for (uint8_t id : { eq, lr, dyn, isf }) resetBlock(*pl->getModuleById(id));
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
    for (uint8_t id : { 0x0F, 0x15 }) { no(CMD_ENABLE_MODULE, id, {}); no(CMD_SET_PARAM, id, Bytes{ 0 } + f32({ 90 })); }     // Virtual Bass of older firmware
    check(refused == n && about(send(CMD_GET_ALL_STATE), MODULE_ID_DYNAMIC_EQ) == before, "commands without a matching block: refused, nothing changed", refused);
}

// ── Switches as masks, from presets of older firmware: the bits of Virtual Bass do nothing ──
static void masks() {
    const uint16_t was = pl->getEnableMask();
    pl->applyEnableMask(0xFFFF); const uint16_t all = pl->getEnableMask();
    pl->applyEnableMask(0x4000); const uint16_t none = pl->getEnableMask();
    pl->applyEnableMask(was);
#ifdef USING_SUB_OUT
    check(all == 0x3EFF && none == 0, "main enable mask: 13 blocks, bit 14 is not used", all);
    const uint8_t sub = pl->getSubEnableMask();
    pl->applySubEnableMask(0xFF); const uint8_t a = pl->getSubEnableMask();
    pl->applySubEnableMask(0x20); const uint8_t n = pl->getSubEnableMask();
    pl->applySubEnableMask(sub);
    check(a == 0x5F && n == 0, "sub enable mask: 6 blocks, bit 5 is not used", a);
#else
    check(all == 0x3FFF && none == 0, "main enable mask: 14 blocks, bit 14 is not used", all);
#endif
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
    check(ok && v.size() > 20, "list of blocks: every effect of the graph with its type and its switch", (int)v.size());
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
    check(find(list(back), eq) && about(back, eq).size() == MAX_EQ_BANDS + 1, "the answer to a new graph has the list too");
    // A built-in block that comes back has factory values: the app must hear about it
    band(MODULE_ID_EQ_DSP_1, 0, EQ_FILTER_TYPE_PEAKING, 440, 6, 1);
    edit([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_1); });
    const Frames b = about(edit([](DspGraph& g) { insert(g, MODULE_ID_EQ_DSP_1, BLOCK_EQ, MODULE_ID_EQ_DSP_2); }), MODULE_ID_EQ_DSP_1);
    check(b.size() == MAX_EQ_BANDS + 1 && b == about(send(CMD_GET_ALL_STATE), MODULE_ID_EQ_DSP_1) && pl->getEqDsp_1().getBandParams(0).gain == 0, "a built-in block that is put back is reported with its factory values");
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
        case BLOCK_BASS_ENHANCER: { auto& b = static_cast<BassEnhancer&>(*m); return f32({ b.getLevelDb(), b.getBoostDb() }); }
        case BLOCK_LIMITER:      { auto& b = static_cast<Limiter&>(*m); return f32({ b.getLevelDb(), b.getGainDb() }); }
        case BLOCK_LOUDNESS:     { auto& b = static_cast<Loudness&>(*m); return f32({ b.getMomentary(), b.getShortTerm(), b.getIntegrated(), b.getBoostDb() }); }
        case BLOCK_LEVELER:      { auto& b = static_cast<Leveler&>(*m); return f32({ b.getLevel(), b.getGainDb() }); }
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
    static const struct { uint8_t type, cmd; } M[] = { { BLOCK_DYNAMIC_BASS, CMD_REPORT_DYNBASS }, { BLOCK_DYNAMIC_EQ, CMD_REPORT_DYNEQ }, { BLOCK_COMPANDER, CMD_REPORT_COMPANDER }, { BLOCK_DRC, CMD_REPORT_DRC }, { BLOCK_BASS_ENHANCER, CMD_REPORT_BASSENH }, { BLOCK_LIMITER, CMD_REPORT_LIMITER }, { BLOCK_LOUDNESS, CMD_REPORT_LOUDNESS }, { BLOCK_LEVELER, CMD_REPORT_LEVELER } };
    static const int TYPES = sizeof(M) / sizeof(M[0]);
    resetBlock(pl->getPreGain()); param(MODULE_ID_PRE_GAIN, 1, 0);
    edit([](DspGraph& g) { for (auto& m : M) insert(g, 0x40 + m.type, m.type, MODULE_ID_EQ_DSP_2); });
    param(0x40 + BLOCK_DRC, 0x20, -60);                     // whatever level the blocks before it leave
    int silent = 0, right = 0, unplugged = 0;
    Bytes idle[TYPES];
    for (int i = 0; i < TYPES; i++) { silent += meter(0x40 + M[i].type).empty(); idle[i] = valueOf(pl->getModuleById(0x40 + M[i].type)); }
    for (auto& m : M) send(CMD_ENABLE_MODULE, 0x40 + m.type);
    sound();
    for (int i = 0; i < TYPES; i++) {
        const uint8_t id = 0x40 + M[i].type; const Bytes v = valueOf(pl->getModuleById(id));
        right += v != idle[i] && meter(id) == Frames{ { M[i].cmd, id, v } };
    }
    check(silent == TYPES && right == TYPES, "meters of added blocks: only while they are on", right);
    edit([](DspGraph& g) { for (auto& m : M) { removeNode(g, 0x40 + m.type); g.node[g.nNodes++] = { (uint8_t)(0x40 + m.type), m.type, 0, 0, 2 }; } });
    for (auto& m : M) unplugged += meter(0x40 + m.type).empty() && pl->getModuleById(0x40 + m.type)->isEnabled();
    check(unplugged == TYPES && meter(0x7F).empty() && meter(MODULE_ID_EXCITER).empty(), "no meter without a signal", unplugged);
#ifdef USING_SUB_OUT
    edit([](DspGraph& g) { for (auto& m : M) { removeNode(g, 0x40 + m.type); insert(g, 0x40 + m.type, m.type, MODULE_ID_SUB_EQ); } });
    int off = 0, on = 0;
    for (auto& m : M) off += meter(0x40 + m.type).empty();
    send(CMD_ENABLE_MODULE, MODULE_ID_SUB_GAIN); sound();
    for (auto& m : M) on += meter(0x40 + m.type).size() == 1;
    check(off == TYPES && on == TYPES, "blocks on the way to the sub: meters only while the sub output is on", on);
    send(CMD_DISABLE_MODULE, MODULE_ID_SUB_GAIN);
#endif
    const uint8_t isf = 0x60;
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
    send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { 1 });
    const auto gain = [](int i) { return pl->getPreEq().getBandParams(i).gain / 256.0f; };
    check(pl->getPreGain().getGainDb() == -6 * 256 && !pl->getPreGain().isMuted(), "load preset: Pre Gain of the preset");
    check(pl->getPreEq().getBandParams(2).f0 == 300, "load preset: Pre EQ bands of the preset");
    check(pl->getMMParamGain().getGainDb() == 0, "load preset: MM Param Gain untouched");
    check(gain(0) == 3 && gain(1) == 4 && gain(2) == 5, "load preset: Pre EQ gains of the preset");
    MainMenuParam menu = { -16, { 8, 0, -8 } };
    pc.setOverlay(&applyMainMenuParam, &menu);
    send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { 1 });
    pc.setOverlay(nullptr, nullptr);
    check(pl->getMMParamGain().getGainDb() == -16 * 256 && gain(0) == 8 && gain(1) == 0 && gain(2) == -8 && pl->getPreGain().getGainDb() == -6 * 256, "load preset, TFT: volume and tone of its menu over it");
}

/** Volume and tone of the menu in flash: also as firmware up to December 2026 wrote them. */
static void menuRecord() {
    auto load = [] { MainMenuParam m = { 1, { 1, 1, 1 } }; pm.loadMainMenuParam(&m); return m; };
    auto is = [](const MainMenuParam& m, float v, float b, float mi, float t) { return m.vol == v && m.tone[0] == b && m.tone[1] == mi && m.tone[2] == t; };
    Bytes& rec = g_nvs["main_menu_param"]["blob"];
    MainMenuParam menu = { -12.5f, { 20, -0.5f, -24 } }; pm.saveMainMenuParam(&menu);
    check(is(load(), -12.5f, 20, -0.5f, -24) && pm.hasMainMenuParam(), "menu: volume and tone in flash");
    rec = { 24, 75, 50, 0 }; check(is(load(), -16, 8, 0, -16) && pm.hasMainMenuParam(), "menu: the record of older firmware, volume 0..32 and tone 0..100");
    rec = { 0, 100, 50, 50 }; check(is(load(), -64, 16, 0, 0), "menu: ... silent");
    rec = { 1, 2 }; check(is(load(), 0, 0, 0, 0) && !pm.hasMainMenuParam(), "menu: a damaged record gives 0 dB");
    const float bad[4] = { NAN, 500, -500, 3 }; rec.assign((const uint8_t*)bad, (const uint8_t*)bad + 16); check(is(load(), 0, 24, -24, 3), "menu: nonsense in it does not get out");
    menu = { -64, { 0, 0, 0 } }; pm.saveMainMenuParam(&menu); applyMainMenuParam(&menu, *pl); const bool off = pl->getMMParamGain().isMuted(); menu.vol = 0; applyMainMenuParam(&menu, *pl);
    check(off && !pl->getMMParamGain().isMuted(), "menu: the lowest volume is silent");
    pm.saveMainMenuParam(&menu);
}

/** What the firmware is: the app offers updates by it. */
static void firmware() {
    const std::string version = FIRMWARE_VERSION, variant = "unknown";       // no build script here
    Bytes want{ (uint8_t)FirmwareInfo::DATA_FORMAT, 0, 0, 0, 0, 0 };
    want.insert(want.end(), version.begin(), version.end()); want.push_back(0); want.insert(want.end(), variant.begin(), variant.end());
    const Frames answer = send(CMD_FIRMWARE_GET);
    check(answer.size() == 1 && answer[0] == Frame{ CMD_FIRMWARE_REPORT, MODULE_ID_SYSTEM, want }, "firmware: data format, build, version and variant", (int)answer.size());
    int n = 0; for (const Frame& f : send(CMD_GET_ALL_STATE)) n += f.cmd == CMD_FIRMWARE_REPORT && f.data == want;
    check(n == 1, "firmware: part of a state dump", n);
    const uint8_t* raw = (const uint8_t*)&FirmwareInfo::own;
    check(!memcmp(raw, "DSPCORE", 8) && raw[8] == 68 && raw[10] == FirmwareInfo::DATA_FORMAT && (raw[64] & FirmwareInfo::FREES_PINS) && !strcmp((const char*)raw + 16, FIRMWARE_VERSION) && !strcmp((const char*)raw + 32, "unknown"), "firmware: the record as the app reads it from the flash");
    const bool before = g_system.installing();
    check(send(CMD_INSTALL).empty() && !before && g_system.installing(), "firmware: about to be replaced, the answer comes once the output is silent");
}

int main() {
    startDevice();
    firmware();
    presetHead();
    menuRecord();
    twins();
    forms();
    hidden();
    curve();
    slopes();
    wrongTargets();
    masks();
    blockList();
    meters();
    bassEnhancer();
    dcBlocker();
    limiter();
    speakers();
    loudness();
    leveler();
    return fails ? 1 : 0;
}

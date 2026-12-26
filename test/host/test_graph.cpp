// Host test of the graph compiler (src/effects/dsp_graph.*): rules, the factory graph, and random graphs whose
// compiled program must give the same samples as a direct evaluation of the drawing, for every allowed core split.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "effects/dsp_graph.h"
#include "control/graph_cmd.h"

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  graph: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

static const uint32_t ALL_MODULES = 0x3FFFFE;       // IDs 0x01..0x15
static const uint8_t MAIN[] = { MODULE_ID_MMPARAM_GAIN, MODULE_ID_PRE_EQ, MODULE_ID_PRE_GAIN, MODULE_ID_COMPANDER, MODULE_ID_EXCITER,
    MODULE_ID_DYNAMIC_BASS, MODULE_ID_VIRTUAL_BASS, MODULE_ID_DYNAMIC_EQ, MODULE_ID_ISF_1, MODULE_ID_EQ_DSP_1, MODULE_ID_EQ_DSP_2,
    MODULE_ID_LEFTRIGHT_EQ, MODULE_ID_DRC, MODULE_ID_POST_GAIN };
static const uint8_t SUB[] = { MODULE_ID_SUB_DYNAMIC_BASS, MODULE_ID_SUB_VIRTUAL_BASS, MODULE_ID_SUB_EQ, MODULE_ID_SUB_DYNAMIC_EQ,
    MODULE_ID_ISF_2, MODULE_ID_SUB_DRC, MODULE_ID_SUB_GAIN };

// ── Drawing helpers ─────────────────────────────────────────────────────────
struct Draw {
    DspGraph g{};
    uint8_t add(uint8_t kind) { const uint8_t id = (uint8_t)(10 + 3 * g.nNodes); g.node[g.nNodes++] = { id, kind, 0, 0 }; return id; }   // IDs are not indices
    void wire(uint8_t a, uint8_t b, uint8_t pin = 0, bool inv = false, float db = 0) {
        g.wire[g.nWires++] = { a, b, pin, (uint8_t)inv, (int16_t)lroundf(db * 256) };
    }
    uint8_t after(uint8_t src, uint8_t kind) { const uint8_t n = add(kind); wire(src, n); return n; }
};
struct Base : Draw {                    // IN -> MM -> Pre EQ, Post Gain -> OUT, Sub Gain -> OUT_SUB; the middle is up to the test
    uint8_t in, mm, pre, post, out, sgain, sout;
    Base() {
        in = add(GRAPH_KIND_IN); mm = after(in, MODULE_ID_MMPARAM_GAIN); pre = after(mm, MODULE_ID_PRE_EQ);
        post = add(MODULE_ID_POST_GAIN); out = after(post, GRAPH_KIND_OUT);
        sgain = add(MODULE_ID_SUB_GAIN); sout = after(sgain, GRAPH_KIND_OUT_SUB);
    }
    void plainSub() { wire(after(pre, GRAPH_KIND_MONO), sgain); }
};

static GraphProgram prog;
static GraphResult build(const DspGraph& g, int buffers = 4, uint32_t modules = ALL_MODULES, bool sub = true) {
    return compileGraph(g, GraphLimits{ modules, (uint8_t)buffers, sub }, prog);
}
static void expect(const Draw& d, GraphError err, uint8_t node, const char* name, int buffers = 4, uint32_t modules = ALL_MODULES, bool sub = true) {
    const GraphResult r = build(d.g, buffers, modules, sub);
    const bool ok = r.err == err && (node == 0xFF || r.node == node);
    if (!ok) printf("      got error %d at node %d\n", r.err, r.node);
    check(ok, name);
}

// ── A tiny world to run programs in: whole numbers and halves, so sums are exact in any order ───────────────
static const int N = 4, BLOCKS = 3;
typedef std::vector<float> Block;       // N stereo frames
struct States { float s[32] = {}; };
static void moduleRun(uint8_t id, float* b, States& st) {
    for (int i = 0; i < 2 * N; i++) { st.s[id] = fmodf(b[i] * (float)(1 + id % 5) + (float)id + st.s[id], 1024.0f); b[i] = st.s[id]; }
}
static Block input(int blk) { Block b(2 * N); for (int i = 0; i < 2 * N; i++) b[i] = (float)((blk * 37 + i * 11) % 64); return b; }

// Direct evaluation of the drawing: every node computed once from its inputs
static Block evalNode(const DspGraph& g, uint8_t id, const Block& in, States& st, std::vector<int>& done, std::vector<Block>& val) {
    int i = 0; while (g.node[i].id != id) i++;
    if (done[i]) return val[i];
    Block out(2 * N, 0.0f);
    const uint8_t kind = g.node[i].kind;
    if (kind == GRAPH_KIND_IN) out = in;
    for (int w = 0; w < g.nWires; w++) if (g.wire[w].dst == id) {
        const Block a = evalNode(g, g.wire[w].src, in, st, done, val);
        for (int k = 0; k < 2 * N; k++) out[k] += g.wire[w].invert && kind == GRAPH_KIND_MIXER ? -a[k] : a[k];
    }
    if (kind == GRAPH_KIND_MONO) for (int k = 0; k < N; k++) out[2 * k] = out[2 * k + 1] = 0.5f * (out[2 * k] + out[2 * k + 1]);
    if (kind < 0x80) moduleRun(kind, out.data(), st);
    done[i] = 1; val[i] = out;
    return out;
}
struct Result { std::vector<float> main, sub; };
static Result evaluate(const DspGraph& g, bool subOn) {
    Result r; States st; uint8_t out = 0, sout = 0;
    for (int i = 0; i < g.nNodes; i++) { if (g.node[i].kind == GRAPH_KIND_OUT) out = g.node[i].id; if (g.node[i].kind == GRAPH_KIND_OUT_SUB) sout = g.node[i].id; }
    for (int b = 0; b < BLOCKS; b++) {
        std::vector<int> done(g.nNodes); std::vector<Block> val(g.nNodes);
        const Block in = input(b), m = evalNode(g, out, in, st, done, val);
        r.main.insert(r.main.end(), m.begin(), m.end());
        if (subOn) { const Block s = evalNode(g, sout, in, st, done, val); r.sub.insert(r.sub.end(), s.begin(), s.end()); }
    }
    return r;
}
static void runMask(const GraphProgram& p, uint64_t mask, float* const* buf, States& st) {
    for (int i = 0; i < p.nSteps; i++) if ((mask >> i) & 1) {
        if (p.step[i].op == GRAPH_OP_MODULE) moduleRun(p.step[i].module, buf[p.step[i].dst], st);
        else graphRunUtility(p.step[i], buf, N);
    }
}
static Result execute(const GraphProgram& p, bool subOn, size_t k, size_t j) {      // first the part on core 0, then the rest
    Result r; States st;
    const uint64_t all = subOn ? p.allMask : p.mainMask, a = (p.cutMain[k] | p.cutSub[j]) & all;
    for (int b = 0; b < BLOCKS; b++) {
        std::vector<Block> mem(p.nBuffers, Block(2 * N, 999.0f)); float* buf[8];
        for (int i = 0; i < p.nBuffers; i++) buf[i] = mem[i].data();
        mem[0] = input(b); buf[0] = mem[0].data();
        runMask(p, a, buf, st); runMask(p, all & ~a, buf, st);
        r.main.insert(r.main.end(), mem[p.mainBuf].begin(), mem[p.mainBuf].end());
        if (subOn) r.sub.insert(r.sub.end(), mem[p.subBuf].begin(), mem[p.subBuf].end());
    }
    return r;
}

static uint32_t rs = 1;
static int rnd(int n) { rs = rs * 1664525u + 1013904223u; return (int)((rs >> 8) % (uint32_t)n); }

// Random drawing: every new block takes its input(s) from blocks that exist already
static DspGraph randomGraph() {
    Base d; std::vector<uint8_t> mods, from{ d.pre };
    for (int id = 1; id <= 0x15; id++) if (id != MODULE_ID_MMPARAM_GAIN && id != MODULE_ID_PRE_EQ && id != MODULE_ID_POST_GAIN && id != MODULE_ID_SUB_GAIN) mods.push_back(id);
    for (size_t i = mods.size(); i > 1; i--) std::swap(mods[i - 1], mods[rnd((int)i)]);
    auto grow = [&](int count, std::vector<uint8_t>& src) {
        for (int i = 0; i < count && d.g.nNodes < GRAPH_MAX_NODES - 1 && d.g.nWires < GRAPH_MAX_WIRES - 7; i++) {
            const int what = rnd(10);
            auto pick = [&] { return rnd(3) ? src.back() : src[rnd((int)src.size())]; };    // mostly go on where we are
            if (what < 7 && !mods.empty()) { src.push_back(d.after(pick(), mods.back())); mods.pop_back(); }
            else if (what < 9) { const uint8_t m = d.add(GRAPH_KIND_MIXER); const int pins = 1 + rnd(4); for (int p = 0; p < pins; p++) d.wire(pick(), m, (uint8_t)((p + 1) % 4), rnd(2)); src.push_back(m); }
            else src.push_back(d.after(pick(), GRAPH_KIND_MONO));
        }
    };
    grow(rnd(14), from);
    d.wire(from.back(), d.post);
    std::vector<uint8_t> sub{ d.after(from[rnd((int)from.size())], GRAPH_KIND_MONO) };
    grow(rnd(8), sub);
    d.wire(sub.back(), d.sgain);
    for (int i = d.g.nNodes; i > 1; i--) std::swap(d.g.node[i - 1], d.g.node[rnd(i)]);       // the order of the lists means nothing
    for (int i = d.g.nWires; i > 1; i--) std::swap(d.g.wire[i - 1], d.g.wire[rnd(i)]);
    return d.g;
}

static bool sameGraph(const DspGraph& a, const DspGraph& b) { return memcmp(&a, &b, sizeof(DspGraph)) == 0; }

// ── Storage and transfer format ─────────────────────────────────────────────
static void testBlob() {
    DspGraph g{}, back{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), g);
    uint8_t b[GRAPH_BLOB_MAX];
    size_t n = graphPack(g, b);
    check(n == 228 && graphUnpack(b, n, back) && sameGraph(g, back), "blob: factory graph in 228 bytes, read back equal");
    bool ok = true;
    for (int i = 0; i < 300; i++) { const DspGraph r = randomGraph(); const size_t m = graphPack(r, b); ok = ok && m <= GRAPH_BLOB_MAX && graphUnpack(b, m, back) && sameGraph(r, back); }
    check(ok, "blob: random graphs with mixers, gains and polarity read back equal");

    n = graphPack(g, b);
    int missed = 0;
    for (size_t i = 0; i < n * 8; i++) { b[i / 8] ^= 1 << (i % 8); missed += graphUnpack(b, n, back); b[i / 8] ^= 1 << (i % 8); }
    check(missed == 0, "blob: every single wrong bit is noticed");
    check(!graphUnpack(b, n - 1, back) && !graphUnpack(b, 0, back) && !graphUnpack(b, 7, back), "blob: cut short is refused");

    // Frames of a transfer: [index][count][data]
    auto send = [&](GraphReceiver& rx, int i, int total) {
        uint8_t f[62]; const size_t at = (size_t)i * GRAPH_FRAME_DATA, len = std::min((size_t)GRAPH_FRAME_DATA, n - at);
        f[0] = (uint8_t)i; f[1] = (uint8_t)total; memcpy(f + 2, b + at, len);
        return rx.push(f, len + 2);
    };
    GraphReceiver rx;
    ok = send(rx, 0, 4) == GraphReceiver::MORE && send(rx, 1, 4) == GraphReceiver::MORE && send(rx, 2, 4) == GraphReceiver::MORE && send(rx, 3, 4) == GraphReceiver::DONE;
    check(ok && rx.size() == n && !memcmp(rx.data(), b, n), "transfer: four frames give the blob");
    ok = send(rx, 0, 4) == GraphReceiver::MORE && send(rx, 2, 4) == GraphReceiver::BAD && send(rx, 3, 4) == GraphReceiver::BAD;
    check(ok, "transfer: a lost frame is refused");
    ok = send(rx, 0, 4) == GraphReceiver::MORE && send(rx, 1, 4) == GraphReceiver::MORE && send(rx, 0, 4) == GraphReceiver::MORE && send(rx, 1, 4) == GraphReceiver::MORE
         && send(rx, 2, 4) == GraphReceiver::MORE && send(rx, 3, 4) == GraphReceiver::DONE && rx.size() == n;
    check(ok, "transfer: frame 0 starts again");
    uint8_t big[62] = { 0, 200 };
    ok = rx.push(big, 62) == GraphReceiver::BAD; big[1] = 0; ok = ok && rx.push(big, 62) == GraphReceiver::BAD && rx.push(big, 1) == GraphReceiver::BAD && rx.push(big, 64) == GraphReceiver::BAD;
    check(ok, "transfer: impossible frames are refused");
}

// ── Two plain chains ────────────────────────────────────────────────────────
static void testChains() {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES]; size_t nm = 0, ns = 0;
    DspGraph g{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), g);
    for (int i = g.nNodes; i > 1; i--) std::swap(g.node[i - 1], g.node[rnd(i)]);
    for (int i = g.nWires; i > 1; i--) std::swap(g.wire[i - 1], g.wire[rnd(i)]);
    check(graphToChains(g, m, nm, s, ns) && nm == sizeof(MAIN) && ns == sizeof(SUB) && !memcmp(m, MAIN, nm) && !memcmp(s, SUB, ns), "chains: read from the drawing");
    graphFromChains(MAIN, sizeof(MAIN), nullptr, 0, g);
    check(graphToChains(g, m, nm, s, ns) && nm == sizeof(MAIN) && ns == 0, "chains: without a sub output");

    // Layout: IN, MM Param Gain and Pre EQ in a row, the rest of the main chain down from Pre EQ, the sub in its own column
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), g);
    bool row = true, column = true, subColumn = true, free = true;
    for (int i = 0; i < g.nNodes; i++) {
        const GraphNode& n = g.node[i];
        if (i < 3) row = row && n.x == i && n.y == 0;
        else if (i < (int)sizeof(MAIN) + 2) column = column && n.x == 2 && n.y == i - 2;
        else subColumn = subColumn && n.x == 3 && n.y == i - (int)sizeof(MAIN) - 1;
        for (int k = 0; k < i; k++) free = free && (g.node[k].x != n.x || g.node[k].y != n.y);
    }
    check(row && column && subColumn && free, "chains: layout of the default drawing");

    { Base d; const uint8_t e = d.after(d.pre, MODULE_ID_EXCITER); d.wire(e, d.post); d.wire(d.after(e, GRAPH_KIND_MONO), d.sgain); check(!graphToChains(d.g, m, nm, s, ns), "chains: another sub source is not a plain chain"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.add(MODULE_ID_DRC); check(!graphToChains(d.g, m, nm, s, ns), "chains: a loose block is not a plain chain"); }
    { Base d; const uint8_t x = d.add(GRAPH_KIND_MIXER); d.wire(d.pre, x, 0); d.wire(d.after(d.pre, MODULE_ID_DRC), x, 1); d.wire(x, d.post); d.plainSub(); check(!graphToChains(d.g, m, nm, s, ns), "chains: parallel branches are not a plain chain"); }
    { Base d; d.wire(d.after(d.pre, GRAPH_KIND_MONO), d.post); d.plainSub(); check(!graphToChains(d.g, m, nm, s, ns), "chains: Mono in the main path is not a plain chain"); }
    { Draw d; const uint8_t in = d.add(GRAPH_KIND_IN), a = d.after(in, MODULE_ID_DRC), b = d.after(a, MODULE_ID_EXCITER); d.wire(b, a); d.add(GRAPH_KIND_OUT); check(!graphToChains(d.g, m, nm, s, ns), "chains: a loop ends"); }
    { DspGraph e{}; check(!graphToChains(e, m, nm, s, ns), "chains: an empty drawing"); }
}

int main() {
    testBlob();
    testChains();

    // ── Factory graph ──
    DspGraph g{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), g);
    GraphResult r = build(g, 2);
    bool same = r.err == GRAPH_OK && prog.nMain == sizeof(MAIN) && prog.nSub == sizeof(SUB);
    for (size_t i = 0; same && i < sizeof(MAIN); i++) same = prog.step[prog.laneMain[i]].module == MAIN[i];
    for (size_t i = 0; same && i < sizeof(SUB); i++) same = prog.step[prog.laneSub[i]].module == SUB[i];
    check(same, "factory chains keep their order in two buffers");
    check(r.err == GRAPH_OK && prog.nSteps == sizeof(MAIN) + sizeof(SUB) + 1 && prog.step[2].op == GRAPH_OP_MONO && prog.step[2].align,
          "factory graph has no copies, only the aligned mono tap after Pre EQ");
    check(r.err == GRAPH_OK && prog.cutMain[2] == 7 && prog.subNeeds[7] == 2 && prog.mainBuf == 0, "the tap is on core 0 with Pre EQ, all sub modules may join it");
    { size_t k = 0, j = 7; graphClampCut(prog, k, j); check(r.err == GRAPH_OK && k == 2 && j == 7, "smallest split is two main modules");
      k = 99; j = 99; graphClampCut(prog, k, j); check(r.err == GRAPH_OK && k == sizeof(MAIN) && j == sizeof(SUB), "split is limited to the lanes"); }
    graphFromChains(MAIN, sizeof(MAIN), nullptr, 0, g);
    r = build(g, 1, ALL_MODULES, false);
    check(r.err == GRAPH_OK && prog.nSteps == sizeof(MAIN) && prog.nBuffers == 1, "without a sub output one buffer is enough");

    // ── Rules ──
    { Base d; d.wire(d.pre, d.post); d.plainSub(); expect(d, GRAPH_OK, 0xFF, "smallest graph"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t x = d.add(MODULE_ID_DRC); d.after(x, MODULE_ID_EXCITER);
      expect(d, GRAPH_OK, 0xFF, "blocks that reach no output are ignored"); check(prog.nMain == 3, "ignored blocks are not run"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.g.nNodes = 33; expect(d, GRAPH_ERR_LIMIT, 0xFF, "too many nodes"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.g.nWires = 41; expect(d, GRAPH_ERR_LIMIT, 0xFF, "too many wires"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t x = d.add(0x99); expect(d, GRAPH_ERR_NODE, x, "unknown block"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.add(MODULE_ID_DRC); d.g.node[d.g.nNodes - 1].id = d.mm; expect(d, GRAPH_ERR_NODE, d.mm, "node ID used twice"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.add(MODULE_ID_DRC); const uint8_t x = d.add(MODULE_ID_DRC); expect(d, GRAPH_ERR_MODULE, x, "module used twice"); }
    { Base d; d.wire(d.after(d.pre, MODULE_ID_DRC), d.post); d.plainSub(); expect(d, GRAPH_ERR_MODULE, 0xFF, "module not in this firmware", 4, ALL_MODULES & ~(1u << MODULE_ID_DRC)); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); expect(d, GRAPH_ERR_PORT, d.sout, "sub output on a firmware without one", 4, ALL_MODULES, false); }
    { Draw d; const uint8_t in = d.add(GRAPH_KIND_IN); d.after(in, MODULE_ID_MMPARAM_GAIN); expect(d, GRAPH_ERR_PORT, 0xFF, "no output"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t x = d.add(GRAPH_KIND_OUT); expect(d, GRAPH_ERR_PORT, x, "two main outputs"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.wire(d.pre, 200); expect(d, GRAPH_ERR_WIRE, 0xFF, "wire to nowhere"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.wire(d.post, d.in); expect(d, GRAPH_ERR_WIRE, d.in, "wire into IN"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t x = d.add(MODULE_ID_DRC); d.wire(d.pre, x, 1); expect(d, GRAPH_ERR_WIRE, x, "pin that does not exist"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.wire(d.mm, d.post); expect(d, GRAPH_ERR_PIN_USED, d.post, "two wires on one input"); }
    { Base d; d.plainSub(); expect(d, GRAPH_ERR_OPEN_INPUT, d.post, "open input"); }
    { Base d; d.plainSub(); const uint8_t x = d.add(GRAPH_KIND_MIXER); d.wire(x, d.post); expect(d, GRAPH_ERR_OPEN_INPUT, x, "mixer without inputs"); }
    { Base d; d.plainSub(); const uint8_t m = d.after(d.pre, GRAPH_KIND_MIXER), e = d.after(m, MODULE_ID_EXCITER); d.wire(e, m, 1); d.wire(e, d.post); expect(d, GRAPH_ERR_LOOP, 0xFF, "loop"); }
    { Base d; d.wire(d.mm, d.post); d.plainSub(); expect(d, GRAPH_ERR_LOCKED, d.mm, "main taken before Pre EQ"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(d.in, GRAPH_KIND_MONO), d.sgain); expect(d, GRAPH_ERR_LOCKED, d.in, "sub taken from IN"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(d.post, GRAPH_KIND_MONO), d.sgain); expect(d, GRAPH_ERR_LOCKED, d.post, "sub taken after Post Gain"); }
    { Draw d; const uint8_t p = d.after(d.after(d.add(GRAPH_KIND_IN), MODULE_ID_MMPARAM_GAIN), MODULE_ID_PRE_EQ); const uint8_t o = d.after(p, GRAPH_KIND_OUT);
      expect(d, GRAPH_ERR_LOCKED, o, "OUT not fed by Post Gain", 4, ALL_MODULES, false); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(d.pre, MODULE_ID_SUB_EQ), d.sgain); expect(d, GRAPH_ERR_SUB_MONO, 0xFF, "sub path without Mono"); }
    { Base d; d.wire(d.pre, d.post); const uint8_t e = d.after(d.pre, MODULE_ID_SUB_EQ), m = d.after(e, GRAPH_KIND_MONO), x = d.add(GRAPH_KIND_MIXER);
      d.wire(m, x, 0); d.wire(d.after(m, GRAPH_KIND_MONO), x, 1); d.wire(x, d.sgain); expect(d, GRAPH_OK, 0xFF, "a stereo block may come before the Mono");
      int aligned = 0, monos = 0; bool first = false;
      for (int i = 0; i < prog.nSteps; i++) if (prog.step[i].op == GRAPH_OP_MONO) { if (prog.step[i].align) { aligned++; first = monos == 0; } monos++; }
      check(monos == 2 && aligned == 1 && first, "the delay sits on the first common Mono"); }
    { Base d; const uint8_t m = d.after(d.pre, GRAPH_KIND_MONO); d.wire(m, d.post); d.wire(m, d.sgain); expect(d, GRAPH_ERR_SUB_MONO, 0xFF, "Mono shared with the main path does not count"); }
    { Base d; d.wire(d.pre, d.post); const uint8_t m = d.add(GRAPH_KIND_MIXER); d.wire(d.after(d.pre, GRAPH_KIND_MONO), m, 0); d.wire(d.after(d.pre, GRAPH_KIND_MONO), m, 1); d.wire(m, d.sgain);
      expect(d, GRAPH_ERR_SUB_MONO, 0xFF, "two taps into the sub path"); }
    { Base d; d.plainSub(); const uint8_t m = d.add(GRAPH_KIND_MIXER); d.wire(d.after(d.pre, MODULE_ID_COMPANDER), m, 0); d.wire(d.after(d.pre, MODULE_ID_DRC), m, 1); d.wire(m, d.post);
      expect(d, GRAPH_ERR_BUFFERS, 0xFF, "parallel branches with two buffers", 2); expect(d, GRAPH_OK, 0xFF, "the same with three", 3); }
    { Base d; d.plainSub(); const uint8_t m = d.add(GRAPH_KIND_MIXER); d.wire(d.pre, m, 0, false, -6.0f); d.wire(d.after(d.pre, MODULE_ID_DRC), m, 1, true, 3.5f); d.wire(m, d.post);
      const bool ok = build(d.g).err == GRAPH_OK; float a = 0, b = 0;
      for (int i = 0; ok && i < prog.nSteps; i++) { if (prog.step[i].op == GRAPH_OP_GAIN) a = prog.step[i].gain; if (prog.step[i].op == GRAPH_OP_ADD) b = prog.step[i].gain; }
      if (a < 0) std::swap(a, b);
      check(ok && fabsf(a - 0.501187f) < 1e-5f && fabsf(b + 1.496236f) < 1e-5f, "mixer gains in dB, polarity"); }

    // ── Random graphs ──
    int compiled = 0, refused = 0, other = 0, wrong = 0, cuts = 0, copies = 0, mixes = 0;
    for (int n = 0; n < 20000; n++) {
        const DspGraph rg = randomGraph();
        const GraphResult q = build(rg, 4);
        if (q.err != GRAPH_OK) { if (q.err == GRAPH_ERR_BUFFERS || q.err == GRAPH_ERR_STEPS) refused++; else { if (!other++) printf("      first unexpected error %d at node %d\n", q.err, q.node); } continue; }
        compiled++;
        for (int i = 0; i < prog.nSteps; i++) { copies += prog.step[i].op == GRAPH_OP_COPY; mixes += prog.step[i].op == GRAPH_OP_ADD; }
        const Result on = evaluate(rg, true), off = evaluate(rg, false);
        for (size_t k = 2; k <= prog.nMain; k++) for (size_t j = 0; j <= prog.nSub; j++) {
            size_t kk = k, jj = j; graphClampCut(prog, kk, jj);
            if (kk != k || jj != j) continue;
            cuts++;
            const Result a = execute(prog, true, k, j), b = execute(prog, false, k, j);
            if (a.main != on.main || a.sub != on.sub || b.main != off.main) wrong++;
        }
    }
    printf("      %d graphs run, %d refused for size, %d core splits, %d copies, %d mixer inputs\n", compiled, refused, cuts, copies, mixes);
    check(other == 0, "random graphs: no rule rejects a valid drawing");
    check(compiled > 5000 && cuts > 100000, "random graphs: enough of them compile");
    check(compiled > 0 && wrong == 0, "random graphs: same samples as the drawing for every core split, sub on and off");
    printf("graph: %d failed\n", fails);
    return fails ? 1 : 0;
}

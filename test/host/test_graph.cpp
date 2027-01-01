// Host test of the graph compiler (src/effects/dsp_graph.*): rules, the factory graph, and random graphs whose
// compiled program must give the same samples as a direct evaluation of the drawing, for every allowed core split.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include "effects/dsp_graph.h"
#include "control/graph_cmd.h"
#include "edit_graph.h"

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  graph: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

static const uint8_t MAIN[] = { MODULE_ID_MMPARAM_GAIN, MODULE_ID_PRE_EQ, MODULE_ID_PRE_GAIN, MODULE_ID_COMPANDER, MODULE_ID_EXCITER,
    MODULE_ID_DYNAMIC_BASS, MODULE_ID_DYNAMIC_EQ, MODULE_ID_ISF_1, MODULE_ID_EQ_DSP_1, MODULE_ID_EQ_DSP_2,
    MODULE_ID_LEFTRIGHT_EQ, MODULE_ID_DRC, MODULE_ID_POST_GAIN };
static const uint8_t SUB[] = { MODULE_ID_SUB_DYNAMIC_BASS, MODULE_ID_SUB_EQ, MODULE_ID_SUB_DYNAMIC_EQ,
    MODULE_ID_ISF_2, MODULE_ID_SUB_DRC, MODULE_ID_SUB_GAIN };

// ── Drawing helpers ─────────────────────────────────────────────────────────
struct Draw {
    DspGraph g{};
    uint8_t put(uint8_t id, uint8_t kind) { g.node[g.nNodes++] = { id, kind, 0, 0, 0 }; return id; }
    // A port, Mono or mixer with any free ID, or a built-in block by its ID
    uint8_t add(uint8_t what) { return what >= 0x80 ? put((uint8_t)(0xC0 + g.nNodes + left), what) : put(what, builtinType(what)); }
    uint8_t more(uint8_t type) { return put((uint8_t)(BLOCK_ID_ADDED + nMore++), type); }                       // an added block
    int nMore = 0, left = 0;            // left: blocks that another drawing has more, for the same IDs in both
    void wire(uint8_t a, uint8_t b, uint8_t pin = 0, bool inv = false, float db = 0, uint8_t out = 0) {
        g.wire[g.nWires++] = { a, b, pin, (uint8_t)inv, (int16_t)lroundf(db * 256), out };
    }
    void output(uint8_t a, uint8_t out, uint8_t b, uint8_t pin = 0) { wire(a, b, pin, false, 0, out); }         // from one of a crossover
    uint8_t after(uint8_t src, uint8_t what) { const uint8_t n = add(what); wire(src, n); return n; }
    uint8_t moreAfter(uint8_t src, uint8_t type) { const uint8_t n = more(type); wire(src, n); return n; }
    uint8_t between(uint8_t a, uint8_t b, uint8_t type) {                                                       // an added block into the wire a -> b
        const uint8_t n = more(type);
        for (int i = 0; i < g.nWires; i++) if (g.wire[i].src == a && g.wire[i].dst == b) g.wire[i].dst = n;
        wire(n, b);
        return n;
    }
};
struct Base : Draw {                    // IN -> MM -> Pre EQ, Post Gain -> OUT, Sub Gain -> OUT_SUB; the middle is up to the test
    uint8_t in, mm, pre, post, out, sgain, sout;
    Base() {
        in = add(GRAPH_KIND_IN); mm = after(in, MODULE_ID_MMPARAM_GAIN); pre = after(mm, MODULE_ID_PRE_EQ);
        post = add(MODULE_ID_POST_GAIN); out = after(post, GRAPH_KIND_OUT);
        sgain = add(MODULE_ID_SUB_GAIN); sout = after(sgain, GRAPH_KIND_OUT_SUB);
    }
    void plainSub() { wire(after(pre, GRAPH_KIND_MONO), sgain); }
    void into(uint8_t dst, uint8_t mixer) { for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == dst) g.wire[i].dst = mixer; wire(mixer, dst); }     // a mixer into the wire to dst
};
struct WithAux : Base {                 // IN and AUX IN -> mixer -> MM
    uint8_t aux, mix;
    WithAux() { aux = add(GRAPH_KIND_IN_AUX); mix = add(GRAPH_KIND_MIXER); into(mm, mix); wire(aux, mix, 1); }
};

static GraphProgram prog;
static GraphResult build(const DspGraph& g, int buffers = 4, bool sub = true, bool monoSub = false) {
    return compileGraph(g, GraphLimits{ (uint8_t)buffers, sub, monoSub, GRAPH_MAX_LINES, true }, prog);
}
static void expect(const Draw& d, GraphError err, uint8_t node, const char* name, int buffers = 4, bool sub = true) {
    const GraphResult r = build(d.g, buffers, sub);
    const bool ok = r.err == err && (node == 0xFF || r.node == node);
    if (!ok) printf("      got error %d at node %d\n", r.err, r.node);
    check(ok, name);
}

// ── A tiny world to run programs in: whole numbers and halves, so sums are exact in any order ───────────────
static const int N = 4, BLOCKS = 3;
typedef std::vector<float> Block;       // N stereo frames
struct States { float s[GRAPH_MAX_OUTPUTS][128] = {}; };
static void moduleRun(uint8_t id, uint8_t part, float* b, States& st) {                // part: a crossover makes another sound at each of its outputs
    float& s = st.s[part][id];
    for (int i = 0; i < 2 * N; i++) { s = fmodf(b[i] * (float)(1 + (id + part) % 5) + (float)(id + 7 * part) + s, 1024.0f); b[i] = s; }
}
static Block input(int blk) { Block b(2 * N); for (int i = 0; i < 2 * N; i++) b[i] = (float)((blk * 37 + i * 11) % 64); return b; }
static Block second(int blk) { Block b(2 * N); for (int i = 0; i < 2 * N; i++) b[i] = (float)((blk * 23 + i * 7 + 5) % 32); return b; }
static int g_blk = 0;                   // the block that is evaluated

// Direct evaluation of the drawing: every node computed once from its inputs
static Block evalNode(const DspGraph& g, uint8_t id, const Block& in, States& st, std::vector<int>& done, std::vector<Block>& val, uint8_t part = 0) {
    int n = 0; while (g.node[n].id != id) n++;
    const int i = n * GRAPH_MAX_OUTPUTS + part;
    if (done[i]) return val[i];
    Block out(2 * N, 0.0f);
    const uint8_t kind = g.node[n].kind;
    if (kind == GRAPH_KIND_IN) out = in;
    if (kind == GRAPH_KIND_IN_AUX) out = second(g_blk);
    for (int w = 0; w < g.nWires; w++) if (g.wire[w].dst == id) {
        const Block a = evalNode(g, g.wire[w].src, in, st, done, val, g.wire[w].out);
        for (int k = 0; k < 2 * N; k++) out[k] += kind != GRAPH_KIND_MIXER ? a[k] : g.wire[w].flags & GRAPH_WIRE_OFF ? 0.0f : g.wire[w].flags & GRAPH_WIRE_INVERT ? -a[k] : a[k];
    }
    if (kind == GRAPH_KIND_MONO) for (int k = 0; k < N; k++) out[2 * k] = out[2 * k + 1] = 0.5f * (out[2 * k] + out[2 * k + 1]);
    if (kind < 0x80) moduleRun(id, part, out.data(), st);
    done[i] = 1; val[i] = out;
    return out;
}
struct Result { std::vector<float> main, sub; };
static Result evaluate(const DspGraph& g, bool subOn) {
    Result r; States st; uint8_t out = 0, sout = 0;
    for (int i = 0; i < g.nNodes; i++) { if (g.node[i].kind == GRAPH_KIND_OUT) out = g.node[i].id; if (g.node[i].kind == GRAPH_KIND_OUT_SUB) sout = g.node[i].id; }
    for (int b = 0; b < BLOCKS; b++) {
        std::vector<int> done(g.nNodes * GRAPH_MAX_OUTPUTS); std::vector<Block> val(g.nNodes * GRAPH_MAX_OUTPUTS);
        g_blk = b;
        const Block in = input(b), m = evalNode(g, out, in, st, done, val);
        r.main.insert(r.main.end(), m.begin(), m.end());
        if (subOn) { const Block s = evalNode(g, sout, in, st, done, val); r.sub.insert(r.sub.end(), s.begin(), s.end()); }
    }
    return r;
}
static void runMask(const GraphProgram& p, uint64_t mask, float* const* buf, States& st) {
    for (int i = 0; i < p.nSteps; i++) if ((mask >> i) & 1) {
        if (p.step[i].op == GRAPH_OP_MODULE) moduleRun(p.step[i].block, p.step[i].pin, buf[p.step[i].dst], st);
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
        Block aux = second(b); buf[GRAPH_AUX_BUFFER] = aux.data();
        runMask(p, a, buf, st); runMask(p, all & ~a, buf, st);
        if (aux != second(b)) r.main.push_back(-1);             // the second input is only read
        r.main.insert(r.main.end(), mem[p.mainBuf].begin(), mem[p.mainBuf].end());
        if (subOn) r.sub.insert(r.sub.end(), mem[p.subBuf].begin(), mem[p.subBuf].end());
    }
    return r;
}

static bool isMixOp(uint8_t op) { return op == GRAPH_OP_GAIN || op == GRAPH_OP_ADD; }
static uint32_t rs = 1;
static int rnd(int n) { rs = rs * 1664525u + 1013904223u; return (int)((rs >> 8) % (uint32_t)n); }

// Random drawing: every new block takes its input(s) from blocks that exist already
static DspGraph randomGraph() {
    Base d; std::vector<uint8_t> mods, from{ d.pre };               // mods: built-in IDs, or 0x80 + type for an added block
    const bool aux = rnd(2);                                        // a second input, in front of MM Param Gain, anywhere behind Pre EQ, or both
    uint8_t in2 = 0;
    if (aux) {
        in2 = d.add(GRAPH_KIND_IN_AUX);
        if (rnd(2)) { const uint8_t m = d.add(GRAPH_KIND_MIXER); d.into(d.mm, m); d.wire(rnd(2) ? in2 : d.moreAfter(in2, TYPES[rnd(sizeof(TYPES))]), m, 1); }
        from.insert(from.begin(), in2);
    }
    if (!rnd(3)) d.between(d.post, d.out, BLOCK_LIMITER);
    if (!rnd(3)) d.between(d.sgain, d.sout, BLOCK_LIMITER);
    for (int id = 1; id <= 0x15; id++) if (builtinType(id) && id != MODULE_ID_MMPARAM_GAIN && id != MODULE_ID_PRE_EQ && id != MODULE_ID_POST_GAIN && id != MODULE_ID_SUB_GAIN) mods.push_back(id);
    for (int i = 0; i < 12; i++) mods.push_back((uint8_t)(0x80 + TYPES[rnd(sizeof(TYPES))]));
    for (int i = rnd(4); i > 0; i--) mods.push_back(0x80 + BLOCK_CROSSOVER);
    for (size_t i = mods.size(); i > 1; i--) std::swap(mods[i - 1], mods[rnd((int)i)]);
    auto grow = [&](int count, std::vector<uint8_t>& src) {
        for (int i = 0; i < count && d.g.nNodes < GRAPH_MAX_NODES - 1 && d.g.nWires < GRAPH_MAX_WIRES - 7; i++) {
            const int what = rnd(10);
            auto pick = [&] { return rnd(3) ? src.back() : src[rnd((int)src.size())]; };    // mostly go on where we are
            if (what < 7 && !mods.empty()) { const uint8_t m = mods.back(), at = pick(); src.push_back(m >= 0x80 ? d.moreAfter(at, m - 0x80) : d.after(at, m)); mods.pop_back(); }
            else if (what < 9) { const uint8_t m = d.add(GRAPH_KIND_MIXER); const int pins = 1 + rnd(4); for (int p = 0; p < pins; p++) { d.wire(pick(), m, (uint8_t)((p + 1) % 4), rnd(2)); if (!rnd(8)) d.g.wire[d.g.nWires - 1].flags |= GRAPH_WIRE_OFF; } src.push_back(m); }
            else src.push_back(d.after(pick(), GRAPH_KIND_MONO));
        }
    };
    grow(rnd(18), from);
    if (aux) { const uint8_t m = d.after(from.back(), GRAPH_KIND_MIXER); d.wire(d.pre, m, 1); from.push_back(m); }       // whatever became of it, IN is heard
    d.wire(from.back(), d.post);
    std::vector<uint8_t> sub{ rnd(2) ? d.after(from[rnd((int)from.size())], GRAPH_KIND_MONO) : rnd(2) ? from.back() : d.pre };      // mono, or stereo from the main path
    if (aux && rnd(2)) sub.insert(sub.begin(), in2);
    grow(rnd(8), sub);
    d.wire(sub.back(), d.sgain);
    for (int i = 0; i < d.g.nWires; i++) if (graphFindNode(d.g, d.g.wire[i].src)->kind == BLOCK_CROSSOVER) d.g.wire[i].out = (uint8_t)rnd(3);
    for (int i = d.g.nNodes; i > 1; i--) std::swap(d.g.node[i - 1], d.g.node[rnd(i)]);       // the order of the lists means nothing
    for (int i = d.g.nWires; i > 1; i--) std::swap(d.g.wire[i - 1], d.g.wire[rnd(i)]);
    return d.g;
}

static bool sameGraph(const DspGraph& a, const DspGraph& b) { return memcmp(&a, &b, sizeof(DspGraph)) == 0; }

// ── Storage and transfer format ─────────────────────────────────────────────
static void testBlob() {
    DspGraph g{}, back{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), 3, g);
    uint8_t b[GRAPH_BLOB_MAX];
    size_t n = graphPack(g, b);
    check(n == 233 && b[0] == 2 && b[3] == 15 && b[4] == 0 && b[5] == 0 && graphUnpack(b, n, back) && sameGraph(g, back), "blob: factory graph in 233 bytes, read back equal");
    bool ok = true;
    for (int i = 0; i < 300; i++) { const DspGraph r = randomGraph(); const size_t m = graphPack(r, b); ok = ok && m <= GRAPH_BLOB_MAX && graphUnpack(b, m, back) && sameGraph(r, back); }
    check(ok, "blob: random graphs with mixers, gains, polarity and inputs that are off read back equal");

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
    auto more = [&](int i) { return send(rx, i, 4) == GraphReceiver::MORE; };
    ok = more(0) && more(1) && more(2) && send(rx, 3, 4) == GraphReceiver::DONE;
    check(ok && rx.size() == n && !memcmp(rx.data(), b, n), "transfer: four frames give the blob");
    ok = more(0) && send(rx, 2, 4) == GraphReceiver::BAD && send(rx, 3, 4) == GraphReceiver::BAD;
    check(ok, "transfer: a lost frame is refused");
    ok = more(0) && more(1) && more(0) && more(1) && more(2) && send(rx, 3, 4) == GraphReceiver::DONE && rx.size() == n;
    check(ok, "transfer: frame 0 starts again");
    uint8_t big[62] = { 0, 200 };
    ok = rx.push(big, 62) == GraphReceiver::BAD; big[1] = 0; ok = ok && rx.push(big, 62) == GraphReceiver::BAD && rx.push(big, 1) == GraphReceiver::BAD && rx.push(big, 64) == GraphReceiver::BAD;
    check(ok, "transfer: impossible frames are refused");
}

// ── Names of blocks (blob version 3) ────────────────────────────────────────
static void testNames() {
    DspGraph g{}, back{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), 3, g);
    static uint8_t b[GRAPH_BLOB_MAX + 64], plain[GRAPH_BLOB_MAX];
    const size_t bare = graphPack(g, plain);
    setName(g, MODULE_ID_SUB_EQ, "Loa si\xC3\xAAu tr\xE1\xBA\xA7m"); setName(g, MODULE_ID_EQ_DSP_1, "x");
    size_t n = graphPack(g, b);
    check(n == bare + 2 + 16 + 2 + 1 && b[0] == 3 && !memcmp(b + 8, plain + 8, bare - 8), "names: a table behind the drawing, version 3");
    check(graphUnpack(b, n, back) && sameGraph(g, back), "names: read back equal");
    int missed = 0;
    for (size_t i = 0; i < n * 8; i++) { b[i / 8] ^= 1 << (i % 8); missed += graphUnpack(b, n, back); b[i / 8] ^= 1 << (i % 8); }
    check(missed == 0, "names: every single wrong bit is noticed");

    // A table that is not one: the CRC is right
    auto table = [&](std::vector<uint8_t> t) {
        const size_t size = bare + t.size();
        memcpy(b, plain, bare); memcpy(b + bare, t.data(), t.size()); b[0] = 3;
        uint16_t crc = 0xFFFF;
        for (size_t i = 0; i < size; i++) if (i != 6 && i != 7) { crc ^= (uint16_t)(b[i] << 8); for (int k = 0; k < 8; k++) crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1); }
        b[6] = (uint8_t)crc; b[7] = (uint8_t)(crc >> 8);
        return graphUnpack(b, size, back);
    };
    check(table({}) && table({ 6, 2, 'a', 'b' }) && table({ 6, 1, 'a', 7, 1, 'a' }), "names: a table by hand is read");
    std::vector<uint8_t> longest(2 + GRAPH_NAME_MAX, 'a'); longest[0] = 6; longest[1] = GRAPH_NAME_MAX;
    std::vector<uint8_t> longer = longest; longer[1]++; longer.push_back('a');
    check(table(longest) && !table(longer), "names: at most 32 bytes");
    check(!table({ 6 }) && !table({ 6, 0 }) && !table({ 6, 3, 'a', 'b' }) && !table({ 6, 1, 'a', 7 }), "names: a table that ends too early is refused");
    check(!table({ 0x7E, 1, 'a' }) && !table({ 6, 1, 'a', 6, 1, 'b' }), "names: only blocks of the drawing, and each one once");

    // As many and as long as there can be
    Draw d;
    for (int i = 0; i < GRAPH_MAX_NODES; i++) { d.more(BLOCK_EQ); setName(d.g, (uint8_t)(BLOCK_ID_ADDED + i), "abcdefghijklmnopqrstuvwxyz012345"); }
    for (int i = 0; i < GRAPH_MAX_WIRES; i++) d.wire(BLOCK_ID_ADDED, BLOCK_ID_ADDED + 1);
    d.g.coursesSize = GRAPH_COURSES_MAX; memset(d.g.courses, 0xA5, GRAPH_COURSES_MAX);
    n = graphPack(d.g, b);
    check(n == GRAPH_BLOB_MAX && graphUnpack(b, n, back) && sameGraph(d.g, back), "names: every block with the longest one, and wires laid by hand");
    GraphReceiver rx; GraphReceiver::State s = GraphReceiver::BAD;
    for (size_t i = 0, total = (n + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA; i < total; i++) {
        uint8_t f[62] = { (uint8_t)i, (uint8_t)total }; const size_t at = i * GRAPH_FRAME_DATA, part = std::min((size_t)GRAPH_FRAME_DATA, n - at);
        memcpy(f + 2, b + at, part); s = rx.push(f, part + 2);
    }
    check(s == GraphReceiver::DONE && rx.size() == n && !memcmp(rx.data(), b, n), "names: the longest transfer");
}

// ── Wires laid by hand (blob version 4) ─────────────────────────────────────
static void testCourses() {
    DspGraph g{}, back{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), 3, g);
    static uint8_t b[GRAPH_BLOB_MAX + 2], plain[GRAPH_BLOB_MAX];
    const size_t bare = graphPack(g, plain);
    for (int i = 0; i < 9; i++) g.courses[g.coursesSize++] = (uint8_t)(0xF0 + i);
    size_t n = graphPack(g, b);
    check(n == bare + 9 && b[0] == 4 && b[4] == 9 && graphUnpack(b, n, back) && sameGraph(g, back), "courses: kept as they are, version 4");
    setName(g, MODULE_ID_EQ_DSP_1, "x");
    n = graphPack(g, b);
    check(n == bare + 12 && graphUnpack(b, n, back) && sameGraph(g, back), "courses: behind the names");
    int missed = 0;
    for (size_t i = 0; i < n * 8; i++) { b[i / 8] ^= 1 << (i % 8); missed += graphUnpack(b, n, back); b[i / 8] ^= 1 << (i % 8); }
    check(missed == 0, "courses: every single wrong bit is noticed");
    auto size = [&](unsigned courses, size_t len) {                 // the CRC is right
        b[4] = (uint8_t)courses; b[5] = (uint8_t)(courses >> 8);
        uint16_t crc = 0xFFFF;
        for (size_t i = 0; i < len; i++) if (i != 6 && i != 7) { crc ^= (uint16_t)(b[i] << 8); for (int k = 0; k < 8; k++) crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1); }
        b[6] = (uint8_t)crc; b[7] = (uint8_t)(crc >> 8);
        return graphUnpack(b, len, back);
    };
    check(size(9, n) && !size(8, n) && !size(13, n) && !size(0xFFFF, n), "courses: a size that is wrong is refused");
    memset(b + bare, 0, sizeof(b) - bare);
    check(size(GRAPH_COURSES_MAX, bare + GRAPH_COURSES_MAX) && !size(GRAPH_COURSES_MAX + 1, bare + GRAPH_COURSES_MAX + 1), "courses: at most 512 bytes");
}

// ── Drawings of firmware before added blocks (blob version 1) ────────────────
// Node [place in the list][module ID or kind][x][y], wire [source][destination][pin, bit 7 = inverted][gain i16]
struct OldNode { uint8_t kind, x, y; };
struct OldWire { uint8_t src, dst, pin; int16_t gain; };
static size_t packOld(const std::vector<OldNode>& nodes, const std::vector<OldWire>& wires, uint8_t* out) {
    std::vector<uint8_t> b{ 1, (uint8_t)nodes.size(), (uint8_t)wires.size(), 0, 0, 0, 0, 0 };
    for (size_t i = 0; i < nodes.size(); i++) b.insert(b.end(), { (uint8_t)i, nodes[i].kind, nodes[i].x, nodes[i].y });
    for (const OldWire& w : wires) b.insert(b.end(), { w.src, w.dst, w.pin, (uint8_t)(w.gain & 0xFF), (uint8_t)((uint16_t)w.gain >> 8) });
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < b.size(); i++) if (i != 6 && i != 7) { crc ^= (uint16_t)(b[i] << 8); for (int k = 0; k < 8; k++) crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1); }
    b[6] = (uint8_t)crc; b[7] = (uint8_t)(crc >> 8);
    memcpy(out, b.data(), b.size());
    return b.size();
}
static void testOldBlob() {
    // What that firmware stored for its factory graph: IN, MM Param Gain, Pre EQ in a row, main chain in column 2, sub in column 3
    std::vector<OldNode> nodes{ { GRAPH_KIND_IN, 0, 0 } }; std::vector<OldWire> wires;
    auto add = [&](uint8_t kind, uint8_t x, uint8_t y, int from) { nodes.push_back({ kind, x, y }); wires.push_back({ (uint8_t)from, (uint8_t)(nodes.size() - 1), 0, 0 }); };
    for (size_t i = 0; i < sizeof(MAIN); i++) add(MAIN[i], (uint8_t)(i < 2 ? i + 1 : 2), (uint8_t)(i < 2 ? 0 : i - 1), (int)nodes.size() - 1);
    add(GRAPH_KIND_OUT, 2, (uint8_t)(sizeof(MAIN) - 1), (int)nodes.size() - 1);
    add(GRAPH_KIND_MONO, 3, 1, 2);
    for (size_t i = 0; i < sizeof(SUB); i++) add(SUB[i], 3, (uint8_t)(i + 2), (int)nodes.size() - 1);
    add(GRAPH_KIND_OUT_SUB, 3, (uint8_t)(sizeof(SUB) + 2), (int)nodes.size() - 1);
    uint8_t b[1024]; size_t n = packOld(nodes, wires, b);
    DspGraph g{}, want{};
    graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), 2, want);
    check(n == 210 && graphUnpack(b, n, g) && sameGraph(g, want), "old blob: the factory graph becomes the same drawing with block IDs");
    int missed = 0; for (size_t i = 0; i < n * 8; i++) { b[i / 8] ^= 1 << (i % 8); missed += graphUnpack(b, n, g); b[i / 8] ^= 1 << (i % 8); }
    check(missed == 0, "old blob: every single wrong bit is noticed");

    // Several Mono blocks and a mixer with gain and polarity
    n = packOld({ { GRAPH_KIND_IN, 0, 0 }, { MODULE_ID_MMPARAM_GAIN, 1, 0 }, { MODULE_ID_PRE_EQ, 2, 0 }, { GRAPH_KIND_MIXER, 255, 100 }, { MODULE_ID_DRC, 0, 0 }, { MODULE_ID_POST_GAIN, 0, 0 },
                  { GRAPH_KIND_OUT, 0, 0 }, { GRAPH_KIND_MONO, 0, 0 }, { GRAPH_KIND_MONO, 0, 0 }, { MODULE_ID_SUB_GAIN, 0, 0 }, { GRAPH_KIND_OUT_SUB, 0, 0 } },
                { { 0, 1, 0, 0 }, { 1, 2, 0, 0 }, { 2, 3, 0, -1536 }, { 2, 4, 0, 0 }, { 4, 3, 0x81, 256 }, { 3, 5, 0, 0 }, { 5, 6, 0, 0 }, { 2, 7, 0, 0 }, { 7, 8, 0, 0 }, { 8, 9, 0, 0 }, { 9, 10, 0, 0 } }, b);
    const bool ok = graphUnpack(b, n, g);
    int monos = 0; bool ids = true;
    for (int i = 0; i < g.nNodes; i++) { monos += g.node[i].kind == GRAPH_KIND_MONO; ids = ids && (g.node[i].kind < 0x80) == (g.node[i].id < 0x80); }
    check(ok && monos == 2 && ids && g.wire[4].src == MODULE_ID_DRC && g.wire[4].flags == GRAPH_WIRE_INVERT && g.wire[4].pin == 1 && g.wire[4].gainQ88 == 256 && g.wire[2].gainQ88 == -1536, "old blob: mixer wires keep pin, polarity and gain");
    check(ok && build(g, 3).err == GRAPH_OK && g.node[3].x == 255, "old blob: compiles, positions stay in range");
    n = packOld({ { GRAPH_KIND_IN, 0, 0 }, { 0x1F, 0, 0 }, { GRAPH_KIND_OUT, 0, 0 } }, { { 0, 1, 0, 0 }, { 1, 2, 0, 0 }, { 1, 9, 0, 0 } }, b);
    check(graphUnpack(b, n, g) && build(g).err != GRAPH_OK, "old blob: an unknown module is refused by the compiler");
}

// ── Drawings from before the sub output had two channels (no flag in the header) ──
// The sub was mono whatever the drawing was: a path without a Mono block gets one, so that it sounds as before.
static bool old(const DspGraph& g, DspGraph& now) {
    static uint8_t b[GRAPH_BLOB_MAX];
    const size_t n = graphPack(g, b);
    b[3] = 0;
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < n; i++) if (i != 6 && i != 7) { crc ^= (uint16_t)(b[i] << 8); for (int k = 0; k < 8; k++) crc = (uint16_t)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1); }
    b[6] = (uint8_t)crc; b[7] = (uint8_t)(crc >> 8);
    return graphUnpack(b, n, now);
}
static void testMonoSub() {
    static uint8_t b[GRAPH_BLOB_MAX];
    DspGraph now{};
    { Base d; const uint8_t c = d.after(d.pre, MODULE_ID_COMPANDER), e = d.after(c, MODULE_ID_SUB_EQ); d.wire(d.after(c, MODULE_ID_DRC), d.post); d.wire(e, d.sgain);
      auto at = [&](DspGraph& g, uint8_t id) -> GraphNode& { int i = 0; while (g.node[i].id != id) i++; return g.node[i]; };
      at(d.g, e).x = 30; at(d.g, e).y = 8; at(d.g, d.sgain).x = 30; at(d.g, d.sgain).y = 12; at(d.g, d.sout).x = 30; at(d.g, d.sout).y = 254; at(d.g, d.post).x = 20; at(d.g, d.post).y = 20;
      setName(d.g, e, "Loa sub");
      const bool ok = old(d.g, now); uint8_t mono = 0;
      for (int i = 0; i < now.nNodes; i++) if (now.node[i].kind == GRAPH_KIND_MONO) mono = now.node[i].id;
      int in = 0, out = 0;
      for (int i = 0; i < now.nWires; i++) { in += now.wire[i].src == c && now.wire[i].dst == mono; out += now.wire[i].src == mono && now.wire[i].dst == e; }
      check(ok && mono == 0x83 && in == 1 && out == 1 && now.nNodes == d.g.nNodes + 1 && now.nWires == d.g.nWires + 1 && now.namesSize == d.g.namesSize, "mono sub: an old drawing without a Mono block gets one where the sub leaves the main path");
      check(ok && mono && at(now, mono).x == 30 && at(now, mono).y == 8 && at(now, e).y == 12 && at(now, d.sgain).y == 16 && at(now, d.sout).y == 255 && at(now, d.post).y == 20, "mono sub: in front of its first block, which moves down");
      DspGraph again{}; check(ok && graphUnpack(b, graphPack(now, b), again) && sameGraph(now, again), "mono sub: stored again, it stays as it is"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.pre, d.sgain); check(old(d.g, now) && now.nNodes == d.g.nNodes + 1 && build(now).err == GRAPH_OK && prog.nSteps == 5 && prog.step[2].op == GRAPH_OP_MONO && prog.step[2].align, "mono sub: also right before Sub Gain"); }
    { Base d; const uint8_t m = d.after(d.pre, GRAPH_KIND_MONO); d.wire(d.after(m, MODULE_ID_DRC), d.post); d.wire(d.after(m, MODULE_ID_SUB_EQ), d.sgain);
      check(old(d.g, now) && now.nNodes == d.g.nNodes + 1, "mono sub: a Mono block of the main path does not count"); check(now.node[now.nNodes - 1].id == 0x83 && build(now).err == GRAPH_OK, "mono sub: with an ID of its own"); }
    { Base d; d.put(0x83, GRAPH_KIND_MONO); d.wire(d.pre, d.post); d.wire(d.pre, d.sgain); check(old(d.g, now) && now.node[now.nNodes - 1].id == 0x84 && build(now).err == GRAPH_OK, "mono sub: the next ID that is free"); }
    auto stays = [&](const DspGraph& g, const char* name) { check(old(g, now) && sameGraph(g, now), name); };
    { DspGraph g{}; graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), 3, g); stays(g, "mono sub: the factory graph stays as it is");
      graphFromChains(MAIN, sizeof(MAIN), nullptr, 0, 3, g); stays(g, "mono sub: no sub output, nothing to do"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(d.after(d.pre, MODULE_ID_SUB_EQ), GRAPH_KIND_MONO), d.sgain); stays(d.g, "mono sub: a Mono block further down is enough"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.add(MODULE_ID_SUB_EQ), d.sgain); stays(d.g, "mono sub: an open path stays open"); }
    { Base d; d.wire(d.pre, d.post); const uint8_t e = d.add(MODULE_ID_SUB_EQ), f = d.after(e, MODULE_ID_SUB_DRC); d.wire(f, e); d.wire(f, d.sgain); stays(d.g, "mono sub: a loop ends"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.pre, d.sgain); while (d.g.nNodes < GRAPH_MAX_NODES) d.more(BLOCK_EQ); stays(d.g, "mono sub: no room left in the drawing"); }
}

// ── Drawings with a Virtual Bass ─────────────────────────────────────────────
// Older firmware had it: type 6, built in as 0x0F and in the sub as 0x15. It is left out, and what fed it feeds what it fed.
static void testOldVirtualBass() {
    static uint8_t b[GRAPH_BLOB_MAX];
    // `draw` gets a function that puts one into a wire. The drawing with it must become the one without it.
    auto same = [&](const char* name, auto draw) {
        Base with, without; DspGraph now{};
        draw(with, [&](uint8_t at, uint8_t id) { with.put(id, 6); with.wire(at, id); return id; });
        draw(without, [&](uint8_t at, uint8_t) { without.left++; return at; });
        check(with.g.nNodes > without.g.nNodes && graphUnpack(b, graphPack(with.g, b), now) && sameGraph(now, without.g), name);
    };
    same("virtual bass: taken out of both paths", [](Base& d, auto put) {
        d.wire(d.after(put(d.after(d.pre, MODULE_ID_DYNAMIC_BASS), 0x0F), MODULE_ID_DYNAMIC_EQ), d.post);
        d.wire(d.after(put(d.after(d.pre, GRAPH_KIND_MONO), 0x15), MODULE_ID_SUB_EQ), d.sgain); });
    same("virtual bass: three in a row, two of them added", [](Base& d, auto put) { d.wire(put(put(put(d.pre, 0x20), 0x0F), 0x7F), d.post); d.plainSub(); });
    same("virtual bass: where the sub leaves the main path", [](Base& d, auto put) { const uint8_t v = put(d.pre, 0x0F); d.wire(v, d.post); d.wire(d.after(v, GRAPH_KIND_MONO), d.sgain); });
    same("virtual bass: in front of a mixer, which keeps pin, polarity and gain", [](Base& d, auto put) {
        const uint8_t v = put(d.pre, 0x25), m = d.add(GRAPH_KIND_MIXER); d.wire(v, m, 2, true, 3.5f); d.wire(d.after(v, MODULE_ID_DRC), m, 1, false, -6.0f); d.wire(m, d.post); d.plainSub(); });
    same("virtual bass: at the end of a loose wire", [](Base& d, auto put) { d.wire(d.pre, d.post); d.plainSub(); put(d.pre, 0x0F); });

    // Nothing in front of it: an open input behind it, as before
    DspGraph now{};
    { Base d; d.plainSub(); d.wire(d.pre, d.post); d.put(0x20, 6); d.put(0x0F, 6); d.wire(0x0F, d.add(MODULE_ID_DRC));
      Base want; want.plainSub(); want.wire(want.pre, want.post); want.add(MODULE_ID_DRC);
      check(graphUnpack(b, graphPack(d.g, b), now) && sameGraph(now, want.g), "virtual bass: without a wire, or with an open input"); }
    { Base d; d.plainSub(); d.put(0x20, 6); d.put(0x21, 6); d.wire(0x20, 0x21); d.wire(0x21, 0x20); d.put(0x22, 6); d.wire(0x22, 0x22); d.wire(0x21, d.post);
      Base want; want.plainSub(); check(graphUnpack(b, graphPack(d.g, b), now) && sameGraph(now, want.g) && build(now).err == GRAPH_ERR_OPEN_INPUT, "virtual bass: loops end"); }

    // Its name goes, those of the others stay
    { Base d, want; for (Base* x : { &d, &want }) { x->wire(x->pre, x->post); x->plainSub(); setName(x->g, x->pre, "tone"); if (x == &d) { d.put(0x0F, 6); setName(d.g, 0x0F, "warm"); d.put(0x20, 6); setName(d.g, 0x20, "more"); } setName(x->g, x->post, "out"); }
      check(graphUnpack(b, graphPack(d.g, b), now) && sameGraph(now, want.g), "virtual bass: its name goes, the other names stay"); }

    // From before the stereo sub: the Mono block goes in front of the first block that is left
    { Base d; d.wire(d.pre, d.post); d.put(0x15, 6); d.wire(d.pre, 0x15); const uint8_t e = d.after(0x15, MODULE_ID_SUB_EQ); d.wire(e, d.sgain);
      const bool ok = old(d.g, now); int in = 0, out = 0;
      for (int i = 0; i < now.nWires; i++) { in += now.wire[i].src == d.pre && now.wire[i].dst == 0x83; out += now.wire[i].src == 0x83 && now.wire[i].dst == e; }
      check(ok && in == 1 && out == 1 && now.nNodes == d.g.nNodes && !graphFindNode(now, 0x15) && build(now).err == GRAPH_OK, "virtual bass: first in an old sub path without Mono"); }

    // The first drawings, where a node is its module ID
    { const size_t n = packOld({ { GRAPH_KIND_IN, 0, 0 }, { MODULE_ID_MMPARAM_GAIN, 1, 0 }, { MODULE_ID_PRE_EQ, 2, 0 }, { 0x0F, 2, 1 }, { MODULE_ID_POST_GAIN, 2, 2 }, { GRAPH_KIND_OUT, 2, 3 },
                                 { GRAPH_KIND_MONO, 3, 1 }, { 0x15, 3, 2 }, { MODULE_ID_SUB_GAIN, 3, 3 }, { GRAPH_KIND_OUT_SUB, 3, 4 } },
                               { { 0, 1, 0, 0 }, { 1, 2, 0, 0 }, { 2, 3, 0, 0 }, { 3, 4, 0, 0 }, { 4, 5, 0, 0 }, { 3, 6, 0, 0 }, { 6, 7, 0, 0 }, { 7, 8, 0, 0 }, { 8, 9, 0, 0 } }, b);
      check(graphUnpack(b, n, now) && now.nNodes == 8 && now.nWires == 7 && build(now).err == GRAPH_OK && prog.nMain == 3 && prog.nSub == 1, "virtual bass: in a drawing of the first version"); }

    // Nothing else can take its place
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x20, 6); expect(d, GRAPH_ERR_MODULE, 0x20, "virtual bass: its type is not used again"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x0F, BLOCK_EQ); expect(d, GRAPH_ERR_MODULE, 0x0F, "virtual bass: nor its ID"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x15, BLOCK_EQ); expect(d, GRAPH_ERR_MODULE, 0x15, "virtual bass: nor the one in the sub"); }
}

// ── Two plain chains ────────────────────────────────────────────────────────
static void testChains() {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES]; size_t nm = 0, ns = 0, tap = 0;
    DspGraph g{};
    for (size_t t = 2; t <= 3; t++) {
        graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), t, g);
        for (int i = g.nNodes; i > 1; i--) std::swap(g.node[i - 1], g.node[rnd(i)]);
        for (int i = g.nWires; i > 1; i--) std::swap(g.wire[i - 1], g.wire[rnd(i)]);
        check(graphToChains(g, m, nm, s, ns, tap) && nm == sizeof(MAIN) && ns == sizeof(SUB) && !memcmp(m, MAIN, nm) && !memcmp(s, SUB, ns) && tap == t,
              t == 2 ? "chains: read from the drawing, sub after Pre EQ" : "chains: read from the drawing, sub after Pre Gain");
    }
    graphFromChains(MAIN, sizeof(MAIN), nullptr, 0, 3, g);
    check(graphToChains(g, m, nm, s, ns, tap) && nm == sizeof(MAIN) && ns == 0, "chains: without a sub output");

    // Layout: IN and the blocks both outputs share in a row, the rest of the main chain down from there, the sub in the next column
    bool row = true, column = true, subColumn = true, free = true;
    for (int t = 2; t <= 3; t++) {
        graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), (size_t)t, g);
        for (int i = 0; i < g.nNodes; i++) {
            const GraphNode& n = g.node[i];
            if (i <= t) row = row && n.x == 10 * i && n.y == 0;
            else if (i < (int)sizeof(MAIN) + 2) column = column && n.x == 10 * t && n.y == 4 * (i - t);
            else subColumn = subColumn && n.x == 10 * (t + 1) && n.y == 4 * (i - (int)sizeof(MAIN) - 1);
            for (int k = 0; k < i; k++) free = free && (g.node[k].x != n.x || g.node[k].y != n.y);
        }
    }
    check(row && column && subColumn && free, "chains: layout of the default drawing");

    { Base d; const uint8_t e = d.after(d.pre, MODULE_ID_EXCITER); d.wire(e, d.post); d.wire(d.after(e, GRAPH_KIND_MONO), d.sgain); check(!graphToChains(d.g, m, nm, s, ns, tap), "chains: another sub source is not a plain chain"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.add(MODULE_ID_DRC); check(!graphToChains(d.g, m, nm, s, ns, tap), "chains: a loose block is not a plain chain"); }
    { Base d; const uint8_t x = d.add(GRAPH_KIND_MIXER); d.wire(d.pre, x, 0); d.wire(d.after(d.pre, MODULE_ID_DRC), x, 1); d.wire(x, d.post); d.plainSub(); check(!graphToChains(d.g, m, nm, s, ns, tap), "chains: parallel branches are not a plain chain"); }
    { Base d; d.wire(d.after(d.pre, GRAPH_KIND_MONO), d.post); d.plainSub(); check(!graphToChains(d.g, m, nm, s, ns, tap), "chains: Mono in the main path is not a plain chain"); }
    { Draw d; const uint8_t in = d.add(GRAPH_KIND_IN), a = d.after(in, MODULE_ID_DRC), b = d.after(a, MODULE_ID_EXCITER); d.wire(b, a); d.add(GRAPH_KIND_OUT); check(!graphToChains(d.g, m, nm, s, ns, tap), "chains: a loop ends"); }
    { DspGraph e{}; check(!graphToChains(e, m, nm, s, ns, tap), "chains: an empty drawing"); }
}

// ── A block with several outputs ────────────────────────────────────────────
static int countSteps(uint8_t op, uint8_t block = 0) { int n = 0; for (int i = 0; i < prog.nSteps; i++) n += prog.step[i].op == op && (!block || prog.step[i].block == block); return n; }
/** Compiles, and every split gives what the drawing says. */
static bool runsLikeDrawn(const DspGraph& g, int buffers = 4, bool monoSub = false) {
    const GraphResult q = build(g, buffers, true, monoSub);
    if (q.err != GRAPH_OK) { printf("      got error %d at node %d\n", q.err, q.node); return false; }
    const Result on = evaluate(g, true), off = evaluate(g, false); bool same = true;
    for (size_t k = 2; k <= prog.nMain; k++) for (size_t j = 0; j <= prog.nSub; j++) {
        size_t kk = k, jj = j; graphClampCut(prog, kk, jj); if (kk != k || jj != j) continue;
        const Result a = execute(prog, true, k, j), b = execute(prog, false, k, j);
        same = same && a.main == on.main && a.sub == on.sub && b.main == off.main;
    }
    return same;
}
static void testOutputs() {
    enum { LO, MI, HI };
    { Base d; const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER); d.output(x, LO, d.sgain); d.output(x, HI, d.post);
      check(runsLikeDrawn(d.g, 2) && countSteps(GRAPH_OP_MODULE, x) == 2, "outputs: low to the sub, high to the main output, in two buffers");
      int at = -1, low = -1; for (int i = 0; i < prog.nSteps; i++) { if (prog.step[i].align) at = i; if (prog.step[i].block == x && prog.step[i].pin == LO) low = i; }
      check(at >= 0 && prog.step[at].op == GRAPH_OP_COPY && at < low && prog.step[low].use == GRAPH_USE_SUB, "outputs: the sub is delayed in front of its side of the crossover");
      check(build(d.g, 2, true, true).err == GRAPH_OK && countSteps(GRAPH_OP_MONO) == 1 && countSteps(GRAPH_OP_COPY) == 0, "outputs: a sub with one channel, as on the classic ESP32"); }
    { Base d; const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER), m = d.add(GRAPH_KIND_MIXER); d.output(x, LO, d.sgain); d.output(x, MI, m, 0); d.output(x, HI, m, 1); d.wire(m, d.post);
      check(runsLikeDrawn(d.g, 3) && countSteps(GRAPH_OP_MODULE, x) == 3, "outputs: three ways, two of them into a mixer, in three buffers"); }
    { Base d; d.plainSub(); const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER), m = d.add(GRAPH_KIND_MIXER); for (int o = 0; o < 3; o++) d.output(x, (uint8_t)o, d.moreAfter(d.pre, BLOCK_EQ) ? m : m, (uint8_t)o); d.wire(m, d.post);
      check(runsLikeDrawn(d.g, 4), "outputs: all three into one mixer, as a multi-band path"); }
    { Base d; d.plainSub(); const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER); d.output(x, HI, d.post); d.after(x, MODULE_ID_DRC);
      check(runsLikeDrawn(d.g, 2) && countSteps(GRAPH_OP_MODULE, x) == 1 && prog.step[prog.laneMain[2]].pin == HI, "outputs: one that leads nowhere is not calculated"); }
    { Base d; d.plainSub(); const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER), m = d.add(GRAPH_KIND_MIXER); d.output(x, MI, m, 0); d.output(x, MI, d.moreAfter(d.pre, BLOCK_EQ), 0); d.g.nWires--; const uint8_t e = d.more(BLOCK_EQ); d.output(x, MI, e); d.wire(e, m, 1); d.wire(m, d.post);
      check(runsLikeDrawn(d.g) && countSteps(GRAPH_OP_MODULE, x) == 1, "outputs: one that leads to two places is calculated once"); }
    { Base d; d.plainSub(); const uint8_t x = d.more(BLOCK_CROSSOVER); d.output(x, LO, d.sgain == 0 ? d.sgain : d.moreAfter(d.pre, BLOCK_EQ)); d.g.nWires -= 2; d.output(x, HI, d.post); expect(d, GRAPH_ERR_OPEN_INPUT, x, "outputs: a crossover without an input"); }
    { Base d; d.plainSub(); const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER); d.output(x, 3, d.post); expect(d, GRAPH_ERR_WIRE, x, "outputs: a fourth one"); }
    for (uint8_t t : TYPES) if (t != BLOCK_CROSSOVER) { Base d; d.plainSub(); const uint8_t e = d.moreAfter(d.pre, t); d.output(e, 1, d.post); if (build(d.g).err != GRAPH_ERR_WIRE) check(false, "outputs: a second one of another effect"); }
    { Base d; d.plainSub(); const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER), e = d.more(BLOCK_EQ), m = d.add(GRAPH_KIND_MIXER); d.output(x, LO, e); d.output(x, HI, m, 1); d.wire(e, m, 0); d.wire(m, d.post); d.g.wire[d.g.nWires - 5].src = e; expect(d, GRAPH_ERR_LOOP, 0xFF, "outputs: a loop through one of them"); }
    // One behind the other: the order of the list means nothing
    for (bool turned : { false, true }) { Base d; d.plainSub(); const uint8_t a = d.moreAfter(d.pre, BLOCK_CROSSOVER), b = d.more(BLOCK_CROSSOVER), m = d.add(GRAPH_KIND_MIXER);
      d.output(a, MI, b); for (int o = 0; o < 3; o++) d.output(b, (uint8_t)o, m, (uint8_t)o); d.output(a, LO, m, 3); d.wire(m, d.post); if (turned) for (int i = 0; i < d.g.nNodes / 2; i++) std::swap(d.g.node[i], d.g.node[d.g.nNodes - 1 - i]);
      check(runsLikeDrawn(d.g, 5) && countSteps(GRAPH_OP_MODULE, a) == 2 && countSteps(GRAPH_OP_MODULE, b) == 3, turned ? "outputs: a crossover behind another one, turned round" : "outputs: a crossover behind another one"); }
    // Each output that is used counts as an effect: there is a limit of what one pass can have
    for (int n : { 8, 20 }) {
        Base d; d.plainSub(); uint8_t at = d.pre;
        for (int i = 0; i < n && d.g.nNodes + 2 < GRAPH_MAX_NODES && d.g.nWires + 5 < GRAPH_MAX_WIRES; i++) { const uint8_t x = d.moreAfter(at, BLOCK_CROSSOVER), m = d.add(GRAPH_KIND_MIXER); for (int o = 0; o < 3; o++) d.output(x, (uint8_t)o, m, (uint8_t)o); at = m; }
        d.wire(at, d.post); const GraphError e = build(d.g).err;
        check(n == 8 ? e == GRAPH_OK || e == GRAPH_ERR_STEPS : e == GRAPH_ERR_LIMIT, n == 8 ? "outputs: eight crossovers with three ways in a row" : "outputs: more than one pass can have are refused"); }
    // Stored in the wire, next to the input of a mixer
    { Base d; d.plainSub(); const uint8_t x = d.moreAfter(d.pre, BLOCK_CROSSOVER), m = d.add(GRAPH_KIND_MIXER); d.output(x, MI, m, 3); d.output(x, HI, m, 1); d.g.wire[d.g.nWires - 1].flags = GRAPH_WIRE_INVERT | GRAPH_WIRE_EARLY; d.wire(m, d.post);
      static uint8_t b[GRAPH_BLOB_MAX]; DspGraph back{}; const size_t n = graphPack(d.g, b); const uint8_t* w = b + 8 + 5 * d.g.nNodes + 5 * (d.g.nWires - 3);
      check(b[0] == 2 && (b[3] & GRAPH_FLAG_OUTPUTS) && w[2] == (3 | 1 << 3) && w[7] == (1 | 2 << 3 | 0x80 | 0x20) && graphUnpack(b, n, back) && sameGraph(d.g, back), "outputs: bits 3 and 4 of the pin in the blob"); }
    // The crossover of older firmware, one side of it per block, is a type of its own, see newCrossovers()
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x20, BLOCK_OLD_CROSSOVER); expect(d, GRAPH_ERR_MODULE, 0x20, "outputs: the type of the old crossover is not used again"); }
}

// ── Delay compensation ──────────────────────────────────────────────────────
// What each block adds, by its ID; only effects that can have a lookahead have one
static int ownDelay(const DspGraph& g, uint8_t id, const std::vector<int>& d) {
    const uint8_t k = graphFindNode(g, id)->kind;
    return k == BLOCK_COMPANDER || k == BLOCK_DYNAMIC_BASS || k == BLOCK_DYNAMIC_EQ || k == BLOCK_ISF || k == BLOCK_DRC || k == BLOCK_LIMITER || k == BLOCK_BASS_ENHANCER ? d[id] : 0;
}
// When the sound arrives behind a node: at a mixer with the latest of its inputs
static int arrival(const DspGraph& g, uint8_t id, const std::vector<int>& d) {
    int t = 0;
    for (int w = 0; w < g.nWires; w++) if (g.wire[w].dst == id) t = std::max(t, arrival(g, g.wire[w].src, d));
    return t + ownDelay(g, id, d);
}
static bool plan(const DspGraph& g, const std::vector<int>& d, GraphDelays& out) {
    uint16_t lat[GRAPH_MAX_STEPS] = {};
    for (int i = 0; i < prog.nSteps; i++) if (prog.step[i].op == GRAPH_OP_MODULE) lat[i] = (uint16_t)ownDelay(g, prog.step[i].block, d);
    graphPlanDelays(prog, lat, out);
    return true;
}
// Every input of every mixer has to wait for the latest one, and the line has to be long enough for that
static bool aligned(const DspGraph& g, const std::vector<int>& d, int most) {
    GraphDelays is; plan(g, d, is);
    uint8_t out = 0, sout = 0; for (int i = 0; i < g.nNodes; i++) { if (g.node[i].kind == GRAPH_KIND_OUT) out = g.node[i].id; if (g.node[i].kind == GRAPH_KIND_OUT_SUB) sout = g.node[i].id; }
    for (int i = 0; i < prog.nSteps; i++) {
        const GraphStep& s = prog.step[i];
        if (s.op != GRAPH_OP_GAIN && s.op != GRAPH_OP_ADD) continue;
        int from = -1; for (int w = 0; w < g.nWires; w++) if (g.wire[w].dst == s.block && g.wire[w].pin == s.pin) from = g.wire[w].src;
        if (from < 0) return false;
        const int want = arrival(g, s.block, d) - arrival(g, (uint8_t)from, d), have = s.late ? is.line[s.line] : 0;
        if (want != have || want > s.late * most) return false;
    }
    return is.sub == arrival(g, out, d) - arrival(g, sout, d);
}
// ── The second input ────────────────────────────────────────────────────────
static void testAux() {
    auto plain = [](Base& d) { d.wire(d.pre, d.post); d.plainSub(); };
    auto mixer = [](Draw& d, uint8_t a, uint8_t b) { const uint8_t m = d.after(a, GRAPH_KIND_MIXER); d.wire(b, m, 1); return m; };
    auto steps = [](uint8_t op) { int n = 0; for (int i = 0; i < prog.nSteps; i++) n += prog.step[i].op == op; return n; };
    auto fromAux = [](uint8_t op) { for (int i = 0; i < prog.nSteps; i++) if (prog.step[i].op == op && prog.step[i].src == GRAPH_AUX_BUFFER) return true; return false; };
    auto runs = [](const Draw& d, const char* name, int buffers = 4, bool monoSub = false) {         // compiles, and every split gives what the drawing says
        const GraphResult q = build(d.g, buffers, true, monoSub);
        if (q.err != GRAPH_OK) { printf("      got error %d at node %d\n", q.err, q.node); check(false, name); return; }
        const Result on = evaluate(d.g, true), off = evaluate(d.g, false); bool same = true;
        for (size_t k = 2; k <= prog.nMain; k++) for (size_t j = 0; j <= prog.nSub; j++) {
            size_t kk = k, jj = j; graphClampCut(prog, kk, jj); if (kk != k || jj != j) continue;
            const Result a = execute(prog, true, k, j), b = execute(prog, false, k, j);
            same = same && a.main == on.main && a.sub == on.sub && b.main == off.main;
        }
        check(same, name);
    };

    { Base d; plain(d); build(d.g); const GraphProgram without = prog; d.add(GRAPH_KIND_IN_AUX);
      expect(d, GRAPH_OK, 0xFF, "aux: may be there without a wire"); check(!memcmp(&without, &prog, sizeof(prog)), "aux: and changes nothing then"); }
    { Base d; plain(d); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); const GraphResult q = compileGraph(d.g, GraphLimits{ 4, true, false, GRAPH_MAX_LINES }, prog);
      check(q.err == GRAPH_ERR_MODULE && q.node == x, "aux: refused by a firmware without a second input"); }
    { Base d; plain(d); d.add(GRAPH_KIND_IN_AUX); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); expect(d, GRAPH_ERR_PORT, x, "aux: two of them"); }
    { Base d; plain(d); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); d.wire(d.pre, x); expect(d, GRAPH_ERR_WIRE, x, "aux: wire into it"); }

    // In front of MM Param Gain: volume and all effects hold for both
    { WithAux d; plain(d); runs(d, "aux: mixed with IN before the menu volume");
      check(prog.nBuffers == 2 && prog.nLines == 0 && steps(GRAPH_OP_COPY) == 0 && prog.step[0].op == GRAPH_OP_GAIN && prog.step[1].op == GRAPH_OP_ADD && prog.step[1].src == GRAPH_AUX_BUFFER, "aux: that takes two steps, no copy and no buffer more"); }
    { WithAux d; plain(d); d.g.wire[0].flags |= GRAPH_WIRE_OFF; runs(d, "aux: with IN switched off"); }
    { WithAux d; plain(d); for (int i = 0; i < d.g.nWires; i++) if (d.g.wire[i].dst == d.mix) d.g.wire[i].pin ^= 1; for (int i = d.g.nNodes / 2; i-- > 0;) std::swap(d.g.node[i], d.g.node[d.g.nNodes - 1 - i]);
      runs(d, "aux: the order of inputs and blocks does not matter"); }
    { WithAux d; plain(d); const uint8_t e = d.between(d.aux, d.mix, BLOCK_EQ); for (int i = 0; i < d.g.nWires; i++) { if (d.g.wire[i].dst == e) d.g.wire[i].pin = 0; if (d.g.wire[i].src == e) d.g.wire[i].pin = 1; }
      runs(d, "aux: an EQ of its own before the mixer"); }
    { WithAux d; plain(d); d.wire(d.in, d.mix, 2); expect(d, GRAPH_ERR_LOCKED, d.in, "aux: IN twice in the first mixer"); }
    { WithAux d; plain(d); const uint8_t x = d.add(GRAPH_KIND_MIXER); d.wire(d.mix, x); d.wire(d.pre, x, 1); for (int i = 0; i < d.g.nWires; i++) if (d.g.wire[i].dst == d.post) d.g.wire[i].src = x;
      expect(d, GRAPH_ERR_LOCKED, d.mix, "aux: the first mixer feeds something else, too"); }
    { WithAux d; plain(d); d.between(d.mix, d.mm, BLOCK_EQ); expect(d, GRAPH_ERR_LOCKED, d.in, "aux: an effect between the first mixer and the menu volume"); }
    { Base d; plain(d); d.between(d.in, d.mm, BLOCK_EQ); expect(d, GRAPH_ERR_LOCKED, d.in, "aux: an effect right behind IN is still refused"); }
    { Base d; plain(d); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); for (int i = 0; i < d.g.nWires; i++) if (d.g.wire[i].dst == d.mm) d.g.wire[i].src = x; expect(d, GRAPH_ERR_LOCKED, d.in, "aux: in the place of IN"); }

    // Behind the first blocks
    { Base d; d.plainSub(); const uint8_t c = d.after(d.pre, MODULE_ID_COMPANDER), m = mixer(d, c, d.add(GRAPH_KIND_IN_AUX)); d.wire(d.after(m, MODULE_ID_DRC), d.post);
      runs(d, "aux: joins in the middle of the main path", 2); check(prog.nLines == 1 && fromAux(GRAPH_OP_ADD), "aux: waits there for the lookahead before it"); }
    { Base d; const uint8_t x = d.add(GRAPH_KIND_IN_AUX), y = d.after(x, MODULE_ID_EXCITER); d.wire(mixer(d, d.pre, y), d.post); d.wire(mixer(d, d.pre, x), d.sgain); runs(d, "aux: goes two ways, to the mains through an effect and to the sub"); }

    // The sub from the second input
    for (int mono = 0; mono < 2; mono++) {
        Base d; d.wire(d.pre, d.post); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); d.wire(d.after(mono ? d.after(x, GRAPH_KIND_MONO) : x, MODULE_ID_SUB_EQ), d.sgain);
        runs(d, mono ? "aux: the sub only from it, mono" : "aux: the sub only from it, stereo");
        int aligned = 0; for (int i = 0; i < prog.nSteps; i++) aligned += prog.step[i].align; check(aligned == 1, "aux: and delayed at one place");
    }
    { Base d; d.wire(d.pre, d.post); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); d.wire(d.after(x, MODULE_ID_SUB_EQ), d.sgain); check(build(d.g, 4, true, true).err == GRAPH_OK && steps(GRAPH_OP_MONO) == 1, "aux: the sub only from it, one channel at the output"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(mixer(d, d.pre, d.add(GRAPH_KIND_IN_AUX)), MODULE_ID_SUB_EQ), d.sgain); runs(d, "aux: the sub from both");
      int n = 0, at = -1; for (int i = 0; i < prog.nSteps; i++) if (prog.step[i].align) { n++; at = i; }
      check(n == 1 && at > 0 && isMixOp(prog.step[at - 1].op), "aux: delayed behind the mixer"); }

    // Which inputs can be heard
    { Base d; plain(d); check(graphInputs(d.g) == GRAPH_INPUT_MAIN, "heard: IN"); const uint8_t x = d.add(GRAPH_KIND_IN_AUX); check(graphInputs(d.g) == GRAPH_INPUT_MAIN, "heard: AUX IN without a wire is not");
      d.after(x, MODULE_ID_DRC); check(graphInputs(d.g) == GRAPH_INPUT_MAIN, "heard: nor where it leads to no output"); }
    { WithAux d; plain(d); check(graphInputs(d.g) == (GRAPH_INPUT_MAIN | GRAPH_INPUT_AUX), "heard: both");
      auto off = [&](uint8_t src, bool on) { for (int i = 0; i < d.g.nWires; i++) if (d.g.wire[i].src == src) d.g.wire[i].flags = on ? 0 : GRAPH_WIRE_OFF; };
      off(d.aux, false); const uint8_t a = graphInputs(d.g); off(d.aux, true); off(d.in, false); check(a == GRAPH_INPUT_MAIN && graphInputs(d.g) == GRAPH_INPUT_AUX, "heard: not through an input that is off"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(d.add(GRAPH_KIND_IN_AUX), GRAPH_KIND_MONO), d.sgain); check(graphInputs(d.g) == (GRAPH_INPUT_MAIN | GRAPH_INPUT_AUX), "heard: at the sub output"); }
}

static void testDelays() {
    std::vector<int> d(256, 0);
    { Base a; a.plainSub(); const uint8_t m = a.add(GRAPH_KIND_MIXER); a.wire(a.pre, m, 0); a.wire(a.after(a.pre, MODULE_ID_COMPANDER), m, 1); a.wire(m, a.post);
      bool ok = build(a.g).err == GRAPH_OK && prog.nLines == 1; d[MODULE_ID_COMPANDER] = 480;
      check(ok && aligned(a.g, d, 960), "delays: the dry branch waits for the lookahead, one line"); }
    { Base a; a.plainSub(); const uint8_t c = a.after(a.pre, MODULE_ID_DRC), m = a.add(GRAPH_KIND_MIXER); a.wire(c, m, 0); a.wire(a.after(c, MODULE_ID_LEFTRIGHT_EQ), m, 1); a.wire(m, a.post);
      d[MODULE_ID_DRC] = 960; check(build(a.g).err == GRAPH_OK && prog.nLines == 0 && aligned(a.g, d, 960), "delays: no line where no branch can be late"); }
    { Base a; a.plainSub(); const uint8_t m = a.add(GRAPH_KIND_MIXER), n = a.add(GRAPH_KIND_MIXER), o = a.add(GRAPH_KIND_MIXER);
      for (int i = 0; i < 4; i++) { a.wire(a.moreAfter(a.pre, BLOCK_DRC), m, (uint8_t)i); a.wire(a.moreAfter(a.pre, BLOCK_DRC), n, (uint8_t)i); }
      a.wire(m, o, 0); a.wire(n, o, 1); a.wire(a.moreAfter(a.pre, BLOCK_EQ), o, 2); a.wire(o, a.post);
      expect(a, GRAPH_ERR_BUFFERS, 0xFF, "delays: more lines than there are are refused"); }
    { Base a; a.wire(a.pre, a.post); a.plainSub(); const uint8_t l = a.between(a.post, a.out, BLOCK_LIMITER); d[MODULE_ID_COMPANDER] = d[MODULE_ID_DRC] = 0; d[l] = 198;
      GraphDelays is; check(build(a.g).err == GRAPH_OK && plan(a.g, d, is) && is.sub == 198 && is.total == 198, "delays: the sub waits for the limiter behind Post Gain"); d[l] = 0; }
    { Base a; a.plainSub(); const uint8_t m = a.add(GRAPH_KIND_MIXER); a.wire(a.pre, m, 0); a.wire(a.moreAfter(a.moreAfter(a.moreAfter(a.pre, BLOCK_DELAY), BLOCK_CROSSOVER), BLOCK_LOUDNESS), m, 1); a.wire(m, a.post);
      check(build(a.g).err == GRAPH_OK && prog.nLines == 0, "delays: a Delay, a Crossover or a Loudness in a branch is no reason for the other one to wait"); }
    int seen = 0, wrong = 0, lines = 0;
    for (int n = 0; n < 5000; n++) {
        const DspGraph g = randomGraph();
        if (build(g).err != GRAPH_OK) continue;
        seen++; lines += prog.nLines;
        for (int k = 0; k < 4; k++) { for (int& x : d) x = k == 0 || rnd(3) == 0 ? 0 : k == 1 ? 960 : 1 + rnd(960); wrong += !aligned(g, d, 960); }
    }
    printf("      %d graphs, %d delay lines\n", seen, lines);
    check(seen > 2000 && lines > 1000 && !wrong, "delays: random graphs, every mixer input waits for the latest one");
}

int main() {
    testBlob();
    testNames(); testCourses();
    testOldBlob();
    testMonoSub();
    testOldVirtualBass();
    testChains();

    // ── The factory graph (sub after Pre Gain) and the one of older presets (sub after Pre EQ) ──
    DspGraph g{};
    GraphResult r;
    for (size_t t = 2; t <= 3; t++) {
        graphFromChains(MAIN, sizeof(MAIN), SUB, sizeof(SUB), t, g);
        r = build(g, 2);
        bool same = r.err == GRAPH_OK && prog.nMain == sizeof(MAIN) && prog.nSub == sizeof(SUB);
        for (size_t i = 0; same && i < sizeof(MAIN); i++) same = prog.step[prog.laneMain[i]].block == MAIN[i];
        for (size_t i = 0; same && i < sizeof(SUB); i++) same = prog.step[prog.laneSub[i]].block == SUB[i];
        check(same, "factory chains keep their order in two buffers");
        check(r.err == GRAPH_OK && prog.nSteps == sizeof(MAIN) + sizeof(SUB) + 1 && prog.step[t].op == GRAPH_OP_MONO && prog.step[t].align,
              "factory graph has no copies, only the aligned mono tap");
        check(r.err == GRAPH_OK && prog.cutMain[t] == (2u << t) - 1 && prog.subNeeds[6] == t && prog.mainBuf == 0, "the tap is on core 0 with the block before it, all sub modules may join it");
        size_t k = 0, j = 6; graphClampCut(prog, k, j); check(r.err == GRAPH_OK && k == 2 && j == (t == 2 ? 6 : 0), "smallest split is two main modules");
        k = 99; j = 99; graphClampCut(prog, k, j); check(r.err == GRAPH_OK && k == sizeof(MAIN) && j == sizeof(SUB), "split is limited to the lanes");
    }
    graphFromChains(MAIN, sizeof(MAIN), nullptr, 0, 3, g);
    r = build(g, 1, false);
    check(r.err == GRAPH_OK && prog.nSteps == sizeof(MAIN) && prog.nBuffers == 1, "without a sub output one buffer is enough");

    // ── Rules ──
    { Base d; d.wire(d.pre, d.post); d.plainSub(); expect(d, GRAPH_OK, 0xFF, "smallest graph"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t x = d.add(MODULE_ID_DRC); d.after(x, MODULE_ID_EXCITER);
      expect(d, GRAPH_OK, 0xFF, "blocks that reach no output are ignored"); check(prog.nMain == 3, "ignored blocks are not run"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.g.nNodes = GRAPH_MAX_NODES + 1; expect(d, GRAPH_ERR_LIMIT, 0xFF, "too many nodes"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.g.nWires = GRAPH_MAX_WIRES + 1; expect(d, GRAPH_ERR_LIMIT, 0xFF, "too many wires"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t x = d.add(0x99); expect(d, GRAPH_ERR_NODE, x, "unknown block"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.add(MODULE_ID_DRC); d.add(MODULE_ID_DRC); expect(d, GRAPH_ERR_NODE, MODULE_ID_DRC, "block ID used twice"); }
    { Base d; d.plainSub(); uint8_t at = d.pre; for (int i = 0; i < 12; i++) at = d.moreAfter(at, BLOCK_EQ); d.wire(at, d.post); expect(d, GRAPH_OK, 0xFF, "twelve added EQs in a row"); check(prog.nMain == 15, "and all of them run"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(MODULE_ID_DRC, BLOCK_EQ); expect(d, GRAPH_ERR_MODULE, MODULE_ID_DRC, "built-in ID with another type"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x16, BLOCK_EQ); expect(d, GRAPH_ERR_MODULE, 0x16, "reserved ID"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0, BLOCK_EQ); expect(d, GRAPH_ERR_MODULE, 0, "ID 0"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x20, BLOCK_TYPES); expect(d, GRAPH_ERR_MODULE, 0x20, "type this firmware does not know"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x20, 0); expect(d, GRAPH_ERR_MODULE, 0x20, "type 0"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x20, GRAPH_KIND_MONO); expect(d, GRAPH_ERR_NODE, 0x20, "Mono with the ID of an effect"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.put(0x90, BLOCK_EQ); expect(d, GRAPH_ERR_NODE, 0x90, "effect with the ID of a port"); }
    for (int extra = 0; extra < 2; extra++) {           // MM Param Gain, Pre EQ, Post Gain, Sub Gain and 36 more
        Base d; d.plainSub(); uint8_t at = d.pre; for (int i = 0; i < GRAPH_MAX_MODULES - 4 + extra; i++) at = d.moreAfter(at, BLOCK_VOLUME); d.wire(at, d.post);
        expect(d, extra ? GRAPH_ERR_LIMIT : GRAPH_OK, 0xFF, extra ? "one effect too many" : "as many effects as fit"); }
    { Draw d; const uint8_t p = d.after(d.after(d.add(GRAPH_KIND_IN), MODULE_ID_MMPARAM_GAIN), MODULE_ID_PRE_EQ); d.after(d.after(p, MODULE_ID_POST_GAIN), GRAPH_KIND_OUT); const uint8_t o = d.after(p, GRAPH_KIND_OUT_SUB);
      expect(d, GRAPH_ERR_PORT, o, "sub output on a firmware without one", 4, false); }
    { Draw d; const uint8_t p = d.after(d.after(d.add(GRAPH_KIND_IN), MODULE_ID_MMPARAM_GAIN), MODULE_ID_PRE_EQ); d.after(d.after(d.after(p, MODULE_ID_SUB_EQ), MODULE_ID_POST_GAIN), GRAPH_KIND_OUT);
      expect(d, GRAPH_ERR_MODULE, MODULE_ID_SUB_EQ, "sub block on a firmware without a sub output", 4, false); }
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
      expect(d, GRAPH_ERR_LOCKED, o, "OUT not fed by Post Gain", 4, false); }
    // Limiters, and nothing else, may stand between the last gain and its output
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t a = d.between(d.post, d.out, BLOCK_LIMITER), b = d.between(d.sgain, d.sout, BLOCK_LIMITER);
      expect(d, GRAPH_OK, 0xFF, "a limiter behind Post Gain and one behind Sub Gain");
      check(prog.nMain == 4 && prog.step[prog.laneMain[3]].block == a && prog.nSub == 2 && prog.step[prog.laneSub[1]].block == b, "they are the last to run"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.between(d.between(d.post, d.out, BLOCK_LIMITER), d.out, BLOCK_LIMITER); expect(d, GRAPH_OK, 0xFF, "two limiters behind Post Gain"); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.between(d.pre, d.post, BLOCK_LIMITER); expect(d, GRAPH_OK, 0xFF, "a limiter in front of Post Gain"); }
    for (uint8_t t : TYPES) if (t != BLOCK_LIMITER) { Base d; d.wire(d.pre, d.post); d.plainSub(); d.between(d.post, d.out, t); if (build(d.g).err != GRAPH_ERR_LOCKED) { check(false, "another effect behind Post Gain"); } }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); d.between(d.between(d.post, d.out, BLOCK_EQ), d.out, BLOCK_LIMITER); expect(d, GRAPH_ERR_LOCKED, d.out, "an EQ between Post Gain and the limiter"); }
    { Base d; d.wire(d.pre, d.post); d.wire(d.after(d.between(d.post, d.out, BLOCK_LIMITER), GRAPH_KIND_MONO), d.sgain); expect(d, GRAPH_ERR_LOCKED, 0x20, "sub taken behind the limiter"); }
    { Base d; d.wire(d.pre, d.post); d.between(d.post, d.out, BLOCK_LIMITER); d.wire(d.after(d.post, GRAPH_KIND_MONO), d.sgain); expect(d, GRAPH_ERR_LOCKED, d.post, "sub taken between Post Gain and the limiter"); }
    { Draw d; const uint8_t p = d.after(d.after(d.add(GRAPH_KIND_IN), MODULE_ID_MMPARAM_GAIN), MODULE_ID_PRE_EQ); const uint8_t o = d.after(d.moreAfter(p, BLOCK_LIMITER), GRAPH_KIND_OUT);
      expect(d, GRAPH_ERR_LOCKED, o, "a limiter in the place of Post Gain", 4, false); }
    { Base d; d.wire(d.pre, d.post); const uint8_t e = d.after(d.pre, MODULE_ID_SUB_EQ), m = d.after(e, GRAPH_KIND_MONO), x = d.add(GRAPH_KIND_MIXER);
      d.wire(m, x, 0); d.wire(d.after(m, GRAPH_KIND_MONO), x, 1); d.wire(x, d.sgain); expect(d, GRAPH_OK, 0xFF, "a stereo block may come before the Mono");
      int aligned = 0, monos = 0; bool first = false;
      for (int i = 0; i < prog.nSteps; i++) if (prog.step[i].op == GRAPH_OP_MONO) { if (prog.step[i].align) { aligned++; first = monos == 0; } monos++; }
      check(monos == 2 && aligned == 1 && first, "the delay sits on the first common Mono"); }

    // A sub path without a Mono block is stereo. It is still delayed at one place: where it leaves the main path.
    // With one channel at the output it is made mono there, as if the drawing had a Mono block.
    auto runsAs = [&](const DspGraph& g, const DspGraph& want, bool monoSub, const char* name) {
        const bool ok = build(g, 4, true, monoSub).err == GRAPH_OK; const GraphProgram a = prog; int aligned = 0, monos = 0;
        for (int i = 0; ok && i < a.nSteps; i++) { aligned += a.step[i].align; monos += a.step[i].op == GRAPH_OP_MONO; }
        bool same = ok && aligned == 1 && monos == (int)std::count_if(want.node, want.node + want.nNodes, [](const GraphNode& n) { return n.kind == GRAPH_KIND_MONO; });
        const Result r = evaluate(want, true);
        for (size_t k = 2; same && k <= a.nMain; k++) for (size_t j = 0; same && j <= a.nSub; j++) {
            size_t kk = k, jj = j; graphClampCut(a, kk, jj); if (kk != k || jj != j) continue;
            const Result got = execute(a, true, k, j); same = got.main == r.main && got.sub == r.sub; }
        char text[120]; snprintf(text, sizeof(text), "%s: %s", name, monoSub ? "one channel" : "stereo"); check(same, text);
    };
    // The delay of the sub: one, on what comes out of a mixer
    auto delayedAfterMixer = [&] { int n = 0, at = -1; for (int i = 0; i < prog.nSteps; i++) if (prog.step[i].align) { n++; at = i; }
        return n == 1 && at > 0 && prog.step[at - 1].op == GRAPH_OP_ADD && prog.step[at - 1].dst == prog.step[at].src; };
    auto twin = [&](const DspGraph& without, const DspGraph& with, const char* name) { runsAs(without, without, false, name); runsAs(without, with, true, name); };
    { Base d; d.wire(d.pre, d.post); d.wire(d.pre, d.sgain); expect(d, GRAPH_OK, 0xFF, "the sub straight from the main path fits into two buffers", 2); }
    { Base a, b; for (Base* d : { &a, &b }) { const uint8_t c = d->after(d->pre, MODULE_ID_COMPANDER); d->wire(d->after(c, MODULE_ID_DRC), d->post);
        d->wire(d->after(d == &b ? d->after(c, GRAPH_KIND_MONO) : c, MODULE_ID_SUB_EQ), d->sgain); } twin(a.g, b.g, "sub straight after a main effect, without Mono"); }
    { Base a, b; for (Base* d : { &a, &b }) { const uint8_t e = d->after(d->after(d->pre, GRAPH_KIND_MONO), MODULE_ID_SUB_EQ); d->wire(d->after(e, MODULE_ID_DRC), d->post);
        d->wire(d == &b ? d->after(e, GRAPH_KIND_MONO) : e, d->sgain); } twin(a.g, b.g, "main straight after a sub effect"); }
    { Base a, b; for (Base* d : { &a, &b }) { const uint8_t c = d->after(d->pre, MODULE_ID_COMPANDER), m = d->add(GRAPH_KIND_MIXER); d->wire(c, d->post); const uint8_t s = d == &b ? d->after(c, GRAPH_KIND_MONO) : c;
        d->wire(d->after(s, MODULE_ID_SUB_EQ), m, 0); d->wire(d->after(s, MODULE_ID_SUB_DRC), m, 1); d->wire(m, d->sgain); } twin(a.g, b.g, "two sub branches from one main effect"); }
    { Base d; d.wire(d.pre, d.post); const uint8_t m = d.add(GRAPH_KIND_MIXER); d.wire(d.pre, m, 0); d.wire(d.mm, m, 1); d.wire(m, d.sgain); expect(d, GRAPH_ERR_LOCKED, d.mm, "sub taken before Pre EQ"); }
    { Base d; const uint8_t c = d.after(d.pre, MODULE_ID_COMPANDER), m = d.add(GRAPH_KIND_MIXER); d.wire(c, d.post); d.wire(d.pre, m, 0); d.wire(c, m, 1); d.wire(m, d.sgain);
      expect(d, GRAPH_OK, 0xFF, "sub from two places of the main path: delayed behind the mixer"); check(delayedAfterMixer(), "and at one place only"); runsAs(d.g, d.g, false, "sub from two places"); }
    { Base d; const uint8_t c = d.after(d.pre, MODULE_ID_COMPANDER), m = d.add(GRAPH_KIND_MIXER); d.wire(c, d.post); d.wire(d.after(d.pre, GRAPH_KIND_MONO), m, 0); d.wire(d.after(c, GRAPH_KIND_MONO), m, 1); d.wire(m, d.sgain);
      expect(d, GRAPH_OK, 0xFF, "two Mono blocks at different places of the main path"); check(delayedAfterMixer(), "delayed where they come together"); runsAs(d.g, d.g, false, "two Mono blocks"); }
    { Base d; d.plainSub(); const uint8_t m = d.add(GRAPH_KIND_MIXER); d.wire(d.after(d.pre, MODULE_ID_COMPANDER), m, 0); d.wire(d.after(d.pre, MODULE_ID_DRC), m, 1); d.wire(m, d.post);
      expect(d, GRAPH_ERR_BUFFERS, 0xFF, "parallel branches with two buffers", 2); expect(d, GRAPH_OK, 0xFF, "the same with three", 3); }
    // Branches are added up as they are finished: four take no more buffers than three
    { Base d; d.plainSub(); const uint8_t s = d.after(d.pre, MODULE_ID_PRE_GAIN), m = d.add(GRAPH_KIND_MIXER);
      for (int i = 0; i < 4; i++) d.wire(d.moreAfter(d.moreAfter(s, BLOCK_EQ), BLOCK_DRC), m, (uint8_t)i); d.wire(m, d.post);
      expect(d, GRAPH_OK, 0xFF, "four branches and a sub in four buffers", 4); }
    { Base d; d.wire(d.pre, d.post); d.plainSub(); const uint8_t m = d.add(GRAPH_KIND_MIXER);
      const GraphResult q = compileGraph(d.g, GraphLimits{ 2, true, false, 0 }, prog); check(q.err == GRAPH_ERR_BUFFERS && q.node == m, "a firmware without delay lines has no mixers"); }
    { Base d; d.plainSub(); const uint8_t m = d.add(GRAPH_KIND_MIXER); d.wire(d.pre, m, 0, false, -6.0f); d.wire(d.after(d.pre, MODULE_ID_DRC), m, 1, true, 3.5f); d.wire(m, d.post);
      const bool ok = build(d.g).err == GRAPH_OK; float a = 0, b = 0;
      for (int i = 0; ok && i < prog.nSteps; i++) { if (prog.step[i].op == GRAPH_OP_GAIN) a = prog.step[i].gain; if (prog.step[i].op == GRAPH_OP_ADD) b = prog.step[i].gain; }
      if (a < 0) std::swap(a, b);
      check(ok && fabsf(a - 0.501187f) < 1e-5f && fabsf(b + 1.496236f) < 1e-5f, "mixer gains in dB, polarity"); }
    { const GraphWire off = { 1, 2, 0, GRAPH_WIRE_OFF, 256 }, loud = { 1, 2, 0, 0, 32767 }, one = { 1, 2, 0, 0, 0 };
      check(graphWireGain(off) == 0.0f && fabsf(graphWireGain(loud) - 15.8489f) < 1e-3f && graphWireGain(one) == 1.0f, "mixer input: off, at most +24 dB, 0 dB is exactly 1"); }
    testAux();
    testOutputs();
    testDelays();

    // ── Random graphs ──
    int compiled = 0, refused = 0, other = 0, wrong = 0, cuts = 0, copies = 0, mixes = 0;
    for (int n = 0; n < 20000; n++) {
        const DspGraph rg = randomGraph();
        const GraphResult q = build(rg, 4);
        if (q.err != GRAPH_OK) { if (q.err == GRAPH_ERR_BUFFERS || q.err == GRAPH_ERR_STEPS || q.err == GRAPH_ERR_LIMIT) refused++; else { if (!other++) printf("      first unexpected error %d at node %d\n", q.err, q.node); } continue; }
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

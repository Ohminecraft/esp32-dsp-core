/** @file dsp_graph.cpp — see dsp_graph.h */
#include "dsp_graph.h"
#include <math.h>
#include <string.h>
#include <esp_attr.h>

static const uint8_t NONE = 0xFF;

static inline uint64_t bit(size_t i) { return (uint64_t)1 << i; }
static inline bool isModule(uint8_t kind) { return kind < 0x80; }

static uint8_t pinsOf(uint8_t kind) {
    return kind == GRAPH_KIND_IN ? 0 : (kind == GRAPH_KIND_MIXER ? GRAPH_MAX_PINS : 1);
}

namespace {

// Everything below works on node indices, not on the IDs of the drawing.
struct Compiler {
    const DspGraph&    g;
    const GraphLimits& lim;
    GraphProgram&      p;

    uint8_t in[GRAPH_MAX_NODES][GRAPH_MAX_PINS];      // wire on each input pin, or NONE
    uint8_t from[GRAPH_MAX_WIRES];                    // source node of each wire
    uint8_t to[GRAPH_MAX_WIRES];
    uint8_t need[GRAPH_MAX_NODES];                    // GRAPH_USE_*: outputs that depend on the node
    uint8_t order[GRAPH_MAX_NODES], nOrder = 0;
    uint8_t uses[GRAPH_MAX_NODES];                    // consumers that have not read the node's buffer yet
    uint8_t bufOf[GRAPH_MAX_NODES];
    uint8_t usedBufs = 0;                             // bit n = buffer n holds something that is still needed
    uint8_t out = NONE, outSub = NONE, input = NONE;  // the ports
    GraphResult res = { GRAPH_OK, NONE };

    Compiler(const DspGraph& graph, const GraphLimits& l, GraphProgram& prog) : g(graph), lim(l), p(prog) {}

    bool fail(GraphError e, uint8_t node = NONE) {
        res = { e, node == NONE ? NONE : g.node[node].id };
        return false;
    }
    uint8_t kind(uint8_t n) const { return g.node[n].kind; }
    uint8_t indexOf(uint8_t id) const {
        for (uint8_t i = 0; i < g.nNodes; i++) if (g.node[i].id == id) return i;
        return NONE;
    }

    bool readNodes() {
        if (g.nNodes > GRAPH_MAX_NODES || g.nWires > GRAPH_MAX_WIRES) return fail(GRAPH_ERR_LIMIT);
        uint32_t seen = 0;
        for (uint8_t i = 0; i < g.nNodes; i++) {
            if (indexOf(g.node[i].id) != i) return fail(GRAPH_ERR_NODE, i);
            const uint8_t k = kind(i);
            uint8_t* port = k == GRAPH_KIND_IN ? &input : (k == GRAPH_KIND_OUT ? &out : (k == GRAPH_KIND_OUT_SUB ? &outSub : nullptr));
            if (port) {
                if (*port != NONE || (k == GRAPH_KIND_OUT_SUB && !lim.sub)) return fail(GRAPH_ERR_PORT, i);
                *port = i;
            } else if (isModule(k)) {
                if (k >= 32 || !((lim.modules >> k) & 1u) || ((seen >> k) & 1u)) return fail(GRAPH_ERR_MODULE, i);
                seen |= 1u << k;
            } else if (k != GRAPH_KIND_MIXER && k != GRAPH_KIND_MONO) {
                return fail(GRAPH_ERR_NODE, i);
            }
        }
        if (input == NONE || out == NONE || (lim.sub && outSub == NONE)) return fail(GRAPH_ERR_PORT);
        return true;
    }

    bool readWires() {
        memset(in, NONE, sizeof(in));
        for (uint8_t w = 0; w < g.nWires; w++) {
            const uint8_t a = indexOf(g.wire[w].src), b = indexOf(g.wire[w].dst), pin = g.wire[w].pin;
            if (a == NONE || b == NONE) return fail(GRAPH_ERR_WIRE);
            if (kind(a) == GRAPH_KIND_OUT || kind(a) == GRAPH_KIND_OUT_SUB) return fail(GRAPH_ERR_WIRE, a);
            if (pin >= pinsOf(kind(b))) return fail(GRAPH_ERR_WIRE, b);
            if (in[b][pin] != NONE) return fail(GRAPH_ERR_PIN_USED, b);
            in[b][pin] = w;
            from[w] = a;
            to[w]   = b;
        }
        return true;
    }

    // Which outputs depend on each node; blocks that reach no output drop out here.
    bool findNeeded() {
        memset(need, 0, sizeof(need));
        need[out] = GRAPH_USE_MAIN;
        if (outSub != NONE) need[outSub] = GRAPH_USE_SUB;
        for (bool changed = true; changed;) {
            changed = false;
            for (uint8_t w = 0; w < g.nWires; w++) {
                const uint8_t add = need[to[w]] & ~need[from[w]];
                if (add) { need[from[w]] |= add; changed = true; }
            }
        }
        for (uint8_t i = 0; i < g.nNodes; i++) {
            if (!need[i]) continue;
            uint8_t wires = 0;
            for (uint8_t pin = 0; pin < pinsOf(kind(i)); pin++) wires += in[i][pin] != NONE;
            if (wires == 0 && i != input) return fail(GRAPH_ERR_OPEN_INPUT, i);
        }
        return true;
    }

    bool fedBy(uint8_t n, uint8_t src) const {
        for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++) if (in[n][pin] != NONE && from[in[n][pin]] == src) return true;
        return false;
    }

    // Topological order. Mono and mixers as early as possible (a tap before the block that overwrites its source, a
    // mixer frees buffers), then the main path before the sub path, then the block that follows the previous one.
    bool sort() {
        uint8_t waiting[GRAPH_MAX_NODES] = {0}, left = 0;
        for (uint8_t i = 0; i < g.nNodes; i++) left += need[i] != 0;
        for (uint8_t w = 0; w < g.nWires; w++) if (need[to[w]]) waiting[to[w]]++;
        bool done[GRAPH_MAX_NODES] = {false};
        uint8_t prev = NONE;
        while (left) {
            uint8_t best = NONE, bestRank = 0;
            for (uint8_t i = 0; i < g.nNodes; i++) {
                if (!need[i] || done[i] || waiting[i]) continue;
                const uint8_t rank = 1 + (isModule(kind(i)) ? 0 : 4) + ((need[i] & GRAPH_USE_MAIN) ? 2 : 0) +
                                     (prev != NONE && fedBy(i, prev) ? 1 : 0);
                if (rank > bestRank) { best = i; bestRank = rank; }
            }
            if (best == NONE) {                                  // only nodes that wait for each other are left
                for (uint8_t i = 0; i < g.nNodes; i++) if (need[i] && !done[i]) return fail(GRAPH_ERR_LOOP, i);
            }
            done[best] = true;
            order[nOrder++] = best;
            left--;
            for (uint8_t w = 0; w < g.nWires; w++) if (from[w] == best && need[to[w]]) waiting[to[w]]--;
            prev = best;
        }
        return true;
    }

    // The only block fed by node n is a `next`
    bool leadsOnlyTo(uint8_t n, uint8_t next) const {
        uint8_t count = 0;
        for (uint8_t w = 0; w < g.nWires; w++) {
            if (from[w] != n || !need[to[w]]) continue;
            if (kind(to[w]) != next) return false;
            count++;
        }
        return count == 1;
    }
    uint8_t source(uint8_t n) const { return from[in[n][0]]; }

    bool checkLocks() {
        if (!leadsOnlyTo(input, MODULE_ID_MMPARAM_GAIN)) return fail(GRAPH_ERR_LOCKED, input);
        for (uint8_t i = 0; i < g.nNodes; i++)
            if (need[i] && kind(i) == MODULE_ID_MMPARAM_GAIN && !leadsOnlyTo(i, MODULE_ID_PRE_EQ)) return fail(GRAPH_ERR_LOCKED, i);
        if (kind(source(out)) != MODULE_ID_POST_GAIN) return fail(GRAPH_ERR_LOCKED, out);
        if (!leadsOnlyTo(source(out), GRAPH_KIND_OUT)) return fail(GRAPH_ERR_LOCKED, source(out));
#ifdef MODULE_ID_SUB_GAIN
        if (outSub != NONE) {
            if (kind(source(outSub)) != MODULE_ID_SUB_GAIN) return fail(GRAPH_ERR_LOCKED, outSub);
            if (!leadsOnlyTo(source(outSub), GRAPH_KIND_OUT_SUB)) return fail(GRAPH_ERR_LOCKED, source(outSub));
        }
#endif
        return true;
    }

    // Is there a way from the main path to OUT_SUB that does not go through node `without`?
    bool subBypasses(uint8_t without) const {
        uint32_t todo = 1u << outSub, seen = 1u << without;
        while (todo) {
            uint8_t n = 0;
            while (!((todo >> n) & 1u)) n++;
            todo &= ~(1u << n);
            if (need[n] & GRAPH_USE_MAIN) return true;
            seen |= 1u << n;
            for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++)
                if (in[n][pin] != NONE) todo |= (1u << from[in[n][pin]]) & ~seen;
        }
        return false;
    }

    // The first Mono that everything on its way to OUT_SUB has to pass: the alignment delay sits there.
    bool findSubTap(uint8_t& tap) {
        tap = NONE;
        if (outSub == NONE) return true;
        for (uint8_t o = 0; o < nOrder; o++) {
            const uint8_t n = order[o];
            if (kind(n) == GRAPH_KIND_MONO && need[n] == GRAPH_USE_SUB && !subBypasses(n)) { tap = n; return true; }
        }
        return fail(GRAPH_ERR_SUB_MONO, outSub);
    }

    GraphStep* emit(uint8_t op, uint8_t dst, uint8_t src, uint8_t n) {
        if (p.nSteps >= GRAPH_MAX_STEPS) { fail(GRAPH_ERR_STEPS, n); return nullptr; }
        GraphStep& s = p.step[p.nSteps++];
        s.op = op; s.dst = dst; s.src = src; s.use = need[n]; s.gain = 1.0f;
        return &s;
    }
    uint8_t alloc(uint8_t n) {
        for (uint8_t b = 0; b < lim.buffers && b < 8; b++) {
            if ((usedBufs >> b) & 1u) continue;
            usedBufs |= (uint8_t)(1u << b);
            if (b + 1 > p.nBuffers) p.nBuffers = b + 1;
            return b;
        }
        fail(GRAPH_ERR_BUFFERS, n);
        return NONE;
    }
    void release(uint8_t src) {
        if (--uses[src] == 0) usedBufs &= (uint8_t)~(1u << bufOf[src]);
    }

    bool emitMixer(uint8_t n) {
        uint8_t first = NONE;                       // start from an input nobody else needs: no extra buffer
        for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++) {
            if (in[n][pin] == NONE) continue;
            if (first == NONE || (uses[from[in[n][first]]] > 1 && uses[from[in[n][pin]]] == 1)) first = pin;
        }
        for (uint8_t k = 0; k < GRAPH_MAX_PINS; k++) {
            const uint8_t pin = k == 0 ? first : (k <= first ? k - 1 : k);
            const uint8_t w = in[n][pin];
            if (w == NONE) continue;
            const uint8_t src  = from[w];
            const float   gain = (g.wire[w].invert ? -1.0f : 1.0f) * (g.wire[w].gainQ88 ? powf(10.0f, (float)g.wire[w].gainQ88 / (256.0f * 20.0f)) : 1.0f);
            const uint8_t sb = bufOf[src];
            if (pin == first) {
                const bool inPlace = uses[src] == 1;
                bufOf[n] = inPlace ? sb : alloc(n);
                if (bufOf[n] == NONE) return false;
                if (!inPlace || gain != 1.0f) {
                    GraphStep* s = emit(GRAPH_OP_GAIN, bufOf[n], sb, n);
                    if (!s) return false;
                    s->gain = gain;
                }
                if (inPlace) uses[src] = 0; else release(src);
            } else {
                GraphStep* s = emit(GRAPH_OP_ADD, bufOf[n], sb, n);
                if (!s) return false;
                s->gain = gain;
                release(src);
            }
        }
        return true;
    }

    bool emitSteps(uint8_t tap) {
        memset(uses, 0, sizeof(uses));
        for (uint8_t w = 0; w < g.nWires; w++) if (need[to[w]]) uses[from[w]]++;
        for (uint8_t o = 0; o < nOrder; o++) {
            const uint8_t n = order[o], k = kind(n);
            if (n == input) { bufOf[n] = alloc(n); if (bufOf[n] == NONE) return false; continue; }
            if (k == GRAPH_KIND_MIXER) { if (!emitMixer(n)) return false; continue; }
            const uint8_t src = source(n), sb = bufOf[src];
            if (k == GRAPH_KIND_OUT)     { p.mainBuf = sb; continue; }       // the buffer stays reserved
            if (k == GRAPH_KIND_OUT_SUB) { p.subBuf  = sb; continue; }
            // Module or mono: in place when nobody else reads the source any more
            const bool inPlace = uses[src] == 1;
            bufOf[n] = inPlace ? sb : alloc(n);
            if (bufOf[n] == NONE) return false;
            if (inPlace) uses[src] = 0; else release(src);
            if (k == GRAPH_KIND_MONO) {
                GraphStep* s = emit(GRAPH_OP_MONO, bufOf[n], sb, n);
                if (!s) return false;
                s->align = n == tap;
            } else {
                if (!inPlace && !emit(GRAPH_OP_COPY, bufOf[n], sb, n)) return false;
                GraphStep* s = emit(GRAPH_OP_MODULE, bufOf[n], bufOf[n], n);
                if (!s) return false;
                s->module = k;
            }
        }
        return true;
    }

    // Steps that must be finished before step j: those that touch the same buffer, unless both only read it.
    uint64_t before(uint8_t j) const {
        uint64_t m = 0;
        const GraphStep& b = p.step[j];
        for (uint8_t i = 0; i < j; i++) {
            const GraphStep& a = p.step[i];
            if (a.dst == b.dst || a.dst == b.src || a.src == b.dst) m |= bit(i);
        }
        return m;
    }

    void makeLanes() {
        uint64_t mainLane = 0;
        for (uint8_t i = 0; i < p.nSteps; i++) {
            p.allMask |= bit(i);
            if (p.step[i].use & GRAPH_USE_MAIN) p.mainMask |= bit(i);
        }
        mainLane = p.mainMask;
        for (uint8_t j = p.nSteps; j-- > 0;) if (mainLane & bit(j)) mainLane |= before(j);

        // Cut only in front of a module, so that taps and mixers stay with the block before them
        uint64_t upMain = 0, upSub = 0;
        for (uint8_t i = 0; i < p.nSteps; i++) {
            const bool     inMain = (mainLane & bit(i)) != 0;
            uint64_t&      up     = inMain ? upMain : upSub;
            if (p.step[i].op == GRAPH_OP_MODULE) {
                if (inMain) { p.cutMain[p.nMain] = up; p.laneMain[p.nMain++] = i; }
                else        { p.cutSub[p.nSub]   = up; p.laneSub[p.nSub++]   = i; }
            }
            up |= bit(i);
        }
        p.cutMain[p.nMain] = upMain;
        p.cutSub[p.nSub]   = upSub;
        p.cutMain[0] = p.cutSub[0] = 0;

        for (uint8_t j = 0; j <= p.nSub; j++) {
            uint64_t wants = 0;
            for (uint8_t i = 0; i < p.nSteps; i++) if (p.cutSub[j] & bit(i)) wants |= before(i);
            wants &= mainLane;
            uint8_t k = 0;
            while (k < p.nMain && (wants & ~p.cutMain[k])) k++;
            p.subNeeds[j] = k;
        }
    }

    bool run() {
        uint8_t tap;
        if (!(readNodes() && readWires() && findNeeded() && sort() && checkLocks() && findSubTap(tap) && emitSteps(tap))) return false;
        makeLanes();
        return true;
    }
};

} // namespace

GraphResult compileGraph(const DspGraph& g, const GraphLimits& lim, GraphProgram& p) {
    memset(&p, 0, sizeof(p));
    Compiler c(g, lim, p);
    c.run();
    return c.res;
}

void graphFromChains(const uint8_t* mainIds, size_t nMain, const uint8_t* subIds, size_t nSub, DspGraph& g) {
    memset(&g, 0, sizeof(g));
    uint8_t prev = NONE, tapFrom = NONE;
    auto add = [&](uint8_t kind, uint8_t x, uint8_t y) {
        const uint8_t id = g.nNodes;
        g.node[g.nNodes++] = { id, kind, x, y };
        if (prev != NONE) g.wire[g.nWires++] = { prev, id, 0, 0, 0 };
        prev = id;
    };
    // Drawn as IN, MM Param Gain, Pre EQ in a row, the main chain down from there and the sub chain in the next column
    add(GRAPH_KIND_IN, 0, 0);
    uint8_t y = 0;
    for (size_t i = 0; i < nMain; i++) {
        if (i < 2) add(mainIds[i], (uint8_t)(i + 1), 0);
        else       add(mainIds[i], 2, ++y);
        if (i == 1) tapFrom = prev;
    }
    add(GRAPH_KIND_OUT, 2, ++y);
    if (nSub == 0) return;
    prev = tapFrom;
    y = 1;
    add(GRAPH_KIND_MONO, 3, y);
    for (size_t i = 0; i < nSub; i++) add(subIds[i], 3, ++y);
    add(GRAPH_KIND_OUT_SUB, 3, ++y);
}

bool graphToChains(const DspGraph& g, uint8_t* mainIds, size_t& nMain, uint8_t* subIds, size_t& nSub) {
    nMain = nSub = 0;
    if (g.nNodes > GRAPH_MAX_NODES || g.nWires > GRAPH_MAX_WIRES) return false;
    auto kindOf = [&](uint8_t id) -> uint8_t {
        for (uint8_t i = 0; i < g.nNodes; i++) if (g.node[i].id == id) return g.node[i].kind;
        return NONE;
    };
    uint8_t in = NONE, tap = NONE, used = 1;             // used: nodes on the two paths
    for (uint8_t i = 0; i < g.nNodes; i++) if (g.node[i].kind == GRAPH_KIND_IN) in = g.node[i].id;
    if (kindOf(in) != GRAPH_KIND_IN) return false;

    // Follow the only wire that leaves each block; the Mono of the sub may leave as well, after the second module
    auto follow = [&](uint8_t id, uint8_t end, uint8_t* ids, size_t& n, bool isMain) {
        for (;;) {
            uint8_t next = NONE, wires = 0;
            for (uint8_t w = 0; w < g.nWires; w++) {
                if (g.wire[w].src != id) continue;
                const uint8_t dst = g.wire[w].dst;
                if (isMain && n == 2 && tap == NONE && kindOf(dst) == GRAPH_KIND_MONO) { tap = dst; used++; continue; }
                next = dst;
                wires++;
            }
            if (wires != 1) return false;
            used++;
            const uint8_t k = kindOf(next);
            if (k == end) return true;
            if (!isModule(k) || n == GRAPH_MAX_MODULES) return false;
            ids[n++] = k;
            id = next;
        }
    };
    if (!follow(in, GRAPH_KIND_OUT, mainIds, nMain, true)) return false;
    if (tap != NONE && !follow(tap, GRAPH_KIND_OUT_SUB, subIds, nSub, false)) return false;
    return used == g.nNodes && g.nWires == g.nNodes - 1;
}

static uint16_t blobCrc(const uint8_t* b, size_t len) {     // CRC-16/CCITT; the CRC field itself is left out
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        if (i == 6 || i == 7) continue;
        crc ^= (uint16_t)(b[i] << 8);
        for (int k = 0; k < 8; k++) crc = (uint16_t)((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

size_t graphPack(const DspGraph& g, uint8_t* out) {
    uint8_t* b = out;
    memset(b, 0, 8);
    b[0] = GRAPH_BLOB_VERSION; b[1] = g.nNodes; b[2] = g.nWires;
    b += 8;
    for (uint8_t i = 0; i < g.nNodes; i++, b += 4) {
        b[0] = g.node[i].id; b[1] = g.node[i].kind; b[2] = g.node[i].x; b[3] = g.node[i].y;
    }
    for (uint8_t i = 0; i < g.nWires; i++, b += 5) {
        const GraphWire& w = g.wire[i];
        b[0] = w.src; b[1] = w.dst; b[2] = (uint8_t)(w.pin | (w.invert ? 0x80 : 0));
        b[3] = (uint8_t)(w.gainQ88 & 0xFF); b[4] = (uint8_t)((uint16_t)w.gainQ88 >> 8);
    }
    const size_t   n   = (size_t)(b - out);
    const uint16_t crc = blobCrc(out, n);
    out[6] = (uint8_t)(crc & 0xFF); out[7] = (uint8_t)(crc >> 8);
    return n;
}

bool graphUnpack(const uint8_t* b, size_t len, DspGraph& g) {
    memset(&g, 0, sizeof(g));
    if (len < 8 || b[0] != GRAPH_BLOB_VERSION || b[1] > GRAPH_MAX_NODES || b[2] > GRAPH_MAX_WIRES) return false;
    if (len != 8u + 4u * b[1] + 5u * b[2] || blobCrc(b, len) != (uint16_t)(b[6] | (b[7] << 8))) return false;
    g.nNodes = b[1]; g.nWires = b[2];
    b += 8;
    for (uint8_t i = 0; i < g.nNodes; i++, b += 4) g.node[i] = { b[0], b[1], b[2], b[3] };
    for (uint8_t i = 0; i < g.nWires; i++, b += 5)
        g.wire[i] = { b[0], b[1], (uint8_t)(b[2] & 0x7F), (uint8_t)(b[2] >> 7), (int16_t)(b[3] | (b[4] << 8)) };
    return true;
}

void IRAM_ATTR graphClampCut(const GraphProgram& p, size_t& k, size_t& j) {
    if (k < 2) k = 2;
    if (k > p.nMain) k = p.nMain;
    if (j > p.nSub) j = p.nSub;
    while (j > 0 && p.subNeeds[j] > k) j--;
}

void IRAM_ATTR graphRunUtility(const GraphStep& s, float* const* buf, size_t n) {
    float*       d = buf[s.dst];
    const float* a = buf[s.src];
    const float  g = s.gain;
    switch (s.op) {
        case GRAPH_OP_COPY: memcpy(d, a, n * 2 * sizeof(float)); break;
        case GRAPH_OP_MONO:
            for (size_t i = 0; i < n; i++) { const float m = 0.5f * (a[2 * i] + a[2 * i + 1]); d[2 * i] = m; d[2 * i + 1] = m; }
            break;
        case GRAPH_OP_GAIN: for (size_t i = 0; i < 2 * n; i++) d[i] = g * a[i]; break;
        case GRAPH_OP_ADD:  for (size_t i = 0; i < 2 * n; i++) d[i] += g * a[i]; break;
        default: break;
    }
}

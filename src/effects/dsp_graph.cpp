/** @file dsp_graph.cpp — see dsp_graph.h */
#include "dsp_graph.h"
#include <math.h>
#include <string.h>
#include <esp_attr.h>
#include "../utils/crc16.h"

static const uint8_t NONE = 0xFF;
static const uint8_t KIND_TAP = 0xFE;           // only inside the compiler: a sub path without a Mono block starts here

static inline uint64_t bit(size_t i) { return (uint64_t)1 << i; }
static inline bool isModule(uint8_t kind) { return kind < 0x80; }
static inline bool isInput(uint8_t kind) { return kind == GRAPH_KIND_IN || kind == GRAPH_KIND_IN_AUX; }

uint8_t builtinType(uint8_t id) {
    switch (id) {
        case MODULE_ID_MMPARAM_GAIN: case MODULE_ID_PRE_GAIN: case MODULE_ID_POST_GAIN: case MODULE_ID_SUB_GAIN: return BLOCK_VOLUME;
        case MODULE_ID_PRE_EQ: case MODULE_ID_EQ_DSP_1: case MODULE_ID_EQ_DSP_2: case MODULE_ID_SUB_EQ:          return BLOCK_EQ;
        case MODULE_ID_COMPANDER:                                 return BLOCK_COMPANDER;
        case MODULE_ID_EXCITER:                                   return BLOCK_EXCITER;
        case MODULE_ID_DYNAMIC_BASS: case MODULE_ID_SUB_DYNAMIC_BASS: return BLOCK_DYNAMIC_BASS;
        case MODULE_ID_DYNAMIC_EQ: case MODULE_ID_SUB_DYNAMIC_EQ: return BLOCK_DYNAMIC_EQ;
        case MODULE_ID_ISF_1: case MODULE_ID_ISF_2:               return BLOCK_ISF;
        case MODULE_ID_LEFTRIGHT_EQ:                              return BLOCK_LEFTRIGHT_EQ;
        case MODULE_ID_DRC: case MODULE_ID_SUB_DRC:               return BLOCK_DRC;
        default:                                                  return 0;
    }
}

// Can a block with this ID and type exist?
static bool blockExists(uint8_t id, uint8_t type, bool sub) {
    if (type == 0 || type >= BLOCK_TYPES || type == BLOCK_OLD_VIRTUAL_BASS || type == BLOCK_OLD_CROSSOVER) return false;
    if (id >= BLOCK_ID_ADDED) return true;
    const bool isSub = id >= MODULE_ID_SUB_GAIN && id <= MODULE_ID_SUB_DRC;
    return builtinType(id) == type && (sub || !isSub);
}

// Can a block of this type have a lookahead? A new type counts as one that can, which costs memory at most.
static bool canBeLate(uint8_t type) {
    switch (type) {
        case BLOCK_VOLUME: case BLOCK_EQ: case BLOCK_LEFTRIGHT_EQ: case BLOCK_DC_BLOCKER: case BLOCK_DELAY:
        case BLOCK_CROSSOVER: case BLOCK_LOUDNESS: case BLOCK_LEVELER: case BLOCK_STEREO_WIDTH: return false;
        default: return isModule(type);
    }
}

static uint8_t pinsOf(uint8_t kind) {
    return isInput(kind) ? 0 : (kind == GRAPH_KIND_MIXER ? GRAPH_MAX_PINS : 1);
}

namespace {

// Everything below works on node indices, not on the IDs of the drawing. splitOutputs() adds a node and a wire for each further
// output of a crossover, addSubTap() one of each. Not more than 64 nodes: there are masks of them.
struct Compiler {
  #ifdef CONFIG_IDF_TARGET_ESP32
    static const size_t N = GRAPH_MAX_NODES + 9;
  #else
    static const size_t N = 64;
  #endif
    static const size_t W = GRAPH_MAX_WIRES + N - GRAPH_MAX_NODES;
    static_assert(N > GRAPH_MAX_NODES && N <= 64, "node masks have 64 bits");
    const DspGraph&    g;
    const GraphLimits& lim;
    GraphProgram&      p;

    uint8_t nNodes = 0, nWires = 0, nModules = 0;
    uint8_t id[N], kind[N];
    uint8_t part[N];                                  // the output of the block that the node stands for
    uint8_t in[N][GRAPH_MAX_PINS];                    // wire on each input pin, or NONE
    uint8_t from[W], to[W];                           // nodes at the ends of each wire
    uint8_t output[W];                                // and the output of `from`, until splitOutputs() has given each a node
    uint8_t need[N];                                  // GRAPH_USE_*: outputs that depend on the node
    uint8_t order[N], nOrder = 0;
    uint8_t uses[N];                                  // consumers that have not read the node's buffer yet
    uint8_t bufOf[N];                                 // NONE: nothing in it yet
    uint64_t passed[N];                               // blocks that can be late and are on every way from IN to the node
    uint8_t usedBufs = 0;                             // bit n = buffer n holds something that is still needed
    uint8_t out = NONE, outSub = NONE, input = NONE, aux = NONE;     // the ports
    GraphResult res = { GRAPH_OK, NONE };

    Compiler(const DspGraph& graph, const GraphLimits& l, GraphProgram& prog) : g(graph), lim(l), p(prog) {}

    bool fail(GraphError e, uint8_t node = NONE) {
        res = { e, node == NONE ? NONE : id[node] };
        return false;
    }
    uint8_t indexOf(uint8_t blockId) const {
        for (uint8_t i = 0; i < nNodes; i++) if (id[i] == blockId) return i;
        return NONE;
    }

    bool readNodes() {
        if (g.nNodes > GRAPH_MAX_NODES || g.nWires > GRAPH_MAX_WIRES) return fail(GRAPH_ERR_LIMIT);
        for (uint8_t i = 0; i < g.nNodes; i++) {
            const uint8_t k = g.node[i].kind;
            id[i] = g.node[i].id;
            kind[i] = k;
            part[i] = 0;
            nNodes = i + 1;
            if (indexOf(id[i]) != i || id[i] == NONE || isModule(k) != (id[i] < BLOCK_ID_PORT)) return fail(GRAPH_ERR_NODE, i);
            uint8_t* port = k == GRAPH_KIND_IN ? &input : (k == GRAPH_KIND_OUT ? &out : (k == GRAPH_KIND_OUT_SUB ? &outSub : (k == GRAPH_KIND_IN_AUX ? &aux : nullptr)));
            if (port) {
                if (k == GRAPH_KIND_IN_AUX && !lim.aux) return fail(GRAPH_ERR_MODULE, i);
                if (*port != NONE || (k == GRAPH_KIND_OUT_SUB && !lim.sub)) return fail(GRAPH_ERR_PORT, i);
                *port = i;
            } else if (isModule(k)) {
                if (!blockExists(id[i], k, lim.sub)) return fail(GRAPH_ERR_MODULE, i);
                if (++nModules > GRAPH_MAX_MODULES) return fail(GRAPH_ERR_LIMIT, i);
            } else if (k != GRAPH_KIND_MIXER && k != GRAPH_KIND_MONO) {
                return fail(GRAPH_ERR_NODE, i);
            } else if (k == GRAPH_KIND_MIXER && !lim.lines) {
                return fail(GRAPH_ERR_BUFFERS, i);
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
            if (kind[a] == GRAPH_KIND_OUT || kind[a] == GRAPH_KIND_OUT_SUB) return fail(GRAPH_ERR_WIRE, a);
            output[w] = g.wire[w].out;
            if (output[w] >= (kind[a] == BLOCK_CROSSOVER ? GRAPH_MAX_OUTPUTS : 1)) return fail(GRAPH_ERR_WIRE, a);
            if (pin >= pinsOf(kind[b])) return fail(GRAPH_ERR_WIRE, b);
            if (in[b][pin] != NONE) return fail(GRAPH_ERR_PIN_USED, b);
            in[b][pin] = w;
            from[w] = a;
            to[w]   = b;
        }
        nWires = g.nWires;
        return true;
    }

    // Each output of a crossover with a wire becomes a node, all of them fed by what feeds the block. One has the node of the block.
    bool splitOutputs() {
        for (uint8_t n = 0; n < g.nNodes; n++) {
            if (kind[n] != BLOCK_CROSSOVER) continue;
            uint8_t node[GRAPH_MAX_OUTPUTS] = { NONE, NONE, NONE }, used = 0;
            for (uint8_t w = 0; w < nWires; w++) {                   // those of other crossovers that were added here, too
                if (from[w] != n) continue;
                uint8_t& at = node[output[w]];
                if (at == NONE && used++ == 0) { at = n; part[n] = output[w]; }
                if (at == NONE) {
                    if (++nModules > GRAPH_MAX_MODULES || nNodes + 1u >= N) return fail(GRAPH_ERR_LIMIT, n);
                    at = nNodes;
                    addNode(id[n], kind[n], in[n][0] == NONE ? NONE : from[in[n][0]]);
                    part[at] = output[w];
                    if (in[n][0] != NONE) output[in[at][0]] = output[in[n][0]];
                }
                from[w] = at;
            }
        }
        return true;
    }
    void addNode(uint8_t blockId, uint8_t k, uint8_t src) {
        id[nNodes]    = blockId;
        kind[nNodes]  = k;
        need[nNodes]  = 0;
        part[nNodes]  = 0;
        if (src != NONE) {
            in[nNodes][0] = nWires;
            from[nWires]  = src;
            to[nWires++]  = nNodes;
        }
        nNodes++;
    }

    // Which outputs depend on each node; blocks that reach no output drop out here.
    bool findNeeded() {
        memset(need, 0, sizeof(need));
        need[out] = GRAPH_USE_MAIN;
        if (outSub != NONE) need[outSub] = GRAPH_USE_SUB;
        for (bool changed = true; changed;) {
            changed = false;
            for (uint8_t w = 0; w < nWires; w++) {
                const uint8_t add = need[to[w]] & ~need[from[w]];
                if (add) { need[from[w]] |= add; changed = true; }
            }
        }
        for (uint8_t i = 0; i < nNodes; i++) {
            if (!need[i]) continue;
            uint8_t wires = 0;
            for (uint8_t pin = 0; pin < pinsOf(kind[i]); pin++) wires += in[i][pin] != NONE;
            if (wires == 0 && !isInput(kind[i])) return fail(GRAPH_ERR_OPEN_INPUT, i);
        }
        return true;
    }

    bool fedBy(uint8_t n, uint8_t src) const {
        for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++) if (in[n][pin] != NONE && from[in[n][pin]] == src) return true;
        return false;
    }

    // Topological order. Mono and mixers as early as possible (a tap before the block that overwrites its source, a
    // mixer frees buffers), then the main path before the sub path, then the block that follows the previous one. IN comes
    // first, its buffer is the one the block arrives in; the second input when nothing else is left to do without it.
    bool sort() {
        uint8_t waiting[N] = {0}, left = 0;
        for (uint8_t i = 0; i < nNodes; i++) left += need[i] != 0;
        for (uint8_t w = 0; w < nWires; w++) if (need[to[w]]) waiting[to[w]]++;
        bool done[N] = {false};
        uint8_t prev = NONE;
        while (left) {
            uint8_t best = NONE, bestRank = 0;
            for (uint8_t i = 0; i < nNodes; i++) {
                if (!need[i] || done[i] || waiting[i]) continue;
                const uint8_t rank = i == aux ? 1 : 2 + (isModule(kind[i]) ? 0 : 4) + ((need[i] & GRAPH_USE_MAIN) ? 2 : 0) +
                                     (prev != NONE && fedBy(i, prev) ? 1 : 0);
                if (rank > bestRank) { best = i; bestRank = rank; }
            }
            if (best == NONE) {                                  // only nodes that wait for each other are left
                for (uint8_t i = 0; i < nNodes; i++) if (need[i] && !done[i]) return fail(GRAPH_ERR_LOOP, i);
            }
            done[best] = true;
            order[nOrder++] = best;
            left--;
            for (uint8_t w = 0; w < nWires; w++) if (from[w] == best && need[to[w]]) waiting[to[w]]--;
            prev = best;
        }
        return true;
    }

    // The only node fed by n is `next`
    bool leadsOnlyTo(uint8_t n, uint8_t next) const {
        uint8_t count = 0;
        for (uint8_t w = 0; w < nWires; w++) {
            if (from[w] != n || !need[to[w]]) continue;
            if (to[w] != next) return false;
            count++;
        }
        return count == 1;
    }
    uint8_t source(uint8_t n) const { return from[in[n][0]]; }
    // `gain` sits right before an output and feeds nothing else. Only limiters may stand between the two.
    bool lockedOutput(uint8_t port, uint8_t gain) {
        uint8_t n = source(port), next = port;
        while (kind[n] == BLOCK_LIMITER) {
            if (!leadsOnlyTo(n, next)) return fail(GRAPH_ERR_LOCKED, n);
            next = n;
            n = source(n);
        }
        if (id[n] != gain) return fail(GRAPH_ERR_LOCKED, port);
        return leadsOnlyTo(n, next) || fail(GRAPH_ERR_LOCKED, n);
    }

    bool checkLocks() {
        const uint8_t mm = indexOf(MODULE_ID_MMPARAM_GAIN);
        uint8_t first = mm;
        if (mm != NONE && in[mm][0] != NONE && kind[source(mm)] == GRAPH_KIND_MIXER) {       // what else it adds cannot come from IN
            first = source(mm);
            if (!leadsOnlyTo(first, mm)) return fail(GRAPH_ERR_LOCKED, first);
        }
        if (!leadsOnlyTo(input, first)) return fail(GRAPH_ERR_LOCKED, input);
        if (!leadsOnlyTo(mm, indexOf(MODULE_ID_PRE_EQ))) return fail(GRAPH_ERR_LOCKED, mm);
        return lockedOutput(out, MODULE_ID_POST_GAIN) && (outSub == NONE || lockedOutput(outSub, MODULE_ID_SUB_GAIN));
    }

    // Where the sub can begin: on the main path, or at the second input
    bool subStart(uint8_t n) const { return (need[n] & GRAPH_USE_MAIN) || n == aux; }
    // Is there a way from there to `end` that does not go through node `without`? seen: the sub's own nodes on the ways
    bool fromMain(uint8_t end, uint8_t without, uint64_t& seen) const {
        uint64_t todo = bit(end);
        bool found = false;
        seen = without == NONE ? 0 : bit(without);
        while (todo) {
            uint8_t n = 0;
            while (!(todo & bit(n))) n++;
            todo &= ~bit(n);
            if (subStart(n)) { found = true; continue; }
            seen |= bit(n);
            for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++)
                if (in[n][pin] != NONE) todo |= bit(from[in[n][pin]]) & ~seen;
        }
        return found;
    }
    bool subBypasses(uint8_t without) const { uint64_t seen; return fromMain(outSub, without, seen); }
    bool isSubTap(uint8_t n) const { return (kind[n] == GRAPH_KIND_MONO || kind[n] == KIND_TAP) && need[n] == GRAPH_USE_SUB && !subBypasses(n); }

    // A sub path that has no Mono block of its own gets a tap where it leaves the main path, or behind the first block that all of
    // it goes through.
    void addSubTap() {
        if (outSub == NONE) return;
        for (uint8_t n = 0; n < nNodes; n++) if (isSubTap(n)) return;
        uint8_t src = NONE;
        bool several = false;
        for (uint8_t w = 0; w < nWires; w++) {
            if (need[to[w]] != GRAPH_USE_SUB || !subStart(from[w])) continue;
            several |= src != NONE && src != from[w];
            src = from[w];
        }
        if (several) {
            uint64_t least = 0;
            src = NONE;
            for (uint8_t n = 0; n < nNodes; n++) {
                uint64_t up;
                if (n == outSub || need[n] != GRAPH_USE_SUB || subBypasses(n)) continue;
                fromMain(n, NONE, up);                       // the first one has the fewest nodes before it, and all others have it
                if (src == NONE || (up & ~least) == 0) { src = n; least = up; }
            }
        }
        if (src == NONE) return;
        for (uint8_t w = 0; w < nWires; w++) if (need[to[w]] == GRAPH_USE_SUB && from[w] == src) from[w] = nNodes;
        addNode(NONE, lim.monoSub ? GRAPH_KIND_MONO : KIND_TAP, src);
        need[nNodes - 1] = GRAPH_USE_SUB;
    }

    // The first Mono or tap that everything on its way to OUT_SUB has to pass: the alignment delay sits there.
    bool findSubTap(uint8_t& tap) {
        tap = NONE;
        if (outSub == NONE) return true;
        for (uint8_t o = 0; o < nOrder; o++) {
            if (isSubTap(order[o])) { tap = order[o]; return true; }
        }
        return fail(GRAPH_ERR_SUB_MONO, outSub);
    }

    GraphStep* emit(uint8_t op, uint8_t dst, uint8_t src, uint8_t n) {
        if (p.nSteps >= GRAPH_MAX_STEPS) { fail(GRAPH_ERR_STEPS, n); return nullptr; }
        GraphStep& s = p.step[p.nSteps++];
        s.op = op; s.dst = dst; s.src = src; s.use = need[n]; s.block = id[n]; s.gain = 1.0f;
        return &s;
    }
    uint8_t alloc(uint8_t n) {
        for (uint8_t b = 0; b < lim.buffers && b < GRAPH_AUX_BUFFER; b++) {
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

    // The most blocks with a lookahead that are on one way to mixer `n` and not on every way to its input `src`
    uint8_t lateBlocks(uint8_t n, uint8_t src) const {
        uint8_t most[N] = {0};
        for (uint8_t o = 0; o < nOrder; o++) {
            const uint8_t k = order[o];
            for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++)
                if (in[k][pin] != NONE && most[from[in[k][pin]]] > most[k]) most[k] = most[from[in[k][pin]]];
            if (k == n) break;
            if (canBeLate(kind[k]) && !(passed[src] & bit(k))) most[k]++;
        }
        return most[n];
    }

    // What node n has made goes into the mixers it feeds. The first input of a mixer becomes the sum the others are added to.
    bool feedMixers(uint8_t n) {
        for (uint8_t w = 0; w < nWires; w++) {
            const uint8_t mix = to[w];
            if (from[w] != n || kind[mix] != GRAPH_KIND_MIXER || !need[mix]) continue;
            const uint8_t sb = bufOf[n];
            const bool first = bufOf[mix] == NONE, inPlace = first && uses[n] == 1;
            if (first) bufOf[mix] = inPlace ? sb : alloc(mix);
            if (bufOf[mix] == NONE) return false;
            GraphStep* s = emit(first ? GRAPH_OP_GAIN : GRAPH_OP_ADD, bufOf[mix], sb, mix);
            if (!s) return false;
            s->pin  = g.wire[w].pin;
            s->gain = graphWireGain(g.wire[w]);
            s->early = g.wire[w].flags & GRAPH_WIRE_EARLY;
            s->late = lateBlocks(mix, n);
            if (s->late) {
                if (p.nLines >= lim.lines) return fail(GRAPH_ERR_BUFFERS, mix);
                s->line = p.nLines++;
            }
            if (inPlace) uses[n] = 0; else release(n);
        }
        return true;
    }

    bool emitSteps(uint8_t tap) {
        memset(uses, 0, sizeof(uses));
        for (uint8_t w = 0; w < nWires; w++) if (need[to[w]]) uses[from[w]]++;
        memset(bufOf, NONE, sizeof(bufOf));
        for (uint8_t o = 0; o < nOrder; o++) {
            const uint8_t n = order[o], k = kind[n];
            passed[n] = isInput(k) ? 0 : ~(uint64_t)0;
            for (uint8_t pin = 0; pin < GRAPH_MAX_PINS; pin++) if (in[n][pin] != NONE) passed[n] &= passed[from[in[n][pin]]];
            if (canBeLate(k)) passed[n] |= bit(n);
            if (!emitNode(n, k, tap) || !feedMixers(n)) return false;
        }
        return true;
    }
    bool emitNode(uint8_t n, uint8_t k, uint8_t tap) {
        if (n == input) { bufOf[n] = alloc(n); return bufOf[n] != NONE; }
        if (n == aux)   { bufOf[n] = GRAPH_AUX_BUFFER; uses[n]++; return true; }      // one use too many: never worked on in place, never free
        if (k == GRAPH_KIND_MIXER) return true;                      // see feedMixers()
        const uint8_t src = source(n), sb = bufOf[src];
        if (k == GRAPH_KIND_OUT)     { p.mainBuf = sb; return true; }        // the buffer stays reserved
        if (k == GRAPH_KIND_OUT_SUB) { p.subBuf  = sb; return true; }
        // Module, mono or tap: in place when nobody else reads the source any more
        const bool inPlace = uses[src] == 1;
        bufOf[n] = inPlace ? sb : alloc(n);
        if (bufOf[n] == NONE) return false;
        if (inPlace) uses[src] = 0; else release(src);
        if (k == GRAPH_KIND_MONO || k == KIND_TAP) {
            GraphStep* s = emit(k == KIND_TAP ? GRAPH_OP_COPY : GRAPH_OP_MONO, bufOf[n], sb, n);
            if (s) s->align = n == tap;
            return s;
        }
        if (!inPlace && !emit(GRAPH_OP_COPY, bufOf[n], sb, n)) return false;
        GraphStep* s = emit(GRAPH_OP_MODULE, bufOf[n], bufOf[n], n);
        if (s) s->pin = part[n];
        return s;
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
        if (!(readNodes() && readWires() && splitOutputs() && findNeeded())) return false;
        addSubTap();
        if (!(sort() && checkLocks() && findSubTap(tap) && emitSteps(tap))) return false;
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

static const uint8_t COLUMN = 10, ROW = 4;              // spacing of blocks in the grid of the drawing
static const uint8_t ID_IN = 0x80, ID_OUT = 0x81, ID_OUT_SUB = 0x82, ID_MONO = 0x83;
static inline uint8_t place(unsigned n, uint8_t step) { return (uint8_t)(n * step > 255 ? 255 : n * step); }

void graphFromChains(const uint8_t* mainIds, size_t nMain, const uint8_t* subIds, size_t nSub, size_t tap, DspGraph& g) {
    memset(&g, 0, sizeof(g));
    uint8_t prev = NONE;
    auto add = [&](uint8_t id, uint8_t kind, size_t col, size_t row) {
        g.node[g.nNodes++] = { id, kind, place((unsigned)col, COLUMN), place((unsigned)row, ROW), 0 };
        if (prev != NONE) g.wire[g.nWires++] = { prev, id, 0, 0, 0 };
        prev = id;
    };
    // IN and the blocks both outputs share in a row, the rest of the main chain down from there, the sub in the next column
    add(ID_IN, GRAPH_KIND_IN, 0, 0);
    for (size_t i = 0; i < nMain; i++) add(mainIds[i], builtinType(mainIds[i]), i < tap ? i + 1 : tap, i < tap ? 0 : i - tap + 1);
    add(ID_OUT, GRAPH_KIND_OUT, tap, nMain - tap + 1);
    if (nSub == 0) return;
    prev = mainIds[tap - 1];
    add(ID_MONO, GRAPH_KIND_MONO, tap + 1, 1);
    for (size_t i = 0; i < nSub; i++) add(subIds[i], builtinType(subIds[i]), tap + 1, i + 2);
    add(ID_OUT_SUB, GRAPH_KIND_OUT_SUB, tap + 1, nSub + 2);
}

bool graphToChains(const DspGraph& g, uint8_t* mainIds, size_t& nMain, uint8_t* subIds, size_t& nSub, size_t& tapAfter) {
    nMain = nSub = tapAfter = 0;
    if (g.nNodes > GRAPH_MAX_NODES || g.nWires > GRAPH_MAX_WIRES) return false;
    auto kindOf = [&](uint8_t id) -> uint8_t {
        for (uint8_t i = 0; i < g.nNodes; i++) if (g.node[i].id == id) return g.node[i].kind;
        return NONE;
    };
    uint8_t in = NONE, tap = NONE, used = 1;             // used: nodes on the two paths
    for (uint8_t i = 0; i < g.nNodes; i++) if (g.node[i].kind == GRAPH_KIND_IN) in = g.node[i].id;
    if (kindOf(in) != GRAPH_KIND_IN) return false;

    // Follow the only wire that leaves each block; the Mono of the sub may leave as well, after Pre EQ or Pre Gain
    auto follow = [&](uint8_t id, uint8_t end, uint8_t* ids, size_t& n, bool isMain) {
        for (;;) {
            uint8_t next = NONE, wires = 0;
            const bool tapHere = isMain && tap == NONE && (n == 2 || (n == 3 && id == MODULE_ID_PRE_GAIN));
            for (uint8_t w = 0; w < g.nWires; w++) {
                if (g.wire[w].src != id) continue;
                const uint8_t dst = g.wire[w].dst;
                if (tapHere && tap == NONE && kindOf(dst) == GRAPH_KIND_MONO) { tap = dst; tapAfter = n; used++; continue; }
                next = dst;
                wires++;
            }
            if (wires != 1) return false;
            used++;
            const uint8_t k = kindOf(next);
            if (k == end) return true;
            if (!isModule(k) || n == GRAPH_MAX_MODULES) return false;
            ids[n++] = next;
            id = next;
        }
    };
    if (!follow(in, GRAPH_KIND_OUT, mainIds, nMain, true)) return false;
    if (tap != NONE && !follow(tap, GRAPH_KIND_OUT_SUB, subIds, nSub, false)) return false;
    return used == g.nNodes && g.nWires == g.nNodes - 1;
}

// Block IDs and types for a drawing whose nodes were numbered in order and had the module ID as their kind. What does not
// exist becomes a type or an ID the compiler refuses.
static void fromVersion1(DspGraph& g) {
    uint8_t was[GRAPH_MAX_NODES], next = ID_MONO;
    for (uint8_t i = 0; i < g.nNodes; i++) {
        GraphNode& n = g.node[i];
        was[i] = n.id;
        n.x = place(n.x, COLUMN);
        n.y = place(n.y, ROW);
        if (isModule(n.kind))                   { n.id = n.kind; n.kind = builtinType(n.kind); }
        else if (n.kind == GRAPH_KIND_IN)       n.id = ID_IN;
        else if (n.kind == GRAPH_KIND_OUT)      n.id = ID_OUT;
        else if (n.kind == GRAPH_KIND_OUT_SUB)  n.id = ID_OUT_SUB;
        else                                    n.id = next++;
    }
    auto now = [&](uint8_t id) -> uint8_t {
        for (uint8_t i = 0; i < g.nNodes; i++) if (was[i] == id) return g.node[i].id;
        return NONE;
    };
    for (uint8_t i = 0; i < g.nWires; i++) { g.wire[i].src = now(g.wire[i].src); g.wire[i].dst = now(g.wire[i].dst); }
}

// Virtual Bass of older firmware: type 6, built in as 0x0F and in the sub as 0x15 (fromVersion1() has no type for those).
static bool isVirtualBass(const GraphNode& n) {
    return n.kind == BLOCK_OLD_VIRTUAL_BASS || (n.kind == 0 && (n.id == 0x0F || n.id == 0x15));
}
static void dropVirtualBass(DspGraph& g) {
    for (uint8_t i = 0; i < g.nNodes;) {
        const uint8_t id = g.node[i].id;
        if (!isVirtualBass(g.node[i])) { i++; continue; }
        uint8_t src = NONE, n = 0;
        for (uint8_t w = 0; w < g.nWires && src == NONE; w++) if (g.wire[w].dst == id && g.wire[w].src != id) src = g.wire[w].src;
        for (uint8_t w = 0; w < g.nWires; w++) {
            GraphWire k = g.wire[w];
            if (k.src == id) k.src = src;
            if (k.dst != id && k.src != NONE) g.wire[n++] = k;
        }
        memset(&g.wire[n], 0, (g.nWires - n) * sizeof(GraphWire));
        g.nWires = n;
        g.nNodes--;
        memmove(&g.node[i], &g.node[i + 1], (g.nNodes - i) * sizeof(GraphNode));
        g.node[g.nNodes] = {};
        for (uint16_t at = 0; at < g.namesSize; at += 2 + g.names[at + 1]) {
            if (g.names[at] != id) continue;
            const uint16_t size = 2 + g.names[at + 1];
            g.namesSize -= size;
            memmove(&g.names[at], &g.names[at + size], g.namesSize - at);
            memset(&g.names[g.namesSize], 0, size);
            break;
        }
    }
}

// See GRAPH_FLAG_STEREO_SUB. Drawings with a mixer and full ones stay as they are. The app does the same with its files.
static void addSubMono(DspGraph& g) {
    auto into = [&](uint8_t id) -> GraphWire* {
        for (uint8_t w = 0; w < g.nWires; w++) if (g.wire[w].dst == id) return &g.wire[w];
        return nullptr;
    };
    auto idOf = [&](uint8_t kind) -> uint8_t {
        for (uint8_t i = 0; i < g.nNodes; i++) if (g.node[i].kind == kind) return g.node[i].id;
        return NONE;
    };
    auto onMain = [&](uint8_t id) {
        uint8_t at = idOf(GRAPH_KIND_OUT);
        for (uint8_t i = 0; i <= g.nNodes; i++) {
            if (at == id) return true;
            const GraphWire* w = into(at);
            if (!w) return false;
            at = w->src;
        }
        return false;
    };
    if (g.nNodes >= GRAPH_MAX_NODES || g.nWires >= GRAPH_MAX_WIRES || idOf(GRAPH_KIND_MIXER) != NONE) return;
    // Up from OUT_SUB to the block of the main path
    GraphWire* w = into(idOf(GRAPH_KIND_OUT_SUB));
    for (uint8_t i = 0; w && !onMain(w->src); i++) {
        const GraphNode* n = graphFindNode(g, w->src);
        if (!n || n->kind == GRAPH_KIND_MONO || i == g.nNodes) return;
        w = into(w->src);
    }
    const GraphNode* first = w ? graphFindNode(g, w->dst) : nullptr;
    if (!first) return;
    GraphNode mono = { ID_MONO, GRAPH_KIND_MONO, first->x, first->y, 0 };
    while (graphFindNode(g, mono.id)) mono.id++;
    if (mono.id != ID_MONO) mono.num = (uint8_t)(mono.id - ID_MONO + 1);
    mono.num |= first->num & 0xC0;                      // turned like the block it stands in front of
    for (uint8_t i = 0; i < g.nNodes; i++)
        if (g.node[i].x == mono.x && g.node[i].y >= mono.y) g.node[i].y = place(g.node[i].y + ROW, 1);
    g.wire[g.nWires++] = { mono.id, w->dst, w->pin, 0, 0 };
    w->dst = mono.id;
    w->pin = 0;
    g.node[g.nNodes++] = mono;
}

float graphWireGain(const GraphWire& w) {
    if (w.flags & GRAPH_WIRE_OFF) return 0.0f;
    const float dB = (float)w.gainQ88 / 256.0f, g = w.gainQ88 ? powf(10.0f, (dB < GRAPH_MAX_GAIN_DB ? dB : GRAPH_MAX_GAIN_DB) / 20.0f) : 1.0f;
    return w.flags & GRAPH_WIRE_INVERT ? -g : g;
}

uint8_t graphInputs(const DspGraph& g) {
    uint8_t kind[256] = {0}, inputs = 0;
    bool    heard[256] = {false};
    for (size_t i = 0; i < g.nNodes; i++) {
        kind[g.node[i].id]  = g.node[i].kind;
        heard[g.node[i].id] = g.node[i].kind == GRAPH_KIND_OUT || g.node[i].kind == GRAPH_KIND_OUT_SUB;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 0; i < g.nWires; i++) {
            const GraphWire& w = g.wire[i];
            if (!heard[w.dst] || heard[w.src] || (kind[w.dst] == GRAPH_KIND_MIXER && (w.flags & GRAPH_WIRE_OFF))) continue;
            heard[w.src] = changed = true;
        }
    }
    for (size_t i = 0; i < g.nNodes; i++)
        if (heard[g.node[i].id]) inputs |= g.node[i].kind == GRAPH_KIND_IN ? GRAPH_INPUT_MAIN : (g.node[i].kind == GRAPH_KIND_IN_AUX ? GRAPH_INPUT_AUX : 0);
    return inputs;
}

bool graphFeeds(const DspGraph& g, uint8_t from, uint8_t to) {
    bool fed[256] = {false}, mixer[256] = {false};
    for (size_t i = 0; i < g.nNodes; i++) mixer[g.node[i].id] = g.node[i].kind == GRAPH_KIND_MIXER;
    fed[from] = true;
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 0; i < g.nWires; i++) {
            const GraphWire& w = g.wire[i];
            if (!fed[w.src] || fed[w.dst] || (mixer[w.dst] && (w.flags & GRAPH_WIRE_OFF))) continue;
            fed[w.dst] = changed = true;
        }
    }
    return fed[to];
}

static uint16_t graphCrc(const uint8_t* b, size_t len) { return blobCrc(b + 8, len - 8, blobCrc(b, 6)); }   // [6..7] = the CRC itself

size_t graphPack(const DspGraph& g, uint8_t* out) {
    uint8_t* b = out;
    memset(b, 0, 8);
    b[0] = g.coursesSize ? 4 : g.namesSize ? 3 : 2; b[1] = g.nNodes; b[2] = g.nWires; b[3] = GRAPH_FLAG_STEREO_SUB | GRAPH_FLAG_COURSES | GRAPH_FLAG_OUTPUTS | GRAPH_FLAG_EQ_TYPES;
    b[4] = (uint8_t)(g.coursesSize & 0xFF); b[5] = (uint8_t)(g.coursesSize >> 8);
    b += 8;
    for (uint8_t i = 0; i < g.nNodes; i++, b += 5) {
        const GraphNode& n = g.node[i];
        b[0] = n.id; b[1] = n.kind; b[2] = n.x; b[3] = n.y; b[4] = n.num;
    }
    for (uint8_t i = 0; i < g.nWires; i++, b += 5) {
        const GraphWire& w = g.wire[i];
        b[0] = w.src; b[1] = w.dst; b[2] = (uint8_t)(w.pin | (w.out << 3) | (w.flags & GRAPH_WIRE_INVERT ? 0x80 : 0) | (w.flags & GRAPH_WIRE_OFF ? 0x40 : 0) | (w.flags & GRAPH_WIRE_EARLY ? 0x20 : 0));
        b[3] = (uint8_t)(w.gainQ88 & 0xFF); b[4] = (uint8_t)((uint16_t)w.gainQ88 >> 8);
    }
    memcpy(b, g.names, g.namesSize);
    memcpy(b + g.namesSize, g.courses, g.coursesSize);
    const size_t   n   = (size_t)(b - out) + g.namesSize + g.coursesSize;
    const uint16_t crc = graphCrc(out, n);
    out[6] = (uint8_t)(crc & 0xFF); out[7] = (uint8_t)(crc >> 8);
    return n;
}

// Is this a table of names: each for another block of the graph?
static bool areNames(const uint8_t* t, size_t size, const DspGraph& g) {
    for (size_t at = 0; at < size;) {
        if (size - at < 2 || t[at + 1] == 0 || t[at + 1] > GRAPH_NAME_MAX || t[at + 1] > size - at - 2 || !graphFindNode(g, t[at])) return false;
        for (size_t k = 0; k < at; k += 2u + t[k + 1]) if (t[k] == t[at]) return false;
        at += 2u + t[at + 1];
    }
    return true;
}

bool graphUnpack(const uint8_t* b, size_t len, DspGraph& g) {
    memset(&g, 0, sizeof(g));
    if (len < 8 || b[0] < 1 || b[0] > GRAPH_BLOB_VERSION || b[1] > GRAPH_MAX_NODES || b[2] > GRAPH_MAX_WIRES) return false;
    const bool   old  = b[0] == 1, stereoSub = b[3] & GRAPH_FLAG_STEREO_SUB;
    const size_t node = old ? 4 : 5, bare = 8u + node * b[1] + 5u * b[2];
    const size_t courses = b[0] < 4 ? 0 : (size_t)(b[4] | (b[5] << 8)), named = bare + courses;        // without the names
    if ((b[0] < 3 ? len != bare : courses > GRAPH_COURSES_MAX || len < named || len - named > GRAPH_NAMES_MAX) || graphCrc(b, len) != (uint16_t)(b[6] | (b[7] << 8))) return false;
    g.nNodes = b[1]; g.nWires = b[2];
    b += 8;
    for (uint8_t i = 0; i < g.nNodes; i++, b += node) g.node[i] = { b[0], b[1], b[2], b[3], old ? (uint8_t)0 : b[4] };
    for (uint8_t i = 0; i < g.nWires; i++, b += 5)
        g.wire[i] = { b[0], b[1], (uint8_t)(b[2] & 7), (uint8_t)((b[2] >> 7) | ((b[2] >> 5) & GRAPH_WIRE_OFF) | ((b[2] >> 3) & GRAPH_WIRE_EARLY)), (int16_t)(b[3] | (b[4] << 8)),
                      (uint8_t)((b[2] >> 3) & 3) };
    if (old) fromVersion1(g);
    if (!areNames(b, len - named, g)) return false;
    g.namesSize = (uint16_t)(len - named);
    memcpy(g.names, b, g.namesSize);
    g.coursesSize = (uint16_t)courses;
    memcpy(g.courses, b + g.namesSize, courses);
    dropVirtualBass(g);
    if (!stereoSub) addSubMono(g);
    return true;
}

void IRAM_ATTR graphClampCut(const GraphProgram& p, size_t& k, size_t& j) {
    if (k < 2) k = 2;
    if (k > p.nMain) k = p.nMain;
    if (j > p.nSub) j = p.nSub;
    while (j > 0 && p.subNeeds[j] > k) j--;
}

const GraphNode* graphFindNode(const DspGraph& g, uint8_t id) {
    for (size_t i = 0; i < g.nNodes; i++) if (g.node[i].id == id) return &g.node[i];
    return nullptr;
}

void IRAM_ATTR graphPlanDelays(const GraphProgram& p, const uint16_t* lat, GraphDelays& out) {
    int32_t at[GRAPH_SLOTS] = {0}, in[GRAPH_MAX_LINES + 1] = {0};            // when the sound in each buffer, and that of each line, arrives
    uint8_t mixer[GRAPH_MAX_LINES + 1] = {0};
    size_t  lines = 0;
    for (size_t i = 0; i < p.nSteps; i++) {
        const GraphStep& s = p.step[i];
        const int32_t src = at[s.src];
        if (s.op == GRAPH_OP_MODULE)                        at[s.dst] = src + lat[i];
        else if (s.op != GRAPH_OP_ADD || src > at[s.dst])   at[s.dst] = src;
        if (s.op != GRAPH_OP_GAIN && s.op != GRAPH_OP_ADD) continue;
        if (s.late) { in[s.line] = src; mixer[s.line] = s.block; lines = s.line + 1; }     // numbered in the order of the steps
        for (size_t k = 0; k < lines; k++) if (mixer[k] == s.block) out.line[k] = (uint16_t)(at[s.dst] - in[k]);
    }
    out.sub   = at[p.mainBuf] - at[p.subBuf];
    out.total = at[p.mainBuf] > at[p.subBuf] ? at[p.mainBuf] : at[p.subBuf];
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

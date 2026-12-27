/**
 * @file graph_control.cpp
 * @brief See graph_control.h
 */
#include "graph_control.h"
#include <new>
#include "../utils/debug_log.h"

#define TAG "GRAPH"

typedef std::lock_guard<std::recursive_mutex> Hold;

GraphResult GraphControl::use(DspPipeline::GraphUpdate* u) {
    if (!u || !_pipeline->getGraph()) return { GRAPH_ERR_MEMORY, 0xFF };
    const GraphResult r = _pipeline->prepareGraph(*u);
    if (r.err != GRAPH_OK) return r;
    auto job = [&]() { _pipeline->useGraph(*u); };
    if (_aq) _aq->runSync(job);
    else     job();
    return r;
}

void GraphControl::refuse(GraphResult r, UartProtocol& out) {
    LOG_WARN(TAG, "Graph refused: error %d, block %d", (int)r.err, r.node);
    const uint8_t d[2] = { (uint8_t)r.err, r.node };
    out.sendAck(MODULE_ID_SYSTEM, 1, d, sizeof(d));
}

int GraphControl::setGraph(const uint8_t* data, size_t len, UartProtocol& out, uint8_t* fresh) {
    GraphResult r = { GRAPH_OK, 0xFF };
    bool more = false;
    int  nFresh = 0;
    {
        Hold lock(_pipeline->graphLock());
        if (len > 0) {
            if (!_rx) _rx.reset(new (std::nothrow) GraphReceiver);
            const GraphReceiver::State s = _rx ? _rx->push(data, len) : GraphReceiver::BAD;
            more = s == GraphReceiver::MORE;
            if (s == GraphReceiver::BAD) r.err = _rx ? GRAPH_ERR_DATA : GRAPH_ERR_MEMORY;
        }
        if (r.err == GRAPH_OK && !more) {
            Update u(new (std::nothrow) DspPipeline::GraphUpdate);
            const DspGraph* old = _pipeline->getGraph();
            if (u && len == 0) _pipeline->factoryGraph(u->graph);
            if (u && len > 0 && !graphUnpack(_rx->data(), _rx->size(), u->graph)) r.err = GRAPH_ERR_DATA;
            for (size_t i = 0; r.err == GRAPH_OK && u && old && i < u->graph.nNodes && nFresh < GRAPH_MAX_MODULES; i++) {
                const GraphNode& n = u->graph.node[i];
                const GraphNode* was = graphFindNode(*old, n.id);
                if (n.kind < BLOCK_TYPES && !(was && was->kind == n.kind)) fresh[nFresh++] = n.id;
            }
            if (r.err == GRAPH_OK) r = use(u.get());
        }
    }
    if (r.err != GRAPH_OK) { refuse(r, out); return -1; }
    out.sendAck(MODULE_ID_SYSTEM, 0);
    if (more) return -1;
    report(out);
    reportOrder(false, out);
#ifdef USING_SUB_OUT
    reportOrder(true, out);
#endif
    return nFresh;
}

void GraphControl::setOrder(bool sub, const uint8_t* ids, size_t n, UartProtocol& out) {
    bool ok = false;
    {
        Hold lock(_pipeline->graphLock());
        const DspGraph* g = _pipeline->getGraph();
        Update u(new (std::nothrow) DspPipeline::GraphUpdate);
        if (u && g) {
            u->graph = *g;
            ok = _pipeline->setOrder(u->graph, sub, ids, n);
            u->graph.namesSize = g->namesSize;          // a drawing from the chain order has none
            memcpy(u->graph.names, g->names, g->namesSize);
            ok = ok && use(u.get()).err == GRAPH_OK;
        }
    }
    if (!ok) LOG_WARN(TAG, "Chain order rejected (%d ids)", (int)n);
    out.sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);      // SYSTEM for the sub chain too: the app treats module 0x10 frames as sub state
    if (ok) report(out);
}

// Frames of [index][number of frames][up to 60 bytes]
static void sendFrames(UartProtocol& out, uint8_t cmd, const uint8_t* data, size_t size) {
    const size_t frames = (size + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA;
    for (size_t i = 0; i < frames; i++) {
        const size_t at = i * GRAPH_FRAME_DATA, n = size - at < GRAPH_FRAME_DATA ? size - at : GRAPH_FRAME_DATA;
        uint8_t f[2 + GRAPH_FRAME_DATA] = { (uint8_t)i, (uint8_t)frames };
        memcpy(f + 2, data + at, n);
        out.sendFrame(cmd, MODULE_ID_SYSTEM, f, (uint16_t)(2 + n));
    }
}

void GraphControl::report(UartProtocol& out) {
    std::unique_ptr<uint8_t[]> blob(new (std::nothrow) uint8_t[GRAPH_BLOB_MAX]);
    if (!blob) { LOG_ERROR(TAG, "Graph not reported: no memory"); return; }
    size_t  size = 0;
    {
        Hold lock(_pipeline->graphLock());
        if (const DspGraph* g = _pipeline->getGraph()) size = graphPack(*g, blob.get());
    }
    sendFrames(out, CMD_REPORT_GRAPH, blob.get(), size);
}

void GraphControl::reportBlocks(UartProtocol& out) {
    static_assert(GRAPH_FRAME_DATA % BLOCK_ENTRY == 0, "no entry may be split between two frames");
    uint8_t list[GRAPH_MAX_MODULES * BLOCK_ENTRY];
    size_t  size = 0;
    {
        Hold lock(_pipeline->graphLock());
        const DspGraph* g = _pipeline->getGraph();
        for (size_t i = 0; g && i < g->nNodes; i++) {
            const DspModule* m = g->node[i].kind < BLOCK_TYPES ? _pipeline->getModuleById(g->node[i].id) : nullptr;
            if (!m) continue;
            const uint16_t load = _pipeline->getLoad(*m);
            const uint8_t  e[BLOCK_ENTRY] = { m->getModuleId(), m->getBlockType(), (uint8_t)((m->isEnabled() ? 1 : 0) | (_pipeline->runs(*m) ? 2 : 0)),
                                              (uint8_t)load, (uint8_t)(load >> 8) };
            memcpy(list + size, e, sizeof(e));
            size += sizeof(e);
        }
    }
    sendFrames(out, CMD_REPORT_BLOCKS, list, size);
}

void GraphControl::reportOrder(bool sub, UartProtocol& out) {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES];
    bool plain = false;
    {
        Hold lock(_pipeline->graphLock());
        const DspGraph* g = _pipeline->getGraph();
        plain = g && _pipeline->getChains(*g, m, s);
    }
    uint8_t p[2 + GRAPH_MAX_MODULES] = { 0, 0 };
    size_t  n = 0;
    if (plain) {
        // Locked: the first three of the main chain and Post Gain, or only Sub Gain
        p[0] = sub ? 0 : (uint8_t)DspPipeline::CHAIN_FIXED_HEAD;
        p[1] = 1;
#ifdef USING_SUB_OUT
        n = sub ? _pipeline->getSubChainLength() : _pipeline->getChainLength();
#else
        n = _pipeline->getChainLength();
#endif
        memcpy(p + 2, sub ? s : m, n);
    }
    out.sendFrame(CMD_REPORT_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM, p, (uint16_t)(2 + n));
}

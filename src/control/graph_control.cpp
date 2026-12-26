/**
 * @file graph_control.cpp
 * @brief See graph_control.h
 */
#include "graph_control.h"
#include <new>
#include "../utils/debug_log.h"

#define TAG "GRAPH"

struct GraphControl::Guard {
    std::atomic<uint32_t>& b;
    explicit Guard(std::atomic<uint32_t>& busy) : b(busy) { while (b.exchange(1, std::memory_order_acquire)) vTaskDelay(1); }
    ~Guard() { b.store(0, std::memory_order_release); }
};

GraphControl::Update GraphControl::current() {
    Update u(new (std::nothrow) DspPipeline::GraphUpdate);
    if (!u) return u;
    bool ok = false;
    onAudioTask([&]() { if (const DspGraph* g = _pipeline->getGraph()) { u->graph = *g; ok = true; } });
    if (!ok) u.reset();
    return u;
}

GraphResult GraphControl::use(DspPipeline::GraphUpdate* u) {
    if (!u || !_pipeline->getGraph()) return { GRAPH_ERR_MEMORY, 0xFF };
    const GraphResult r = _pipeline->prepareGraph(*u);
    if (r.err == GRAPH_OK) onAudioTask([&]() { _pipeline->useGraph(*u); });
    return r;
}

void GraphControl::refuse(GraphResult r, UartProtocol& out) {
    LOG_WARN(TAG, "Graph refused: error %d, block %d", (int)r.err, r.node);
    const uint8_t d[2] = { (uint8_t)r.err, r.node };
    out.sendAck(MODULE_ID_SYSTEM, 1, d, sizeof(d));
}

void GraphControl::setGraph(const uint8_t* data, size_t len, UartProtocol& out) {
    GraphResult r = { GRAPH_OK, 0xFF };
    {
        Guard g(_busy);
        if (len > 0) {
            if (!_rx) _rx.reset(new (std::nothrow) GraphReceiver);
            const GraphReceiver::State s = _rx ? _rx->push(data, len) : GraphReceiver::BAD;
            if (s == GraphReceiver::MORE) { out.sendAck(MODULE_ID_SYSTEM, 0); return; }
            if (s == GraphReceiver::BAD) r.err = _rx ? GRAPH_ERR_DATA : GRAPH_ERR_MEMORY;
        }
        if (r.err == GRAPH_OK) {
            Update u(new (std::nothrow) DspPipeline::GraphUpdate);
            if (u && len == 0) _pipeline->factoryGraph(u->graph);
            if (u && len > 0 && !graphUnpack(_rx->data(), _rx->size(), u->graph)) r.err = GRAPH_ERR_DATA;
            else r = use(u.get());
        }
    }
    if (r.err != GRAPH_OK) { refuse(r, out); return; }
    out.sendAck(MODULE_ID_SYSTEM, 0);
    report(out);
    reportOrder(false, out);
#ifdef USING_SUB_OUT
    reportOrder(true, out);
#endif
}

void GraphControl::setOrder(bool sub, const uint8_t* ids, size_t n, UartProtocol& out) {
    bool ok;
    {
        Guard g(_busy);
        Update u = current();
        ok = u && _pipeline->setOrder(u->graph, sub, ids, n) && use(u.get()).err == GRAPH_OK;
    }
    if (!ok) LOG_WARN(TAG, "Chain order rejected (%d ids)", (int)n);
    out.sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);      // SYSTEM for the sub chain too: the app treats module 0x10 frames as sub state
    if (ok) report(out);
}

void GraphControl::report(UartProtocol& out) {
    uint8_t blob[GRAPH_BLOB_MAX];
    size_t  size = 0;
    onAudioTask([&]() { if (const DspGraph* g = _pipeline->getGraph()) size = graphPack(*g, blob); });
    const size_t frames = (size + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA;
    for (size_t i = 0; i < frames; i++) {
        const size_t at = i * GRAPH_FRAME_DATA, n = size - at < GRAPH_FRAME_DATA ? size - at : GRAPH_FRAME_DATA;
        uint8_t f[2 + GRAPH_FRAME_DATA] = { (uint8_t)i, (uint8_t)frames };
        memcpy(f + 2, blob + at, n);
        out.sendFrame(CMD_REPORT_GRAPH, MODULE_ID_SYSTEM, f, (uint16_t)(2 + n));
    }
}

void GraphControl::reportOrder(bool sub, UartProtocol& out) {
    uint8_t m[GRAPH_MAX_MODULES], s[GRAPH_MAX_MODULES];
    bool plain = false;
    onAudioTask([&]() { const DspGraph* g = _pipeline->getGraph(); plain = g && _pipeline->getChains(*g, m, s); });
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

// Edits of an effect graph for the tests
#pragma once
#include "effects/dsp_graph.h"

// A new effect on the wire that feeds `before`
static void insert(DspGraph& g, uint8_t id, uint8_t type, uint8_t before) {
    g.node[g.nNodes++] = { id, type, 0, 0, 2 };
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == before) { g.wire[g.nWires++] = { id, before, 0, 0, 0 }; g.wire[i].dst = id; return; }
}
// Closes the gap
static void removeNode(DspGraph& g, uint8_t id) {
    uint8_t src = 0xFF;
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == id) { src = g.wire[i].src; g.wire[i] = g.wire[--g.nWires]; break; }
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].src == id) g.wire[i].src = src;
    for (int i = 0; i < g.nNodes; i++) if (g.node[i].id == id) { g.node[i] = g.node[--g.nNodes]; break; }
    g.node[g.nNodes] = {}; g.wire[g.nWires] = {};
}

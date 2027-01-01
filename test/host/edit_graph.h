// Edits of an effect graph for the tests
#pragma once
#include <string.h>
#include <array>
#include "effects/dsp_graph.h"

// The types of effects there are: all but 6, which was Virtual Bass, and 15, one side of a crossover
static constexpr auto TYPES = [] {
    std::array<uint8_t, BLOCK_TYPES - 3> all{};
    size_t n = 0;
    for (uint8_t t = 1; t < BLOCK_TYPES; t++) if (t != BLOCK_OLD_VIRTUAL_BASS && t != BLOCK_OLD_CROSSOVER) all[n++] = t;
    return all;
}();

// A new effect on the wire that feeds `before`; `out`: the output of a crossover that goes on
static void insert(DspGraph& g, uint8_t id, uint8_t type, uint8_t before, uint8_t out = 0) {
    g.node[g.nNodes++] = { id, type, 0, 0, 2 };
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == before) { g.wire[g.nWires++] = { id, before, 0, 0, 0, out }; g.wire[i].dst = id; return; }
}
// A mixer on the wire that feeds `before`: what came there on input 0, `dry` on input 1
static void insertMixer(DspGraph& g, uint8_t id, uint8_t before, uint8_t dry, int16_t gain = 0, uint8_t flags = 0) {
    insert(g, id, GRAPH_KIND_MIXER, before);
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == id) g.wire[i].gainQ88 = gain;
    g.wire[g.nWires++] = { dry, id, 1, flags, gain };
}
// A name for a block that has none
static void setName(DspGraph& g, uint8_t id, const char* name) {
    const size_t n = strlen(name);
    g.names[g.namesSize] = id; g.names[g.namesSize + 1] = (uint8_t)n;
    memcpy(g.names + g.namesSize + 2, name, n);
    g.namesSize = (uint16_t)(g.namesSize + 2 + n);
}
// Closes the gap
static void removeNode(DspGraph& g, uint8_t id) {
    uint8_t src = 0xFF, out = 0;
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == id) { src = g.wire[i].src; out = g.wire[i].out; g.wire[i] = g.wire[--g.nWires]; break; }
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].src == id) { g.wire[i].src = src; g.wire[i].out = out; }
    for (int i = 0; i < g.nNodes; i++) if (g.node[i].id == id) { g.node[i] = g.node[--g.nNodes]; break; }
    g.node[g.nNodes] = {}; g.wire[g.nWires] = {};
}
// What came on input 0 goes straight on
static void removeMixer(DspGraph& g, uint8_t id) {
    for (int i = g.nWires; i-- > 0;) if (g.wire[i].dst == id && g.wire[i].pin) { g.wire[i] = g.wire[--g.nWires]; g.wire[g.nWires] = {}; }
    removeNode(g, id);
}

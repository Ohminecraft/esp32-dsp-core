/**
 * @file dsp_blocks.h
 * @brief Effect blocks created at run time, and the parameters of any effect block as bytes.
 *
 * Record of one block, little-endian, the unit presets are made of:
 *   [id][type][flags][length of the head][number of items][length of an item][head ...][items ...]
 * Flags: bit 0 = enabled, bit 1 = FilterForm of its filters.
 * Items are what an effect has several of: EQ bands, DRC bands, ISF presets. A new parameter goes to the end of the head or
 * of the item, so records stay readable in both directions: what the reader does not know is skipped, what the record does
 * not have gets a neutral value, never a leftover of the settings before.
 *
 * Hidden parameters are those that only the CLI shows, as <block>.adv: they are part of the record like all the others, and also have
 * a number, in the order in which head() lists them. Over the wire they are the parameters from PARAM_HIDDEN on.
 *
 * Nothing here is for the audio path: applyBlock() designs filters, createBlock() allocates.
 */
#ifndef DSP_BLOCKS_H
#define DSP_BLOCKS_H

#include "dsp_module.h"

#define BLOCK_RECORD_HEADER 6
#define BLOCK_RECORD_MAX    (BLOCK_RECORD_HEADER + 16 + ISF_MAX_PRESETS * (4 + 8 * MAX_EQ_BANDS))    // the ISF, the largest one

// Internal RAM that has to stay free for tasks, WiFi and serial. A block that would go below it is refused.
#define BLOCK_HEAP_RESERVE  (24 * 1024)
// ... and while WiFi runs, which has taken its share then
#define BLOCK_HEAP_RESERVE_WIFI  (12 * 1024)
void   setWifiRunning(bool on);
size_t blockHeapReserve();
// What the port of the second input takes when a graph has one: the DMA buffers and their descriptors
#define AUX_PORT_BYTES      (DSP_DMA_BUFFER_COUNT * (DSP_FRAME_SAMPLES * 4 + 64))

/** A block of its own on the heap with factory values. nullptr: unknown type, or too little internal RAM left. */
DspModule* createBlock(uint8_t type, uint8_t id, int32_t sampleRate);
/** What a GRAPH_OP_GAIN or GRAPH_OP_ADD step runs (mix_input.h). nullptr: no memory. */
DspModule* createMixInput(const GraphStep& s);
/** Only for blocks from these two that no task uses any more. */
void       destroyBlock(DspModule* m);

/** Returns the length of the record, 0 when `cap` is too small. */
size_t packBlock(DspModule& m, uint8_t* out, size_t cap);
/** `rec` must come from a block of the same type, see findRecord(). `m` in use: only on the audio task, between blocks. */
void   applyBlock(DspModule& m, const uint8_t* rec, size_t len);
/** The record of a block among those of a preset, nullptr: none. For a crossover also the one of an old crossover. */
const uint8_t* findRecord(const uint8_t* records, size_t size, uint8_t id, uint8_t type, size_t& len);
/** The graph of a preset from before January 2027: each BLOCK_OLD_CROSSOVER becomes a crossover with two ways of which only the output
 *  that it was is wired. */
void   newCrossovers(DspGraph& g, const uint8_t* records, size_t size);
/** Factory values, including whether the block is on. */
void   resetBlock(DspModule& m);

/** Hidden parameter `number` of a block, from 0. false: it has none with this number. */
bool   getHidden(DspModule& m, int number, float& value);
/** The same way, limited to its range. Only on the audio task, between blocks. */
bool   setHidden(DspModule& m, int number, float value);

#endif // DSP_BLOCKS_H

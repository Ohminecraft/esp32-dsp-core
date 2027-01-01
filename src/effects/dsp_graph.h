/**
 * @file dsp_graph.h
 * @brief The effect graph: blocks and wires, and the compiler that turns them into a list of steps for the audio task.
 *
 *   DspGraph      what the user draws: nodes (ports, effects, mixer, mono) and wires, always stereo
 *   compileGraph  checks it and produces a GraphProgram, or says what is wrong and at which node
 *   GraphProgram  steps in execution order, each working on numbered stereo buffers. Nothing to decide at run time.
 *
 * Every node has an ID of its own, and any number of them can have the same type: see BlockType and BLOCK_ID_*.
 *
 * Rules checked by the compiler:
 *   - one IN, one OUT and (with a sub output) one OUT_SUB; at most one IN_AUX, the second input
 *   - IN -> MM Param Gain -> Pre EQ is fixed at the head, only a mixer may stand behind IN (for the second input); OUT is fed by Post Gain, OUT_SUB by Sub Gain, with nothing but
 *     limiters between them
 *   - no loops, no open input on the way to an output (blocks that reach no output are ignored)
 *
 * The sub is stereo unless a Mono block is on its way. For an output with one channel the compiler puts one there. The delay
 * that aligns it with the mains sits where the sub leaves the main path. If it does so at several places: at the first Mono
 * block all of them go through, else behind the mixer where they come together.
 *
 * A mixer adds up its inputs as they are finished, so any number of parallel branches needs three buffers. An input that can be
 * earlier than another one, because of blocks with a lookahead, has a delay line: graphPlanDelays() sets them for every block.
 *
 * A crossover has an output for each of its bands (GRAPH_MAX_OUTPUTS). Each one that leads somewhere becomes a step of its own, as
 * if it were a block with the same input, so the bands can go to different outputs and run on different cores.
 *
 * Dual core: the steps form two lanes, "main" (everything the main output needs, plus what must come before it) and
 * "sub". Any prefix of the main lane together with a prefix of the sub lane can run on core 0 with the rest one block
 * later on core 1, as long as graphClampCut() accepts the pair.
 *
 * Plain C++ without Arduino or FreeRTOS: see test/host/test_graph.cpp.
 */
#ifndef DSP_GRAPH_H
#define DSP_GRAPH_H

#include <stddef.h>
#include <stdint.h>
#include "config.h"
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"      // CONFIG_IDF_TARGET_ESP32: every file must see the same limits below
#endif

class DspModule;

/** What a block does. Stored in presets and known to the app: never renumber, append only. */
enum BlockType : uint8_t {
    BLOCK_VOLUME = 1,
    BLOCK_EQ,
    BLOCK_COMPANDER,
    BLOCK_EXCITER,
    BLOCK_DYNAMIC_BASS,
    BLOCK_OLD_VIRTUAL_BASS,            // removed in December 2026, see graphUnpack()
    BLOCK_DYNAMIC_EQ,
    BLOCK_ISF,
    BLOCK_LEFTRIGHT_EQ,
    BLOCK_DRC,
    BLOCK_BASS_ENHANCER,
    BLOCK_DC_BLOCKER,
    BLOCK_LIMITER,
    BLOCK_DELAY,
    BLOCK_OLD_CROSSOVER,               // one side of a crossover per block, until January 2027: see newCrossovers() in dsp_blocks.h
    BLOCK_LOUDNESS,
    BLOCK_LEVELER,
    BLOCK_STEREO_WIDTH,
    BLOCK_CROSSOVER,
    BLOCK_TYPES                        // one past the last
};

// Block IDs: the address of a block in commands, presets and the CLI
//   0x01..0x14  built-in blocks (MODULE_ID_* in config.h), up to 0x1F reserved for more of them. 0x0F and 0x15 were Virtual Bass.
#define BLOCK_ID_ADDED       0x20      // ..0x7F: added by the user, any type
#define BLOCK_ID_PORT        0x80      // ..0xFE: ports, Mono and mixers

/** Type of a built-in block; 0: no built-in block has this ID. */
uint8_t builtinType(uint8_t id);

// Kinds of a node: a BlockType, or
#define GRAPH_KIND_IN        0x80
#define GRAPH_KIND_OUT       0x81
#define GRAPH_KIND_OUT_SUB   0x82
#define GRAPH_KIND_MIXER     0x83
#define GRAPH_KIND_MONO      0x84      // (L+R)/2 on both channels
#define GRAPH_KIND_IN_AUX    0x85      // the second input

#define GRAPH_MAX_PINS       4         // inputs of a mixer
#define GRAPH_MAX_OUTPUTS    3         // outputs of a crossover: low, mid, high. Every other block has one.
#define GRAPH_NAME_MAX       32        // bytes of a name
#ifdef CONFIG_IDF_TARGET_ESP32         // static RAM is nearly full there
  #define GRAPH_MAX_NODES    32
  #define GRAPH_MAX_WIRES    40
  #define GRAPH_MAX_MODULES  22        // effects (every node but ports, Mono and mixers); each output of a crossover that is used counts
  #define GRAPH_MAX_STEPS    32
#else
  #define GRAPH_MAX_NODES    48
  #define GRAPH_MAX_WIRES    64
  #define GRAPH_MAX_MODULES  40
  #define GRAPH_MAX_STEPS    64        // not more: step masks have 64 bits
#endif

// Stereo buffers of one block: three for parallel branches (what they start from, their sum, the one at work), one more for the
// sub. Two plain chains need one each, and that is all the classic ESP32 has room for: no mixers there (GRAPH_MAX_LINES 0).
#ifndef GRAPH_MAX_BUFFERS
  #ifdef CONFIG_IDF_TARGET_ESP32
    #ifdef USING_SUB_OUT
      #define GRAPH_MAX_BUFFERS 2
    #else
      #define GRAPH_MAX_BUFFERS 1
    #endif
  #elif defined(USING_SUB_OUT)
    #define GRAPH_MAX_BUFFERS 4
  #else
    #define GRAPH_MAX_BUFFERS 3
  #endif
#endif
#ifdef CONFIG_IDF_TARGET_ESP32
  #define GRAPH_MAX_LINES    0
#else
  #define GRAPH_MAX_LINES    8         // mixer inputs with a delay line
#endif
#define GRAPH_AUX_BUFFER     7         // the block of the second input: only read, and none of the GRAPH_MAX_BUFFERS
#define GRAPH_SLOTS          (GRAPH_AUX_BUFFER + 1)
#define GRAPH_MAX_GAIN_DB    24.0f     // of a mixer input

// x, y: place in the drawing, in steps of its grid. num: bits 0-5 the 3 of "eq3", 0 = none; bits 6, 7 how the app has turned the block
struct GraphNode { uint8_t id, kind, x, y, num; };
// src, dst: node IDs; flags and gain (dB*256): mixer inputs only; out: which output of a crossover, else 0
struct GraphWire { uint8_t src, dst, pin, flags; int16_t gainQ88; uint8_t out = 0; };
#define GRAPH_WIRE_INVERT 1
#define GRAPH_WIRE_OFF    2
#define GRAPH_WIRE_EARLY  4             // does not wait for the inputs that come later because of a lookahead

// What the user calls the blocks, one after another: [ID][length 1..GRAPH_NAME_MAX][UTF-8], not in every graph and not for every
// block. Only the app shows them.
#define GRAPH_NAMES_MAX      (GRAPH_MAX_NODES * (2 + GRAPH_NAME_MAX))
// How the user has laid wires by hand. Only the app reads it: packCourses() in graph-core.js.
#define GRAPH_COURSES_MAX    512

struct DspGraph {
    uint8_t   nNodes, nWires;
    uint16_t  namesSize;
    GraphNode node[GRAPH_MAX_NODES];
    GraphWire wire[GRAPH_MAX_WIRES];
    uint8_t   names[GRAPH_NAMES_MAX];
    uint16_t  coursesSize;
    uint8_t   courses[GRAPH_COURSES_MAX];
};

enum GraphError : uint8_t {
    GRAPH_OK = 0,
    GRAPH_ERR_LIMIT,             // too many nodes, wires or effects (or outputs of crossovers)
    GRAPH_ERR_NODE,              // unknown kind, ID used twice, or an ID that does not fit the kind
    GRAPH_ERR_MODULE,            // not in this firmware: unknown type or built-in ID, or no second input
    GRAPH_ERR_PORT,              // IN / OUT / OUT_SUB missing, a port used twice, or no sub output in this firmware
    GRAPH_ERR_WIRE,              // wire to a node or pin, or from an output, that does not exist
    GRAPH_ERR_PIN_USED,          // two wires on one input
    GRAPH_ERR_OPEN_INPUT,
    GRAPH_ERR_LOOP,
    GRAPH_ERR_LOCKED,            // a fixed block is not in its place
    GRAPH_ERR_SUB_MONO,          // older firmware: the sub leaves the main path at several places and has no common Mono block
    GRAPH_ERR_BUFFERS,           // too many parallel branches, or a mixer on a chip without memory for them
    GRAPH_ERR_STEPS,
    GRAPH_ERR_DATA,              // transfer incomplete or damaged
    GRAPH_ERR_MEMORY
};
struct GraphResult { GraphError err; uint8_t node; };         // node: ID of the block to look at (0xFF: none)

struct GraphLimits {
    uint8_t  buffers;            // 1..GRAPH_AUX_BUFFER
    bool     sub;                // firmware has a sub output (and the built-in sub blocks)
    bool     monoSub;            // it has one channel: a sub path without a Mono block gets one
    uint8_t  lines;              // up to GRAPH_MAX_LINES; 0: no mixers
    bool     aux;                // firmware has a second input
};

enum GraphOp : uint8_t {
    GRAPH_OP_MODULE,             // module in place on buffer dst
    GRAPH_OP_COPY,               // dst = src (the same buffer: only with `align`)
    GRAPH_OP_MONO,               // dst = (L+R)/2 of src
    GRAPH_OP_GAIN,               // dst = gain * src
    GRAPH_OP_ADD                 // dst += gain * src
};
#define GRAPH_USE_MAIN 1
#define GRAPH_USE_SUB  2

struct GraphStep {
    uint8_t    op, dst, src;
    uint8_t    use;              // GRAPH_USE_*: which outputs need this step
    uint8_t    block;            // block ID (GRAPH_OP_MODULE), or that of the mixer (GRAPH_OP_GAIN, GRAPH_OP_ADD)
    uint8_t    align;            // GRAPH_OP_MONO or GRAPH_OP_COPY: the sub alignment delay sits here
    uint8_t    pin;              // mixer: its input; GRAPH_OP_MODULE: the output of the block that this step makes, see DspModule::part()
    uint8_t    late;             // mixer: another input can have up to this many blocks with a lookahead more; 0: no delay line
    uint8_t    line;             // number of the delay line, if late
    float      gain;
    bool       early;       // mixer: GRAPH_WIRE_EARLY. Like the gain it can change while the program runs
    DspModule* m;                // filled in by the pipeline
};

struct GraphProgram {
    uint8_t   nSteps;
    uint8_t   nBuffers;
    uint8_t   mainBuf, subBuf;                    // where the outputs are after the last step
    uint8_t   nMain, nSub;                        // modules in each lane
    uint8_t   nLines;
    GraphStep step[GRAPH_MAX_STEPS];
    uint8_t   laneMain[GRAPH_MAX_MODULES];        // step index of the n-th module of the lane
    uint8_t   laneSub[GRAPH_MAX_MODULES];
    uint8_t   subNeeds[GRAPH_MAX_MODULES + 1];    // j sub modules on core 0 need at least this many main modules there
    uint64_t  allMask, mainMask;                  // bit n = step n; mainMask: steps to run while the sub is off
    uint64_t  cutMain[GRAPH_MAX_MODULES + 1];     // steps on core 0 with the first k main modules there
    uint64_t  cutSub[GRAPH_MAX_MODULES + 1];
};

/** `p` is only valid when the result is GRAPH_OK. Not for the audio path of a running block (about 1.5 KB of stack). */
GraphResult compileGraph(const DspGraph& g, const GraphLimits& lim, GraphProgram& p);

/** The graph of two plain chains (IDs of built-in blocks in order); the sub leaves the main chain after its first `tap`
 *  blocks. nSub 0: no sub. */
void graphFromChains(const uint8_t* mainIds, size_t nMain, const uint8_t* subIds, size_t nSub, size_t tap, DspGraph& g);

/** Reads two plain chains back from any drawing of them; `tap` as above, 2 or 3 (0: no sub). false: the graph is
 *  something else (another sub source, parallel branches, loose blocks). Both arrays need GRAPH_MAX_MODULES entries. */
bool graphToChains(const DspGraph& g, uint8_t* mainIds, size_t& nMain, uint8_t* subIds, size_t& nSub, size_t& tap);

// Storage and transfer format, little-endian:
//   header 8 bytes  [version][nodes][wires][flags][size of the courses u16][CRC-16 of all other bytes]
//   node   5 bytes  [id][kind][x][y][num]
//   wire   5 bytes  [source][destination][input pin, bits 3-4 = output of the source, bit 7 = inverted, bit 6 = off, bit 5 = early][gain int16, dB*256]
//   names           see DspGraph, up to the courses or the end: version 3. A graph without names is written as version 2, which has none.
//   courses         see DspGraph, up to the end: version 4, only written if there are any
// A Virtual Bass, which older firmware had, is left out by graphUnpack(): what fed it feeds what it fed.
// Version 1 is still read. Firmware without added blocks wrote it: nodes of 4 bytes, where the ID is only the place in
// the list and a kind below 0x80 is a module ID.
// Without the flag GRAPH_FLAG_STEREO_SUB the graph is from before the sub output had two channels. The sub was mono then
// with any drawing, so graphUnpack() adds the Mono block that a sub path without one was played with.
#define GRAPH_BLOB_VERSION 4
#define GRAPH_FLAG_STEREO_SUB 1
#define GRAPH_FLAG_COURSES    2      // written, never read: tells the app that this firmware keeps them
#define GRAPH_FLAG_OUTPUTS    4      // the same: it has the crossover with several outputs
#define GRAPH_FLAG_EQ_TYPES   8      // the same: EQ bands from Butterworth to all-pass, with slopes (helper/eq_band.h)
#define GRAPH_BLOB_BARE    (8 + 5 * GRAPH_MAX_NODES + 5 * GRAPH_MAX_WIRES)      // without names and courses
#define GRAPH_BLOB_MAX     (GRAPH_BLOB_BARE + GRAPH_NAMES_MAX + GRAPH_COURSES_MAX)
size_t graphPack(const DspGraph& g, uint8_t* out);                       // returns the size, at most GRAPH_BLOB_MAX
bool   graphUnpack(const uint8_t* in, size_t len, DspGraph& g);          // false: damaged. The graph itself is not checked

/** nullptr: no node with this ID. */
const GraphNode* graphFindNode(const DspGraph& g, uint8_t id);

/** The inputs that an output gets something from: GRAPH_INPUT_*. An input of a mixer that is off lets nothing through. */
#define GRAPH_INPUT_MAIN 1
#define GRAPH_INPUT_AUX  2
uint8_t graphInputs(const DspGraph& g);
/** Does what block `from` makes reach the input of block `to`? The same about an input that is off. */
bool graphFeeds(const DspGraph& g, uint8_t from, uint8_t to);

/** Limit a wanted core split to one that is allowed: k main modules (at least 2) and j sub modules on core 0. */
void graphClampCut(const GraphProgram& p, size_t& k, size_t& j);

/** Factor of a mixer input: 0 when it is off, negative when it is inverted, at most GRAPH_MAX_GAIN_DB. */
float graphWireGain(const GraphWire& w);

struct GraphDelays {
    uint16_t line[GRAPH_MAX_LINES + 1];           // frames each delay line has to wait
    int32_t  sub;                                 // frames the mains arrive later than the sub
    int32_t  total;                               // until the last output has the sound of now
};
/** lat[n]: what the module of step n delays now, in frames. */
void graphPlanDelays(const GraphProgram& p, const uint16_t* lat, GraphDelays& out);

/** Run a COPY, MONO, GAIN or ADD step on n stereo frames. */
void graphRunUtility(const GraphStep& s, float* const* buf, size_t n);

#endif // DSP_GRAPH_H

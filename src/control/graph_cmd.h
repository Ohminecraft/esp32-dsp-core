/**
 * @file graph_cmd.h
 * @brief Protocol for sending the effect graph (effects/dsp_graph.h) between the control app and the device.
 *
 *  app -> device  CMD_SET_GRAPH (module SYSTEM)     one frame of a graph; no payload = back to the factory graph
 *  app -> device  CMD_GET_GRAPH (module SYSTEM)     no payload, the device answers with CMD_REPORT_GRAPH frames
 *  device -> app  CMD_REPORT_GRAPH (module SYSTEM)  one frame of a graph. Also inside every GET_ALL_STATE dump.
 *
 * Frame: [index][number of frames][up to 60 bytes], index from 0. The joined data is the blob of graphPack(), which is
 * also part of what a preset slot stores (preset_manager.cpp).
 *
 * Every CMD_SET_GRAPH frame gets an ACK: 0 = taken; after the last frame 0 = the graph is accepted (the output fades out,
 * switches and fades in, well below 0.1 s). Then follow the reports of the graph and the chain orders, the parameters of
 * the blocks that are new in it (factory values, as frames of the state dump) and the list of blocks. A refused graph
 * changes nothing: [1][GraphError][node ID, 0xFF = none].
 *
 *  app -> device  CMD_GET_BLOCKS (module SYSTEM)     no payload
 *  device -> app  CMD_REPORT_BLOCKS (module SYSTEM)  every effect of the graph. Also inside every GET_ALL_STATE dump.
 *
 * Frame: [index][number of frames] and up to 12 times [ID][BlockType][flags][load u16]. Flags: bit 0 = switched on,
 * bit 1 = running (on, connected, and not on the way to a sub output that is off). Load: what the block needed when it ran
 * last, in 0.1 % of one core; 0 = it never ran.
 *
 *  app -> device  CMD_GET_CORE_LOAD (module SYSTEM)     no payload
 *  device -> app  CMD_REPORT_CORE_LOAD (module SYSTEM)  [core 0 u16][core 1 u16]: time each core needed for its part of the
 *                 last audio block, in 0.1 % of the time there is; CORE_NOT_USED = it does no audio
 *
 * All other commands address a block by its ID in the MODULE byte, added blocks (0x20..0x7F) like built-in ones.
 */
#ifndef GRAPH_CMD_H
#define GRAPH_CMD_H

#include <string.h>
#include "../effects/dsp_graph.h"

#ifndef CMD_SET_GRAPH
#define CMD_SET_GRAPH     0x5B
#endif
#ifndef CMD_GET_GRAPH
#define CMD_GET_GRAPH     0x5C
#endif
#ifndef CMD_REPORT_GRAPH
#define CMD_REPORT_GRAPH  0x5D
#endif
#ifndef CMD_GET_BLOCKS
#define CMD_GET_BLOCKS    0x5E
#endif
#ifndef CMD_REPORT_BLOCKS
#define CMD_REPORT_BLOCKS 0x5F
#endif
#ifndef CMD_GET_CORE_LOAD
#define CMD_GET_CORE_LOAD 0x60
#endif
#ifndef CMD_REPORT_CORE_LOAD
#define CMD_REPORT_CORE_LOAD 0x61
#endif
#define CORE_NOT_USED     0xFFFF

#define GRAPH_FRAME_DATA  60
#define GRAPH_FRAMES_MAX  ((GRAPH_BLOB_MAX + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA)
#define BLOCK_ENTRY       5             // bytes per block in CMD_REPORT_BLOCKS

/** Joins the frames of one transfer. Frames must arrive in order; index 0 starts again. */
class GraphReceiver {
public:
    enum State { BAD, MORE, DONE };
    State push(const uint8_t* frame, size_t len) {
        const size_t n = len - 2;
        if (len < 3 || n > GRAPH_FRAME_DATA) return stop();
        if (frame[0] == 0) { _next = 0; _count = frame[1]; _size = 0; }
        if (_count == 0 || _count > GRAPH_FRAMES_MAX || frame[0] != _next || frame[1] != _count || _size + n > sizeof(_buf)) return stop();
        memcpy(_buf + _size, frame + 2, n);
        _size += n;
        if (++_next < _count) return MORE;
        _count = 0;                                 // the next transfer has to start with frame 0
        return DONE;
    }
    const uint8_t* data() const { return _buf; }
    size_t size() const { return _size; }

private:
    State stop() { _count = 0; return BAD; }
    uint8_t _buf[GRAPH_BLOB_MAX];
    size_t  _size = 0;
    uint8_t _next = 0, _count = 0;                  // _count 0: no transfer running
};

#endif // GRAPH_CMD_H

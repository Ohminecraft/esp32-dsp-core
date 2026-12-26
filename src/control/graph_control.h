/**
 * @file graph_control.h
 * @brief Commands that change or report the effect graph (graph_cmd.h) and, on top of it, the chain order (chain_cmd.h).
 *
 * Runs on the task that received the command (control task or async_tcp), never on the audio task: a graph is received,
 * checked and compiled here, and the audio task only takes the result over between two blocks.
 *
 * Commands can come from two tasks: DspPipeline::graphLock() keeps them apart. Nothing is sent while it is held, because a
 * state dump on the other task has the wire (UartProtocol::startBatch()) and waits for the lock.
 */
#ifndef GRAPH_CONTROL_H
#define GRAPH_CONTROL_H

#include <memory>
#include "graph_cmd.h"
#include "chain_cmd.h"
#include "uart_protocol.h"
#include "../effects/dsp_pipeline.h"
#include "../utils/audio_cmd_queue.h"

class GraphControl {
public:
    void init(DspPipeline* pipeline, AudioCmdQueue* aq) { _pipeline = pipeline; _aq = aq; }

    /** CMD_SET_GRAPH: one frame, or no data = the factory graph. Sends the ACK, and after a change the reports of the graph
     *  and the chain orders. Returns -1 as long as no new graph is in use, else the number of blocks that are new in it:
     *  their IDs are in `fresh` (GRAPH_MAX_MODULES entries), and the app does not know their parameters yet. */
    int  setGraph(const uint8_t* data, size_t len, UartProtocol& out, uint8_t* fresh);
    /** CMD_SET_CHAIN_ORDER. Refused (ACK 1) while the graph is something else than two plain chains. */
    void setOrder(bool sub, const uint8_t* ids, size_t n, UartProtocol& out);

    void report(UartProtocol& out);                    // CMD_REPORT_GRAPH frames
    void reportBlocks(UartProtocol& out);              // CMD_REPORT_BLOCKS frames
    /** CMD_REPORT_CHAIN_ORDER of one chain; [0][0] without IDs when the graph is not two plain chains. */
    void reportOrder(bool sub, UartProtocol& out);

private:
    typedef std::unique_ptr<DspPipeline::GraphUpdate> Update;

    GraphResult use(DspPipeline::GraphUpdate* u);      // holding graphLock()
    void refuse(GraphResult r, UartProtocol& out);

    DspPipeline*   _pipeline = nullptr;
    AudioCmdQueue* _aq = nullptr;
    std::unique_ptr<GraphReceiver> _rx;                // allocated by the first transfer
};

#endif // GRAPH_CONTROL_H

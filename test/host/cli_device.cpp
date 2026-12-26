// The device as a program for test_cli_graph.mjs: the command dispatcher, presets, graph and pipeline of the firmware behind
// protocol frames as hex lines on stdin and stdout.
#include <iostream>
#include <string>
#include "fake_control.h"

int main() {
    startDevice();
    for (std::string line; std::getline(std::cin, line);) {
        Bytes b;
        for (size_t i = 0; i + 1 < line.size(); i += 2) b.push_back((uint8_t)std::stoi(line.substr(i, 2), nullptr, 16));
        if (b.size() < 2) continue;
        for (const Frame& f : Frames(send(b[0], b[1], Bytes(b.begin() + 2, b.end())))) {
            printf("%02x%02x", f.cmd, f.module);
            for (uint8_t x : f.data) printf("%02x", x);
            printf("\n");
        }
        fflush(stdout);
        for (int i = 0; i < 4 || pl->graphBusy(); i++) {     // some sound: the graph switches and the blocks report their load
            float x[2 * DSP_FRAME_SIZE] = { 0.1f };
            pl->serviceGraph(true);
            pl->processFrame(x, DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
            pl->processSub(DSP_FRAME_SIZE);
#endif
        }
        pl->freeRetired();
    }
}

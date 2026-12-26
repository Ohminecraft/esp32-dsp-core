// The graph part of the firmware as a program: protocol frames as hex lines on stdin and stdout (see test_cli_graph.mjs).
#include <Arduino.h>
#include <iostream>
#include <string>
#include <vector>
#include "control/graph_control.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}
void UartProtocol::sendFrame(uint8_t cmd, uint8_t module, const uint8_t* d, uint16_t n) {
    printf("%02x%02x", cmd, module);
    for (uint16_t i = 0; i < n; i++) printf("%02x", d[i]);
    printf("\n"); fflush(stdout);
}
void UartProtocol::sendAck(uint8_t module, uint8_t status, const uint8_t* d, uint16_t n) {
    uint8_t b[8] = { status }; if (n) memcpy(b + 1, d, n);
    sendFrame(CMD_ACK_RESPONSE, module, b, n + 1);
}

int main() {
    DspPipeline* pl = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
    pl->init(48000, 2);
    UartProtocol uart; GraphControl gc;
    gc.init(pl, nullptr);
    for (std::string line; std::getline(std::cin, line);) {
        std::vector<uint8_t> b;
        for (size_t i = 0; i + 1 < line.size(); i += 2) b.push_back((uint8_t)std::stoi(line.substr(i, 2), nullptr, 16));
        if (b.size() < 2) continue;
        const uint8_t* d = b.data() + 2; const size_t n = b.size() - 2;
        const bool sub = b[1] == MODULE_ID_SUB_GAIN;
        switch (b[0]) {
            case CMD_SET_GRAPH:       gc.setGraph(d, n, uart); break;
            case CMD_GET_GRAPH:       gc.report(uart); break;
            case CMD_SET_CHAIN_ORDER: gc.setOrder(sub, d, n, uart); break;
            case CMD_GET_ALL_STATE: {
                const uint16_t m = pl->getEnableMask(); const uint8_t mask[2] = { (uint8_t)m, (uint8_t)(m >> 8) }, slot = 0;
                uart.sendFrame(CMD_REPORT_ENABLE_MASK, MODULE_ID_SYSTEM, mask, 2);
                gc.report(uart); gc.reportOrder(false, uart);
#ifdef USING_SUB_OUT
                const uint8_t sm = pl->getSubEnableMask(); uart.sendFrame(CMD_REPORT_ENABLE_MASK, MODULE_ID_SUB_GAIN, &sm, 1);
                gc.reportOrder(true, uart);
#endif
                uart.sendFrame(CMD_GET_CURRENT_PRESET_INDEX, MODULE_ID_SYSTEM, &slot, 1);
                uart.sendAck(MODULE_ID_SYSTEM, 0);
                break;
            }
        }
        pl->serviceGraph(true);
    }
}

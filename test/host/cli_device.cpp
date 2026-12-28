// The device as a program for test_cli_graph.mjs: the command dispatcher, presets, graph and pipeline of the firmware behind
// protocol frames as hex lines on stdin and stdout. With the argument "system" it has system settings, with "battery" an INA226 too,
// with both of them room for sounds.
#include <iostream>
#include <string>
#include "fake_control.h"
#include "audio/sound_player.h"
#include "control/panel.h"
#include <RotaryEncoder.h>

void pinMode(uint8_t, uint8_t) {}
int digitalRead(uint8_t) { return HIGH; }
long RotaryEncoder::getPosition() { return 0; }

int main(int argc, char** argv) {
    startDevice();
    g_panel.begin(pl, &pm, &pc, &q);
    BatteryMonitor battery;
    g_hasSystem = argc > 1;
    if (argc > 1 && g_sounds.begin(true)) pc.setSounds(&g_sounds);
    if (argc > 1 && std::string(argv[1]) == "battery") { INA226::present = true; INA226::volts = 11.4f; INA226::milliamps = 300.0f; battery.begin(41, 42); pc.setBatteryMonitor(&battery); }
    for (std::string line; std::getline(std::cin, line);) {
        Bytes b;
        for (size_t i = 0; i + 1 < line.size(); i += 2) b.push_back((uint8_t)std::stoi(line.substr(i, 2), nullptr, 16));
        if (b.size() < 2) continue;
        Frames all = send(b[0], b[1], Bytes(b.begin() + 2, b.end()));
        g_sent.clear();
        while (g_sounds.writing()) g_sounds.service(true, uart);
        all.insert(all.end(), g_sent.begin(), g_sent.end());
        for (const Frame& f : all) {
            printf("%02x%02x", f.cmd, f.module);
            for (uint8_t x : f.data) printf("%02x", x);
            printf("\n");
        }
        fflush(stdout);
        battery.update();
        for (int i = 0; i < 4 || pl->graphBusy(); i++) {     // some sound: the graph switches and the blocks report their load
            float x[2 * DSP_FRAME_SIZE] = { 0.1f }, aux[2 * DSP_FRAME_SIZE] = { 0.1f };
            pl->serviceGraph(true);
            pl->processFrame(x, DSP_FRAME_SIZE, aux);
#ifdef USING_SUB_OUT
            pl->processSub(DSP_FRAME_SIZE);
#endif
        }
        pl->freeRetired();
    }
}

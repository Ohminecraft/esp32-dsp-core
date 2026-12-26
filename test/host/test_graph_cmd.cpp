// Commands for the effect graph and the chain order, with the real pipeline and command queue and a running audio task.
#include <Arduino.h>
#include <memory>
#include <thread>
#include <vector>
#include "control/graph_control.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  commands: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

typedef std::vector<uint8_t> Bytes;
struct Frame { uint8_t cmd, module; Bytes data; };
static std::vector<Frame> g_sent;
void UartProtocol::sendFrame(uint8_t cmd, uint8_t module, const uint8_t* d, uint16_t n) { g_sent.push_back({ cmd, module, Bytes(d, d + n) }); }
void UartProtocol::sendAck(uint8_t module, uint8_t status, const uint8_t* d, uint16_t n) {
    Bytes b{ status }; b.insert(b.end(), d, d + n); sendFrame(CMD_ACK_RESPONSE, module, b.data(), (uint16_t)b.size());
}

static UartProtocol uart;
static DspPipeline* pl;
static AudioCmdQueue q;
static GraphControl gc;

static std::vector<Frame> sent(uint8_t cmd) { std::vector<Frame> v; for (const Frame& f : g_sent) if (f.cmd == cmd) v.push_back(f); return v; }
static Bytes ack() { const auto a = sent(CMD_ACK_RESPONSE); return a.size() == 1 && a[0].module == MODULE_ID_SYSTEM ? a[0].data : Bytes{ 99 }; }
static bool same(const DspGraph& a, const DspGraph& b) { return !memcmp(&a, &b, sizeof(a)); }
static DspGraph reported() {
    GraphReceiver rx; DspGraph g = {};
    for (const Frame& f : sent(CMD_REPORT_GRAPH)) if (rx.push(f.data.data(), f.data.size()) == GraphReceiver::DONE) graphUnpack(rx.data(), rx.size(), g);
    return g;
}
static Bytes order(bool sub) { g_sent.clear(); gc.reportOrder(sub, uart); return g_sent.at(0).data; }
// Sends a graph frame by frame; false as soon as one is refused
static bool send(const DspGraph& g, size_t frames = 99) {
    uint8_t b[GRAPH_BLOB_MAX]; const size_t n = graphPack(g, b), cnt = (n + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA;
    for (size_t i = 0; i < cnt && i < frames; i++) {
        Bytes f{ (uint8_t)i, (uint8_t)cnt }; f.insert(f.end(), b + i * GRAPH_FRAME_DATA, b + std::min(n, (i + 1) * GRAPH_FRAME_DATA));
        g_sent.clear(); gc.setGraph(f.data(), f.size(), uart);
        if (ack() != Bytes{ 0 }) return false;
    }
    return true;
}
static uint8_t idOf(const DspGraph& g, uint8_t kind) { for (int i = 0; i < g.nNodes; i++) if (g.node[i].kind == kind) return g.node[i].id; return 0xFF; }

int main() {
    pl = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
    pl->init(48000, 2);
    gc.init(pl, &q);
    std::atomic<bool> stop{ false };
    std::atomic<int> heard{ 0 };                            // switches made while the output was not silent
    std::thread audio([&] {                                 // the loop of audioTask, without the sound
        int level = 3; uint32_t prog = 0;
        while (!stop) {
            const bool busy = pl->graphBusy();
            level = busy ? std::max(0, level - 1) : 3;
            q.drain();
            pl->serviceGraph(level == 0);
            const uint32_t v = pl->getChainOrderVersion();
            if (v != prog && prog && level) heard++;
            prog = v;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });
    auto idle = [&] { for (int i = 0; i < 500 && pl->graphBusy(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(1)); return !pl->graphBusy(); };
    std::this_thread::sleep_for(std::chrono::milliseconds(20));

    DspGraph factory; pl->factoryGraph(factory);
    gc.report(uart); check(same(reported(), factory), "report: the factory graph after start");

    // Chain order, as the app sends it
    const Bytes all = order(false);
    check(all.size() > 5 && all[0] == 3 && all[1] == 1 && all[2] == MODULE_ID_MMPARAM_GAIN && all.back() == MODULE_ID_POST_GAIN, "chain report as in v20");
    Bytes mov(all.begin() + 5, all.end() - 1); std::swap(mov[0], mov[3]);
    g_sent.clear(); gc.setOrder(false, mov.data(), mov.size(), uart);
    check(ack() == Bytes{ 0 } && !same(reported(), factory), "chain order: taken, the new graph is reported");
    const Bytes now = order(false);
    check(Bytes(now.begin() + 5, now.end() - 1) == mov && idle(), "chain order: in use");
    mov[1] = mov[0]; g_sent.clear(); gc.setOrder(false, mov.data(), mov.size(), uart);
    check(ack() == Bytes{ 1 } && order(false) == now, "chain order: a wrong list changes nothing");
#ifdef USING_SUB_OUT
    Bytes sub = order(true); check(sub[0] == 0 && sub[1] == 1 && sub.back() == MODULE_ID_SUB_GAIN, "sub chain report as in v20");
    Bytes sm(sub.begin() + 2, sub.end() - 1); std::swap(sm[0], sm[1]);
    g_sent.clear(); gc.setOrder(true, sm.data(), sm.size(), uart);
    check(ack() == Bytes{ 0 } && order(true) != sub && order(false) == now && idle(), "sub chain order: in use, main chain untouched");
#endif

    // A graph: the exciter left out
    g_sent.clear(); gc.setGraph(nullptr, 0, uart);
    check(ack() == Bytes{ 0 } && same(reported(), factory) && sent(CMD_REPORT_CHAIN_ORDER).size() >= 1 && idle(), "no data: back to the factory graph");
    DspGraph d = factory; const uint8_t gone = idOf(d, MODULE_ID_EXCITER); uint8_t src = 0;
    for (int i = 0; i < d.nWires; i++) if (d.wire[i].dst == gone) { src = d.wire[i].src; d.wire[i] = d.wire[--d.nWires]; d.wire[d.nWires] = {}; break; }
    for (int i = 0; i < d.nWires; i++) if (d.wire[i].src == gone) d.wire[i].src = src;
    check(send(d) && same(reported(), d) && idle(), "graph: taken over and reported");
    check(order(false) == (Bytes{ 0, 0 }), "graph: no chain order any more");
    g_sent.clear(); gc.setOrder(false, now.data() + 5, now.size() - 6, uart);
    check(ack() == Bytes{ 1 } && same(*pl->getGraph(), d), "chain order refused: it would drop the drawing");

    // Refused graphs
    DspGraph bad = d; for (int i = 0; i < bad.nWires; i++) if (bad.wire[i].dst == idOf(d, MODULE_ID_DRC)) { bad.wire[i] = bad.wire[--bad.nWires]; bad.wire[bad.nWires] = {}; break; }
    check(!send(bad) && ack() == (Bytes{ 1, GRAPH_ERR_OPEN_INPUT, idOf(d, MODULE_ID_DRC) }) && same(*pl->getGraph(), d), "open input: refused with the block, nothing changed");
    const uint8_t junk[] = { 2, 4, 1, 2, 3 }; g_sent.clear(); gc.setGraph(junk, sizeof(junk), uart);
    check(ack() == (Bytes{ 1, GRAPH_ERR_DATA, 0xFF }), "frame out of order: refused");
    send(factory, 2); check(same(*pl->getGraph(), d) && send(factory) && same(*pl->getGraph(), factory) && idle(), "half a transfer does nothing, the next one counts");

    check(heard == 0, "every switch happened in silence");
    stop = true; audio.join();
    return fails ? 1 : 0;
}

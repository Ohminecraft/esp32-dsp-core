// CPU profile of the CLI (`prof on`): one line for every block that works in the running graph, built-in or added, with its core.
#include <map>
#include <memory>
#include <string>
#include <Arduino.h>
#include "control/log_stream.h"
#include "control/uart_protocol.h"
#include "effects/dsp_split.h"
#include "edit_graph.h"

HardwareSerial Serial, Serial0;
uint32_t g_ms = 0;
static std::string g_text;
void UartProtocol::sendFrame(uint8_t cmd, uint8_t, const uint8_t* d, uint16_t n) { if (cmd == CMD_LOG_DATA) g_text.append((const char*)d, n); }
bool UartProtocol::txReady() const { return true; }

static int fails = 0;
static void check(bool ok, const char* mode, const char* name) { printf("%s  prof, %s: %s\n", ok ? "PASS" : "FAIL", mode, name); if (!ok) fails++; }

struct Line { std::string tag, name; int count = 0; };
static std::map<std::string, std::string> g_inputs;          // inputs of mixers in the last profile: name and core
static DspPipeline* pl;
static std::unique_ptr<DspSplit> split;                      // empty: one core
static UartProtocol uart;

/** One turn of audioTask. */
static void block() {
    static float mono[2 * DSP_FRAME_SIZE]; static int t = 0;
    if (split) split->waitIdle();
    pl->serviceGraph(true);
    float* in = split ? split->inputBuffer() : mono;
    for (int i = 0; i < DSP_FRAME_SIZE; i++, t++) in[2 * i] = in[2 * i + 1] = 0.1f * sinf(0.01f * (float)t);
    if (split) { split->process(DSP_FRAME_SIZE); return; }
    pl->processFrame(in, DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
    pl->processSub(DSP_FRAME_SIZE);
#endif
}

/** The lines of the blocks by ID. */
static std::map<int, Line> profile() {
    const uint8_t on[] = { 1, 1 };
    logStreamControl(on, 2);
    logStreamPoll(uart, *pl, 48000);
    for (int i = 0; i < 40; i++) block();
    g_text.clear();
    g_ms += 2000;                                            // the report is due, and leaves in frames of 64 bytes
    for (int i = 0; i < 100; i++, g_ms += 15) logStreamPoll(uart, *pl, 48000);
    std::map<int, Line> found;
    g_inputs.clear();
    const std::string& text = g_text;
    for (size_t at = 0; at < text.size(); ) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at); at = end + 1;
        const size_t x = line.find(" 0x");
        if (line.rfind("[PROF] ", 0) || x == std::string::npos) continue;
        Line& l = found[(int)strtol(line.c_str() + x + 1, nullptr, 16)];
        l.count++;
        l.tag  = line.substr(7, 4);          l.tag.erase(0, l.tag.find_first_not_of(' ')); l.tag.erase(l.tag.find_last_not_of(' ') + 1);
        l.name = line.substr(12, x - 12);    l.name.erase(l.name.find_last_not_of(' ') + 1);
        if (l.name.rfind("Mixer", 0) == 0) g_inputs[l.name] = l.tag;
    }
    return found;
}

static bool use(const DspGraph& g) {
    auto u = std::make_unique<DspPipeline::GraphUpdate>(); u->graph = g;
    if (pl->prepareGraph(*u).err != GRAPH_OK) return false;
    if (split) split->waitIdle();
    pl->useGraph(*u);
    for (int i = 0; i < 100 && pl->graphBusy(); i++) block();
    pl->freeRetired();
    return true;
}

static void test(bool dual) {
    const char* mode = dual ? "two cores" : "one core";
    pl = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
    pl->init(48000, 2);
    if (dual) { split.reset(new DspSplit); split->begin(pl); }

    DspGraph g; pl->factoryGraph(g);
    insert(g, 0x20, BLOCK_EQ, MODULE_ID_DRC); insert(g, 0x21, BLOCK_COMPANDER, MODULE_ID_DRC);
    for (int i = 0; i < g.nNodes; i++) if (g.node[i].id == 0x20) g.node[i].num = 0x80 | 3; else if (g.node[i].id == MODULE_ID_EQ_DSP_1) g.node[i].num = 0x40;    // bits 6, 7: turned in the drawing
    int subs = 0;
#ifdef USING_SUB_OUT
    insert(g, 0x22, BLOCK_DRC, MODULE_ID_SUB_EQ); insert(g, 0x23, BLOCK_VOLUME, MODULE_ID_SUB_GAIN); subs = 2;
    pl->getSubGain().enable();
#endif
    if (!use(g)) { check(false, mode, "graph"); return; }
    pl->getEqDsp_1().enable();
    for (uint8_t id = 0x20; id < 0x22 + subs; id++) pl->getModuleById(id)->enable();
    pl->getModuleById(0x21)->setEnabled(false);
    pl->setFixedSplit(5, 1);                                 // core 0: up to the exciter; sub: Dynamic Bass

    std::map<int, Line> p = profile();
    bool all = true;
    for (int id = 1; id < 0x80; id++) {
        DspModule* m = pl->getModuleById((uint8_t)id);
        const int want = m && pl->runs(*m) ? 1 : 0;
        if ((p.count(id) ? p[id].count : 0) != want) { printf("      block %02x: %d lines\n", id, p.count(id) ? p[id].count : 0); all = false; }
    }
    check(all, mode, "one line for each block that runs");
    check(p[0x20].name.size() > 2 && p[0x20].name.substr(p[0x20].name.size() - 2) == " 3", mode, "the number of an added block is in its name");
    const std::string first = dual ? "c0" : "-", second = dual ? "c1" : "-";
    check(p[MODULE_ID_EQ_DSP_1].name.find("64") == std::string::npos, mode, "a block that is turned in the drawing gets no number by that");
    check(p[MODULE_ID_PRE_GAIN].tag == first && p[MODULE_ID_EQ_DSP_1].tag == second && p[0x20].tag == second, mode, "with the core they are on");
#ifdef USING_SUB_OUT
    check(p[MODULE_ID_SUB_EQ].tag == (dual ? "sc1" : "-") && p[0x22].tag == (dual ? "sc1" : "-"), mode, "also in the sub");
#endif

    removeNode(g, 0x20); if (!use(g)) check(false, mode, "graph");
    p = profile();
    check(!p.count(0x20) && p.count(MODULE_ID_EQ_DSP_1), mode, "a removed block has no line any more");
    check(g_inputs.empty(), mode, "no mixer, no line of an input");

    // Both inputs of a mixer, on the core that mixes: one in the part of core 0, one in that of core 1, one in the sub
    insertMixer(g, 0x90, MODULE_ID_EXCITER, MODULE_ID_PRE_GAIN); g.node[g.nNodes - 1].num = 0x40 | 1;
    insertMixer(g, 0x91, MODULE_ID_POST_GAIN, MODULE_ID_EQ_DSP_1); g.node[g.nNodes - 1].num = 2;
    std::map<std::string, std::string> want = { { "Mixer 1 input 1", first }, { "Mixer 1 input 2", first },
                                                { "Mixer 2 input 1", second }, { "Mixer 2 input 2", second } };
#ifdef USING_SUB_OUT
    insertMixer(g, 0x92, MODULE_ID_SUB_GAIN, MODULE_ID_SUB_EQ); g.node[g.nNodes - 1].num = 3;
    want["Mixer 3 input 1"] = want["Mixer 3 input 2"] = dual ? "sc1" : "-";
#endif
    if (!use(g)) { check(false, mode, "graph with mixers"); return; }
    p = profile();
    check(g_inputs == want, mode, "each input of a mixer has a line, with its core");
    if (g_inputs != want) for (auto& i : g_inputs) printf("      %s: %s\n", i.first.c_str(), i.second.c_str());
    if (dual) split->flush();
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    logBegin();
    test(false);
    test(true);
    return fails ? 1 : 0;
}

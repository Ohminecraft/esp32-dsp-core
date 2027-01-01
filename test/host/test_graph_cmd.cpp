// Commands for the effect graph and the chain order with a running audio task, as they come from the app: dispatcher, graph
// commands, command queue, pipeline and core split of the firmware.
#include <algorithm>
#include <atomic>
#include <memory>
#include <thread>
#include "fake_control.h"
#include "edit_graph.h"
#include "effects/dsp_split.h"

static int fails = 0;
static void check(bool ok, const char* name, int value = 0) { printf("%s  commands: %s (%d)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }
static void ms(int n) { std::this_thread::sleep_for(std::chrono::milliseconds(n)); }

static Frames sent(uint8_t cmd) { Frames v; for (const Frame& f : g_sent) if (f.cmd == cmd) v.push_back(f); return v; }
// Answer to the graph command itself; those of queued commands before it come first, with the ID of their block
static Bytes ack() { Frames v; for (const Frame& f : sent(CMD_ACK_RESPONSE)) if (f.module == MODULE_ID_SYSTEM) v.push_back(f); return v.size() == 1 ? v[0].data : Bytes{ 99 }; }
// Answer to the last command that has one
static Bytes last() { const Frames v = sent(CMD_ACK_RESPONSE); return v.empty() ? Bytes{ 99 } : v.back().data; }
static bool same(const DspGraph& a, const DspGraph& b) { return !memcmp(&a, &b, sizeof(a)); }
static DspGraph now() { std::lock_guard<std::recursive_mutex> lock(pl->graphLock()); return *pl->getGraph(); }
static DspGraph reported() {
    GraphReceiver rx; DspGraph g = {};
    for (const Frame& f : sent(CMD_REPORT_GRAPH)) if (rx.push(f.data.data(), f.data.size()) == GraphReceiver::DONE) graphUnpack(rx.data(), rx.size(), g);
    return g;
}
static Bytes order(bool sub) { return send(CMD_GET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM).at(0).data; }
static void setOrder(bool sub, const Bytes& ids) { send(CMD_SET_CHAIN_ORDER, sub ? MODULE_ID_SUB_GAIN : MODULE_ID_SYSTEM, ids); }
// Sends a graph frame by frame; false as soon as one is refused
static bool sendGraph(const DspGraph& g, size_t frames = 99, bool control = true) {
    uint8_t b[GRAPH_BLOB_MAX]; const size_t n = graphPack(g, b), cnt = (n + GRAPH_FRAME_DATA - 1) / GRAPH_FRAME_DATA;
    for (size_t i = 0; i < cnt && i < frames; i++) {
        send(CMD_SET_GRAPH, MODULE_ID_SYSTEM, Bytes{ (uint8_t)i, (uint8_t)cnt } + Bytes(b + i * GRAPH_FRAME_DATA, b + std::min(n, (i + 1) * GRAPH_FRAME_DATA)), control);
        if (ack() != Bytes{ 0 }) return false;
    }
    return true;
}

// The loop of audioTask, without the I2S driver: three blocks to fade out
struct Audio {
    std::atomic<bool> stop{ false }, hold{ false }, parked{ false };
    std::atomic<int>  heard{ 0 }, blocks{ 0 }, bad{ 0 };    // switches while the output was not silent; samples that are not finite
    std::atomic<int>  foreign{ 0 };                         // graphs another task put in place while a block was running
    std::unique_ptr<DspSplit> core{ new DspSplit };
    std::thread t;
    Audio() { core->begin(pl); t = std::thread([this] { loop(); }); ms(20); }
    ~Audio() { stop = true; t.join(); }
    void park()   { hold = true; while (!parked) ms(1); }
    void resume() { hold = false; while (parked) ms(1); }
    void loop() {
        DspSplit& split = *core;
        int level = 3; uint32_t prog = 0; Rng r{ 1 };
        while (!stop) {
            split.waitIdle();
            if (hold) {
                split.flush(); parked = true;
                while (hold) ms(1);
                level = 0; prog = 0; parked = false;
            }
            const bool busy = pl->graphBusy();
            level = busy ? std::max(0, level - 1) : 3;
            q.drain();
            pl->serviceGraph(level == 0);
            const bool changing = pl->graphBusy();
            const uint32_t v = pl->getChainOrderVersion();
            if (v != prog && prog && level) heard++;
            prog = v;
            float* in = split.inputBuffer();
            for (int i = 0; i < 2 * DSP_FRAME_SIZE; i++) in[i] = r.step(-1000, 1000, 0.0003f);
            const DspSplit::Out o = split.process(DSP_FRAME_SIZE);
            for (int i = 0; i < 2 * DSP_FRAME_SIZE; i++) if (!(fabsf(o.main[i]) < 1e6f)) bad++;
            blocks++;
            ms(1);                                          // like the board: a fade lasts longer than a command
            if (!changing && pl->graphBusy()) foreign++;
        }
        split.flush();
    }
};
static bool idle() { for (int i = 0; i < 2000 && pl->graphBusy(); i++) ms(1); return !pl->graphBusy(); }

static void commands() {
    Audio audio;
    DspGraph factory; pl->factoryGraph(factory);
    send(CMD_GET_GRAPH); check(same(reported(), factory), "report: the factory graph after start");

    // Chain order, as the app sends it
    const Bytes all = order(false);
    check(all.size() > 5 && all[0] == 3 && all[1] == 1 && all[2] == MODULE_ID_MMPARAM_GAIN && all.back() == MODULE_ID_POST_GAIN, "chain report as in v20");
    Bytes mov(all.begin() + 5, all.end() - 1); std::swap(mov[0], mov[3]);
    setOrder(false, mov);
    check(ack() == Bytes{ 0 } && !same(reported(), factory), "chain order: taken, the new graph is reported");
    const Bytes other = order(false);
    check(Bytes(other.begin() + 5, other.end() - 1) == mov && idle(), "chain order: in use");
    mov[1] = mov[0]; setOrder(false, mov);
    check(ack() == Bytes{ 1 } && order(false) == other, "chain order: a wrong list changes nothing");
#ifdef USING_SUB_OUT
    const Bytes sub = order(true); check(sub[0] == 0 && sub[1] == 1 && sub.back() == MODULE_ID_SUB_GAIN, "sub chain report as in v20");
    Bytes sm(sub.begin() + 2, sub.end() - 1); std::swap(sm[0], sm[1]);
    setOrder(true, sm);
    check(ack() == Bytes{ 0 } && order(true) != sub && order(false) == other && idle(), "sub chain order: in use, main chain untouched");
#endif

    // A graph: the exciter left out
    send(CMD_SET_GRAPH);
    check(ack() == Bytes{ 0 } && same(reported(), factory) && sent(CMD_REPORT_CHAIN_ORDER).size() >= 1 && idle(), "no data: back to the factory graph");
    DspGraph d = factory; removeNode(d, MODULE_ID_EXCITER);
    check(sendGraph(d) && same(reported(), d) && idle(), "graph: taken over and reported");
    check(order(false) == (Bytes{ 0, 0 }), "graph: no chain order any more");
    setOrder(false, Bytes(other.begin() + 5, other.end() - 1));
    check(ack() == Bytes{ 1 } && same(now(), d), "chain order refused: it would drop the drawing");

    // Names
    const uint32_t version = pl->getChainOrderVersion();
    DspGraph named = d; setName(named, MODULE_ID_DRC, "Loa si\xC3\xAAu tr\xE1\xBA\xA7m"); setName(named, MODULE_ID_EQ_DSP_1, "b");
    check(sendGraph(named) && same(reported(), named) && !pl->graphBusy() && pl->getChainOrderVersion() == version, "names: taken over and reported, the sound goes on");
    check(sendGraph(d) && same(reported(), d) && !pl->graphBusy(), "names: gone again");
    named = factory; setName(named, MODULE_ID_DRC, "Bass"); sendGraph(named); idle();
    setOrder(false, Bytes(other.begin() + 5, other.end() - 1));
    check(ack() == Bytes{ 0 } && now().namesSize == 6 && !memcmp(now().names, named.names, 6) && idle(), "names: a chain order from an older app keeps them");
    sendGraph(d); idle();

    // A drawing from an app that still has Virtual Bass
    DspGraph older = d; insert(older, 0x0F, 6, MODULE_ID_DYNAMIC_EQ); insert(older, 0x20, 6, MODULE_ID_DRC);
    check(sendGraph(older) && !graphFindNode(now(), 0x0F) && !graphFindNode(now(), 0x20) && now().nNodes == d.nNodes && now().nWires == d.nWires && same(reported(), now()) && idle(),
          "virtual bass in a drawing: taken without it, and the app hears about it");
    sendGraph(d); idle();

    // Refused graphs
    DspGraph bad = d; for (int i = 0; i < bad.nWires; i++) if (bad.wire[i].dst == MODULE_ID_DRC) { bad.wire[i] = bad.wire[--bad.nWires]; bad.wire[bad.nWires] = {}; break; }
    check(!sendGraph(bad) && ack() == (Bytes{ 1, GRAPH_ERR_OPEN_INPUT, MODULE_ID_DRC }) && same(now(), d), "open input: refused with the block, nothing changed");
    DspGraph unknown = d; insert(unknown, 0x20, BLOCK_TYPES, MODULE_ID_DRC);
    check(!sendGraph(unknown) && ack()[0] == 1 && same(now(), d), "a type this firmware does not have: refused");
    send(CMD_SET_GRAPH, MODULE_ID_SYSTEM, { 2, 4, 1, 2, 3 });
    check(ack() == (Bytes{ 1, GRAPH_ERR_DATA, 0xFF }), "frame out of order: refused");
    sendGraph(factory, 2); check(same(now(), d) && sendGraph(factory) && same(now(), factory) && idle(), "half a transfer does nothing, the next one counts");

    // Mixers
    DspGraph mix = factory; insertMixer(mix, 0x90, MODULE_ID_DRC, MODULE_ID_PRE_GAIN, -6 * 256);
    check(sendGraph(mix) && same(reported(), mix) && idle(), "mixer: taken over and reported");
    auto input = [&](uint8_t param, float v, uint8_t id = 0x90) { send(CMD_SET_PARAM, id, Bytes{ param } + f32({ v })); q.fence(); pc.flushResults(); return last() == Bytes{ 0 }; };
    const int n = mix.nWires - 1;                           // the direct wire into input 1
    check(input(0x01, -9.5f) && input(0x11, 1) && input(0x20, 0) && input(0x31, 0), "mixer: gain of input 1, its polarity, that it does not wait, input 0 off");
    mix.wire[n].gainQ88 = -2432; mix.wire[n].flags = GRAPH_WIRE_INVERT | GRAPH_WIRE_EARLY; for (int i = 0; i < n; i++) if (mix.wire[i].dst == 0x90) mix.wire[i].flags = GRAPH_WIRE_OFF;
    send(CMD_GET_GRAPH); check(same(reported(), mix) && !pl->graphBusy(), "mixer: the graph has them, the sound goes on");
    check(!input(0x02, 0) && !input(0x01, 25) && !input(0x01, NAN) && !input(0x11, 2) && !input(0x31, 2) && !input(0x41, 0) && !input(0x01, 0, 0x91) && !input(0, 0, 0x81), "mixer: free input, value out of range, no mixer");
    send(CMD_SET_PARAM, 0x90, { 1, 0 }); q.fence(); pc.flushResults(); check(last() == Bytes{ 1 } && same(now(), mix), "mixer: nothing changed by those");
    sendGraph(factory); idle();

    const size_t room = g_heap.internalFree; g_heap.internalFree = 25000;
    DspGraph full = factory; insert(full, 0x21, BLOCK_ISF, MODULE_ID_DRC);
    const bool refused = !sendGraph(full) && ack() == (Bytes{ 1, GRAPH_ERR_MEMORY, 0x21 }); g_heap.internalFree += room - 25000;
    check(refused && same(now(), factory), "no memory for another block: refused with the block");

    check(audio.heard == 0, "every switch happened in silence");
    check(audio.foreign == 0, "only the audio task takes a graph over", audio.foreign);
}

// Two tasks give commands while the sound runs on two cores: one draws and sets parameters, the other one polls everything.
// One of them is the control task, which also gives removed blocks back; the other one is WebSocket. Freed blocks are full of
// 0xDD (stub/esp_heap_caps.h).
static void busy(bool controlDraws, int changes) {
    const size_t blocks = g_heap.blocks;
    std::atomic<int> graphs{ 0 }, refused{ 0 }, dumps{ 0 }, garbage{ 0 }, meters{ 0 }, loads{ 0 }, saves{ 0 };
    std::atomic<bool> stop{ false };
    auto look = [&] {
        for (const Frame& f : g_sent) for (size_t i = 0; i + 3 < f.data.size(); i++)
            if (f.data[i] == 0xDD && f.data[i + 1] == 0xDD && f.data[i + 2] == 0xDD && f.data[i + 3] == 0xDD) { garbage++; break; }
    };
    static const uint8_t LIKE[] = { MODULE_ID_EQ_DSP_1, MODULE_ID_COMPANDER, MODULE_ID_DYNAMIC_BASS, MODULE_ID_DYNAMIC_EQ, MODULE_ID_ISF_2, MODULE_ID_DRC, MODULE_ID_LEFTRIGHT_EQ };
    auto poke = [&](Rng& r, bool control) {
        if (!r.pick(4)) { send(CMD_SET_PARAM, 0x90, Bytes{ (uint8_t)(r.pick(2) + 16 * r.pick(3)) } + f32({ (float)r.pick(2) }), control); return; }
        const Command c = randomCommand(r, LIKE[r.pick(sizeof(LIKE))]);
        if (r.pick(3)) send(CMD_ENABLE_MODULE, 0x20 + r.pick(8), {}, control); else send(c.cmd, 0x20 + r.pick(8), c.data, control);
    };
    auto rest = [&](bool control) {
        look();
        if (control) { std::lock_guard<std::recursive_mutex> lock(pl->graphLock()); pl->freeRetired(); }
    };
    int heard, ran, notFinite;
    g_frameUs = 20;
    {
        Audio audio;
        std::thread draw([&] {
            Rng r{ 5 };
            DspGraph g; pl->factoryGraph(g);
            for (int i = 0; i < changes; i++) {
                const uint8_t id = 0x20 + r.pick(8);
                const DspGraph old = g;
                if (graphFindNode(g, 0x90)) removeMixer(g, 0x90);
                if (graphFindNode(g, id)) removeNode(g, id);
#ifdef USING_SUB_OUT
                if (r.pick(3)) insert(g, id, TYPES[r.pick(sizeof(TYPES))], r.pick(3) ? MODULE_ID_DRC : MODULE_ID_SUB_EQ);
#else
                if (r.pick(3)) insert(g, id, TYPES[r.pick(sizeof(TYPES))], MODULE_ID_DRC);
#endif
                if (r.pick(3)) insertMixer(g, 0x90, MODULE_ID_DRC, MODULE_ID_PRE_GAIN, -6 * 256);
                if (sendGraph(g, 99, controlDraws)) graphs++; else { refused++; g = old; }
                rest(controlDraws);
                for (int k = r.pick(12); k > 0; k--) { if (r.pick(4)) ms(1); else poke(r, controlDraws); rest(controlDraws); }
            }
            stop = true;
        });
        std::thread poll([&] {
            Rng r{ 9 };
            while (!stop) {
                switch (r.pick(8)) {
                    case 0:  send(CMD_GET_ALL_STATE, MODULE_ID_SYSTEM, {}, !controlDraws); dumps++; break;
                    case 1:  send(CMD_GET_BLOCKS, MODULE_ID_SYSTEM, {}, !controlDraws); break;
                    case 2:  send(CMD_GET_ISF_STATE, 0x20 + r.pick(8), {}, !controlDraws); break;
                    case 3:  poke(r, !controlDraws); break;
                    case 4:  send(CMD_SAVE_PRESET, MODULE_ID_SYSTEM, { (uint8_t)r.pick(MAX_PRESET_SLOTS) }, !controlDraws); saves += last() == Bytes{ 0 }; break;
                    case 5:  send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { (uint8_t)r.pick(MAX_PRESET_SLOTS) }, !controlDraws); loads += last() == Bytes{ 0 }; break;
                    default: for (uint8_t id = 0x20; id < 0x28; id++) meters += (int)send(CMD_GET_MODULE_METER, MODULE_ID_SYSTEM, { id }, !controlDraws).size(); break;
                }
                rest(!controlDraws);
            }
        });
        for (const uint32_t t0 = aq_micros(); aq_micros() - t0 < 90000000u && !stop;) ms(5);
        if (!stop) { printf("FAIL  commands: two tasks at once: they wait for each other\n"); fflush(stdout); _Exit(1); }
        draw.join(); poll.join();
        idle();
        heard = audio.heard; ran = audio.blocks; notFinite = audio.bad;
    }
    g_frameUs = 0;
    check(graphs == changes && refused == 0, "two tasks at once: graphs taken over while playing", graphs);
    check(dumps > 0, "two tasks at once: state read meanwhile", dumps);
    check(meters > 0, "two tasks at once: meters read meanwhile", meters);
    check(loads > 5 && saves > 5, "two tasks at once: presets loaded and saved meanwhile", loads);
    check(garbage == 0, "two tasks at once: nothing read from a block that is gone", garbage);
    check(heard == 0 && notFinite == 0 && ran > 200, "two tasks at once: blocks of sound without a click or a wrong value", ran);
    send(CMD_SET_GRAPH);
    for (int i = 0; i < 200 && pl->graphBusy(); i++) pl->serviceGraph(true);
    pl->freeRetired();
    size_t added = 0; for (uint8_t id = 0x20; id < 0x80; id++) added += pl->getModuleById(id) != nullptr;
    check(added == 0 && g_heap.blocks == blocks, "two tasks at once: every removed block was given back", (int)(g_heap.blocks - blocks));
}

// The source changes its sample rate while the app sends: the audio task is parked and commands run on the task they come from,
// but not while the pipeline is made ready for the new rate.
static std::atomic<bool> g_making{ false };
static void rateChange(int changes) {
    q.stallUs = 2000;                                       // parked: the queue notices after 2 ms, not after 100
    Rng r{ 3 };
    DspGraph g; pl->factoryGraph(g);
    for (uint8_t id = 0x20; id < 0x28; id++) insert(g, id, TYPES[r.pick(sizeof(TYPES))], MODULE_ID_DRC);
    sendGraph(g); pl->serviceGraph(true); pl->freeRetired();
    send(CMD_SAVE_PRESET, MODULE_ID_SYSTEM, { 1 }); send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { 1 });
    const size_t blocks = g_heap.blocks;
    int back = 0; std::atomic<bool> stop{ false }; static std::atomic<int> ran{ 0 }, between{ 0 };
    {
        Audio audio;
        std::thread app([&] {
            Rng a{ 21 };
            while (!stop) {
                const Command c = randomCommand(a, MODULE_ID_ISF_2); send(c.cmd, 0x20 + a.pick(8), c.data);
                q.post([](void*, const uint8_t*, uint16_t) { ran++; between += g_making; }, nullptr, nullptr, 0);
            }
        });
        for (int i = 0; i < changes; i++) {
            audio.park();
            ms(3);
            g_cpuFreqRead = [] { g_making = true; ms(2); g_making = false; };
            pm.reinit(*pl, i % 2 ? 48000 : 96000, 2);
            g_cpuFreqRead = nullptr;
            back += same(now(), g);
            audio.resume();
            ms(3);
        }
        stop = true; app.join();
    }
    pl->freeRetired();
    check(back == changes && g_heap.blocks == blocks, "new sample rate: the graph is still there, nothing lost", back);
    check(ran > changes && between == 0, "new sample rate: no command in between", between);
}

/** A command runs on the audio task as long as that is alive, also when it marks its next block at the very moment somebody asks. */
static void alive() {
    static AudioCmdQueue own;
    own.stallUs = 10000000;
    std::atomic<bool> stop{ false };
    std::thread audio([&] { while (!stop) own.drain(); });
    while (!own.drainedOnce()) ms(1);
    int wrong = 0;
    for (int i = 0; i < 5000000; i++) wrong += own.audioIdlePublic();
    stop = true; audio.join();
    check(!wrong, "the queue never takes a running audio task for one that stands still", wrong);
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    startDevice();
    const std::string part = argc > 1 ? argv[1] : "";
    if (part == "commands")  { commands(); alive(); }
    if (part == "websocket") busy(false, 60);
    if (part == "control")   busy(true, 60);
    if (part == "rate")      rateChange(60);
    return fails ? 1 : 0;
}

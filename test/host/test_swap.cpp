// Changing the effect graph while audio plays: the loop of audioTask with the real pipeline, core split and output stage.
// A low sine goes in; any step at the DAC that is larger than the steps of the sine itself is a click.
// Blocks that are added and removed live on a heap that shows every use of freed memory (stub/esp_heap_caps.h).
#include <Arduino.h>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <esp_heap_caps.h>
#define private public
#define protected public
#include "audio/audio_io.h"
#include "effects/dsp_split.h"
#include "effects/dsp_blocks.h"
#undef private
#undef protected
#include "edit_graph.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

// The driver: keeps what is written
struct FakeChannel { std::vector<float> dac; };
static std::vector<FakeChannel*> g_ch;              // main TX, main RX, sub TX
static FakeChannel* add() { g_ch.push_back(new FakeChannel); return g_ch.back(); }
esp_err_t i2s_new_channel(const i2s_chan_config_t*, i2s_chan_handle_t* tx, i2s_chan_handle_t* rx) { if (tx) *tx = add(); if (rx) *rx = add(); return ESP_OK; }
esp_err_t i2s_del_channel(i2s_chan_handle_t) { return ESP_OK; }
esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t, const i2s_std_config_t*) { return ESP_OK; }
esp_err_t i2s_channel_reconfig_std_clock(i2s_chan_handle_t, const i2s_std_clk_config_t*) { return ESP_OK; }
esp_err_t i2s_channel_register_event_callback(i2s_chan_handle_t, const i2s_event_callbacks_t*, void*) { return ESP_OK; }
esp_err_t i2s_channel_enable(i2s_chan_handle_t) { return ESP_OK; }
esp_err_t i2s_channel_disable(i2s_chan_handle_t) { return ESP_OK; }
esp_err_t i2s_channel_preload_data(i2s_chan_handle_t, const void*, size_t n, size_t* done) { *done = n; return ESP_OK; }
esp_err_t i2s_channel_read(i2s_chan_handle_t, void*, size_t, size_t*, uint32_t) { return ESP_ERR_TIMEOUT; }
esp_err_t gpio_pulldown_en(gpio_num_t) { return ESP_OK; }
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t, uint8_t) {}
esp_err_t i2s_channel_write(i2s_chan_handle_t h, const void* d, size_t n, size_t* done, uint32_t) {
    for (size_t i = 0; i < n / 4; i++) h->dac.push_back((float)(((const int32_t*)d)[i] / 2147483648.0));
    *done = n; return ESP_OK;
}

static int fails = 0;
static void check(bool ok, const char* mode, const char* name, double value) {
    printf("%s  swap, %s: %s (%g)\n", ok ? "PASS" : "FAIL", mode, name, value); if (!ok) fails++;
}

struct Rng {
    uint32_t s;
    int pick(int n) { s = s * 1664525u + 1013904223u; return (int)((s >> 8) % (uint32_t)n); }
};
static const int   N = DSP_FRAME_SIZE;
static const float FS = 96000, HZ = 50, LEVEL = 0.25f;

static bool g_alone = false;                        // the split pipeline on one core, as with the second core switched off
static const char* modeName(bool dual) { return !dual ? "one core" : g_alone ? "second core off" : "two cores"; }

struct Player {
    AudioIO io; DspPipeline* p; DspSplit* s; bool dual, on = true; long t = 0; float level = LEVEL;
    bool twoTones = false;                          // another signal on the right
    float aux = 0;                                  // the second input gets the same signal, times this
    explicit Player(bool d) : dual(d) {
        g_ch.clear();
        p = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
        s = new (calloc(1, sizeof(DspSplit))) DspSplit;
        io.init((int32_t)FS, 2); p->init((int32_t)FS, 2);
        if (dual) { p->setFixedSplit(6, 2); s->begin(p); }
    }
    void block() {                                  // one turn of audioTask
        if (dual) s->waitIdle();
        io.setOutputOn(on && !p->graphBusy(), p->graphBusy());
        p->serviceGraph(io.silent());
        static float mono[DSP_FRAME_SAMPLES], mono2[DSP_FRAME_SAMPLES];
        float *in = dual ? s->inputBuffer() : mono, *in2 = dual && s->auxBuffer() ? s->auxBuffer() : mono2;
        for (int i = 0; i < N; i++, t++) {
            in[2 * i] = in[2 * i + 1] = level * sinf((float)(2 * M_PI * fmod(HZ * (double)t / FS, 1.0)));
            if (twoTones) in[2 * i + 1] = 0.5f * level * sinf((float)(2 * M_PI * fmod(3 * HZ * (double)t / FS, 1.0)));
            for (int c = 0; c < 2; c++) in2[2 * i + c] = aux * in[2 * i + c];
        }
        const float *m, *sub = nullptr;
        if (dual) { const DspSplit::Out o = s->process(N, !g_alone); m = o.main; sub = o.sub; }
        else {
            m = p->processFrame(in, N, in2);
#ifdef USING_SUB_OUT
            sub = p->processSub(N);
#endif
        }
        io.writeFrame(m, N);
#ifdef USING_SUB_OUT
        if (sub) io.writeSub(sub, N);
#endif
    }
    void run(int blocks) { while (blocks--) block(); }
    static double step(int ch) {                    // largest step between two frames since clear()
        const std::vector<float>& d = g_ch[ch]->dac; const size_t w = ch == 0 ? 2 : SUB_OUT_CHANNELS; double worst = 0;
        for (size_t i = w; i < d.size(); i += w) worst = std::max(worst, (double)fabsf(d[i] - d[i - w]));
        return worst;
    }
    static void clear() {                           // keeps the last frame, so that a step at the border counts
        for (FakeChannel* c : g_ch) if (c->dac.size() > 2) c->dac.erase(c->dac.begin(), c->dac.end() - 2);
    }
};
typedef DspPipeline::GraphUpdate Update;

static void test(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    DspPipeline& p = *a.p;
    // Modules whose order matters: an EQ that boosts the bass, a compander after or before it, lookahead in both ways
    EQFilterParams b{}; b.enabled = 1; b.type = EQ_FILTER_TYPE_LOW_SHELF; b.f0 = 200; b.Q = FLOAT_TO_Q_Q610(0.7f); b.gain = FLOAT_TO_DB_Q8(6.0f);
    p.getEqDsp_1().setBand(0, b); p.getEqDsp_1().enable();
    p.getCompander().setThreshold(-20); p.getCompander().setLookahead(5.0f); p.getCompander().enable();
    p.getDynamicBass().setLookahead(10.0f); p.getDynamicBass().enable();
#ifdef USING_SUB_OUT
    p.getSubGain().enable();
#endif
    a.run(400); Player::clear(); a.run(100);
    const double normal = Player::step(0), normalSub = g_ch.size() > 2 ? Player::step(2) : 0;

    // How much a click would be: the change without the fade
    auto u = std::make_unique<Update>();
    uint8_t ids[GRAPH_MAX_MODULES]; const size_t n = p.getOrder(*p.getGraph(), false, ids);
    auto reversed = [&] { u->graph = *p.getGraph(); uint8_t r[GRAPH_MAX_MODULES]; const size_t k = p.getOrder(u->graph, false, r); std::reverse(r, r + k); return p.setOrder(u->graph, false, r, k) && p.prepareGraph(*u).err == GRAPH_OK; };
    check(n == p.getChainLength() - 4 && reversed(), mode, "a reversed chain is accepted", (double)n);
    Player::clear(); if (dual) a.s->waitIdle(); p.useGraph(*u); p.serviceGraph(true); p._settle = 0; a.run(60);
    const double raw = Player::step(0);
    check(raw > 3 * normal, mode, "without the fade this test would hear a click", raw / normal);

    // With the fade
    a.run(400); Player::clear();
    reversed(); if (dual) a.s->waitIdle(); p.useGraph(*u);
    int blocks = 0; do { a.block(); blocks++; } while (p.graphBusy() && blocks < 1000);
    a.run(100);
    check(Player::step(0) < 1.6 * normal, mode, "new order while playing: largest step, 1 = the signal itself", Player::step(0) / normal);
#ifdef USING_SUB_OUT
    check(Player::step(2) < 1.6 * normalSub, mode, "the same at the sub output", Player::step(2) / normalSub);
#endif
    check(blocks * N < 0.05 * FS, mode, "ms until the sound comes back", blocks * N / FS * 1000);
    uint8_t now[GRAPH_MAX_MODULES]; p.getOrder(*p.getGraph(), false, now);
    check(!memcmp(now, ids, n) && !p.graphBusy(), mode, "the new order is in use", 0);

    // A block that was left out has old audio in its delay line
    auto without = [&](uint8_t id) {
        DspGraph& g = u->graph; g = *p.getGraph(); uint8_t node = 0xFF, src = 0xFF;
        for (int i = 0; i < g.nNodes; i++) if (g.node[i].id == id) node = id;
        for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == node) { src = g.wire[i].src; g.wire[i] = g.wire[--g.nWires]; g.wire[g.nWires] = {}; break; }
        for (int i = 0; i < g.nWires; i++) if (g.wire[i].src == node) g.wire[i].src = src;
        return p.prepareGraph(*u).err == GRAPH_OK;
    };
    a.run(200); Player::clear();
    check(without(MODULE_ID_DYNAMIC_BASS), mode, "a block can be left out", 0);
    if (dual) a.s->waitIdle();
    p.useGraph(*u); a.run(200);
    uint8_t none[GRAPH_MAX_MODULES];
    check(p.getOrder(*p.getGraph(), false, none) == 0 && Player::step(0) < 1.6 * normal, mode, "leaving a block out: largest step", Player::step(0) / normal);
    p.factoryGraph(u->graph); p.prepareGraph(*u);
    Player::clear(); if (dual) a.s->waitIdle(); p.useGraph(*u); a.run(200);
    check(Player::step(0) < 1.6 * normal, mode, "putting it back: largest step", Player::step(0) / normal);

    // The same wiring again (another drawing): nothing is heard
    for (int i = 0; i < u->graph.nNodes; i++) u->graph.node[i].y += 3;
    p.prepareGraph(*u); if (dual) a.s->waitIdle();
    p.useGraph(*u);
    check(!p.graphBusy() && p.getGraph()->node[0].y == 3, mode, "moving blocks in the drawing does not interrupt the sound", 0);

    // Two changes in a row, the second one takes the first one back
    if (dual) a.s->waitIdle();
    auto v = std::make_unique<Update>();
    v->graph = u->graph; p.prepareGraph(*v);
    reversed(); p.useGraph(*u); a.run(1); if (dual) a.s->waitIdle();
    p.useGraph(*v); a.run(100);
    p.getOrder(*p.getGraph(), false, now);
    check(!memcmp(now, ids, n) && !p.graphBusy(), mode, "changed back before the switch", 0);

    // A refused graph changes nothing
    u->graph = *p.getGraph(); u->graph.nWires--;
    const GraphResult bad = p.prepareGraph(*u);
    check(bad.err != GRAPH_OK && !memcmp(p.getGraph(), &v->graph, sizeof(DspGraph)), mode, "a refused graph changes nothing", bad.err);
    p.factoryGraph(u->graph); u->graph.node[u->graph.nNodes++] = { 0x90, GRAPH_KIND_MIXER, 0, 0, 0 };
    check(p.prepareGraph(*u).err == GRAPH_OK && !p.isRunning(*u) == (GRAPH_MAX_LINES == 0), mode, "a mixer that is not wired yet changes nothing", 0);

    // A preset with another graph: silence first, then everything changes at once
    p.requestSilence(); for (blocks = 0; !p.isSilent() && blocks < 100; blocks++) a.block();
    check(p.isSilent() && blocks <= 4, mode, "silence before a preset: blocks", blocks);
    reversed(); if (dual) a.s->waitIdle();
    p.useGraph(*u); a.run(100);
    check(!p.graphBusy() && !p.isSilent(), mode, "and the sound comes back", 0);

    // A filter that rings for a long time is cut off while it is loud, and wired up again while nothing is playing
    EQFilterParams ring{}; ring.enabled = 1; ring.type = EQ_FILTER_TYPE_PEAKING; ring.f0 = 50; ring.Q = FLOAT_TO_Q_Q610(20.0f); ring.gain = FLOAT_TO_DB_Q8(12.0f);
    p.factoryGraph(u->graph); p.prepareGraph(*u); if (dual) a.s->waitIdle(); p.useGraph(*u);
    p.getEqDsp_2().setBand(0, ring); p.getEqDsp_2().enable(); a.run(400);
    without(MODULE_ID_EQ_DSP_2); if (dual) a.s->waitIdle(); p.useGraph(*u); a.run(20);
    a.level = 0; p.getEqDsp_1().disable(); p.getDynamicBass().disable(); a.run(400);
    p.factoryGraph(u->graph); p.prepareGraph(*u); if (dual) a.s->waitIdle(); p.useGraph(*u); a.run(20);
    Player::clear(); a.run(50);
    check(p.getEqDsp_2().getBandParams(0).enabled && Player::step(0) < 1e-6, mode, "a block that was only unplugged keeps its values, but no old sound", Player::step(0));

    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

// Volume at "Silent". A PCM5102A switches its output off after 1024 frames of zeros (datasheet, 9.3.2.3), and on again at the
// first other value: a small step each time. So while music comes in there must be something left of it, far too low to hear.
static void silent(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    a.run(400); Player::clear(); a.run(100);
    const double normal = Player::step(0);
    auto quiet = [&](bool on) { if (dual) a.s->waitIdle(); a.p->getMMParamGain().setMute(on); };
    auto zeros = [] {
        const std::vector<float>& d = g_ch[0]->dac; int now = 0, most = 0;
        for (size_t i = 0; i + 1 < d.size(); i += 2) { now = d[i] == 0 && d[i + 1] == 0 ? now + 1 : 0; most = std::max(most, now); }
        return most;
    };
    Player::clear(); quiet(true); a.run(200);
    check(Player::step(0) < 1.6 * normal, mode, "volume to silent: largest step", Player::step(0) / normal);
    check(zeros() < 1024, mode, "frames of zeros in a row while it is silent", zeros());
    Player::clear(); a.run(100);
    double peak = 0; for (float v : g_ch[0]->dac) peak = std::max(peak, (double)fabsf(v));
    check(peak <= 1.01e-5 * LEVEL, mode, "what is left of the music, dB", 20 * log10(peak / LEVEL + 1e-12));
    check(a.p->getMMParamGain().isMuted(), mode, "it still counts as muted", 0);
    Player::clear(); quiet(false); a.run(50);
    check(Player::step(0) < 1.6 * normal, mode, "back from silent: largest step", Player::step(0) / normal);
    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

// ── Blocks that are added and removed ──

static bool sameHeap(const HostHeap& a) { return g_heap.blocks == a.blocks && g_heap.bytes == a.bytes; }

static void blocks(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    DspPipeline& p = *a.p;
#ifdef USING_SUB_OUT
    p.getSubGain().enable();
#endif
    a.run(50);
    const HostHeap base = g_heap;
    Player::clear(); a.run(100);
    const double normal = Player::step(0);
    auto u = std::make_unique<Update>();
    auto draw = [&](auto edit) { u->graph = *p.getGraph(); edit(u->graph); return p.prepareGraph(*u).err == GRAPH_OK; };
    auto use  = [&] { if (dual) a.s->waitIdle(); p.useGraph(*u); };
    auto calm = [&] { int n = 0; while (p.graphBusy() && n++ < 1000) a.block(); a.run(3); };

    // Add one while playing
    const uint8_t id = 0x20;
    check(draw([&](DspGraph& g) { insert(g, id, BLOCK_VOLUME, MODULE_ID_EQ_DSP_1); }) && !p.getModuleById(id), mode, "a new block is ready before the graph is used", 0);
    Player::clear(); use();
    VolumeControl* vol = static_cast<VolumeControl*>(p.getModuleById(id));
    check(vol && vol->getBlockType() == BLOCK_VOLUME && vol->isEnabled(), mode, "and is there afterwards", 0);
    if (!vol) return;
    vol->setGainDb(FLOAT_TO_DB_Q8(-6.0206f));
    a.run(200);
    check(Player::step(0) < 1.6 * normal, mode, "adding a block: largest step", Player::step(0) / normal);
    Player::clear(); a.run(100);
    check(fabs(Player::step(0) / normal - 0.5) < 0.02, mode, "the new block is in the signal path: -6 dB", Player::step(0) / normal);

    // The other blocks stay what they are when something else changes
    draw([&](DspGraph& g) { insert(g, 0x21, BLOCK_EQ, id); }); use(); calm();
    check(p.getModuleById(id) == vol && vol->getGainDb() == FLOAT_TO_DB_Q8(-6.0206f) && p.getModuleById(0x21), mode, "a second one leaves the first one alone", 0);

    // Remove both: the memory comes back, but not before the last block that uses them has been played
    Player::clear(); const HostHeap two = g_heap;
    draw([&](DspGraph& g) { removeNode(g, id); removeNode(g, 0x21); }); use();
    p.freeRetired();
    check(!p.getModuleById(id) && sameHeap(two), mode, "removed, but still playing: kept", 0);
    int early = 0, n = 0;
    while (p.graphBusy() && n++ < 1000) { a.block(); p.freeRetired(); if (p.graphBusy() && !sameHeap(two)) early++; }
    p.freeRetired(); a.run(100);
    check(!early && sameHeap(base), mode, "given back once the sound is back", (double)(g_heap.bytes - base.bytes));
    check(Player::step(0) < 1.6 * normal, mode, "removing blocks: largest step", Player::step(0) / normal);

    // The same ID with another type is another block
    draw([&](DspGraph& g) { insert(g, id, BLOCK_EQ, MODULE_ID_EQ_DSP_1); }); use(); calm();
    draw([&](DspGraph& g) { removeNode(g, id); insert(g, id, BLOCK_DRC, MODULE_ID_EQ_DSP_1); });
    const DspModule* before = p.getModuleById(id);
    use();
    check(before->getBlockType() == BLOCK_EQ && p.getModuleById(id)->getBlockType() == BLOCK_DRC, mode, "an ID can come back with another type", 0);
    calm(); p.freeRetired();
    const HostHeap withDrc = g_heap; destroyBlock(createBlock(BLOCK_DRC, 1, 48000));       // how much one DRC takes
    DspModule* one1 = createBlock(BLOCK_DRC, 1, 48000); const size_t drc = g_heap.bytes - withDrc.bytes; destroyBlock(one1);
    check(withDrc.bytes == base.bytes + drc, mode, "the block that had the ID before is gone", (double)(withDrc.bytes - base.bytes - drc));
    draw([&](DspGraph& g) { removeNode(g, id); }); use(); calm(); p.freeRetired();
    check(sameHeap(base), mode, "and nothing is left of either", (double)(g_heap.bytes - base.bytes));

    // Graphs that are never used
    u->graph = *p.getGraph(); insert(u->graph, id, BLOCK_ISF, MODULE_ID_EQ_DSP_1);
    p.prepareGraph(*u); const HostHeap one = g_heap; p.prepareGraph(*u);
    check(sameHeap(one), mode, "prepared twice: blocks are created once", 0);
    u->graph.nWires--;
    const bool open = p.prepareGraph(*u).err != GRAPH_OK;
    check(open && sameHeap(base), mode, "a refused graph keeps no blocks", (double)(g_heap.bytes - base.bytes));
    draw([&](DspGraph& g) { insert(g, id, BLOCK_ISF, MODULE_ID_EQ_DSP_1); });
    u = std::make_unique<Update>();
    check(sameHeap(base), mode, "a graph that is dropped takes its blocks along", (double)(g_heap.bytes - base.bytes));
    {
        const size_t room = g_heap.internalFree;
        u->graph = *p.getGraph(); insert(u->graph, 0x22, BLOCK_EQ, MODULE_ID_EQ_DSP_1); insert(u->graph, 0x23, BLOCK_ISF, 0x22);
        g_heap.internalFree = BLOCK_HEAP_RESERVE + sizeof(ParametricEQ) + 100;
        const GraphResult r = p.prepareGraph(*u);
        check(r.err == GRAPH_ERR_MEMORY && r.node == 0x23 && g_heap.blocks == base.blocks, mode, "no memory for a block: refused, and says which", r.err);
        g_heap.internalFree = room;
    }

    // A built-in block that was taken out starts over when it comes back
    EQFilterParams b{}; b.enabled = 1; b.type = EQ_FILTER_TYPE_LOW_SHELF; b.f0 = 200; b.Q = 724; b.gain = FLOAT_TO_DB_Q8(3.0f);
    p.getEqDsp_1().setBand(0, b); p.getEqDsp_1().enable();
    draw([&](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_1); }); use(); calm();
    check(p.getEqDsp_1().getBandParams(0).enabled, mode, "a built-in block without a place keeps its values", 0);
    draw([&](DspGraph& g) { insert(g, MODULE_ID_EQ_DSP_1, BLOCK_EQ, MODULE_ID_EQ_DSP_2); }); use(); calm();
    check(!p.getEqDsp_1().getBandParams(0).enabled && !p.getEqDsp_1().isEnabled(), mode, "put back, it has factory values", 0);

    // Two graphs before the audio task gets to the first one: blocks that never ran go at once
    draw([&](DspGraph& g) { insert(g, id, BLOCK_EQ, MODULE_ID_EQ_DSP_1); }); use();
    draw([&](DspGraph& g) { removeNode(g, id); }); use();
    p.freeRetired();
    check(sameHeap(base), mode, "a block that never ran is given back at once", (double)(g_heap.bytes - base.bytes));
    calm();

    // Every type at once, on both paths (as many blocks as a graph can have), then another sample rate
    bool full = true;
    const bool all = draw([&](DspGraph& g) {
        for (uint8_t t : TYPES) insert(g, 0x30 + t, t, MODULE_ID_EQ_DSP_2);
#ifdef USING_SUB_OUT
        int effects = 0; for (int i = 0; i < g.nNodes; i++) effects += g.node[i].kind < BLOCK_TYPES;
        for (uint8_t t : TYPES) if (effects < GRAPH_MAX_MODULES) { insert(g, 0x50 + t, t, MODULE_ID_SUB_EQ); effects++; }
        full = effects == GRAPH_MAX_MODULES;
#endif
    });
    if (!all || !full) { check(false, mode, "a graph with every type is accepted", 0); return; }
    use();
    int have = 0;
    for (uint8_t i = 0x30; i < 0x70; i++) if (DspModule* m = p.getModuleById(i)) { m->enable(); have++; }
    calm(); a.run(300);
    int ran = 0;
    for (uint8_t i = 0x30; i < 0x70; i++) if (DspModule* m = p.getModuleById(i)) ran += m->part(0)->loadCyc > 0;
    Player::clear(); a.run(100);
    check(have >= (int)sizeof(TYPES) && ran == have && Player::step(0) > 0.2 * normal && Player::step(0) < 20 * normal && !p.getNanResets(), mode, "all types on every path: blocks that ran", ran);
    if (dual) { a.s->waitIdle(); a.s->flush(); }
    p.init(48000, 2);
    int rate = 0;
    for (uint8_t i = 0x30; i < 0x70; i++) if (DspModule* m = p.getModuleById(i)) rate += m->_sampleRate == 48000;
    a.run(50);
    check(rate >= (int)sizeof(TYPES) && rate == have && !p.graphBusy(), mode, "a new sample rate reaches the added blocks", rate);
    if (dual) { a.s->waitIdle(); a.s->flush(); }
    p.init((int32_t)FS, 2);

    // Anything at any time: a random graph every few blocks, IDs that come back with the same or another type
    Rng r{ dual ? 77u : 5u };
    int refused = 0, mixed = 0, tooMany = 0;
    for (int i = 0; i < 400; i++) {
        uint8_t ids[2][GRAPH_MAX_MODULES], type[0x80] = {}; size_t count[2] = {};
        static const uint8_t mainIds[] = { 0x02, 0x03, 0x04, 0x05, 0x0B, 0x06, 0x07, 0x0A, 0x08 }, subIds[] = { 0x11, 0x12, 0x13, 0x0C, 0x14 };
        for (int s = 0; s < 2; s++) {
            const uint8_t* have = s ? subIds : mainIds; const size_t nHave = s ? sizeof(subIds) : sizeof(mainIds);
            for (size_t k = 0; k < nHave; k++) if (r.pick(100) < 70) ids[s][count[s]++] = have[k];
            for (int k = r.pick(5); k > 0; k--) { const uint8_t x = 0x20 + 8 * s + r.pick(8); if (!type[x]) { type[x] = TYPES[r.pick(sizeof(TYPES))]; ids[s][count[s]++] = x; } }
            for (size_t k = count[s]; k > 1; k--) std::swap(ids[s][k - 1], ids[s][r.pick((int)k)]);
        }
        uint8_t m[GRAPH_MAX_MODULES] = { MODULE_ID_MMPARAM_GAIN, MODULE_ID_PRE_EQ, MODULE_ID_PRE_GAIN };
        memcpy(m + 3, ids[0], count[0]); m[3 + count[0]] = MODULE_ID_POST_GAIN;
        ids[1][count[1]] = MODULE_ID_SUB_GAIN;
#ifdef USING_SUB_OUT
        graphFromChains(m, count[0] + 4, ids[1], count[1] + 1, 2 + r.pick(2), u->graph);
#else
        graphFromChains(m, count[0] + 4, nullptr, 0, 0, u->graph);
#endif
        for (int k = 0; k < u->graph.nNodes; k++) { const uint8_t x = u->graph.node[k].id; if (x < 0x80 && type[x]) u->graph.node[k].kind = type[x]; }
        // Up to three mixers, each with a second input from any block further up
        int nMix = r.pick(4);
        for (int k = 0; k < nMix && u->graph.nWires < GRAPH_MAX_WIRES - 1; k++) {
            DspGraph& g = u->graph;
            const GraphWire at = g.wire[r.pick(g.nWires)];
            if (at.dst == MODULE_ID_MMPARAM_GAIN || at.dst == MODULE_ID_PRE_EQ || at.dst == 0x81 || at.dst == 0x82 || at.dst >= 0x90) continue;
            uint8_t dry = at.src;
            for (int up = r.pick(8); up > 0 && dry != MODULE_ID_PRE_EQ; up--) for (int w = 0; w < g.nWires; w++) if (g.wire[w].dst == dry && g.wire[w].pin == 0) { dry = g.wire[w].src; break; }
            insertMixer(g, (uint8_t)(0x90 + k), at.dst, dry, (int16_t)(-r.pick(12 * 256)), (uint8_t)r.pick(4));
        }
        const GraphResult got = p.prepareGraph(*u);
        if (got.err == GRAPH_ERR_BUFFERS && nMix) tooMany++;
        else if (got.err != GRAPH_OK) { refused++; printf("      refused: error %d, block 0x%02X, %d mixers\n", got.err, got.node, nMix); }
        else { use(); for (const GraphStep& s : u->prog.step) mixed += s.op == GRAPH_OP_ADD; }
        for (int k = r.pick(40); k > 0; k--) {
            if (dual) a.s->waitIdle();
            if (DspModule* m = p.getModuleById(0x01 + r.pick(0x30))) if (m->getModuleId() != MODULE_ID_SUB_GAIN || r.pick(4) == 0) m->setEnabled(r.pick(3) != 0);
            p.setMixerInput((uint8_t)(0x90 + r.pick(3)), (uint8_t)r.pick(3), (uint8_t)(r.pick(4) << 4), r.pick(2) ? 1.0f : 0.0f);
            a.block();
            if (r.pick(2)) p.freeRetired();
        }
    }
    check(mixed > 100 && tooMany < 200, mode, "mixer inputs in them; refused for want of buffers", tooMany);
    p.factoryGraph(u->graph); p.prepareGraph(*u); use(); calm(); p.freeRetired();
    bool finite = true;
    for (FakeChannel* c : g_ch) for (float x : c->dac) finite = finite && fabsf(x) <= 1.0f;
    check(!refused && sameHeap(base), mode, "400 random graphs while playing: bytes left on the heap", (double)(g_heap.bytes - base.bytes));

    check(finite, mode, "and every sample is a number", 0);

    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

// Parallel branches
static void mixers(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    DspPipeline& p = *a.p;
    a.twoTones = true;
#ifdef USING_SUB_OUT
    p.getSubGain().enable(); p.getSubEq().disable();
#endif
    auto u = std::make_unique<Update>();
    auto draw = [&](auto edit) { u->graph = *p.getGraph(); edit(u->graph); return p.prepareGraph(*u).err; };
    auto use  = [&] { if (dual) a.s->waitIdle(); p.useGraph(*u); };
    auto calm = [&] { int n = 0; while (p.graphBusy() && n++ < 1000) a.block(); a.run(3); p.freeRetired(); };
    auto late = [&](DspModule* m, float ms) { Compander& c = *static_cast<Compander*>(m); c.setRatioBelow(100); c.setRatioAbove(100); c.setLookahead(ms); c.enable(); };     // 1:1, only a delay
    auto live = [&](uint8_t pin, uint8_t what, float v) { if (dual) a.s->waitIdle(); return p.setMixerInput(0x90, pin, what, v); };
    auto loudest = [&](size_t ch = 0) { for (FakeChannel* c : g_ch) c->dac.clear(); a.run(60); double most = 0; for (float x : g_ch[ch]->dac) most = std::max(most, (double)fabsf(x)); return most; };
    a.run(100);
    const HostHeap base = g_heap;
    const double normal = loudest();
    Player::clear(); a.run(100); const double step = Player::step(0);

    // A branch with a lookahead against the direct one with the other polarity: silence only if they arrive together
    check(draw([&](DspGraph& g) { insertMixer(g, 0x90, MODULE_ID_EQ_DSP_1, MODULE_ID_PRE_GAIN, 0, GRAPH_WIRE_INVERT); }) == GRAPH_OK, mode, "a mixer is accepted", 0);
    use(); late(&p.getCompander(), 5.0f); calm(); a.run(20);
    check(loudest() < 1e-6 && normal > 0.2, mode, "a branch minus the direct one, 5 ms of lookahead in it", loudest());
    late(&p.getCompander(), 10.0f); a.run(20);
    check(loudest() < 1e-6, mode, "10 ms", loudest());
    p.getCompander().disable(); a.run(20);
    check(loudest() < 1e-6, mode, "none", loudest());
    // An input that does not wait for the others
    late(&p.getCompander(), 5.0f); a.run(20);
    Player::clear(); check(live(1, MIX_SYNC, 0) && !p.graphBusy(), mode, "sync off: without a break", 0); a.run(20);
    check(Player::step(0) < 2.5 * step, mode, "sync off: largest step", Player::step(0) / step);
    check(loudest() > 0.1 && p.getGraph()->wire[p.getGraph()->nWires - 1].flags == (GRAPH_WIRE_INVERT | GRAPH_WIRE_EARLY), mode, "sync off: the direct branch comes 5 ms before the other one", loudest());
    check(live(0, MIX_SYNC, 0), mode, "sync off for the late one", 0); live(1, MIX_SYNC, 1); a.run(20); check(loudest() < 1e-6, mode, "sync on again: together, the late one never waits", loudest());
    { DspGraph kept; uint8_t bytes[GRAPH_BLOB_MAX]; check(graphUnpack(bytes, graphPack(*p.getGraph(), bytes), kept) && !memcmp(kept.wire, p.getGraph()->wire, sizeof(kept.wire)), mode, "sync is stored with the graph", 0); }
    draw([&](DspGraph& g) { g.wire[g.nWires - 1].flags |= GRAPH_WIRE_EARLY; }); check(p.isRunning(*u), mode, "sync is not another graph", 0); use(); a.run(20); check(loudest() > 0.1, mode, "a graph with it", loudest());
    draw([&](DspGraph& g) { insert(g, 0x20, BLOCK_VOLUME, 0x90); }); use(); calm(); a.run(20); check(loudest() > 0.1, mode, "a new graph with it", loudest());
    draw([&](DspGraph& g) { removeNode(g, 0x20); for (int i = 0; i < g.nWires; i++) g.wire[i].flags &= ~GRAPH_WIRE_EARLY; }); use(); calm(); a.run(20); check(loudest() < 1e-6, mode, "and one without it", loudest());
    late(&p.getCompander(), 3.3f); a.run(20);
    p.setProfiling(true);
    if (dual) { bool all = true; for (int k = 2; k <= 13; k++) { a.s->waitIdle(); p.setFixedSplit((size_t)k, (size_t)(k % 7)); all = all && loudest() < 1e-6; } check(all, mode, "wherever the split between the cores is", 0); a.s->waitIdle(); p.setFixedSplit(6, 2); }

    // Inputs while playing: no fade, no click
    Player::clear();
    check(live(1, MIX_ON, 0) && !p.graphBusy(), mode, "an input can be switched off without a break", 0);
    a.run(60);
    check(Player::step(0) < 1.6 * step, mode, "largest step", Player::step(0) / step);
    check(fabs(loudest() - normal) < 1e-3, mode, "then only the other one is heard", loudest() / normal);
    Player::clear(); live(1, MIX_ON, 1); live(1, MIX_INVERT, 0); a.run(10); live(0, MIX_GAIN, -6.0f); live(1, MIX_GAIN, -6.0f); a.run(60);
    check(Player::step(0) < 2.5 * step, mode, "polarity and gain: largest step", Player::step(0) / step);
    check(fabs(loudest() / normal - 1.0024) < 1e-3, mode, "two times -6 dB is what it was", loudest() / normal);
    const GraphWire& w = p.getGraph()->wire[p.getGraph()->nWires - 1];
    check(w.src == MODULE_ID_PRE_GAIN && w.gainQ88 == -6 * 256 && w.flags == 0, mode, "the graph has the values, for presets and the app", w.gainQ88);
    check(!live(2, MIX_GAIN, 0) && !live(0, 0x40, 0) && !live(0, MIX_GAIN, 24.1f) && !live(0, MIX_GAIN, NAN) && !live(0, MIX_GAIN, -61) && !p.setMixerInput(0x91, 0, MIX_GAIN, 0), mode, "no such input, no such mixer, out of range", 0);

    // The same drawing with other gains: also without a break
    check(draw([&](DspGraph& g) { for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == 0x90) g.wire[i].gainQ88 = -12 * 256; }) == GRAPH_OK && p.isRunning(*u), mode, "other gains are not another graph", 0);
    Player::clear(); use();
    const bool quiet = !p.graphBusy(); a.run(60);
    check(quiet && Player::step(0) < 1.6 * step && fabs(loudest() / normal - 0.5024) < 1e-3, mode, "they are taken over while playing", loudest() / normal);
    p.freeRetired();
    draw([&](DspGraph& g) { insert(g, 0x20, BLOCK_VOLUME, 0x90); }); use(); live(0, MIX_GAIN, 0); live(1, MIX_ON, 0); calm();
    check(fabs(loudest() / normal - 1) < 1e-3, mode, "a gain that changes while the graph is being switched", loudest() / normal);

    // Four branches, each with its own lookahead, and what is left when they are taken out
    draw([&](DspGraph& g) { removeNode(g, 0x20);
        for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == 0x90) { g.wire[i].gainQ88 = -3083; g.wire[i].flags = 0; }     // -12.04 dB
        for (uint8_t k = 0; k < 2; k++) { const uint8_t id = (uint8_t)(0x20 + k); g.node[g.nNodes++] = { id, BLOCK_COMPANDER, 0, 0, 0 };
            g.wire[g.nWires++] = { MODULE_ID_PRE_GAIN, id, 0, 0, 0 }; g.wire[g.nWires++] = { id, 0x90, (uint8_t)(2 + k), 0, -3083 }; } });
    use(); late(p.getModuleById(0x20), 7.0f); late(p.getModuleById(0x21), 1.0f); calm(); a.run(20);
    check(fabs(loudest() / normal - 1) < 2e-3, mode, "four branches with 3.3, 0, 7 and 1 ms", loudest() / normal);
#ifdef USING_SUB_OUT
    auto apart = [&] { for (FakeChannel* c : g_ch) c->dac.clear(); a.run(60); const std::vector<float> &m = g_ch[0]->dac, &s = g_ch[2]->dac; double worst = 0;
        for (size_t i = 0; i < m.size() / 2; i++) worst = std::max(worst, (double)fabsf(s[SUB_OUT_CHANNELS * i] - 0.5f * (m[2 * i] + m[2 * i + 1]))); return worst; };
    check(apart() < 1e-3, mode, "the sub waits for the latest branch", apart());
#endif
    // A NaN in a delay line does not stay
    if (dual) a.s->waitIdle();
    p.setOutputGuard(true);
    for (GraphStep& s : p._prog[p._active].step) if (s.op == GRAPH_OP_ADD && s.late) { MixInput& m = *static_cast<MixInput*>(s.m); m._ring[2 * ((m._w + m._size - 1) % m._size)] = NAN; }
    a.run(100);
    check(p.getNanResets() > 0 && p.getNanResets() < 5 && fabs(loudest() / normal - 1) < 2e-3, mode, "NaN in a delay line: times muted", p.getNanResets());
    p.setOutputGuard(false);
#ifdef USING_SUB_OUT
    // The sub leaves the main path at two places
    late(&p.getCompander(), 5.0f);
    draw([&](DspGraph& g) { p.factoryGraph(g); insertMixer(g, 0x91, MODULE_ID_SUB_GAIN, MODULE_ID_COMPANDER, 0, GRAPH_WIRE_INVERT); g.wire[g.nWires - 1].src = 0x92;
        g.node[g.nNodes++] = { 0x92, GRAPH_KIND_MONO, 0, 0, 0 }; g.wire[g.nWires++] = { MODULE_ID_COMPANDER, 0x92, 0, 0, 0 }; });
    use(); calm(); p.getSubEq().disable(); a.run(20);
    check(loudest(2) < 1e-6 && loudest() > 0.2, mode, "sub from two places of the main path, one minus the other", loudest(2));
    draw([&](DspGraph& g) { for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == 0x91) { g.wire[i].flags = 0; g.wire[i].gainQ88 = -1541; } }); use(); a.run(20);
    check(apart() < 1e-3, mode, "and their sum in step with the mains", apart());
#endif
    // A new sample rate keeps mixers; then nothing is left of them
    if (dual) { a.s->waitIdle(); a.s->flush(); }
    p.init(48000, 2); a.run(20);
    if (dual) { a.s->waitIdle(); a.s->flush(); }
    p.init((int32_t)FS, 2); a.run(20);
    check(!p.graphBusy(), mode, "sample rate changed with mixers", 0);
    {
        const size_t room = g_heap.internalFree; const HostHeap now = g_heap;
        draw([&](DspGraph& g) { p.factoryGraph(g); insertMixer(g, 0x93, MODULE_ID_EQ_DSP_1, MODULE_ID_PRE_GAIN); }); u->dropFresh();
        g_heap.internalFree = BLOCK_HEAP_RESERVE + 10;
        const GraphResult r = p.prepareGraph(*u);
        check(r.err == GRAPH_ERR_MEMORY && r.node == 0x93 && g_heap.blocks == now.blocks, mode, "no memory for a mixer: refused, and says which", r.err);
        g_heap.internalFree = room;
    }
    draw([&](DspGraph& g) { p.factoryGraph(g); }); use(); calm();
    check(sameHeap(base), mode, "mixers removed: bytes left on the heap", (double)(g_heap.bytes - base.bytes));
    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

// ── The second input ──
static void second(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    DspPipeline& p = *a.p;
    a.twoTones = true; a.aux = 1;
#ifdef USING_SUB_OUT
    p.getSubGain().enable(); p.getSubEq().disable();
#endif
    auto u = std::make_unique<Update>();
    auto draw = [&](auto edit) { p.factoryGraph(u->graph); u->graph.node[u->graph.nNodes++] = { 0x91, GRAPH_KIND_IN_AUX, 0, 0, 0 }; edit(u->graph); return p.prepareGraph(*u); };
    auto use  = [&] { if (dual) a.s->waitIdle(); p.useGraph(*u); int n = 0; while (p.graphBusy() && n++ < 1000) a.block(); a.run(20); p.freeRetired(); };
    auto set  = [&](uint8_t pin, uint8_t what, float v) { if (dual) a.s->waitIdle(); p.setMixerInput(0x90, pin, what, v); a.run(20); };
    auto loudest = [&](size_t ch = 0) { for (FakeChannel* c : g_ch) c->dac.clear(); a.run(60); double most = 0; for (float x : g_ch[ch]->dac) most = std::max(most, (double)fabsf(x)); return most; };
    a.run(100);
    const double normal = loudest();
    check(!p.hasAux() && p.heardInputs() == GRAPH_INPUT_MAIN, mode, "aux: not in the factory graph", p.heardInputs());
    check(draw([](DspGraph&) {}).err == GRAPH_OK && p.isRunning(*u), mode, "aux: without a wire nothing changes", 0);

    // Both are the same signal: one minus the other is silence only if each block meets its own
    draw([](DspGraph& g) { insertMixer(g, 0x90, MODULE_ID_MMPARAM_GAIN, 0x91, 0, GRAPH_WIRE_INVERT); }); use();
    check(p.hasAux() && p.heardInputs() == (GRAPH_INPUT_MAIN | GRAPH_INPUT_AUX) && loudest() == 0 && normal > 0.2, mode, "aux: IN minus AUX IN before the menu volume", loudest());
    if (dual) { bool all = true; for (int k = 2; k <= 13; k++) { a.s->waitIdle(); p.setFixedSplit((size_t)k, (size_t)(k % 7)); all = all && loudest() == 0; } check(all, mode, "aux: wherever the split between the cores is", 0); a.s->waitIdle(); p.setFixedSplit(6, 2); }
    set(0, MIX_ON, 0);
    check(fabs(loudest() / normal - 1) < 1e-3 && p.heardInputs() == GRAPH_INPUT_AUX, mode, "aux: only this one", loudest() / normal);
    set(0, MIX_ON, 1); set(1, MIX_ON, 0);
    check(fabs(loudest() / normal - 1) < 1e-3 && p.heardInputs() == GRAPH_INPUT_MAIN && p.hasAux(), mode, "aux: only the other one", loudest() / normal);

    // Behind an effect with a lookahead, where it has to wait
    draw([](DspGraph& g) { insertMixer(g, 0x90, MODULE_ID_EXCITER, 0x91, 0, GRAPH_WIRE_INVERT); }); use();
    p.getCompander().setRatioBelow(100); p.getCompander().setRatioAbove(100); p.getCompander().setLookahead(5.0f); p.getCompander().enable(); a.run(20);
    check(loudest() < 1e-6, mode, "aux: joins behind 5 ms of lookahead", loudest());
#ifdef USING_SUB_OUT
    // The sub plays the second input alone, in step with the mains
    draw([](DspGraph& g) { for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == 0x83) g.wire[i].src = 0x91; }); use();
    for (FakeChannel* c : g_ch) c->dac.clear(); a.run(60);
    const std::vector<float> &m = g_ch[0]->dac, &s = g_ch[2]->dac; double worst = 0;
    for (size_t i = 0; i < m.size() / 2; i++) worst = std::max(worst, (double)fabsf(s[SUB_OUT_CHANNELS * i] - 0.5f * (m[2 * i] + m[2 * i + 1])));
    check(worst < 1e-5 && p.heardInputs() == (GRAPH_INPUT_MAIN | GRAPH_INPUT_AUX), mode, "aux: feeds the sub, in step with the mains", worst);
    a.aux = 0; a.run(20); check(loudest(2) == 0 && loudest() > 0.2, mode, "aux: silent, and so is the sub", loudest(2)); a.aux = 1;
#endif
    // Its DMA buffers need memory as well, but only once
    const size_t room = g_heap.internalFree;
    p.factoryGraph(u->graph); p.prepareGraph(*u); use();
    check(!p.hasAux(), mode, "aux: gone with the factory graph", 0);
    g_heap.internalFree = BLOCK_HEAP_RESERVE + AUX_PORT_BYTES - 1;
    const GraphResult r = draw([](DspGraph&) {});
    check(r.err == GRAPH_ERR_MEMORY && r.node == 0x91, mode, "aux: no memory for its port: refused, and says which block", r.err);
    g_heap.internalFree = room; draw([](DspGraph&) {}); use();
    g_heap.internalFree = BLOCK_HEAP_RESERVE + 100;
    check(draw([](DspGraph&) {}).err == GRAPH_OK, mode, "aux: what is open needs none", 0);
    g_heap.internalFree = room;
    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

#if DSP_DUAL_CORE
// Internal RAM, which WiFi needs as well: only the buffers that every graph uses. Those of mixers and of the second input are in the PSRAM
static void memory() {
    const size_t block = DSP_FRAME_SAMPLES * sizeof(float);
    check(sizeof(DspFrame) < 2 * block + 256, "two cores", "bytes of a frame", (double)sizeof(DspFrame));
    check(sizeof(SharedScratchpad) == 5 * block, "two cores", "bytes of a scratchpad", (double)sizeof(SharedScratchpad));
    // With neither PSRAM nor internal RAM for them: no second input, no mixer besides a sub, but the factory graph plays
    const size_t room = g_heap.internalFree;
    g_heap.noPsram = true; g_heap.internalFree = block;
    Player a(true); DspPipeline& p = *a.p;
    g_heap.noPsram = false; g_heap.internalFree = room;
    a.run(100); for (FakeChannel* c : g_ch) c->dac.clear(); a.run(60);
    double most = 0; for (float x : g_ch[0]->dac) most = std::max(most, (double)fabsf(x));
    auto u = std::make_unique<Update>();
    p.factoryGraph(u->graph); insertMixer(u->graph, 0x90, MODULE_ID_EQ_DSP_1, MODULE_ID_PRE_GAIN); const uint8_t mix = p.prepareGraph(*u).err;
    p.factoryGraph(u->graph); u->graph.node[u->graph.nNodes++] = { 0x91, GRAPH_KIND_IN_AUX, 0, 0, 0 }; const uint8_t aux = p.prepareGraph(*u).err;
    p.factoryGraph(u->graph); const uint8_t plain = p.prepareGraph(*u).err;
    check(most > 0.2 && (mix != GRAPH_OK) == (GRAPH_MAX_BUFFERS > 3) && aux != GRAPH_OK && plain == GRAPH_OK, "two cores", "no memory for the buffers of mixers: what needs them is refused, the rest plays", most);
    a.s->flush(); a.s->~DspSplit();
}

// With the second core switched off the split pipeline plays what the plain one plays, sample by sample
static void alone() {
    std::vector<float> main[2], sub[2];
    for (int k = 0; k < 2; k++) {
        g_alone = k; Player a(k); DspPipeline& p = *a.p; a.twoTones = true;
        p.getCompander().setThreshold(-20); p.getCompander().setLookahead(5.0f); p.getCompander().enable(); p.getExciter().enable(); p.getDrc().enable();
#ifdef USING_SUB_OUT
        a.run(5); if (k) a.s->waitIdle(); p.getSubGain().enable();
#endif
        a.run(200);
        main[k] = g_ch[0]->dac; if (g_ch.size() > 2) sub[k] = g_ch[2]->dac;
        if (k) { a.s->flush(); a.s->~DspSplit(); }
    }
    g_alone = false;
    check(main[0].size() > 50000 && main[0] == main[1] && sub[0] == sub[1], "second core off", "same samples as the plain pipeline", (double)main[1].size());
}
#endif

// The bands of a crossover are steps of their own: into a mixer, to the sub, on either core
static void crossovers(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    DspPipeline& p = *a.p;
    a.twoTones = true;
#ifdef USING_SUB_OUT
    p.getSubGain().enable(); p.getSubEq().disable();
#endif
    auto u = std::make_unique<Update>();
    auto draw = [&](auto edit) { u->graph = *p.getGraph(); edit(u->graph); return p.prepareGraph(*u).err; };
    auto use  = [&] { if (dual) a.s->waitIdle(); p.useGraph(*u); };
    auto calm = [&] { int n = 0; while (p.graphBusy() && n++ < 1000) a.block(); a.run(30); p.freeRetired(); };
    auto loudest = [&](size_t ch = 0) { for (FakeChannel* c : g_ch) c->dac.clear(); a.run(60); double most = 0; for (float x : g_ch[ch]->dac) most = std::max(most, (double)fabsf(x)); return most; };
    a.run(100);
    const HostHeap base = g_heap;
    const double normal = loudest();
    Player::clear(); a.run(100); const double step = Player::step(0);

    const uint8_t x = 0x20, mix = 0x90;
    const GraphError e = draw([&](DspGraph& g) {
        insert(g, x, BLOCK_CROSSOVER, MODULE_ID_EQ_DSP_1); insertMixer(g, mix, MODULE_ID_EQ_DSP_1, x);
        for (uint8_t o = 0, w = 0; w < g.nWires; w++) if (g.wire[w].src == x) g.wire[w].out = o++;
        g.wire[g.nWires++] = { x, mix, 2, 0, 0, 2 };
#ifdef USING_SUB_OUT
        for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == 0x83) { g.wire[i].src = x; g.wire[i].out = 0; }
#endif
    });
    check(e == GRAPH_OK, mode, "a crossover with all outputs is accepted", e); if (e) return;
    Crossover* c = nullptr; for (DspModule* m = u->fresh; m; m = m->nextBlock) if (m->getModuleId() == x) c = static_cast<Crossover*>(m);
    c->setWays(3); c->setFreq(0, 90); c->setFreq(2, 400);
    Player::clear(); use(); calm();
    check(Player::step(0) < 1.6 * step, mode, "a crossover comes in: largest step", Player::step(0) / step);
    check(fabs(loudest() / normal - 1) < 2e-3, mode, "three bands into a mixer are what it was", loudest() / normal);
    check(p.runs(*c) && p.getLoad(*c) >= 0 && c->part(0)->loadCyc && c->part(1)->loadCyc && c->part(2)->loadCyc && !c->loadCyc, mode, "all three ran", p.getLoad(*c));
    const float cyc = p._cycPerSample; p._cycPerSample = 1000.0f * (c->part(0)->loadCyc + c->part(1)->loadCyc + c->part(2)->loadCyc) / (250.0f * N);
    const uint16_t load = p.getLoad(*c); p._cycPerSample = cyc;
    check(load == 250, mode, "the load of the block is that of its bands", load);
#if DSP_DUAL_CORE
    if (dual) { double worst = 0; Player::clear(); for (int k = 2; k <= 16; k++) { a.s->waitIdle(); p.setFixedSplit((size_t)k, (size_t)(k % 7)); worst = std::max(worst, fabs(loudest() / normal - 1)); } check(worst < 2e-3, mode, "wherever the split between the cores is", worst); a.s->waitIdle(); p.setFixedSplit(6, 2); }
#endif
#ifdef USING_SUB_OUT
    const double low = loudest(2); if (dual) a.s->waitIdle(); c->setGain(0, -6.0206f); a.run(20);
    check(fabs(loudest(2) / low - 0.5) < 2e-3, mode, "the sub gets the low band", loudest(2) / low);
    if (dual) a.s->waitIdle(); c->setGain(0, 0);
#endif
    // While it plays: ways, filters, off and on
    a.run(20); Player::clear();
    const auto set = [&](auto f) { if (dual) a.s->waitIdle(); f(); a.run(20); };
    set([&] { c->setWays(2); }); set([&] { c->setFilter(0, XOVER_LR48); }); set([&] { c->setFreq(0, 300); }); set([&] { c->setWays(3); }); set([&] { c->setInvert(1, 1); }); set([&] { c->setInvert(1, 0); });
    check(Player::step(0) < 3.5 * step, mode, "ways, filters and polarity while it plays: largest step (a band turned round within a block has 2.5)", Player::step(0) / step);
    set([&] { c->disable(); });
    check(fabs(loudest() / normal - 3) < 2e-2, mode, "switched off: everything at each output, three times in the mixer", loudest() / normal);
    set([&] { c->enable(); c->setFilter(0, XOVER_LR24); }); a.run(40);
    check(fabs(loudest() / normal - 1) < 2e-3, mode, "on again", loudest() / normal);

    // Another output on a wire is another graph
    draw([&](DspGraph& g) { for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == mix && g.wire[i].pin == 2) g.wire[i].out = 1; });
    const bool same = p.isRunning(*u);
    Player::clear(); use(); calm();
    check(!same && Player::step(0) < 1.6 * step, mode, "a wire from another output: faded, largest step", Player::step(0) / step);
    // Taken out while it runs, straight from the mixer
    draw([&](DspGraph& g) { p.factoryGraph(g); }); use();
    for (int i = 0; i < 4; i++) { p.freeRetired(); a.block(); }
    calm();
    check(g_heap.blocks == base.blocks && g_heap.bytes == base.bytes, mode, "a crossover that is taken out gives its memory back", (double)(g_heap.bytes - base.bytes));
    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

#ifdef USING_SUB_OUT
// What the sub output plays without a Mono block on its way, next to a main path with lookahead
static void stereoSub(bool dual) {
    const char* mode = modeName(dual);
    Player a(dual);
    DspPipeline& p = *a.p;
    a.twoTones = true;
    p.getSubGain().enable(); p.getSubEq().disable();
    p.getCompander().setRatioBelow(100); p.getCompander().setRatioAbove(100); p.getCompander().setLookahead(5.0f); p.getCompander().enable();       // 1:1, 480 frames late
    auto u = std::make_unique<Update>();
    // Largest difference between the sub DAC and the mains, or their middle
    auto compare = [&](bool middle) {
        for (FakeChannel* c : g_ch) c->dac.clear();
        a.run(60);
        const std::vector<float> &m = g_ch[0]->dac, &s = g_ch[2]->dac; double worst = s.size() == m.size() / 2 * SUB_OUT_CHANNELS ? 0 : 9;
        for (size_t i = 0; i < m.size() / 2 && worst < 9; i++) for (int c = 0; c < SUB_OUT_CHANNELS; c++)
            worst = std::max(worst, (double)fabsf(s[SUB_OUT_CHANNELS * i + c] - (middle ? 0.5f * (m[2 * i] + m[2 * i + 1]) : m[2 * i + c])));
        return worst;
    };
    a.run(100);
    check(compare(true) < 1e-5, mode, "sub with a Mono block: (L+R)/2 in step with the mains", compare(true));
    auto use = [&](auto edit) { u->graph = *p.getGraph(); edit(u->graph); const bool ok = p.prepareGraph(*u).err == GRAPH_OK; if (dual) a.s->waitIdle(); if (ok) p.useGraph(*u); a.run(100); return ok; };
    const bool all = use([](DspGraph& g) { removeNode(g, 0x83); });
    const bool oneChannel = SUB_OUT_CHANNELS == 1;                  // nothing changes there
    check(all && compare(oneChannel) < 1e-5, mode, "sub without one: left and right in step with the mains", compare(oneChannel));
    p.getCompander().setLookahead(10.0f); a.run(100);
    check(compare(oneChannel) < 1e-5, mode, "and after the lookahead has changed", compare(oneChannel));
    // Straight from the main path into Sub Gain, and the lookahead on the shared part
    const bool bare = use([](DspGraph& g) { for (uint8_t id : { MODULE_ID_SUB_DYNAMIC_BASS, MODULE_ID_SUB_EQ, MODULE_ID_SUB_DYNAMIC_EQ, MODULE_ID_ISF_2, MODULE_ID_SUB_DRC }) removeNode(g, id);
        for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == MODULE_ID_SUB_GAIN) g.wire[i].src = MODULE_ID_COMPANDER; });
    check(bare && compare(oneChannel) < 1e-5, mode, "sub straight from the Compander", compare(oneChannel));
    const bool back = use([&](DspGraph& g) { p.factoryGraph(g); });
    p.getSubEq().disable(); a.run(100);                             // it came back with its low pass
    check(back && compare(true) < 1e-5, mode, "the factory graph again: mono", compare(true));
    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}
#endif

#if DSP_DUAL_CORE
// While the two cores work on two blocks, no effect may be in both parts
static void shared() {
    DspPipeline* p = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
    p->init((int32_t)FS, 2);
#ifdef USING_SUB_OUT
    p->getSubGain().enable();
#endif
    auto a = std::make_unique<Update>(), b = std::make_unique<Update>();
    p->factoryGraph(a->graph); p->prepareGraph(*a);
    b->graph = a->graph; removeNode(b->graph, MODULE_ID_DRC); insert(b->graph, MODULE_ID_DRC, BLOCK_DRC, MODULE_ID_COMPANDER); p->prepareGraph(*b);
    auto frame = [&](const Update& u, size_t k, size_t j) {
        p->_prog[p->_active] = u.prog; p->setFixedSplit(k, j);
        auto f = std::make_unique<DspFrame>(); p->planStages(*f, N); f->prog = &u.prog; return f;
    };
    int wrong = 0, n = 0, yes = 0;
    for (const Update* x : { a.get(), b.get() }) for (const Update* y : { a.get(), b.get() })
        for (size_t k1 = 2; k1 <= 14; k1++) for (size_t k2 = 2; k2 <= 14; k2++) for (size_t j = 0; j < 8; j++) {
            auto next = frame(*x, k1, j), pending = frame(*y, k2, (j * 3) % 8);
            bool both = false;
            for (int i = 0; i < x->prog.nSteps; i++) for (int m = 0; m < y->prog.nSteps; m++) {
                const GraphStep &s = x->prog.step[i], &t = y->prog.step[m];
                if (!(next->maskA >> i & 1) || !(pending->maskB >> m & 1)) continue;
                if ((s.op == GRAPH_OP_MODULE && t.op == GRAPH_OP_MODULE && s.block == t.block) || (s.align && t.align)) both = true;
            }
            n++; yes += both;
            if (DspPipeline::stagesShareModule(*next, *pending) != both) wrong++;
        }
    check(!wrong && yes > 100 && n - yes > 100, "two cores", "blocks that must wait for the other core: wrong decisions", wrong);
}
#endif

int main() {
#if DSP_DUAL_CORE
    shared();
#endif
    test(false);
    test(true);
    second(false);
    second(true);
    silent(false);
    silent(true);
#if DSP_DUAL_CORE
    memory();
    alone();
    g_alone = true;
    test(true); second(true); mixers(true);
    g_alone = false;
#endif
    blocks(false);
    blocks(true);
    mixers(false);
    mixers(true);
    crossovers(false);
    crossovers(true);
#ifdef USING_SUB_OUT
    stereoSub(false);
    stereoSub(true);
#endif
    return fails ? 1 : 0;
}

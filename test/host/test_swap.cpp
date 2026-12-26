// Changing the effect graph while audio plays: the loop of audioTask with the real pipeline, core split and output stage.
// A low sine goes in; any step at the DAC that is larger than the steps of the sine itself is a click.
#include <Arduino.h>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#define private public
#define protected public
#include "audio/audio_io.h"
#include "effects/dsp_split.h"
#undef private
#undef protected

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
esp_err_t i2s_channel_write(i2s_chan_handle_t h, const void* d, size_t n, size_t* done, uint32_t) {
    for (size_t i = 0; i < n / 4; i++) h->dac.push_back((float)(((const int32_t*)d)[i] / 2147483648.0));
    *done = n; return ESP_OK;
}

static int fails = 0;
static void check(bool ok, const char* mode, const char* name, double value) {
    printf("%s  swap, %s: %s (%g)\n", ok ? "PASS" : "FAIL", mode, name, value); if (!ok) fails++;
}

static const int   N = DSP_FRAME_SIZE;
static const float FS = 96000, HZ = 50, LEVEL = 0.25f;

struct Player {
    AudioIO io; DspPipeline* p; DspSplit* s; bool dual, on = true; long t = 0;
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
        static float mono[DSP_FRAME_SAMPLES];
        float* in = dual ? s->inputBuffer() : mono;
        for (int i = 0; i < N; i++, t++) in[2 * i] = in[2 * i + 1] = LEVEL * sinf((float)(2 * M_PI * fmod(HZ * (double)t / FS, 1.0)));
        const float *m, *sub = nullptr;
        if (dual) { const DspSplit::Out o = s->process(N); m = o.main; sub = o.sub; }
        else {
            m = p->processFrame(in, N);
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
        const std::vector<float>& d = g_ch[ch]->dac; const size_t w = ch == 0 ? 2 : 1; double worst = 0;
        for (size_t i = w; i < d.size(); i += w) worst = std::max(worst, (double)fabsf(d[i] - d[i - w]));
        return worst;
    }
    static void clear() {                           // keeps the last frame, so that a step at the border counts
        for (FakeChannel* c : g_ch) if (c->dac.size() > 2) c->dac.erase(c->dac.begin(), c->dac.end() - 2);
    }
};
typedef DspPipeline::GraphUpdate Update;

static void test(bool dual) {
    const char* mode = dual ? "two cores" : "one core";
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
        for (int i = 0; i < g.nNodes; i++) if (g.node[i].kind == id) node = g.node[i].id;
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
    auto v = std::make_unique<Update>(*u);
    reversed(); p.useGraph(*u); a.run(1); if (dual) a.s->waitIdle();
    p.useGraph(*v); a.run(100);
    p.getOrder(*p.getGraph(), false, now);
    check(!memcmp(now, ids, n) && !p.graphBusy(), mode, "changed back before the switch", 0);

    // A refused graph changes nothing
    u->graph = *p.getGraph(); u->graph.nWires--;
    const GraphResult bad = p.prepareGraph(*u);
    check(bad.err != GRAPH_OK && !memcmp(p.getGraph(), &v->graph, sizeof(DspGraph)), mode, "a refused graph changes nothing", bad.err);
    p.factoryGraph(u->graph); u->graph.node[u->graph.nNodes++] = { 77, GRAPH_KIND_MIXER, 0, 0 };
    const GraphResult mix = p.prepareGraph(*u);
    check(mix.err == GRAPH_ERR_BUFFERS && mix.node == 77, mode, "mixers are refused for now", mix.err);

    // A preset with another graph: silence first, then everything changes at once
    p.requestSilence(); for (blocks = 0; !p.isSilent() && blocks < 100; blocks++) a.block();
    check(p.isSilent() && blocks <= 4, mode, "silence before a preset: blocks", blocks);
    reversed(); if (dual) a.s->waitIdle();
    p.useGraph(*u); a.run(100);
    check(!p.graphBusy() && !p.isSilent(), mode, "and the sound comes back", 0);

    if (dual) { a.s->flush(); a.s->~DspSplit(); }
}

int main() {
    test(false);
    test(true);
    return fails ? 1 : 0;
}

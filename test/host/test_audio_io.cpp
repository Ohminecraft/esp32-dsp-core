// Host test of src/audio/audio_io.cpp on a fake driver: the I2S clock setup and the edges of the output signal.
//
// Clock: as a slave the port samples BCLK/WS with its own module clock, 8 x BCLK of the CONFIGURED rate (IDF i2s_std.c).
// IDF asks for at least 8 x the real BCLK. The source changes its rate 1.5-2 s before AudioSync reports it, so this has to
// hold for every pair of configured and real rate.
//
// Edges: a DC signal is played through a model of the driver's DMA ring (starts at buffer 0; a buffer is cleared after it was
// sent; buffers not sent yet keep their data over a restart). Any jump at the DAC is a pop.
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <vector>
#include "dsp_types.h"
#include "audio/audio_io.h"

static const int RING = DSP_DMA_BUFFER_COUNT;
struct FakeChannel {
    uint32_t rate = 0;
    bool     enabled = false;
    size_t   words = DSP_FRAME_SAMPLES;             // per DMA buffer
    std::vector<int32_t> desc[RING];
    int      play = 0, queued = 0;
    std::vector<float> dac;                         // every word sent
    void fill(const void* d, size_t bytes) { desc[(play + queued++) % RING].assign((const int32_t*)d, (const int32_t*)d + bytes / 4); }
    void period() {                                 // one DMA buffer goes out
        std::vector<int32_t>& b = desc[play];
        b.resize(words, 0);
        for (int32_t v : b) dac.push_back((float)(v / 2147483648.0));
        b.assign(words, 0);
        play = (play + 1) % RING;
        if (queued) queued--;
    }
};
static std::vector<FakeChannel*> g_ch;              // in the order they were created: main TX, main RX, sub TX
static int g_late = 0;                              // clock changed while the channel was running: the driver refuses that
HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}
static FakeChannel* add() { g_ch.push_back(new FakeChannel); return g_ch.back(); }
esp_err_t i2s_new_channel(const i2s_chan_config_t*, i2s_chan_handle_t* tx, i2s_chan_handle_t* rx) { if (tx) *tx = add(); if (rx) *rx = add(); return ESP_OK; }
esp_err_t i2s_del_channel(i2s_chan_handle_t) { return ESP_OK; }
esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t h, const i2s_std_config_t* c) { h->rate = c->clk_cfg.sample_rate_hz; h->words = DSP_FRAME_SIZE * c->slot_cfg.slot_mode; return ESP_OK; }
esp_err_t i2s_channel_reconfig_std_clock(i2s_chan_handle_t h, const i2s_std_clk_config_t* c) { if (h->enabled) g_late++; h->rate = c->sample_rate_hz; return ESP_OK; }
esp_err_t i2s_channel_register_event_callback(i2s_chan_handle_t, const i2s_event_callbacks_t*, void*) { return ESP_OK; }
esp_err_t i2s_channel_enable(i2s_chan_handle_t h) { h->enabled = true; return ESP_OK; }
esp_err_t i2s_channel_disable(i2s_chan_handle_t h) { h->enabled = false; h->play = h->queued = 0; return ESP_OK; }
esp_err_t i2s_channel_preload_data(i2s_chan_handle_t h, const void* d, size_t n, size_t* done) {
    if (h->queued < RING) { h->fill(d, n); *done = n; } else *done = 0;
    return ESP_OK;
}
esp_err_t i2s_channel_read(i2s_chan_handle_t, void*, size_t, size_t*, uint32_t) { return ESP_ERR_TIMEOUT; }
esp_err_t i2s_channel_write(i2s_chan_handle_t h, const void* d, size_t n, size_t* done, uint32_t) {
    while (h->queued >= RING - 1) h->period();      // waits for a free buffer
    h->fill(d, n);
    *done = n;
    return ESP_OK;
}

static int g_mode[64], g_level[64];                 // of the pins, before the driver has them
void pinMode(uint8_t pin, uint8_t mode) { g_mode[pin] = mode; }
void digitalWrite(uint8_t pin, uint8_t level) { g_level[pin] = level; }

static int fails = 0;
static void check(bool ok, const char* name, double value) { printf("%s  audio_io: %s (%g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

// ── Clock setup ─────────────────────────────────────────────────────────────
static const int RATES[] = { 44100, 48000, 96000 };
static void checkRatio(int real, const char* what, int configured) {
    double ratio = 1e9;
    bool on = true;
    for (FakeChannel* c : g_ch) { ratio = std::min(ratio, 8.0 * c->rate / real); on = on && c->enabled; }
    char name[96];
    snprintf(name, sizeof(name), "%s %d Hz, source at %d Hz: module clock / BCLK", what, configured, real);
    check(ratio >= 8.0 && on && !g_late, name, ratio);
}
static void testClock() {
    AudioIO io;
    io.init(DSP_SAMPLE_RATE_DEFAULT, 2);
    for (int real : RATES) checkRatio(real, "after boot at", DSP_SAMPLE_RATE_DEFAULT);
    for (int configured : RATES) {
        io.reinit(configured);
        for (int real : RATES) checkRatio(real, "running at", configured);
    }
}

// ── Output edges ────────────────────────────────────────────────────────────
static const float  LEVEL  = 0.5f, RIGHT = -0.25f;  // left and right channel
static const double SMOOTH = 0.0005;                // largest step between two frames that counts as a fade
static void play(AudioIO& io, int blocks) {         // what audioTask does per block
    static float b[DSP_FRAME_SAMPLES];
    for (size_t i = 0; i < DSP_FRAME_SAMPLES; i++) b[i] = i & 1 ? RIGHT : LEVEL;
    while (blocks--) {
        io.writeFrame(b, DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
        io.writeSub(b, DSP_FRAME_SIZE);
#endif
    }
}
static int stop(AudioIO& io) {                      // audioTask after parkAudioTask(): plays on until the output is silent
    int n = 0;
    io.setOutputOn(false);
    while (!io.outputDrained() && n < 1000) { play(io, 1); n++; }
    return n;
}
static void clearDac() { for (FakeChannel* c : g_ch) c->dac.clear(); }
static void idle(int periods) { for (FakeChannel* c : g_ch) for (int i = 0; i < periods; i++) c->period(); }
static double worstStep(float before) {             // left channel of the mains; `before` = level ahead of the capture
    double worst = 0;
    const std::vector<float>& d = g_ch[0]->dac;
    for (size_t i = 0; i < d.size(); i += 2) { worst = std::max(worst, (double)fabsf(d[i] - before)); before = d[i]; }
    return worst;
}

static float left() { return g_ch[0]->dac.end()[-2]; }      // of the last frame

static void testEdges() {
    int n;
    g_ch.clear();
    AudioIO io;
    io.init(DSP_SAMPLE_RATE_DEFAULT, 2);

    io.setOutputOn(true); play(io, 40);
    check(worstStep(0) < SMOOTH, "start: largest step", worstStep(0));
    check(left() == LEVEL, "playing: samples unchanged", left());

    clearDac();
    const int blocks = stop(io);
    io.reinit(96000); idle(30);                     // the pipeline is being rebuilt: the ring runs on its own
    io.setOutputOn(true); play(io, 40);
    check(worstStep(LEVEL) < SMOOTH, "rate change: largest step over stop, restart and start", worstStep(LEVEL));
    check(blocks > 0 && blocks * DSP_FRAME_SIZE < 9600, "rate change: blocks until silent", blocks);
#ifdef USING_SUB_OUT
    const std::vector<float>&m = g_ch[0]->dac, &s = g_ch[2]->dac;
    const size_t every = DSP_NUM_CHANNELS / SUB_OUT_CHANNELS;       // one channel: the left one
    bool same = s.size() * every == m.size();
    for (size_t i = 0; same && i < s.size(); i++) same = s[i] == m[every * i];
    check(same, "sub fades exactly like the mains", (double)s.size());
    check(s.size() > 2 && s[s.size() - 1] == (SUB_OUT_CHANNELS == 2 ? RIGHT : LEVEL), "sub: channels at the DAC", SUB_OUT_CHANNELS);
#endif

    // The clock stopped: nothing can be faded, and old audio is still in the ring
    play(io, 10); io.cutOutput(); io.setOutputOn(false);
    check(io.outputDrained(), "no clock: stops at once", stop(io));
    clearDac();
    io.reinit(96000); idle(30);
    double old = 0;
    for (FakeChannel* c : g_ch) for (float v : c->dac) old = std::max(old, (double)fabsf(v));
    check(old == 0, "restart after a clock gap: only silence in every channel", old);
    io.setOutputOn(true); play(io, 40);
    check(worstStep(0) < SMOOTH, "restart after a clock gap: old audio is not replayed", worstStep(0));

    clearDac();
    io.setOutputOn(false, true);
    for (n = 0; !io.silent() && n < 100; n++) play(io, 1);
    play(io, 1);
    io.setOutputOn(true); play(io, 40);
    check(worstStep(LEVEL) < 4 * SMOOTH, "short fade-out: largest step", worstStep(LEVEL));
    check(n == 2 && !io.silent(), "short fade-out: blocks", n);

    clearDac();
    io.setOutputOn(false); play(io, 3);
    io.setOutputOn(true);  play(io, 40);
    check(worstStep(LEVEL) < SMOOTH && left() == LEVEL, "on again during the fade-out: no step", worstStep(LEVEL));
}

// Until init() nobody drives the data lines, but the source may give a clock already: a DAC plays what it picks up there
static void testLines() {
    std::vector<int> pins = { I2S_IN_OUT_DATA_OUT_PIN };
    if (I2S_SUB_DATA_OUT_PIN >= 0) pins.push_back(I2S_SUB_DATA_OUT_PIN);
    for (int& l : g_level) l = -1;
    AudioIO::quietLines();
    bool low = g_ch.empty();
    for (int p : pins) low = low && g_mode[p] == OUTPUT && g_level[p] == LOW;
    check(low, "before the driver runs: the data lines of the DACs are low", (double)pins.size());
}

int main() {
    testLines();
    testClock();
    testEdges();
    return fails ? 1 : 0;
}

// The pages of the TFT as LVGL draws them, from the real menu, pipeline and presets: what is drawn anew after a change equals a
// complete drawing, how much that is, and what a finger does. Writes a picture of every page (PPM) into the directory it is given.
#define SUITE "screens"
#define HOST_WIFI
#include <WiFi.h>
#include <Preferences.h>
#define private public                                      // a WiFiManager that is ready without a network
#include "control/wifi/wifi_manager.h"
#undef private
#include "fake_menu.h"
#define private public                                      // where what glides is
#include "control/display/ui.h"
#undef private
#include "control/display/ui_draw.h"
#include "control/display/spectrum.h"
#include "control/display/tft_frame.h"

extern "C" {
void  lv_mem_init(void) {}
void  lv_mem_deinit(void) {}
void* lv_malloc_core(size_t n) { return malloc(n); }
void* lv_realloc_core(void* p, size_t n) { return realloc(p, n); }
void  lv_free_core(void* p) { free(p); }
void  lv_mem_monitor_core(lv_mem_monitor_t* m) { memset(m, 0, sizeof(*m)); }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
lv_mem_pool_t lv_mem_add_pool(void*, size_t) { return nullptr; }
void  lv_mem_remove_pool(lv_mem_pool_t) {}
}

// ── WiFi and battery as the pages ask for them ──────────────────────────────
static WiFiManager& wifi = *new WiFiManager;
IPAddress WiFiManager::getIP() const { return _apMode ? IPAddress(192, 168, 4, 1) : IPAddress(192, 168, 1, 57); }
String WiFiManager::getSSID() const { return String(std::string("Living room")); }
int8_t WiFiManager::getRSSI() const { return -58; }
void WiFiManager::getApCredentials(char* s, size_t n, char* p, size_t m) const { snprintf(s, n, "ESP32-DSP"); snprintf(p, m, "dsp12345"); }

// ── Screen ──────────────────────────────────────────────────────────────────
static constexpr int W = 320, H = 240;
static uint16_t g_fb[W * H];
static uint32_t g_px = 0;                                   // pixels sent
static std::string g_dir;
static Ui g_ui;
static TouchSetup g_setup;                                  // of a resistive panel; the finger of the tests comes from another one

// What the panel gets, as display.cpp does it: nothing before a change is complete, then what is different
static TftFrame g_frame;
static uint16_t g_panel[W * H];
static uint32_t g_bytes = 0;                                // with 11 for each rectangle
static int g_wrong = 0;                                     // pictures that were not what LVGL has drawn
static void flush(lv_display_t* d, const lv_area_t* a, uint8_t* px) {
    const uint16_t* q = (const uint16_t*)px;
    for (int y = a->y1; y <= a->y2; y++) for (int x = a->x1; x <= a->x2; x++) g_fb[y * W + x] = *q++;
    g_px += lv_area_get_size(a);
    g_frame.put(a->x1, a->y1, a->x2, a->y2, (const uint16_t*)px);
    if (lv_display_flush_is_last(d)) {
        static uint16_t piece[W * 8];
        for (TftFrame::Rect r; g_frame.next(r, piece, W * 8);) {
            const uint16_t* p = piece;
            for (int y = r.y0; y <= r.y1; y++) for (int x = r.x0; x <= r.x1; x++) g_panel[y * W + x] = *p++;
            g_bytes += 11 + 2 * (uint32_t)(p - piece);
        }
        g_wrong += memcmp(g_panel, g_fb, sizeof(g_fb)) != 0;
    }
    lv_display_flush_ready(d);
}
/** Lets what glides go on for so many steps of 16 ms, on a clock of its own. Returns those it took. */
static int glide(int steps = 1000) {
    static uint32_t ms = 0;
    int n = 0;
    while (n < steps && g_ui.tick(ms += 16)) n++;
    return n;
}
/** The first picture after a change, before anything has moved. */
static uint32_t first() { g_px = 0; g_ui.show(v(), g_ms); lv_refr_now(nullptr); return g_px; }
static uint32_t draw() { g_px = 0; g_ui.show(v(), g_ms); glide(); lv_refr_now(nullptr); return g_px; }
static void picture(const char* name) {
    draw();
    if (g_dir.empty()) return;
    FILE* f = fopen((g_dir + "/" + name + ".ppm").c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (uint16_t p : g_fb) { const uint8_t c[3] = { (uint8_t)((p >> 11) * 255 / 31), (uint8_t)((p >> 5 & 63) * 255 / 63), (uint8_t)((p & 31) * 255 / 31) }; fwrite(c, 1, 3, f); }
    fclose(f);
}
/** Where the picture differs from one that is drawn from nothing. */
static std::string stale() {
    static uint16_t was[W * H];
    memcpy(was, g_fb, sizeof(was));
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(nullptr);
    int n = 0, x0 = W, y0 = H, x1 = 0, y1 = 0;
    for (int i = 0; i < W * H; i++) if (was[i] != g_fb[i]) { n++; x0 = std::min(x0, i % W); x1 = std::max(x1, i % W); y0 = std::min(y0, i / W); y1 = std::max(y1, i / W); }
    return n ? std::to_string(n) + " pixels in " + std::to_string(x0) + "," + std::to_string(y0) + " to " + std::to_string(x1) + "," + std::to_string(y1) : "";
}

// ── Finger ──────────────────────────────────────────────────────────────────
static lv_indev_t* g_finger;
static lv_point_t g_at;
static bool g_down = false;
static bool touch(bool down, int x, int y) { return act([=] { g_down = down; g_at = { x, y }; lv_indev_read(g_finger); }); }
/** Everything as in the display task: the finger is read, the menu follows, the screen too. `act` lets 200 ms pass. */
static void step(bool down, int x, int y) { touch(down, x, y); draw(); }
static void tapAt(int x, int y) { step(true, x, y); step(false, x, y); }
static void drag(int x0, int y0, int x1, int y1, int steps = 6) {
    for (int i = 0; i <= steps; i++) step(true, x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps);
    step(false, x1, y1);
}
/** Middle of a row on the screen, or of what stands there. */
static int rowY(int row) { const bool pane = v().pane.kind != MenuPane::NONE; const int h = pane ? 37 : 40; return 36 + (pane ? 92 : 0) + (v().tiles ? 104 : 0) + (row - v().tiles) * h + h / 2; }

// ── Pages ───────────────────────────────────────────────────────────────────
static void band(ParametricEQ& eq, int i, uint8_t type, int hz, float db, float q) {
    EQFilterParams b = {};
    b.type = type; b.f0 = (uint16_t)hz; b.gain = (int16_t)(db * 256); b.Q = (uint16_t)(q * 1024); b.enabled = true;
    eq.setBand((uint8_t)i, b);
}
static void scene(std::function<void(DspGraph&)> extra = nullptr) {
    useGraph([&](DspGraph& g) {
        insertMixer(g, MIX, MODULE_ID_MMPARAM_GAIN, 0x91); g.node[g.nNodes - 1].num = 1;
        g.node[g.nNodes++] = { 0x91, GRAPH_KIND_IN_AUX, 0, 0, 0 };
        insert(g, 0x21, BLOCK_LIMITER, MODULE_ID_POST_GAIN); g.node[g.nNodes - 1].num = 1;
        if (extra) extra(g);
    });
}
static void sound() {                                       // settings that somebody could have
    ParametricEQ& eq = pl->getEqDsp_1();
    band(eq, 0, EQ_FILTER_TYPE_HIGH_PASS, 32, 0, 0.7f); band(eq, 1, EQ_FILTER_TYPE_PEAKING, 63, 5, 1.1f); band(eq, 2, EQ_FILTER_TYPE_PEAKING, 210, -3.5f, 1.2f);
    band(eq, 3, EQ_FILTER_TYPE_PEAKING, 1500, 2, 0.9f);   band(eq, 4, EQ_FILTER_TYPE_HIGH_SHELF, 8000, 4, 0.7f);
    eq.setEnabled(true);
    pl->getCompander().setEnabled(true); pl->getExciter().setEnabled(true); pl->getDynamicBass().setEnabled(true);
    DRC& d = pl->getDrc();
    d.setMode(DRC_MODE_3BAND);
    for (uint8_t b = 0; b < 4; b++) { d.setThreshold(b, -20.0f - 2 * b); d.setRatio(b, 300); }
    d.setEnabled(true);
}
static void music(int blocks, float level) {
    static double ph = 0; static float buf[2 * DSP_FRAME_SIZE], aux[2 * DSP_FRAME_SIZE];
    for (int b = 0; b < blocks; b++) {
        for (int i = 0; i < DSP_FRAME_SIZE; i++, ph += 1.0 / 48000) buf[2 * i] = buf[2 * i + 1] = level * (float)(0.6 * sin(2 * M_PI * 60 * ph) + 0.3 * sin(2 * M_PI * 900 * ph) + 0.2 * sin(2 * M_PI * 6000 * ph));
        pl->processFrame(buf, DSP_FRAME_SIZE, aux); pl->processSub(DSP_FRAME_SIZE);
    }
}

/** Something like a song, for the spectrum: a beat, a bass line, a chord with its harmonics and a hi-hat. The picture every 33 ms. */
static float g_source = 0.8f;                                // how loud the source gives it
static void song(int pictures, const std::function<void()>& each = [] { draw(); }) {
    static double t = 0; static uint32_t seed = 7; static float hat = 0, a[2 * 1584];
    for (int k = 0; k < pictures; k++) {
        for (int i = 0; i < 1584; i++, t += 1.0 / 48000) {
            const double beat = fmod(t, 0.5), off = fmod(t + 0.25, 0.5), note = fmod(t, 2.0) < 1 ? 55 : 73.4;
            double x = 0.55 * exp(-beat / 0.12) * sin(2 * M_PI * (50 * beat + 3.5 * (1 - exp(-beat / 0.03)))), side = 0;
            for (int h = 1; h < 12; h++) x += 0.13 / h * sin(2 * M_PI * note * h * t);
            int c = 0;
            for (double f : { 220.0, 277.2, 329.6, 440.0 }) { for (int h = 1; h < 24; h++) { const double p = 0.05 / pow(h, 1.1) * sin(2 * M_PI * f * h * t * (1 + 0.0003 * c)); x += p; side += c & 1 ? p : -p; } c++; }
            seed = seed * 1664525u + 1013904223u;
            const float w = (float)(int32_t)seed * 4.6566e-10f; const float high = w - hat; hat = w;
            x += high * (0.10 * exp(-off / 0.04) + 0.004);
            a[2 * i] = (float)(g_source * (x + 0.4 * side)); a[2 * i + 1] = (float)(g_source * (x - 0.4 * side));
        }
        g_spectrum.feed(a, nullptr, 1584, 48000);
        g_ms += 33; menu.update(g_ms, false); each();
    }
}
static void code(const char* name) {
    int dark = 0, light = 0;
    for (int y = 78; y < 202; y++) for (int x = 20; x < 144; x++) { dark += g_fb[y * W + x] == 0; light += g_fb[y * W + x] == 0xFFFF; }
    check(dark > 3500 && light > 5000, name, std::to_string(dark) + " dark, " + std::to_string(light) + " light");
}
static void pages() {
    scene(); sound();
    home(); turn(-9); g_peak = 0.4f; later(200); song(40); picture("home"); song(7); picture("home_beat"); song(6); picture("home_between");
    act([] { menu.setHome(0, -44, g_ms); }); draw(); song(40); picture("home_low"); act([] { menu.setHome(1, 9, g_ms); menu.setHome(0, -10, g_ms); }); draw(); song(40); picture("home_bass"); act([] { menu.setHome(1, 2, g_ms); menu.setHome(0, -18, g_ms); });
    draw(); song(40);
    click(); picture("home_tone");
    turn(8); act([] { menu.setHome(0, -2, g_ms); }); click(); click(); click(); click(); later(100); song(40); picture("home_loud");
    turn(-100); picture("home_silent");
    act([] { menu.setHome(0, -18, g_ms); }); later(200);
    g_shutdownCountdown = g_ms; g_shutdownButtonIsHolding = true; later(2500); picture("home_off");
    g_shutdownButtonIsHolding = false; later(200);
    hold(); focus(2); picture("menu");
    go("Presets"); go("Save"); focus(1); click(); focus(1); picture("presets");
    later(2000);
    home(); hold(); go("Effects"); focus(find("EQ 1")); later(1500); picture("effects");
    go("EQ 1"); picture("eq");
    go("2  Peak"); go("Gain"); turn(1); picture("eq_band");
    {
        ParametricEQ& eq = pl->getEqDsp_2();
        const struct { uint8_t type, slope; int hz; float q; } B[] = { { EQ_FILTER_TYPE_HIGH_PASS_BUTTERWORTH, 3, 35, 0.7f }, { EQ_FILTER_TYPE_LOW_PASS_CHEBYSHEV, 2, 12000, 3 }, { EQ_FILTER_TYPE_ALL_PASS, 0, 90, 0.7f }, { EQ_FILTER_TYPE_HIGH_PASS_BESSEL, 1, 60, 0.7f } };
        for (int i = 0; i < 4; i++) { EQFilterParams b = {}; b.enabled = 1; b.type = B[i].type; b.slope = B[i].slope; b.f0 = (uint16_t)B[i].hz; b.Q = FLOAT_TO_Q_Q610(B[i].q); eq.setBand((uint8_t)i, b); }
        eq.setEnabled(true);
        openPage("EQ 2"); picture("eq_slope");
        go("2  Chebyshev LP"); go("Slope"); turn(1); picture("eq_slope_band");
        check(eq.getBandParams(1).slope == 3, "the slope is turned on its page", where());
        // The ripples of a Chebyshev are all as high, also the last one before the steep edge. 12 kHz is at x = 296
        const auto topOf = [](int x0, int x1) { for (int y = 36; y < 128; y++) for (int x = x0; x < x1; x++) { const uint16_t p = g_fb[y * W + x]; if ((p >> 5 & 63) > 37 && (p >> 11) < 15) return y; } return 999; };
        check(topOf(296, 300) >= topOf(200, 290) - 1, "a steep edge is not drawn above the curve", std::to_string(topOf(200, 290)) + " " + std::to_string(topOf(296, 300)));
    }
    openPage("DRC"); music(400, 0.8f); later(300); picture("drc");
    go("Low band"); picture("drc_band");
    openPage("Compander"); music(100, 0.3f); later(300); picture("compander");
    openPage("Left/Right EQ"); picture("lreq");
    openPage("Dynamic EQ"); picture("dyneq");
    openPage("Dynamic Bass"); picture("bass");
    openPage("Exciter"); picture("exciter");
    openPage("Limiter 1"); picture("limiter");
    openPage("Mixer 1"); picture("mixer");
    scene([](DspGraph& g) {
        uint8_t id = 0x30;
        for (uint8_t t : { BLOCK_LEVELER, BLOCK_STEREO_WIDTH, BLOCK_CROSSOVER, BLOCK_LOUDNESS, BLOCK_DELAY }) { insert(g, id++, t, MODULE_ID_PRE_GAIN); g.node[g.nNodes - 1].num = 1; }
    });
    home(); hold(); go("Effects"); later(1500); picture("effects_new");
    std::string blank;
    for (int i = 0; i < 5; i++) { int n = 0; for (int y = rowY(i) - 12; y < rowY(i) + 12; y++) for (int x = 30; x < 60; x++) n += g_fb[y * W + x] != g_fb[rowY(i) * W + 8]; if (n < 20) blank += std::string(" ") + v().row[i].name; }
    check(blank.empty(), "the font has the icons of the effects", blank);
    scene();
    home(); hold(); go("Bluetooth"); focus(1); picture("bluetooth");
    home(); hold(); go("Settings"); picture("settings");
    go("WiFi"); picture("wifi_off"); g_wifiOn = true;
    wifi._ready = false; g_system.setWifiNoRoom(true); later(200); picture("wifi_no_room");
    check(!strcmp(v().status, "Not enough memory"), "WiFi: says why it does not run", v().status);
    g_system.setWifiNoRoom(false); later(200); check(!strcmp(v().status, "Connecting"), "WiFi: still looking for the network", v().status);
    wifi._ready = true; later(200); picture("wifi_ap"); code("WiFi: the QR code is there");
    wifi._apMode = false; later(200); picture("wifi_home"); code("the one with the address too");
    hold(); go("Battery"); picture("battery");
    hold(); go("Device"); picture("device");
    hold(); go("Touch panel"); picture("touch");
    auto reading = [](bool down) { act([down] { menu.raw(down, 500, 500, g_ms); }); };
    reading(false); for (int i = 0; i < 8; i++) reading(true);
    check(v().crossHeld && draw() > 0 && stale().empty(), "a cross that is held shows it", stale());
    picture("touch_held");
    reading(false);
    check(v().cross == 1 && draw() > 0 && stale().empty(), "then the next one", std::to_string(v().cross) + " " + stale());
    picture("touch_next");
    home();
}

// ── Is there room for every text? ───────────────────────────────────────────
static std::string g_cut;
static int g_lines = 0;
static void fits() {
    using namespace ui;
    for (int i = v().tiles; i < v().rows; i++) {
        const MenuRow& r = v().row[i];
        const bool number = r.scale || (r.look == MenuRow::READING && (r.value[0] < 'A' || r.value[0] > 'z'));
        int need = 288 - (r.thumb || (v().page == Page::EFFECTS && r.symbol != Symbol::NONE) ? 74 : r.symbol != Symbol::NONE ? 34 : 0);
        if (r.look == MenuRow::SWITCH || r.toggle) need -= 50;
        if (r.look == MenuRow::OPEN && v().page != Page::EFFECTS) need -= 22;
        if (r.unit[0]) need -= textWidth(ui_font_small, r.unit) + 4;
        if (r.value[0]) need -= textWidth(number ? ui_font_num : r.look == MenuRow::VALUE ? ui_font_text : ui_font_small, r.value) + 10;
        g_lines++;
        if (textWidth(ui_font_text, r.name) > need) g_cut += std::string(" ") + v().title + "/" + r.name + " " + r.value + " " + r.unit + ",";
        if (r.look == MenuRow::VALUE && r.scale && textWidth(ui_font_small, r.name) > 142 - 16 - 6) g_cut += std::string(" ") + v().title + "/" + r.name + " beside the buttons,";
    }
    if (textWidth(ui_font_title, v().title) > (v().hasSwitch ? 252 : 304) - 38 - (v().status[0] ? textWidth(ui_font_small, v().status) + 10 : 0)) g_cut += std::string(" title ") + v().title + ",";
}
static void through(int depth) {
    fits();
    for (int i = v().tiles; i < v().rows; i++) {
        if (v().row[i].look != MenuRow::OPEN || depth > 3) continue;
        const std::string title = v().title;
        focus(i); click();
        if (title == v().title) continue;
        through(depth + 1);
        hold();
    }
}
static void room() {
    scene([](DspGraph& g) { for (uint8_t t : TYPES) if (t != BLOCK_LIMITER) { insert(g, (uint8_t)(0x20 + 2 * t), t, MODULE_ID_DRC); g.node[g.nNodes - 1].num = 63; } });
    home(); hold();
    through(0);
    check(g_cut.empty() && g_lines > 700, "every text has room", std::to_string(g_lines) + " lines, cut:" + g_cut);
}

// ── Only what changed is drawn, and all of it ───────────────────────────────
static void spectrum(bool on) { home(); hold(); go("Settings"); if (v().row[find("Spectrum")].on != on) go("Spectrum"); home(); }
static void cost() {
    scene(); sound(); home(); act([] { menu.setHome(0, -18, g_ms); }); draw(); song(40);
    uint32_t most = 0, sum = 0; int n = 0; Rng r{ 3 };
    std::string left;
    g_bytes = 0;
    song(120, [&] { const uint32_t p = draw(); most = std::max(most, p); sum += p; if (++n % 20 == 0) left += stale(); });
    printf("      spectrum: %u pixels drawn for a picture, at most %u, %u bytes sent\n", (unsigned)(sum / n), (unsigned)most, (unsigned)(g_bytes / n));
    check(left.empty() && most < 320 * 110, "the music over the frequency: what moved is drawn, nothing is left behind", left + std::to_string(most));
    // The source gives the same song 30 dB lower: as high as before a few seconds later, but for the 2 dB (4 rows) that the scale does not follow
    const auto highest = [] { int y = 9999; song(60, [&] { draw(); y = std::min(y, (int)*std::min_element(g_ui._music, g_ui._music + MenuCurve::POINTS)); }); return y / 16; };
    const int loud = highest(), edge = *std::max_element(g_ui._y, g_ui._y + MenuCurve::POINTS) / 16;
    g_source *= 0.0316f; song(400); const int quiet = highest(); picture("home_quiet");
    g_source /= 0.0316f; const int again = highest();
    check(loud <= edge + 2 && abs(quiet - loud) <= 4 && abs(again - loud) <= 4, "the music is as high with a quiet source", "rows " + std::to_string(loud) + " " + std::to_string(quiet) + " " + std::to_string(again) + ", curve " + std::to_string(edge));
    spectrum(false);
    g_peak = 0.5f; later(300); draw();
    most = sum = 0; n = 0;
    for (int i = 0; i < 100; i++) { g_peak = 0.2f + 0.01f * (float)r.pick(60); g_ms += 33; menu.update(g_ms, false); const uint32_t p = draw(); most = std::max(most, p); sum += p; n++; }
    check(most < 13000 && sum / n < 10000, "home page: the moving level is a small part of the picture, even with jumps of 6 dB", std::to_string(sum / n) + " pixels, at most " + std::to_string(most));
    check(stale().empty(), "and leaves nothing behind", stale());
    g_peak = 0; later(8000); draw(); later(500);
    check(draw() == 0, "nothing moves: nothing is drawn", std::to_string(g_px));
    g_bytes = 0; turn(1);
    const uint32_t volume = draw(), volumeSent = g_bytes;
    hold(); g_bytes = 0; draw();
    const uint32_t menuSent = g_bytes;
    printf("      sent: volume %u of %u bytes, another page %u of %u\n", (unsigned)volumeSent, (unsigned)volume * 2, (unsigned)menuSent, (unsigned)g_px * 2);
    check(volumeSent < volume, "what is the same is not sent again", std::to_string(volumeSent) + " of " + std::to_string(2 * volume));
    spectrum(true);
    openPage("EQ 1"); draw();
    focus(v().rows - 2); draw(); turn(1);
    const uint32_t focused = draw();
    openPage("EQ 1"); go("2  Peak"); go("Gain"); draw(); turn(1);
    const uint32_t edited = draw();
    check(volume < 70000 && focused <= 320 * (240 - 128) && edited <= 320 * (92 + 37), "volume, focus, a value with its curve", std::to_string(volume) + " " + std::to_string(focused) + " " + std::to_string(edited));
}

// ── What glides ─────────────────────────────────────────────────────────────
static void glides() {
    auto now = [] { lv_refr_now(nullptr); };
    scene(); sound(); home(); act([] { menu.setHome(0, -20, g_ms); }); later(300); draw();
    const int from = g_ui._y[40];
    turn(5); first();
    static uint16_t was[W * H];
    memcpy(was, g_fb, sizeof(was));
    const int start = g_ui._y[40];
    glide(2); now();
    const int half = g_ui._y[40];
    const std::string s = stale();
    const bool number = !memcmp(was + 30 * W, g_fb + 30 * W, 60 * W * 2);
    const int left = glide(), to = g_ui._y[40];
    now();
    check(start == from && half < from && half > to && number && s.empty(), "volume: the number changes at once, the curve goes there", std::to_string(from) + " " + std::to_string(half) + " " + std::to_string(to) + " " + s);
    check(left > 2 && left < 14 && stale().empty(), "and is there soon", std::to_string(left + 2) + " steps of 16 ms " + stale());
    turn(5); first(); glide(1); turn(-10); first();
    const int mid = g_ui._y[40];
    glide(1);
    check(g_ui._y[40] > mid, "another turn meanwhile counts at once");
    draw();
    uint32_t most = 0;
    turn(1); first();
    for (bool on = true; on;) { on = glide(2) == 2; g_px = 0; now(); most = std::max(most, g_px); }
    check(most < 50000, "a step of it is a part of the picture", std::to_string(most));

    drag(200, 200, 200, 190, 2);
    touch(true, 200, 200); first(); touch(true, 200, 170); first();
    check(!glide() && stale().empty(), "what a finger holds follows it without a glide", stale());
    step(false, 200, 170);

    home(); hold(); go("Effects"); draw();
    check(v().rows > 10, "the list is long");
    focus(1); draw();
    const int box = g_ui._box;
    turn(1); first(); glide(2); now();
    const std::string b = stale();
    check(g_ui._box > box && g_ui._box < g_ui.boxAt(v()) && b.empty(), "list: the box goes to the next line", std::to_string(box) + " " + std::to_string(g_ui._box) + " " + b);
    draw();
    check(g_ui._box == g_ui.boxAt(v()), "and arrives there");
    focus(4); draw();
    const int top = lv_obj_get_scroll_y(g_ui._list);
    turn(3); first(); glide(2); now();
    const int on = lv_obj_get_scroll_y(g_ui._list), goal = g_ui._scroll;
    const std::string l = stale();
    draw();
    check(on > top && on < goal && l.empty() && lv_obj_get_scroll_y(g_ui._list) == goal, "the list rolls there", std::to_string(top) + " " + std::to_string(on) + " " + std::to_string(goal) + " " + l);
    focus(1); focus(v().rows - 1); first();
    click(); first();
    check(!glide(), "another page is there at once");
    home(); draw();
}

static void anything(int steps) {
    Rng r{ 11 };
    std::string wrong, at;
    int bad = 0;
    scene(); sound(); home();
    for (int i = 0; i < steps; i++) {
        if (r.pick(80) == 0) { if (r.pick(2)) scene(); else scene([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_2); insert(g, 0x30, BLOCK_LOUDNESS, MODULE_ID_DRC); }); }
        g_peak = r.pick(3) ? 0.01f * (float)r.pick(100) : 0;
        const int e = r.pick(27);
        if (e < 8)       turn(1 + r.pick(3));
        else if (e < 11) turn(-1 - r.pick(3));
        else if (e < 15) click();
        else if (e < 16) hold();
        else if (e < 22) tapAt(r.pick(W), r.pick(H));
        else if (e < 24) drag(r.pick(W), r.pick(H), r.pick(W), r.pick(H), 1 + r.pick(5));
        else if (e < 25) { g_shutdownCountdown = g_ms - 2000; g_shutdownButtonIsHolding = !g_shutdownButtonIsHolding; later(60); }
        else if (e < 26) { g_wifiOn = !g_wifiOn; wifi._apMode = r.pick(2); later(100); }
        else             for (int n = 1 + r.pick(12), down = r.pick(4) > 0; n--;) menu.raw(down, r.pick(4096), r.pick(4096), g_ms += 20);
        first();
        glide(r.pick(5)); lv_refr_now(nullptr);             // also while something is on its way
        std::string s = stale();
        if (s.empty() && r.pick(3)) { draw(); s = stale(); }                   // else the next action comes meanwhile
        if (s.empty()) continue;
        bad++;
        if (wrong.empty()) { wrong = s; at = where() + " after action " + std::to_string(e) + " step " + std::to_string(i); }
    }
    g_shutdownButtonIsHolding = false; g_wifiOn = false; later(200); g_peak = 0;
    check(!bad, "after anything the picture is as if drawn from nothing", std::to_string(bad) + " times not, first " + wrong + " " + at);
}

// ── What a finger does ──────────────────────────────────────────────────────
static void finger() {
    scene(); sound(); home(); act([] { menu.setHome(0, -20, g_ms); }); later(9000); draw();
    auto vol = [] { return pl->getMMParamGain().getGainDb() / 256.0f; };
    auto bass = [] { return pl->getPreEq().getBandParams(0).gain / 256.0f; };
    drag(200, 200, 200, 181);
    check(vol() > -11 && vol() < -9 && v().page == Page::HOME, "home page: up by 19 pixels is 10 dB louder", std::to_string(vol()));
    const float b = bass(), before = vol();
    drag(45, 135, 45, 115);
    check(bass() == b + 5 && vol() == before && v().home.active == 1, "a handle of the curve sets its tone", std::to_string(bass() - b) + " " + std::to_string(vol()));
    const float after = bass();
    tapAt(150, 60);
    check(vol() == before && bass() == after && v().page == Page::HOME, "a tap changes nothing");
    tapAt(296, 60);
    check(v().page == Page::MENU && !v().byKnob, "the button opens the menu", where());
    tapAt(100, rowY(find("Effects")));
    check(v().page == Page::EFFECTS, "a tap on a line opens it", where());
    const int eq = find("EQ 2");
    drag(160, 200, 160, 60); for (int i = 0; i < 20; i++) step(false, 160, 60);
    check(v().page == Page::EFFECTS && !v().editing, "a finger that moves scrolls and opens nothing", where());
    drag(160, 60, 160, 235, 3); drag(160, 60, 160, 235, 3); for (int i = 0; i < 20; i++) step(false, 160, 60);
    const bool was = pl->getExciter().isEnabled();
    tapAt(290, rowY(find("Exciter")));
    check(pl->getExciter().isEnabled() != was && v().page == Page::EFFECTS && eq > 0, "a tap on the switch of a line", where());
    tapAt(60, 18);
    check(v().page == Page::MENU, "the title goes back", where());
    openPage("EQ 1"); draw();
    const bool on = pl->getEqDsp_1().isEnabled();
    tapAt(285, 18);
    check(pl->getEqDsp_1().isEnabled() != on, "the switch at the top");
    const int row = find("Pre-gain") >= 0 ? find("Pre-gain") : 0;
    const int g = pl->getEqDsp_1().getPregain();
    tapAt(80, rowY(row));
    const bool edits = v().editing && v().focus == row;
    tapAt(290, rowY(row)); const int one = pl->getEqDsp_1().getPregain() - g;
    tapAt(168, rowY(row)); const int back = pl->getEqDsp_1().getPregain() - g;
    for (int i = 0; i < 12; i++) step(true, 290, rowY(row));
    step(false, 290, rowY(row));
    const int held = pl->getEqDsp_1().getPregain() - g;
    check(edits && one == 128 && back == 0 && held > 5 * 128, "a line that is edited has - and +, held they go on", std::to_string(one) + " " + std::to_string(back) + " " + std::to_string(held));
    picture("finger_edit");
    tapAt(80, rowY(row));
    check(!v().editing, "a tap beside them ends it");
    home(); hold(); go("Presets"); draw();
    tapAt(290, 90);
    check(pm.getCurrentPresetIndex() == 4, "a tap on a preset", std::to_string(pm.getCurrentPresetIndex()));
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1) g_dir = argv[1];
    wifi._ready = wifi._apMode = true;
    static struct Battery : BatteryMonitor { Battery() { BatteryStatus& s = const_cast<BatteryStatus&>(getStatus()); s.inaPresent = true; s.soc = 0.78f; s.busVoltage = 15.42f; s.currentMa = 640; } } battery;
    startMenu(&wifi, &battery);
    menu.setTouch(&g_setup);

    static uint16_t buf[W * 16];
    memset(g_panel, 0x5A, sizeof(g_panel));                 // whatever it shows when it is switched on
    g_frame.begin();
    lv_init();
    lv_tick_set_cb([]() -> uint32_t { return g_ms; });
    lv_display_t* d = lv_display_create(W, H);
    lv_display_set_flush_cb(d, flush);
    lv_display_set_buffers(d, buf, nullptr, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    g_finger = lv_indev_create();
    lv_indev_set_type(g_finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_mode(g_finger, LV_INDEV_MODE_EVENT);
    lv_indev_set_read_cb(g_finger, [](lv_indev_t*, lv_indev_data_t* data) { data->point = g_at; data->state = g_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED; });
    if (!g_ui.begin(menu)) { check(false, "begin"); return 1; }
    g_ui.setTouch(true);

    pages();
    room();
    cost();
    glides();
    finger();
    anything(1500);
    check(!g_wrong, "after each change the panel shows what was drawn", std::to_string(g_wrong));
    return fails ? 1 : 0;
}

// The drivers of the TFT (st7789.*, touch.*) against a simulated panel and simulated touch chips: what the panel is told and where
// pixels end up, where a finger is for each chip, and that a chip that sleeps or is not there disturbs nothing. The resistive panel is
// two sheets of resistance with a contact between them, and what the XPT2046 reads of them is calculated.
#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_lcd_io_spi.h>
#include <string>
#include <vector>
#include "fake_nvs.h"
#include "control/display/st7789.h"
#include "control/display/tft_frame.h"
#include "control/display/touch.h"
#include "pin_config.h"
#include "utils/crc16.h"

uint32_t g_ms = 1000;
void logPrintf(Print*, const char*, ...) {}
HardwareSerial Serial, Serial0, Serial2;
static int fails = 0;
static void check(bool ok, const char* name, const std::string& got = "") { printf("%s  tft: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) { printf("      %s\n", got.c_str()); fails++; } }

static uint32_t g_seed = 1;
static int any(int n) { g_seed = g_seed * 1664525u + 1013904223u; return (int)((g_seed >> 12) % (uint32_t)n); }

// ── The panel ───────────────────────────────────────────────────────────────
struct Command { int cmd; std::vector<uint8_t> data; };
static std::vector<Command> g_said;
static std::vector<std::pair<int, int>> g_pins;
static esp_lcd_panel_io_spi_config_t g_io;
static spi_bus_config_t g_bus;
static uint16_t g_mem[320][240];                                    // rows and columns of the chip, portrait
static int g_col[2], g_row[2], g_mad;
static bool g_awake, g_on, g_negative;

esp_err_t spi_bus_initialize(int, const spi_bus_config_t* c, int) { g_bus = *c; return ESP_OK; }
esp_err_t esp_lcd_new_panel_io_spi(int, const esp_lcd_panel_io_spi_config_t* c, esp_lcd_panel_io_handle_t* io) { g_io = *c; *io = nullptr; return ESP_OK; }
esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t, int cmd, const void* p, size_t n) {
    const uint8_t* d = (const uint8_t*)p;
    g_said.push_back({ cmd, std::vector<uint8_t>(d, d + n) });
    if (cmd == 0x11) g_awake = true;
    if (cmd == 0x29) g_on = true;
    if (cmd == 0x20 || cmd == 0x21) g_negative = cmd == 0x21;
    if (cmd == 0x36) g_mad = d[0];
    if (cmd == 0x2A) { g_col[0] = d[0] << 8 | d[1]; g_col[1] = d[2] << 8 | d[3]; }
    if (cmd == 0x2B) { g_row[0] = d[0] << 8 | d[1]; g_row[1] = d[2] << 8 | d[3]; }
    return ESP_OK;
}
esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int cmd, const void* p, size_t n) {
    const uint8_t* d = (const uint8_t*)p;
    if (cmd == 0x2C) for (int r = g_row[0]; r <= g_row[1]; r++) for (int c = g_col[0]; c <= g_col[1] && n >= 2; c++, d += 2, n -= 2) {
        int x = c, y = r;                                           // MADCTL: MV exchanges rows and columns, MX and MY count from the other end
        if (g_mad & 0x20) std::swap(x, y);
        if (g_mad & 0x40) x = 239 - x;
        if (g_mad & 0x80) y = 319 - y;
        if (x >= 0 && x < 240 && y >= 0 && y < 320) g_mem[y][x] = (uint16_t)(d[0] << 8 | d[1]);
    }
    g_io.on_color_trans_done(io, nullptr, g_io.user_ctx);
    return ESP_OK;
}
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t pin, uint8_t level) { g_pins.push_back({ pin, level }); }

/** Pixel of the landscape picture: the panel is turned so that its column 239 is at the top. */
static uint16_t at(int x, int y) { return g_mem[x][239 - y]; }

static void panel() {
    static St7789 tft;
    const bool ok = tft.begin(320 * 8 * 2);
    check(ok && g_io.spi_mode == 3 && g_io.pclk_hz == 40000000 && g_io.cs_gpio_num == 10 && g_io.dc_gpio_num == 9 && g_bus.mosi_io_num == 11 && g_bus.sclk_io_num == 12 && g_bus.miso_io_num == TOUCH_MISO_PIN && g_bus.max_transfer_sz == 5120, "SPI: pins, mode and clock of the wiring that is there");
    check(g_pins == std::vector<std::pair<int, int>>({ { 46, 1 }, { 46, 0 }, { 46, 1 } }), "reset pin");
    // The registers that TFT_eSPI set (TFT_Drivers/ST7789_Init.h, ST7789_Rotation.h), in the same order
    const std::vector<Command> want = {
        { 0x11, {} }, { 0x13, {} }, { 0xB6, { 0x0A, 0x82 } }, { 0xB0, { 0x00, 0xE0 } }, { 0x3A, { 0x55 } }, { 0xB2, { 0x0c, 0x0c, 0x00, 0x33, 0x33 } }, { 0xB7, { 0x35 } }, { 0xBB, { 0x28 } },
        { 0xC0, { 0x0C } }, { 0xC2, { 0x01, 0xFF } }, { 0xC3, { 0x10 } }, { 0xC4, { 0x20 } }, { 0xC6, { 0x0f } }, { 0xD0, { 0xa4, 0xa1 } },
        { 0xE0, { 0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0e, 0x12, 0x14, 0x17 } }, { 0xE1, { 0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x31, 0x54, 0x47, 0x0e, 0x1c, 0x17, 0x1b, 0x1e } },
        { 0x20, {} }, { 0x36, { 0x68 } }, { 0x29, {} } };
    std::string wrong;
    for (size_t i = 0; i < std::max(want.size(), g_said.size()); i++) if (i >= want.size() || i >= g_said.size() || want[i].cmd != g_said[i].cmd || want[i].data != g_said[i].data) wrong += " " + std::to_string(i);
    check(wrong.empty() && g_awake && g_on && !g_negative, "the registers are set as before", "differs at" + wrong);

    static uint16_t px[320 * 240];
    for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) px[y * 320 + x] = (uint16_t)(x * 211 + y * 7);
    for (int y = 0; y < 240; y += 8) { tft.send(0, y, 319, y + 7, px + y * 320); tft.wait(); }
    int bad = 0;
    for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) bad += at(x, y) != (uint16_t)(x * 211 + y * 7);
    check(!bad, "a whole picture: every pixel at its place, landscape", std::to_string(bad));
    uint16_t some[6] = { 0xF800, 0x07E0, 0x001F, 0x1234, 0xFFFF, 0x0001 };
    tft.send(317, 238, 319, 239, some);
    check(at(317, 238) == 0xF800 && at(319, 238) == 0x001F && at(319, 239) == 0x0001 && at(316, 238) == (uint16_t)(316 * 211 + 238 * 7), "a piece in the corner, nothing beside it");
}

/** What changes in the picture, whatever it is, is on the panel afterwards, and little else was sent. */
static void frame() {
    static St7789 tft; tft.begin(320 * 16 * 2);
    static TftFrame f;
    static uint16_t want[320 * 240], piece[320 * 8];
    size_t sent = 0, pieces = 0, big = 0;
    auto send = [&] { sent = pieces = 0; for (TftFrame::Rect r; f.next(r, piece, 320 * 8); pieces++) { const size_t n = (size_t)(r.x1 - r.x0 + 1) * (size_t)(r.y1 - r.y0 + 1); big += n > 320 * 8; sent += n; tft.send(r.x0, r.y0, r.x1, r.y1, piece); tft.wait(); } };
    auto wrong = [&] { int n = 0; for (int y = 0; y < 240; y++) for (int x = 0; x < 320; x++) n += at(x, y) != want[y * 320 + x]; return n; };
    check(f.begin() && f.there(), "picture: memory for it");
    send();
    check(sent == 320 * 240 && pieces == 30 && !wrong(), "picture: the first time all of it goes, whatever was there before", std::to_string(sent) + " " + std::to_string(wrong()));
    send();
    check(!pieces, "picture: and then nothing more");
    auto draw = [&](int x0, int y0, int x1, int y1, int kind) {        // kind 0: one colour, 1: anything, 2: the same again
        static uint16_t px[320 * 240]; uint16_t* p = px; const uint16_t c = (uint16_t)any(65536);
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) *p++ = want[y * 320 + x] = kind == 0 ? c : kind == 1 ? (uint16_t)any(65536) : want[y * 320 + x];
        f.put(x0, y0, x1, y1, px);
    };
    draw(10, 10, 200, 100, 1); send(); draw(0, 0, 319, 239, 2); send();
    check(!pieces, "picture: drawn again as it was: nothing goes");
    draw(3, 7, 3, 7, 0); draw(317, 7, 317, 7, 0); draw(100, 230, 120, 239, 0); send();
    check(!wrong() && pieces == 2 && sent == 315 + 21 * 10, "picture: only the lines and columns between what is different", std::to_string(pieces) + " " + std::to_string(sent));
    int bad = 0;
    for (int i = 0; i < 400; i++) {
        for (int n = 1 + any(4); n--;) { const int x = any(320), y = any(240); draw(x, y, std::min(319, x + any(any(3) ? 40 : 320)), std::min(239, y + any(any(3) ? 20 : 240)), any(3)); }
        send(); bad += wrong() != 0;
    }
    check(!bad && !big, "picture: several places at once, each time right, no piece larger than its buffer", std::to_string(bad) + " " + std::to_string(big));
}

// ── The resistive panel ─────────────────────────────────────────────────────
static struct Sheets {
    enum { OPEN, LOW_, NOISE, CHIP } wire = OPEN;                   // what is at MISO
    double x = 0, y = 0, contact = 1e9;                             // pixel that is touched, ohms between the sheets
    double axes[6] = { 11.6, 0, 190, 0, 15.2, 230 };                // raw x = a0 * x + a1 * y + a2, raw y = a3 * x + a4 * y + a5
    int    noise = 4, spikes = 0;                                   // each value; one of so many is any value
    double slow = 0;                                                // so much of the value before is still there (capacitors at the sheets)
    double last = 0;
    int    calls = 0, wrong = 0, conversions = 0;
} g_sheet;
static spi_device_interface_config_t g_dev;
static int g_devices = 0, g_pullup = -1;

static int g_weak[50];                                              // the weak resistors in the chip: 1 up, -1 down
esp_err_t gpio_pullup_en(gpio_num_t pin) { g_pullup = pin; g_weak[pin] = 1; return ESP_OK; }
esp_err_t gpio_pullup_dis(gpio_num_t pin) { if (g_weak[pin] > 0) g_weak[pin] = 0; return ESP_OK; }
esp_err_t gpio_pulldown_en(gpio_num_t pin) { g_weak[pin] = -1; return ESP_OK; }
esp_err_t gpio_pulldown_dis(gpio_num_t pin) { if (g_weak[pin] < 0) g_weak[pin] = 0; return ESP_OK; }
int gpio_get_level(gpio_num_t pin) { return Wire.pulled || g_weak[pin] > 0; }
void delayMicroseconds(uint32_t) {}
esp_err_t spi_bus_add_device(int, const spi_device_interface_config_t* c, spi_device_handle_t* to) { g_dev = *c; g_devices++; *to = (spi_device_handle_t)&g_dev; return ESP_OK; }

/** One conversion of the chip: 0..4095. Rx and Ry are the sheets, the finger is at fraction fx of one and fy of the other. */
static int convert(uint8_t what) {
    Sheets& s = g_sheet;
    const double Rx = 350, Ry = 500, fx = (s.axes[0] * s.x + s.axes[1] * s.y + s.axes[2]) / 4096, fy = (s.axes[3] * s.x + s.axes[4] * s.y + s.axes[5]) / 4096;
    const bool touched = s.contact < 1e6;
    const double all = (1 - fy) * Ry + s.contact + fx * Rx;         // from Y+ through the contact to X-
    double v = 0;
    switch (what) {
        case 0xD0: v = touched ? fx : s.last; break;                // the other sheet floats without a contact
        case 0x90: v = touched ? fy : s.last; break;
        case 0xB0: v = touched ? fx * Rx / all : 0; break;
        case 0xC0: v = touched ? (fx * Rx + s.contact) / all : 1; break;
        default: s.wrong++;
    }
    s.conversions++;
    v = s.last = v + (s.last - v) * s.slow;
    if (s.spikes && !any(s.spikes)) return any(4096);
    return std::min(4095, std::max(0, (int)(v * 4095) + (s.noise ? any(2 * s.noise + 1) - s.noise : 0)));
}
esp_err_t spi_device_polling_transmit(spi_device_handle_t, spi_transaction_t* t) {
    const uint8_t* tx = (const uint8_t*)t->tx_buffer;
    uint8_t* rx = (uint8_t*)t->rx_buffer;
    const size_t n = t->length / 8;
    g_sheet.calls++;
    if (t->length % 32 || (uintptr_t)rx % 4) g_sheet.wrong++;       // the DMA would need a copy
    for (size_t i = 0; i < n; i++) rx[i] = g_sheet.wire == Sheets::OPEN ? 0xFF : g_sheet.wire == Sheets::NOISE ? (uint8_t)any(256) : 0;
    if (g_sheet.wire != Sheets::CHIP) return ESP_OK;
    for (size_t i = 0; i < n; i++) {
        if (!(tx[i] & 0x80)) continue;
        if (i + 2 >= n) { g_sheet.wrong++; continue; }
        const int w = convert(tx[i]) << 3 | (any(2) << 15);         // the clock while it is busy can read as anything
        rx[i + 1] = (uint8_t)(w >> 8); rx[i + 2] = (uint8_t)w;
    }
    return ESP_OK;
}

// ── Touch chips ─────────────────────────────────────────────────────────────
static void finger(TwoWire::Chip& c, int px, int py, int n) {       // CST816, FT6x36: event in the upper bits of the first byte
    c.reg[0x02] = (uint8_t)n; c.reg[0x03] = (uint8_t)(0x80 | px >> 8); c.reg[0x04] = (uint8_t)px; c.reg[0x05] = (uint8_t)(py >> 8); c.reg[0x06] = (uint8_t)py;
}
static void named(TwoWire::Chip& c) { c.reg[0x8140] = '9'; c.reg[0x8141] = c.reg[0x8142] = '1'; }
static bool run(Touch& t, int ms) { bool read = false; for (int i = 0; i < ms; i++) { g_ms++; read |= t.poll(g_ms); } return read; }
static std::string where(const Touch& t) { return std::to_string(t.pressed()) + " " + std::to_string(t.x()) + "," + std::to_string(t.y()); }

static void touch() {
    Wire.chips.clear();
    {
        Touch t; t.begin(41, 42, true); run(t, 2000);
        check(!t.there() && !t.pressed(), "no touch panel");
        bool seen = false;
        Wire.wild = 0; const int opened = Wire.opened;
        for (int n : { 1, 2, 3, 5, 8, 60 }) { Wire.ghosts = n; run(t, 2000); seen |= t.there(); }
        check(!seen, "and none made of noise");
        check(!Wire.wild && Wire.opened > opened, "a reading that fails: the bus is opened anew before anything else goes over it", "wild " + std::to_string(Wire.wild) + ", opened " + std::to_string(Wire.opened - opened));
        Wire.pulled = false; Wire.sent = 0; Wire.ghosts = 60; g_weak[41] = g_weak[42] = 1; run(t, 4000);
        check(!Wire.sent && !t.there() && g_weak[41] == 1 && g_weak[42] == 1, "pins with nothing on them: nothing is sent, and they are left as they were", std::to_string(Wire.sent) + " sent, " + std::to_string(g_weak[41]) + " " + std::to_string(g_weak[42]));
        Wire.pulled = true; Wire.ghosts = 0;
        TwoWire::Chip& c = Wire.chips[0x15]; c.reg[0xA7] = 0xB4;
        c.asleep = true; run(t, 1000);
        const bool early = t.there();
        c.asleep = false; run(t, 450);                              // a finger wakes it
        check(!early && t.there() && c.reg[0xFE] == 1, "CST816: found once a finger wakes it, then told to stay awake");
        finger(c, 239, 0, 1); run(t, 25); const std::string a = where(t);
        finger(c, 0, 319, 1); run(t, 25); const std::string b = where(t);
        finger(c, 100, 200, 1); run(t, 25); const std::string d = where(t);
        finger(c, 100, 200, 0); run(t, 25);
        check(a == "1 0,0" && b == "1 319,239" && d == "1 200,139" && !t.pressed() && t.x() == 200, "its corners are those of the picture, the last place stays", a + " " + b + " " + d + " " + where(t));
        finger(c, 100, 200, 1); run(t, 25); c.asleep = true; run(t, 25);
        check(!t.pressed() && !c.errors, "asleep: no finger, and it is not talked to", where(t) + " errors " + std::to_string(c.errors));
        c.asleep = false; run(t, 25); Wire.wild = 0;                // answers, and is gone before it is read
        struct Leaves : TwoWire { static void now() { ghosts = 1; } };
        TwoWire::Chip kept = c; Wire.chips.erase(0x15); Leaves::now(); run(t, 60);
        const bool gone = !t.pressed() && !Wire.wild;
        Wire.chips[0x15] = kept; run(t, 25);
        check(gone && t.pressed(), "gone in the middle of a reading and back: nothing is written anywhere, and it goes on", "wild " + std::to_string(Wire.wild) + " " + where(t));
    }
    Wire.chips.clear();
    {
        TwoWire::Chip& c = Wire.chips[0x38]; c.reg[0xA8] = 0x11; finger(c, 239, 0, 255);
        Touch t; t.begin(41, 42, true); run(t, 500);
        const bool nonsense = t.pressed();
        finger(c, 239, 0, 1); run(t, 25);
        check(t.there() && !nonsense && where(t) == "1 0,0" && !c.reg.count(0xFE), "FT6x36: the same, without what it says after its start", where(t));
    }
    for (int address : { 0x5D, 0x14 }) {
        Wire.chips.clear();
        TwoWire::Chip& c = Wire.chips[address]; c.wide = true; named(c);
        c.reg[0x8048] = 240; c.reg[0x8049] = 0; c.reg[0x804A] = 320 & 255; c.reg[0x804B] = 1;
        Touch t; t.begin(41, 42, true); run(t, 450);
        c.reg[0x814E] = 0x81; c.reg[0x8150] = 239; c.reg[0x8151] = 0; c.reg[0x8152] = 0; c.reg[0x8153] = 0;
        run(t, 25); const std::string a = where(t); const bool taken = c.reg[0x814E] == 0;
        run(t, 25); const std::string kept = where(t);              // nothing new: the finger is still there
        c.reg[0x814E] = 0x80; run(t, 25);
        check(a == "1 0,0" && taken && kept == a && !t.pressed(), address == 0x5D ? "GT911" : "GT911 at its other address", a + " " + kept + " " + where(t));
    }
    {
        Wire.chips.clear();
        TwoWire::Chip& c = Wire.chips[0x5D]; c.wide = true; named(c);
        c.reg[0x8048] = 480 & 255; c.reg[0x8049] = 1; c.reg[0x804A] = 320 & 255; c.reg[0x804B] = 1;
        Touch t; t.begin(41, 42, true); run(t, 450);
        c.reg[0x814E] = 0x81; c.reg[0x8150] = 240; c.reg[0x8151] = 0; c.reg[0x8152] = 160; c.reg[0x8153] = 0; run(t, 25);
        check(where(t) == "1 160,120", "GT911 set to landscape and another size", where(t));
    }
}

static void press(double x, double y, double ohms = 800) { g_sheet.x = x; g_sheet.y = y; g_sheet.contact = ohms; }
static void lift() { g_sheet.contact = 1e9; }
/** As the menu does it: every reading goes to the setup. */
static TouchSetup::Result touchOne(Touch& t, double x, double y, int ms = 400, double ohms = 800) {
    TouchSetup::Result r = TouchSetup::GOES_ON;
    auto pass = [&](int n) { for (int i = 0; i < n; i++) { g_ms++; if (t.poll(g_ms)) { const auto a = t.setup()->finger(t.pressed(), t.rawX(), t.rawY()); if (a != TouchSetup::GOES_ON) r = a; } } };
    press(x, y, ohms); pass(ms); lift(); pass(100);
    return r;
}
static TouchSetup::Result crosses(Touch& t, int miss = -1, double by = 0) {
    TouchSetup::Result r = TouchSetup::GOES_ON;
    t.setup()->start();
    for (int i = 0; i < 4; i++) { const TouchSetup::Point c = TouchSetup::cross(i); r = touchOne(t, c.x + (i == miss ? by : 0) + any(5) - 2, c.y + any(5) - 2); }
    return r;
}
/** How far the finger is seen from where it is, at worst, in pixels. */
static double off(Touch& t, std::string* where = nullptr) {
    double worst = 0;
    for (int y = 5; y < 240; y += 23) for (int x = 5; x < 320; x += 31) {
        press(x, y); run(t, 80);
        const double d = t.pressed() ? hypot(t.x() - x, t.y() - y) : 999;
        if (d > worst) { worst = d; if (where) *where = std::to_string(x) + "," + std::to_string(y) + " seen " + ::where(t); }
        lift(); run(t, 60);
    }
    return worst;
}

static void resistive() {
    Wire.chips.clear();
    g_nvs.clear();
    {
        g_devices = 0;
        Touch t; t.begin(41, 42, true);
        check(g_devices == 1 && g_dev.spics_io_num == 17 && g_dev.mode == 0 && g_dev.clock_speed_hz <= 2500000 && g_pullup == 14, "XPT2046: a second device on the bus of the picture, not faster than it can");
        std::string seen;
        for (auto w : { Sheets::OPEN, Sheets::LOW_, Sheets::NOISE }) { g_sheet.wire = w; run(t, 20000); if (t.there()) seen += " " + std::to_string(w); }
        check(seen.empty(), "not found on a wire that is open, low or noisy", seen);
        TwoWire::Chip& c = Wire.chips[0x15]; c.reg[0xA7] = 0xB4;
        g_sheet.wire = Sheets::OPEN; run(t, 900);
        check(t.there() && !t.setup(), "a capacitive one is still found beside it, and needs no setup");
        Wire.chips.clear();
        Touch none; g_devices = 0; none.begin(41, 42, false); const int before = g_sheet.calls; run(none, 1000);
        check(!g_devices && g_sheet.calls == before, "without the bus of the picture it is not asked");
    }
    g_sheet.wire = Sheets::CHIP;
    Touch t; t.begin(41, 42, true);
    press(100, 100); run(t, 900);
    const bool early = t.there();
    lift(); run(t, 450);
    check(!early && t.there() && t.setup() && !t.setup()->known(), "found as soon as no finger is on it, not set up yet");
    g_sheet.conversions = 0; run(t, 1000);
    check(!t.pressed() && g_sheet.conversions <= 110, "without a finger two conversions each time", std::to_string(g_sheet.conversions));

    const TouchSetup::Result r = crosses(t);
    std::string at;
    const double far = off(t, &at);
    check(r == TouchSetup::DONE && t.setup()->known() && far < 5, "four crosses, touched within 2 pixels: then right everywhere", std::to_string(r) + " " + std::to_string(far) + " at " + at);
    {
        Touch again; again.begin(41, 42, true); run(again, 450);
        const double same = off(again, &at);
        check(again.there() && again.setup()->known() && same < 5, "still so after a restart", std::to_string(same) + " at " + at);
        std::vector<uint8_t>& b = g_nvs["sys"]["touch"];
        const std::vector<uint8_t> good = b;
        b[1] ^= 1; const uint16_t crc = blobCrc(b.data() + 4, 24, blobCrc(b.data(), 2)); memcpy(&b[2], &crc, 2);
        Touch turned; turned.begin(41, 42, true); run(turned, 450);
        press(40, 60); run(turned, 80);
        check(turned.setup()->known() && abs(turned.x() - 279) <= 4 && abs(turned.y() - 179) <= 4, "the picture was turned by 180 degrees since: turned too", ::where(turned));
        lift();
        b = good; b[9] ^= 4;
        Touch broken; broken.begin(41, 42, true); run(broken, 450);
        check(broken.there() && !broken.setup()->known(), "a damaged record: not set up");
        b = good;
    }
    int bad = 0; std::string which;
    const double AXES[][6] = { { 0, 15.4, 200, 11.2, 0, 260 }, { -11.6, 0, 3900, 0, 15.2, 230 }, { 0, -15.4, 3890, -11.2, 0, 3850 }, { 11.4, 0.5, 190, -0.4, -15.0, 3850 }, { 9.0, 0, 700, 0, 11.0, 800 } };
    for (const auto& a : AXES) { memcpy(g_sheet.axes, a, sizeof(a)); const bool done = crosses(t) == TouchSetup::DONE; const double d = done ? off(t, &at) : 999; if (d >= 5) { bad++; which += " " + std::to_string(d) + " at " + at; } }
    check(!bad, "axes exchanged, mirrored, askew, another range: all the same", which);

    memcpy(g_sheet.axes, AXES[0], sizeof(AXES[0]));
    crosses(t);
    const std::vector<uint8_t> kept = g_nvs["sys"]["touch"];
    const TouchSetup::Result missed = crosses(t, 2, -60);
    check(missed == TouchSetup::AGAIN && t.setup()->step() == 0 && t.setup()->known() && off(t) < 5 && g_nvs["sys"]["touch"] == kept, "one cross missed: once more, and what was known stays", std::to_string(missed));
    t.setup()->start();
    TouchSetup::Result same = TouchSetup::GOES_ON;
    for (int i = 0; i < 4; i++) same = touchOne(t, 160, 120);
    check(same == TouchSetup::AGAIN, "four times the same place: once more");
    t.setup()->start();
    touchOne(t, 30, 30, 60); const int brushed = t.setup()->step();
    press(30, 30); for (int i = 0; i < 400; i++) { g_ms++; if (t.poll(g_ms)) t.setup()->finger(t.pressed(), t.rawX(), t.rawY()); }
    const bool held = t.setup()->held(); const int waits = t.setup()->step();
    t.setup()->start();
    for (int i = 0; i < 300; i++) { g_ms++; if (t.poll(g_ms)) t.setup()->finger(t.pressed(), t.rawX(), t.rawY()); }
    const bool counts = t.setup()->held();
    lift(); for (int i = 0; i < 100; i++) { g_ms++; if (t.poll(g_ms)) t.setup()->finger(t.pressed(), t.rawX(), t.rawY()); }
    check(!brushed && held && !waits && !counts && !t.setup()->step(), "a cross counts when it was held for a moment and the finger is gone, not the finger that was there before", std::to_string(brushed) + std::to_string(held) + std::to_string(waits) + std::to_string(counts));

    // How firm a finger has to be, in the corners too: there one of the sheets has hardly any resistance left
    std::string deaf, loud;
    for (int y : { 6, 120, 233 }) for (int x : { 6, 160, 313 }) {
        press(x, y, 1500); run(t, 80); if (!t.pressed()) deaf += " " + std::to_string(x) + "," + std::to_string(y);
        lift(); run(t, 80);
        press(x, y, 20000); run(t, 200); if (t.pressed()) loud += " " + std::to_string(x) + "," + std::to_string(y);
        lift(); run(t, 80);
    }
    check(deaf.empty() && loud.empty(), "equally sensitive everywhere", "not felt" + deaf + ", felt" + loud);

    press(200, 100); run(t, 100);
    int breaks = 0, moves = 0, jump = 0, px = t.x(), py = t.y();
    auto follow = [&](int ms) { for (int i = 0; i < ms; i++) { g_ms++; if (!t.poll(g_ms)) continue; breaks += !t.pressed(); moves += t.x() != px || t.y() != py; jump = std::max(jump, std::max(abs(t.x() - px), abs(t.y() - py))); px = t.x(); py = t.y(); } };
    g_sheet.noise = 12; follow(4000);
    check(!breaks && moves <= 8 && jump <= 1, "a finger that rests stays where it is", std::to_string(breaks) + " " + std::to_string(moves) + " " + std::to_string(jump));
    g_sheet.spikes = 40; breaks = moves = jump = 0; follow(10000);
    check(!breaks && jump <= 6, "single wild values do no harm", std::to_string(breaks) + " " + std::to_string(jump));
    g_sheet.spikes = 0; g_sheet.noise = 4;
    breaks = 0; double behind = 0;
    for (int i = 0; i < 60; i++) { press(200 - i * 3, 100 + i * 2); run(t, 20); breaks += !t.pressed(); if (i > 3) behind = std::max(behind, hypot(t.x() - g_sheet.x, t.y() - g_sheet.y)); }
    check(!breaks && behind < 8, "it follows a finger that moves", std::to_string(breaks) + " " + std::to_string(behind));
    press(60, 200); run(t, 100); breaks = 0;
    for (int i = 0; i < 20; i++) { lift(); run(t, 20); breaks += !t.pressed(); press(60, 200); run(t, 40); breaks += !t.pressed(); }
    check(!breaks, "a gap of one reading does not lift it", std::to_string(breaks));
    lift(); run(t, 40);
    check(!t.pressed(), "and it is gone when it is gone");
    int ghosts = 0;
    g_sheet.slow = 0.3; g_sheet.noise = 12; g_sheet.spikes = 40;
    for (int i = 0; i < 60000; i++) { g_ms++; if (t.poll(g_ms)) ghosts += t.pressed(); }
    check(!ghosts, "nobody there for a minute, slow sheets and noise: no finger", std::to_string(ghosts));
    g_sheet.spikes = 0; g_sheet.noise = 4; g_sheet.last = 0;
    std::string slow;
    crosses(t); const double d = off(t, &slow);
    check(d < 6, "slow sheets are read right", std::to_string(d) + " at " + slow);
    g_sheet.slow = 0;
    g_sheet.wire = Sheets::OPEN; run(t, 500); const bool open = t.pressed();
    g_sheet.wire = Sheets::LOW_; run(t, 500);
    check(!open && !t.pressed(), "a wire that breaks later is no finger");
    check(!g_sheet.wrong, "only commands that the chip knows, in pieces that the DMA takes", std::to_string(g_sheet.wrong));
}

int main() { panel(); frame(); touch(); resistive(); return fails ? 1 : 0; }

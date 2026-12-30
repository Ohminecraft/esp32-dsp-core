// The drivers of the TFT (st7789.*, touch.*) against a simulated panel and simulated touch chips: what the panel is told and where
// pixels end up, where a finger is for each chip, and that a chip that sleeps or is not there disturbs nothing.
#include <Arduino.h>
#include <Wire.h>
#include <driver/spi_master.h>
#include <esp_lcd_io_spi.h>
#include <string>
#include <vector>
#include "control/display/st7789.h"
#include "control/display/touch.h"
#include "pin_config.h"

uint32_t g_ms = 1000;
void logPrintf(Print*, const char*, ...) {}
HardwareSerial Serial, Serial0, Serial2;
static int fails = 0;
static void check(bool ok, const char* name, const std::string& got = "") { printf("%s  tft: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) { printf("      %s\n", got.c_str()); fails++; } }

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
    check(ok && g_io.spi_mode == 3 && g_io.pclk_hz == 40000000 && g_io.cs_gpio_num == 10 && g_io.dc_gpio_num == 9 && g_bus.mosi_io_num == 11 && g_bus.sclk_io_num == 12 && g_bus.max_transfer_sz == 5120, "SPI: pins, mode and clock of the wiring that is there");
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

// ── Touch chips ─────────────────────────────────────────────────────────────
static void finger(TwoWire::Chip& c, int px, int py, int n) {       // CST816, FT6x36: event in the upper bits of the first byte
    c.reg[0x02] = (uint8_t)n; c.reg[0x03] = (uint8_t)(0x80 | px >> 8); c.reg[0x04] = (uint8_t)px; c.reg[0x05] = (uint8_t)(py >> 8); c.reg[0x06] = (uint8_t)py;
}
static bool run(Touch& t, int ms) { bool read = false; for (int i = 0; i < ms; i++) { g_ms++; read |= t.poll(g_ms); } return read; }
static std::string where(const Touch& t) { return std::to_string(t.pressed()) + " " + std::to_string(t.x()) + "," + std::to_string(t.y()); }

static void touch() {
    Wire.chips.clear();
    {
        Touch t; t.begin(41, 42); run(t, 2000);
        check(!t.there() && !t.pressed(), "no touch panel");
        TwoWire::Chip& c = Wire.chips[0x15];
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
    }
    Wire.chips.clear();
    {
        TwoWire::Chip& c = Wire.chips[0x38]; finger(c, 239, 0, 255);
        Touch t; t.begin(41, 42); run(t, 500);
        const bool nonsense = t.pressed();
        finger(c, 239, 0, 1); run(t, 25);
        check(t.there() && !nonsense && where(t) == "1 0,0" && !c.reg.count(0xFE), "FT6x36: the same, without what it says after its start", where(t));
    }
    for (int address : { 0x5D, 0x14 }) {
        Wire.chips.clear();
        TwoWire::Chip& c = Wire.chips[address]; c.wide = true;
        c.reg[0x8048] = 240; c.reg[0x8049] = 0; c.reg[0x804A] = 320 & 255; c.reg[0x804B] = 1;
        Touch t; t.begin(41, 42); run(t, 450);
        c.reg[0x814E] = 0x81; c.reg[0x8150] = 239; c.reg[0x8151] = 0; c.reg[0x8152] = 0; c.reg[0x8153] = 0;
        run(t, 25); const std::string a = where(t); const bool taken = c.reg[0x814E] == 0;
        run(t, 25); const std::string kept = where(t);              // nothing new: the finger is still there
        c.reg[0x814E] = 0x80; run(t, 25);
        check(a == "1 0,0" && taken && kept == a && !t.pressed(), address == 0x5D ? "GT911" : "GT911 at its other address", a + " " + kept + " " + where(t));
    }
    {
        Wire.chips.clear();
        TwoWire::Chip& c = Wire.chips[0x5D]; c.wide = true;
        c.reg[0x8048] = 480 & 255; c.reg[0x8049] = 1; c.reg[0x804A] = 320 & 255; c.reg[0x804B] = 1;
        Touch t; t.begin(41, 42); run(t, 450);
        c.reg[0x814E] = 0x81; c.reg[0x8150] = 240; c.reg[0x8151] = 0; c.reg[0x8152] = 160; c.reg[0x8153] = 0; run(t, 25);
        check(where(t) == "1 160,120", "GT911 set to landscape and another size", where(t));
    }
}

int main() { panel(); touch(); return fails ? 1 : 0; }

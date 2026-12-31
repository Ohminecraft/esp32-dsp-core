/** @file touch.cpp — see touch.h */
#include "touch.h"

#ifdef HAS_DISPLAY

#include <Arduino.h>
#include <algorithm>
#include <driver/gpio.h>
#include <string.h>
#include "pin_config.h"
#include "i2c_bus.h"
#include "../../utils/debug_log.h"

void Touch::begin(int sda, int scl, bool spi) {
    g_i2c.begin(sda, scl);                                          // does nothing if the battery monitor was first
    if (!spi || TOUCH_MISO_PIN < 0 || TOUCH_CS_PIN < 0) return;
    spi_device_interface_config_t dev = {};                         // the driver keeps it and the picture apart
    dev.mode = 0;
    dev.clock_speed_hz = 2000000;
    dev.spics_io_num = TOUCH_CS_PIN;
    dev.queue_size = 1;
    if (spi_bus_add_device(SPI2_HOST, &dev, &_spi) != ESP_OK) _spi = nullptr;
    gpio_pullup_en((gpio_num_t)TOUCH_MISO_PIN);
}

/** Address only. Asked before every reading: a CST816 without a finger sleeps and does not answer, which is no error. */
bool Touch::answers(uint8_t address) { g_i2c.beginTransmission(address); return g_i2c.endTransmission() == 0; }

bool Touch::read(uint16_t reg, uint8_t* to, size_t n) {
    g_i2c.beginTransmission(_address);
    if (_chip == GT911) g_i2c.write((uint8_t)(reg >> 8));
    g_i2c.write((uint8_t)reg);
    if (g_i2c.endTransmission(false) != 0 || g_i2c.requestFrom(_address, n) != n) return false;
    for (size_t i = 0; i < n; i++) to[i] = (uint8_t)g_i2c.read();
    return true;
}

void Touch::write(uint16_t reg, uint8_t value) {
    g_i2c.beginTransmission(_address);
    if (_chip == GT911) g_i2c.write((uint8_t)(reg >> 8));
    g_i2c.write((uint8_t)reg);
    g_i2c.write(value);
    g_i2c.endTransmission();
}

/** Wires with nothing on them pick up noise that looks like an answer now and then, and read as 0xFF. */
bool Touch::real() {
    uint8_t a[3] = {}, b[3] = {};
    const uint16_t id = _chip == GT911 ? 0x8140 : _chip == CST816 ? 0xA7 : 0xA8;       // "911", number of the chip, of its maker
    const size_t   n  = _chip == GT911 ? 3 : 1;
    if (!read(id, a, n) || !read(id, b, n) || memcmp(a, b, n)) return false;
    return _chip == GT911 ? !memcmp(a, "911", 3) : a[0] != 0 && a[0] != 0xFF;
}

// ── XPT2046 ─────────────────────────────────────────────────────────────────
// Start bit, what to measure, 12 bits, against the voltage at the sheets, off in between. X and Y are the places on the two sheets,
// Z1 and Z2 the voltages at both sides of the point where they touch each other
enum : uint8_t { MEASURE_X = 0xD0, MEASURE_Y = 0x90, MEASURE_Z1 = 0xB0, MEASURE_Z2 = 0xC0 };

/** 16 clocks each: the answer to one arrives while the next one is sent. */
bool Touch::measure(const uint8_t* what, int* to, int n) {
    alignas(4) uint8_t tx[40] = {}, rx[40] = {};
    for (int i = 0; i < n; i++) tx[2 * i] = what[i];
    spi_transaction_t t = {};
    t.length = (size_t)(((2 * n + 1 + 3) & ~3) * 8);
    t.tx_buffer = tx;
    t.rx_buffer = rx;
    if (spi_device_polling_transmit(_spi, &t) != ESP_OK) return false;
    for (int i = 0; i < n; i++) to[i] = ((rx[2 * i + 1] << 8 | rx[2 * i + 2]) >> 3) & 0xFFF;
    return true;
}

/** It has no number to ask for. But without a finger Z1 is at one end and Z2 at the other, which no open or shorted wire says. */
bool Touch::realSpi() {
    static const uint8_t ASK[] = { MEASURE_Z1, MEASURE_Z2, MEASURE_Z1, MEASURE_Z2, MEASURE_Z1, MEASURE_Z2, MEASURE_Z1, MEASURE_Z2 };
    int v[8];
    if (!_spi || !measure(ASK, v, 8)) return false;
    _idle[0] = v[6];
    _idle[1] = v[7];
    for (int i = 2; i < 8; i += 2) if (v[i] > 200 || v[i + 1] < 3895) return false;
    return true;
}

/** Resistance between the sheets, by the formula of the data sheet, below `limit` times that of the X sheet. */
static bool touching(int x, int z1, int z2, int limit) { return z1 > 30 && z2 > z1 && x * (z2 - z1) < limit * 4096 * z1; }

void Touch::readSpi() {
    static const uint8_t ASK[] = { MEASURE_Z1, MEASURE_Z1, MEASURE_Z2, MEASURE_X, MEASURE_X, MEASURE_X, MEASURE_X, MEASURE_X, MEASURE_X, MEASURE_X,
                                   MEASURE_Y, MEASURE_Y, MEASURE_Y, MEASURE_Y, MEASURE_Y, MEASURE_Y, MEASURE_Y, MEASURE_Z1, MEASURE_Z1 };
    int v[19];                                                      // not used: the first Z1, two X and two Y, which may not have settled yet
    const int limit = _pressed ? 10 : 6;
    bool finger = measure(ASK, v, 2) && v[1] > 30 && measure(ASK, v, 19);       // most of the time there is none, which two say
    if (finger) {
        std::sort(v + 5, v + 10);
        std::sort(v + 12, v + 17);
        const int x = v[7], y = v[14];
        finger = touching(x, v[1], v[2], limit) && v[18] > 30;
        const bool steady = v[8] - v[6] < 60 && v[15] - v[13] < 60;
        if (finger && steady) { _rawX = x; _rawY = y; }
        else if (!_pressed) finger = false;
    }
    const bool fresh = finger != _pressed;
    if (fresh) {                                                    // believed when it is said twice
        _change = !_change;
        if (_change) return;
        _pressed = finger;
    }
    _change = false;
    if (!finger || !_setup.known()) return;
    const TouchSetup::Point p = _setup.place(_rawX, _rawY);
    const int play = fresh ? 0 : 1;                                 // px: a finger that rests does not tremble
    _x = constrain(_x, p.x - play, p.x + play);
    _y = constrain(_y, p.y - play, p.y + play);
}

// ── All of them ─────────────────────────────────────────────────────────────

void Touch::search() {
    if (realSpi()) {
        _chip = XPT2046;
        _setup.load();
        LOG_INFO("TOUCH", "XPT2046 found%s", _setup.known() ? "" : ", not set up yet");
        return;
    }
    if (_searches < 5 && ++_searches == 5) LOG_INFO("TOUCH", "No touch panel yet. An XPT2046 would say about 0 and 4095, here is %d and %d", _idle[0], _idle[1]);
    if (!g_i2c.wired()) return;
    static constexpr struct { Chip chip; uint8_t address; const char* name; } KNOWN[] = { { CST816, 0x15, "CST816" }, { FT6X36, 0x38, "FT6x36" }, { GT911, 0x5D, "GT911" }, { GT911, 0x14, "GT911" } };
    for (const auto& k : KNOWN) {
        if (!answers(k.address)) continue;
        _chip = k.chip;
        _address = k.address;
        if (!real()) { _chip = NONE; continue; }
        uint8_t size[4];
        if (_chip == GT911 && read(0x8048, size, 4)) {              // its configuration says what it counts to
            const int w = size[0] | size[1] << 8, h = size[2] | size[3] << 8;
            if (w > 0 && h > 0) { _w = w; _h = h; _landscape = w > h; }
        }
        if (_chip == CST816) write(0xFE, 1);                        // stay awake, so that it answers without a finger
        LOG_INFO("TOUCH", "%s found (0x%02X), %d x %d", k.name, k.address, _w, _h);
        return;
    }
}

/** The TFT is a portrait panel that is used on its side, and the touch panel is glued on it. */
void Touch::setPoint(int px, int py) {
    int x = _landscape ? px * 320 / _w : py * 320 / _h, y = _landscape ? py * 240 / _h : 239 - px * 240 / _w;
    if (TOUCH_FLIP_X != TFT_UPSIDE_DOWN) x = 319 - x;
    if (TOUCH_FLIP_Y != TFT_UPSIDE_DOWN) y = 239 - y;
    _x = constrain(x, 0, 319);
    _y = constrain(y, 0, 239);
}

void Touch::readChip() {
    if (_chip == XPT2046) { readSpi(); return; }
    uint8_t d[5];
    if (!answers(_address)) { _pressed = false; return; }
    if (_chip == GT911) {
        if (!read(0x814E, d, 1) || !(d[0] & 0x80)) return;          // nothing new since the last time
        const bool finger = d[0] & 0x0F;
        if (finger && read(0x8150, d, 4)) setPoint(d[0] | d[1] << 8, d[2] | d[3] << 8);
        _pressed = finger;
        write(0x814E, 0);
        return;
    }
    if (!read(0x02, d, 5)) { _pressed = false; return; }            // [fingers][event, x high][x low][y high][y low], both chips
    const uint8_t fingers = d[0] & 0x0F;
    _pressed = fingers == 1 || fingers == 2;                        // 15 right after a FT6x36 has started
    if (_pressed) setPoint((d[1] & 0x0F) << 8 | d[2], (d[3] & 0x0F) << 8 | d[4]);
}

bool Touch::poll(uint32_t now) {
    if (_chip == NONE) {
        if (now - _searchMs < SEARCH_MS) return false;
        _searchMs = now;
        search();
        return false;
    }
    if (now - _ms < POLL_MS) return false;
    _ms = now;
    readChip();
    return true;
}

#endif // HAS_DISPLAY

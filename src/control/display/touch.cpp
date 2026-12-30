/** @file touch.cpp — see touch.h */
#include "touch.h"

#ifdef HAS_DISPLAY

#include <Arduino.h>
#include <Wire.h>
#include "pin_config.h"
#include "../../utils/debug_log.h"

void Touch::begin(int sda, int scl) { Wire.begin(sda, scl); }       // does nothing if the battery monitor was first

/** Address only. Asked before every reading: a CST816 without a finger sleeps and does not answer, which is no error. */
bool Touch::answers(uint8_t address) { Wire.beginTransmission(address); return Wire.endTransmission() == 0; }

bool Touch::read(uint16_t reg, uint8_t* to, size_t n) {
    Wire.beginTransmission(_address);
    if (_chip == GT911) Wire.write((uint8_t)(reg >> 8));
    Wire.write((uint8_t)reg);
    if (Wire.endTransmission(false) != 0 || Wire.requestFrom(_address, n) != n) return false;
    for (size_t i = 0; i < n; i++) to[i] = (uint8_t)Wire.read();
    return true;
}

void Touch::write(uint16_t reg, uint8_t value) {
    Wire.beginTransmission(_address);
    if (_chip == GT911) Wire.write((uint8_t)(reg >> 8));
    Wire.write((uint8_t)reg);
    Wire.write(value);
    Wire.endTransmission();
}

void Touch::search() {
    static constexpr struct { Chip chip; uint8_t address; const char* name; } KNOWN[] = { { CST816, 0x15, "CST816" }, { FT6X36, 0x38, "FT6x36" }, { GT911, 0x5D, "GT911" }, { GT911, 0x14, "GT911" } };
    for (const auto& k : KNOWN) {
        if (!answers(k.address)) continue;
        _chip = k.chip;
        _address = k.address;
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

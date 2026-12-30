/**
 * @file touch.h
 * @brief Capacitive touch panel of the TFT on the I2C bus of the battery monitor. Found by itself, needs no settings:
 *        CST816 (0x15), FT6x36 (0x38), GT911 (0x5D or 0x14). Not for resistive ones (XPT2046, on SPI).
 *
 * Display task only, like the battery monitor in a build with a display: they share the buffers of Wire.
 */
#ifndef TOUCH_H
#define TOUCH_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <stddef.h>

class Touch {
public:
    static constexpr uint32_t POLL_MS = 20, SEARCH_MS = 400;

    void begin(int sda, int scl);
    /** Every pass. x, y: pixels of the landscape picture, kept after the finger is gone. true: read just now. */
    bool poll(uint32_t now);
    bool there() const   { return _chip != NONE; }
    bool pressed() const { return _pressed; }
    int  x() const { return _x; }
    int  y() const { return _y; }

private:
    enum Chip : uint8_t { NONE, CST816, FT6X36, GT911 };
    bool answers(uint8_t address);
    bool read(uint16_t reg, uint8_t* to, size_t n);
    void write(uint16_t reg, uint8_t value);
    void search();
    void readChip();
    void setPoint(int px, int py);                  // as the chip counts, portrait or not

    Chip     _chip = NONE;
    uint8_t  _address = 0;
    bool     _pressed = false, _landscape = false;
    int      _x = 0, _y = 0, _w = 240, _h = 320;    // size in what the chip counts
    uint32_t _ms = 0, _searchMs = 0;
};

#endif // HAS_DISPLAY
#endif // TOUCH_H

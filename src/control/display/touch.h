/**
 * @file touch.h
 * @brief Touch panel of the TFT, found by itself. Capacitive ones on the I2C bus of the battery monitor: CST816 (0x15), FT6x36 (0x38),
 *        GT911 (0x5D or 0x14). Resistive ones with an XPT2046 on the SPI bus of the picture; TouchSetup says where their finger is.
 *
 * Display task only, like the battery monitor in a build with a display: they share the bus (i2c_bus.h).
 */
#ifndef TOUCH_H
#define TOUCH_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <driver/spi_master.h>
#include <stddef.h>
#include "touch_setup.h"

class Touch {
public:
    static constexpr uint32_t POLL_MS = 20, SEARCH_MS = 400;

    /** spi: the bus of the picture runs (St7789::begin()). */
    void begin(int sda, int scl, bool spi);
    /** Every pass. x, y: pixels of the landscape picture, kept after the finger is gone. true: read just now. */
    bool poll(uint32_t now);
    bool there() const   { return _chip != NONE; }
    bool pressed() const { return _pressed; }
    int  x() const { return _x; }
    int  y() const { return _y; }

    /** What a resistive panel needs to be set up, else nullptr. As long as it is not, x and y say nothing. */
    TouchSetup* setup() { return _chip == XPT2046 ? &_setup : nullptr; }
    int  rawX() const { return _rawX; }
    int  rawY() const { return _rawY; }

private:
    enum Chip : uint8_t { NONE, CST816, FT6X36, GT911, XPT2046 };
    bool answers(uint8_t address);
    bool read(uint16_t reg, uint8_t* to, size_t n);
    void write(uint16_t reg, uint8_t value);
    void search();
    bool real();                                    // not only an answer: it says twice the same about what it is
    void readChip();
    void setPoint(int px, int py);                  // as the chip counts, portrait or not

    bool measure(const uint8_t* what, int* to, int n);       // XPT2046: n conversions, 0..4095 each
    bool realSpi();
    void readSpi();

    Chip     _chip = NONE;
    uint8_t  _address = 0;
    bool     _pressed = false, _landscape = false;
    int      _x = 0, _y = 0, _w = 240, _h = 320;    // size in what the chip counts
    uint32_t _ms = 0, _searchMs = 0;

    spi_device_handle_t _spi = nullptr;
    TouchSetup _setup;
    int      _rawX = 0, _rawY = 0, _idle[2] = {};   // _idle: what the search read last
    bool     _change = false;                       // the last reading said that a finger came or went
    uint8_t  _searches = 0;
};

#endif // HAS_DISPLAY
#endif // TOUCH_H

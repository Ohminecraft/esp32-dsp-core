/** @file encoder.h — rotary encoder (EC11 or KY-040): position from interrupts, and its button */
#pragma once

#include <Arduino.h>

class Encoder {
public:
    /** Once. sw: button to GND, with the pull-up of the ESP32. */
    void init(uint8_t pinA, uint8_t pinB, uint8_t sw);
    /** Steps since init(). */
    long position() const;
    bool pressed() const { return digitalRead(_sw) == LOW; }

private:
    uint8_t _sw = 0;
};

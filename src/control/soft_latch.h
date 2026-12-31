/**
 * @file soft_latch.h
 * @brief Power latch: the firmware holds its own power on with POWER_PIN_OUT (high = on) and reads the power button on
 *        POWER_PIN_OFF (low = pressed).
 *
 * The level of the latch pin is held (gpio_hold_en), so it does not move while the chip restarts: on stays on, off stays off.
 *
 * Switching off: pin low, brownout reset off, then light sleep until the voltage is gone. With the brownout reset on, the falling
 * voltage would reset the chip, a reset gives the pin its pull-up back (GPIO39 of the ESP32-S3), that switches the transistor on
 * again, and so on. If the chip is reset all the same, begin() finds the mark in RTC memory and goes back to sleep.
 * If the voltage stays (USB), the button switches the device on again. Until then the USB port of the S3 is gone for a computer.
 *
 * After a full loss of power there is no mark and the pull-up is back: only a pull-down at the base of the transistor keeps it off.
 */
#ifndef SOFT_LATCH_H
#define SOFT_LATCH_H

#include <stdint.h>

namespace SoftLatch {

enum OffReason : uint8_t { OFF_NONE = 0, OFF_BUTTON = 1, OFF_NO_CLOCK = 2, OFF_BATTERY = 3, OFF_NO_MUSIC = 4 };     // stored in NVS

// In setup(), right after the outputs are muted. Only returns if the device is to be on. onHoldMs: how long the button has to be held
// for that. It is not asked for when the device starts without the button (USB plugged in) or restarts by itself.
void begin(uint32_t onHoldMs);
[[noreturn]] void off(OffReason why);       // the outputs are muted and nothing plays any more
bool buttonDown();                          // pressed, and not still from switching it on
OffReason lastOff();                        // what switched the device off before this start, OFF_NONE = not the firmware

}

#endif // SOFT_LATCH_H

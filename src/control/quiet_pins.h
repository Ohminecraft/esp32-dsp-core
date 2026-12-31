/**
 * @file quiet_pins.h
 * @brief The pins that decide whether the DACs are silent: mute output and data lines.
 *
 * While the chip is in its bootloader nobody drives them. The source still gives its clock, and a DAC plays what an open data line picks
 * up. A pin that is held keeps its level through a restart over the USB port of the ESP32-S3: that one leaves the RTC part of the chip
 * alone, where the hold is. The EN pin resets everything (USB-UART chips, the reset button, every restart of a classic ESP32 by the app).
 */
#pragma once
#include <driver/gpio.h>
#include "pin_config.h"

#ifndef MUTE_PIN
#define MUTE_PIN -1
#endif

namespace QuietPins {

constexpr int LIST[] = { MUTE_PIN, I2S_IN_OUT_DATA_OUT_PIN, I2S_SUB_DATA_OUT_PIN };       // -1 = not there

/** Before `true` they have to be at the level that is silent. */
inline void hold(bool on) {
    for (const int pin : LIST) if (pin >= 0) on ? gpio_hold_en((gpio_num_t)pin) : gpio_hold_dis((gpio_num_t)pin);
}

}

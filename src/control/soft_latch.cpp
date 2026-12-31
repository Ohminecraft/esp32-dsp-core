/** @file soft_latch.cpp — see soft_latch.h */
#include "soft_latch.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_private/brownout.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <nvs.h>
#if __has_include(<hal/usb_serial_jtag_ll.h>)            // the ESP32-S3; the classic ESP32 has no USB port of its own
#include <hal/usb_serial_jtag_ll.h>
#define HAS_USB_PORT
#endif

#include "config.h"
#include "pin_config.h"

#ifndef MUTE_PIN
#define MUTE_PIN -1
#endif

namespace SoftLatch {
namespace {

constexpr int  LATCH = POWER_PIN_OUT, BUTTON = POWER_PIN_OFF;
constexpr bool AVAILABLE = LATCH >= 0 && BUTTON >= 0;
constexpr uint32_t OFF_MARK = 0x0FF1A7C4;
constexpr uint32_t STEP_MS = 10, DEBOUNCE_MS = 100;

uint32_t s_onHoldMs = 0;
bool s_released = false;                    // the button was up since the start

RTC_NOINIT_ATTR uint32_t s_mark;            // OFF_MARK: switched off. Survives a reset, not a loss of power
OffReason s_lastOff = OFF_NONE;

// The pin keeps its old level until the hold is taken off, so it goes from one level to the other without a gap
void drive(bool on) {
    gpio_set_level((gpio_num_t)LATCH, on);
    gpio_config_t c = {};
    c.pin_bit_mask = 1ULL << (AVAILABLE ? LATCH : 0);
    c.mode = GPIO_MODE_OUTPUT;
    c.pull_up_en = GPIO_PULLUP_DISABLE;
    c.pull_down_en = GPIO_PULLDOWN_DISABLE;
    c.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&c);
    gpio_hold_dis((gpio_num_t)LATCH);
    gpio_hold_en((gpio_num_t)LATCH);
}

bool pressed() { return digitalRead(BUTTON) == LOW; }

// true: the button was in this position for the whole time
bool stays(bool down, uint32_t ms) {
    for (uint32_t t = 0; t < ms; t += STEP_MS) {
        if (pressed() != down) return false;
        delay(STEP_MS);
    }
    return pressed() == down;
}

// A chip that sleeps answers nothing: a computer that still sees the port waits for it for ever. The registers survive a restart.
void showUsb(bool on) {
#ifdef HAS_USB_PORT
    const usb_serial_jtag_pull_override_vals_t none = {};
    if (on) usb_serial_jtag_ll_phy_disable_pull_override();
    else    usb_serial_jtag_ll_phy_enable_pull_override(&none);
#endif
}

[[noreturn]] void sleepUntilButton() {
    s_mark = OFF_MARK;
    esp_brownout_disable();
#if MUTE_PIN >= 0
    gpio_hold_en((gpio_num_t)MUTE_PIN);
#endif
    drive(false);
    showUsb(false);

    while (!stays(false, DEBOUNCE_MS)) delay(STEP_MS);   // the button itself may supply the board while it is down
    gpio_sleep_sel_dis((gpio_num_t)BUTTON); // keeps its pull-up in light sleep
    gpio_wakeup_enable((gpio_num_t)BUTTON, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    do {
        delay(STEP_MS);
        esp_light_sleep_start();
    } while (!stays(true, s_onHoldMs > DEBOUNCE_MS ? s_onHoldMs : DEBOUNCE_MS));

    s_mark = 0;
    drive(true);
    showUsb(true);
    esp_restart();
}

OffReason takeStored() {
    nvs_handle_t h;
    if (nvs_open("latch", NVS_READWRITE, &h) != ESP_OK) return OFF_NONE;
    uint8_t v = OFF_NONE;
    if (nvs_get_u8(h, "off", &v) == ESP_OK) { nvs_erase_key(h, "off"); nvs_commit(h); }
    nvs_close(h);
    return v <= OFF_NO_MUSIC ? (OffReason)v : OFF_NONE;
}

void store(OffReason why) {
    nvs_handle_t h;
    if (nvs_open("latch", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u8(h, "off", why);
    nvs_commit(h);
    nvs_close(h);
}

// Started by hand or by new power, not by a reset while the voltage was falling
bool freshStart() {
    switch (esp_reset_reason()) {
        case ESP_RST_POWERON: case ESP_RST_EXT: case ESP_RST_USB: case ESP_RST_JTAG: return true;
        default: return false;
    }
}

}

bool buttonDown() {
    const bool down = pressed();
    if (!down) s_released = true;
    return down && s_released;
}

void begin(uint32_t onHoldMs) {
    s_onHoldMs = onHoldMs;
    s_released = false;
    if (AVAILABLE) {
        pinMode(BUTTON, INPUT_PULLUP);
        const bool wasOff = s_mark == OFF_MARK && !freshStart();
        if (wasOff) drive(false);
        delay(STEP_MS);                     // the pull-up of the button has just been switched on
        if (pressed()) {                    // it supplies the board until the pin does
            const uint32_t now = millis();  // the button has been down for at least that long
            const bool byButton = wasOff || esp_reset_reason() == ESP_RST_POWERON;
            if (byButton && onHoldMs > now && !stays(true, onHoldMs - now)) sleepUntilButton();
        } else if (wasOff) {
            sleepUntilButton();
        }
        s_mark = 0;
        drive(true);
        showUsb(true);
#if MUTE_PIN >= 0
        gpio_hold_dis((gpio_num_t)MUTE_PIN);
#endif
    }
    s_lastOff = takeStored();
}

void off(OffReason why) {
    store(why);
    sleepUntilButton();
}

OffReason lastOff() { return s_lastOff; }

}

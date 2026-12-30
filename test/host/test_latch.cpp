// Host test of the power latch (src/control/soft_latch.cpp) on a fake board: the pin keeps its level through a reset only while it is
// held, a reset switches the transistor on (pull-up of GPIO39), and the voltage goes away a while after the pin went low.
#include "fake_nvs.h"
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <hal/usb_serial_jtag_ll.h>
#include <functional>
#include "pin_config.h"
#include "control/soft_latch.h"

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  latch: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

uint32_t g_ms = 0;
struct Restart {};                                  // esp_restart()
struct Asleep {};                                   // light sleep that nothing ends
static esp_reset_reason_t g_reset = ESP_RST_POWERON;
static struct Pin { int level = -1, out = -1; bool held = false; } g_pin[50];
static bool g_brownoutOn = true, g_wakes = false;
static int  g_sleeps = 0;
static bool g_early = false;                        // the latch was on while the button was still being looked at
static std::function<bool()> g_button;              // true = pressed
static std::function<void()> g_onSleep;

static void settle(Pin& p) { if (!p.held) p.out = p.level; }
esp_err_t gpio_config(const gpio_config_t* c) { for (int i = 0; i < 50; i++) if (c->pin_bit_mask >> i & 1) settle(g_pin[i]); return ESP_OK; }
esp_err_t gpio_set_level(gpio_num_t pin, uint32_t level) { g_pin[pin].level = (int)level; if (g_pin[pin].out >= 0) settle(g_pin[pin]); return ESP_OK; }
esp_err_t gpio_hold_en(gpio_num_t pin) { g_pin[pin].held = true; return ESP_OK; }
esp_err_t gpio_hold_dis(gpio_num_t pin) { g_pin[pin].held = false; settle(g_pin[pin]); return ESP_OK; }
esp_err_t gpio_sleep_sel_dis(gpio_num_t) { return ESP_OK; }
esp_err_t gpio_wakeup_enable(gpio_num_t pin, gpio_int_type_t type) { g_wakes = pin == POWER_PIN_OFF && type == GPIO_INTR_LOW_LEVEL; return ESP_OK; }
esp_err_t esp_sleep_enable_gpio_wakeup() { return ESP_OK; }
esp_err_t esp_light_sleep_start() { g_sleeps++; if (!g_onSleep) throw Asleep(); g_onSleep(); return ESP_OK; }
esp_reset_reason_t esp_reset_reason() { return g_reset; }
void esp_restart() { throw Restart(); }
void esp_brownout_disable() { g_brownoutOn = false; }
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t pin, uint8_t level) { gpio_set_level(pin, level); g_pin[pin].out < 0 ? g_pin[pin].out = level : 0; }
int digitalRead(uint8_t pin) { g_early |= g_pin[POWER_PIN_OUT].out == 1; return pin == POWER_PIN_OFF && g_button && g_button() ? LOW : HIGH; }

enum End { ON, ASLEEP, RESTARTED };
static bool powered() { return g_pin[POWER_PIN_OUT].out == 1; }
static bool held() { return g_pin[POWER_PIN_OUT].held; }
// What the chip does before setup(): a pin that is not held loses its level
static End start(esp_reset_reason_t why, bool pressed = false, bool holdLost = true, uint32_t onMs = 0, int samples = 1000000) {
    g_reset = why; g_brownoutOn = true; g_onSleep = nullptr; g_sleeps = 0;
    for (Pin& p : g_pin) { if (holdLost) p.held = false; p.level = -1; if (!p.held) p.out = -1; }
    int n = 0; g_button = [&n, pressed, samples] { return pressed && n++ < samples; };      // released after that many looks
    g_early = false;
    End end = ON;
    try { SoftLatch::begin(onMs); } catch (Asleep) { end = ASLEEP; } catch (Restart) { end = RESTARTED; }
    g_button = nullptr;
    return end;
}
static End switchOff(SoftLatch::OffReason why) {
    try { SoftLatch::off(why); } catch (Asleep) { return ASLEEP; } catch (Restart) { return RESTARTED; }
}

int main() {
    check(start(ESP_RST_POWERON, true) == ON && powered() && held(), "switched on: the power is held from the first moment");
    check(SoftLatch::lastOff() == SoftLatch::OFF_NONE, "never switched off by the firmware");
    for (esp_reset_reason_t r : { ESP_RST_SW, ESP_RST_PANIC, ESP_RST_TASK_WDT, ESP_RST_BROWNOUT })
        check(start(r, false, false) == ON && powered() && held(), "restart while it runs: stays on");

    {   // the button is still down after the 5 seconds
        int reads = 0; g_button = [&] { return ++reads < 30; }; g_onSleep = nullptr; g_sleeps = 0;
        check(switchOff(SoftLatch::OFF_BUTTON) == ASLEEP && reads >= 30, "switched off: waits until the button is released");
        check(!powered() && held() && !g_brownoutOn, "switched off: pin low and held, a falling voltage does not reset");
        check(g_pin[MUTE_PIN].held, "switched off: the mute output keeps its level");
        check(g_wakes, "switched off: the button wakes it");
        check(!g_usbSeen, "switched off: the USB port goes away, a computer does not wait for an answer"); }
    for (esp_reset_reason_t r : { ESP_RST_BROWNOUT, ESP_RST_WDT, ESP_RST_PANIC, ESP_RST_UNKNOWN, ESP_RST_BROWNOUT })
        check(start(r) == ASLEEP && !powered() && held() && !g_brownoutOn, "reset while the voltage falls: stays off");
    check(!g_usbSeen, "reset while the voltage falls: the USB port stays away");
    check(start(ESP_RST_BROWNOUT, true) == ON && powered(), "reset while off with the button pressed: on");
    check(g_usbSeen, "on again: the USB port is back");
    check(SoftLatch::lastOff() == SoftLatch::OFF_BUTTON, "says what switched it off");
    check(!g_pin[MUTE_PIN].held, "on again: the mute output is free");
    check(start(ESP_RST_BROWNOUT) == ON && SoftLatch::lastOff() == SoftLatch::OFF_NONE, "the next start does not say it again");

    g_button = nullptr; switchOff(SoftLatch::OFF_NO_CLOCK);
    check(start(ESP_RST_POWERON) == ON && powered() && SoftLatch::lastOff() == SoftLatch::OFF_NO_CLOCK, "power came back after it was gone: on");
    g_button = nullptr; switchOff(SoftLatch::OFF_BATTERY);
    check(start(ESP_RST_USB) == ON && powered() && SoftLatch::lastOff() == SoftLatch::OFF_BATTERY, "reset from the computer: on");

    check(start(ESP_RST_POWERON, true, true, 200) == ON && powered() && !g_early, "time to hold: on after it, not before");
    check(start(ESP_RST_POWERON, true, true, 200, 10) == ASLEEP && !powered(), "time to hold: off again when released too early");
    check(start(ESP_RST_BROWNOUT, true, true, 200, 10) == ASLEEP && !powered(), "time to hold: also after a reset while off");
    check(start(ESP_RST_POWERON, false, true, 5000) == ON && powered(), "time to hold: power without the button is on at once");
    check(start(ESP_RST_SW, true, false, 5000) == ON && powered(), "time to hold: not asked for after a restart");
    {   start(ESP_RST_POWERON, true);
        bool down = true; g_button = [&] { return down; };
        const bool still = SoftLatch::buttonDown(); down = false; const bool up = SoftLatch::buttonDown(); down = true;
        check(!still && !up && SoftLatch::buttonDown(), "the press that switched it on does not count for switching off"); }

    {   // supplied by USB: the power does not go away, the chip sleeps
        bool down = false; int reads = 0;
        g_button = [&] { if (!down) return false; return g_sleeps == 1 ? ++reads < 3 : true; };      // first a short glitch, then a press
        g_sleeps = 0; g_onSleep = [&] { down = true; };
        check(switchOff(SoftLatch::OFF_BUTTON) == RESTARTED && g_sleeps == 2, "asleep: a glitch does not switch it on, the button does");
        check(powered() && held() && g_usbSeen, "asleep: the power is held and USB is back before it restarts"); }
    check(start(ESP_RST_SW, false, false) == ON && powered(), "asleep: runs after that restart");
    {   int press = 0, reads = 0;
        start(ESP_RST_SW, false, false, 200);
        g_button = [&] { if (!press) return false; return ++reads <= (press == 1 ? 15 : 1000); };      // 150 ms, then long
        g_sleeps = 0; g_onSleep = [&] { press++; reads = 0; };
        check(switchOff(SoftLatch::OFF_BUTTON) == RESTARTED && g_sleeps == 2, "asleep: the button has to be held for the time set"); }
    return fails ? 1 : 0;
}

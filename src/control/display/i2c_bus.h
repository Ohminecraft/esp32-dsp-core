/**
 * @file i2c_bus.h
 * @brief The I2C bus on BATT_SDA and BATT_SCL, for the battery monitor and a capacitive touch panel. In place of Wire, because of a
 *        fault in the driver of ESP-IDF 6.1.1: it does not forget a reading that failed. Whatever is sent next, even the question
 *        whether a chip is there, then makes its interrupt store what came in at an address that is no longer valid. That restarted
 *        the device while music played (2026-12-30).
 *
 * One task opens and uses it, on core 0: the interrupt runs on the core that opened the bus. On the other one it can come after the
 * call that it belongs to, whose buffers are gone by then.
 */
#ifndef I2C_BUS_H
#define I2C_BUS_H

#include <Arduino.h>
#include <Wire.h>
#include <driver/gpio.h>

class I2cBus : public TwoWire {
public:
    I2cBus() : TwoWire(0) {}
    using TwoWire::requestFrom;

    /** Is anything connected? A bus has pull-up resistors, on the modules, and they win against the weak pull-down in the chip. Pins
     *  with nothing on them do not, and what they pick up looks like an answer now and then. */
    bool wired() {
        const gpio_num_t pins[] = { (gpio_num_t)sda, (gpio_num_t)scl };
        for (gpio_num_t p : pins) { gpio_pullup_dis(p); gpio_pulldown_en(p); }
        delayMicroseconds(50);
        const bool high = gpio_get_level(pins[0]) && gpio_get_level(pins[1]);
        for (gpio_num_t p : pins) { gpio_pulldown_dis(p); gpio_pullup_en(p); }
        return high;
    }

    /** A bus that was opened anew knows nothing of a reading that failed. */
    size_t requestFrom(uint8_t address, size_t n, bool stop) override {
        const size_t got = TwoWire::requestFrom(address, n, stop);
        if (got != n) { end(); begin(sda, scl); }
        return got;
    }
};

inline I2cBus g_i2c;

#endif // I2C_BUS_H

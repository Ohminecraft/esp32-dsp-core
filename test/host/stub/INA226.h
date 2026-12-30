#pragma once
#include <Wire.h>
// The chip as the test sets it
struct INA226 {
    static inline bool present = false;
    static inline float volts = 0.0f, milliamps = 0.0f;
    static inline TwoWire* bus = nullptr;
    explicit INA226(int, TwoWire* wire = &Wire) { bus = wire; }
    bool begin() { return present; }
    unsigned getManufacturerID() { return 0x5449; }
    void setAverage(int) {}
    void setBusVoltageConversionTime(int) {}
    void setShuntVoltageConversionTime(int) {}
    int setMaxCurrentShunt(float, float) { return 0; }
    float getBusVoltage() { return volts; }
    float getCurrent_mA() { return milliamps; }
    float getPower_mW() { return volts * milliamps; }
};
enum { INA226_16_SAMPLES, INA226_1100_us, INA226_ERR_NONE = 0 };

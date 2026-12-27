#pragma once
#include <Arduino.h>
struct RotaryEncoder {
    enum class LatchMode { FOUR3 = 1, FOUR0 = 2, TWO03 = 3 };
    RotaryEncoder(int, int, LatchMode) {}
    void tick() {}
    long getPosition();                     // from the test
};

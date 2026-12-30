#pragma once
#include <Arduino.h>
struct IPAddress {
    uint8_t b[4] = {};
    IPAddress(uint32_t = 0) {}
    IPAddress(uint8_t a0, uint8_t a1, uint8_t a2, uint8_t a3) : b{ a0, a1, a2, a3 } {}
    uint8_t operator[](int i) const { return b[i]; }
    String toString() const { return String(std::string("0.0.0.0")); }
};
#define INADDR_NONE 0xFFFFFFFFu

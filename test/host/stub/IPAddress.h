#pragma once
#include <Arduino.h>
struct IPAddress {
    IPAddress(uint32_t = 0) {}
    IPAddress(uint8_t, uint8_t, uint8_t, uint8_t) {}
    String toString() const { return String(std::string("0.0.0.0")); }
};
#define INADDR_NONE 0xFFFFFFFFu

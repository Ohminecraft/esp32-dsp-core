#pragma once
#include <stddef.h>
#include <stdint.h>
#include <random>
inline void esp_fill_random(void* d, size_t n) { static std::mt19937 r(std::random_device{}()); for (size_t i = 0; i < n; i++) ((uint8_t*)d)[i] = (uint8_t)r(); }

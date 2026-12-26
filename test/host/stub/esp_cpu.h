#pragma once
#include <stdint.h>
#include <x86intrin.h>
inline uint32_t esp_cpu_get_cycle_count() { return (uint32_t)__rdtsc(); }   // real loads: the core split moves during a test

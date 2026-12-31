#pragma once
#include <stdint.h>
inline uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* b, uint32_t n) { crc = ~crc; while (n--) { crc ^= *b++; for (int k = 0; k < 8; k++) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0); } return ~crc; }

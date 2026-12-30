// One partition "sounds" in memory that behaves like flash: erased = 0xFF, writing only clears bits.
#pragma once
#include <string.h>
#include <map>
#include <vector>
#include "nvs.h"
#define ESP_PARTITION_TYPE_DATA 1
#define ESP_PARTITION_SUBTYPE_DATA_SPIFFS 0x82
#define ESP_PARTITION_MMAP_DATA 0
#define ESP_FAIL (-1)
typedef int esp_partition_type_t;
typedef int esp_partition_subtype_t;
typedef int esp_partition_mmap_memory_t;
typedef uint32_t esp_partition_mmap_handle_t;
struct esp_partition_t { uint32_t address, size; };
struct HostFlash {
    bool there = true, broken = false;
    std::map<uint32_t, size_t> mapped;                      // handle -> place
    uint32_t maps = 0, erased = 0;
    esp_partition_t part = { 0x550000, 0x740000 };
    std::vector<uint8_t> data = std::vector<uint8_t>(0x740000, 0xFF);
};
inline HostFlash g_flash;
inline const esp_partition_t* esp_partition_find_first(esp_partition_type_t, esp_partition_subtype_t, const char* label) { return g_flash.there && !strcmp(label, "sounds") ? &g_flash.part : nullptr; }
inline esp_err_t esp_partition_read(const esp_partition_t*, size_t at, void* out, size_t n) { memcpy(out, &g_flash.data[at], n); return ESP_OK; }
inline esp_err_t esp_partition_erase_range(const esp_partition_t* p, size_t at, size_t n) {
    if (at % 4096 || n % 4096 || at + n > p->size) return ESP_FAIL;
    for (auto& m : g_flash.mapped) if (m.second >= at && m.second < at + n) return ESP_FAIL;       // still read by somebody
    memset(&g_flash.data[at], 0xFF, n); g_flash.erased += (uint32_t)n; return ESP_OK;
}
inline esp_err_t esp_partition_write(const esp_partition_t* p, size_t at, const void* d, size_t n) {
    if (at + n > p->size) return ESP_FAIL;
    for (size_t i = 0; i < n; i++) g_flash.data[at + i] &= ((const uint8_t*)d)[i] & (g_flash.broken ? 0x7F : 0xFF);
    return ESP_OK;
}
inline esp_err_t esp_partition_mmap(const esp_partition_t*, size_t at, size_t, esp_partition_mmap_memory_t, const void** out, esp_partition_mmap_handle_t* h) { *out = &g_flash.data[at]; *h = ++g_flash.maps; g_flash.mapped[*h] = at; return ESP_OK; }
inline void esp_partition_munmap(esp_partition_mmap_handle_t h) { g_flash.mapped.erase(h); }

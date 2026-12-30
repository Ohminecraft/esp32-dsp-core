// The core dump of the chip: there is one if a test sets g_dump.there
#pragma once
#include <stdint.h>
#include <stdio.h>
#define CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH 1
#define CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF 1
typedef int esp_err_t;
#ifndef ESP_OK
#define ESP_OK 0
#endif
typedef struct {
    char exc_task[16]; uint32_t exc_pc;
    struct { uint32_t bt[16]; uint32_t depth; bool corrupted; } exc_bt_info;
    uint8_t app_elf_sha256[10];
    struct { uint32_t exc_cause, exc_vaddr; } ex_info;
} esp_core_dump_summary_t;
struct FakeDump { bool there = false; const char* reason = ""; esp_core_dump_summary_t s{}; };
inline FakeDump g_dump;
inline esp_err_t esp_core_dump_image_check() { return g_dump.there ? ESP_OK : 0x105; }
inline esp_err_t esp_core_dump_image_erase() { g_dump.there = false; return ESP_OK; }
inline esp_err_t esp_core_dump_get_summary(esp_core_dump_summary_t* s) { *s = g_dump.s; return ESP_OK; }
inline esp_err_t esp_core_dump_get_panic_reason(char* b, size_t n) { if (!g_dump.reason[0]) return 0x105; snprintf(b, n, "%s", g_dump.reason); return ESP_OK; }

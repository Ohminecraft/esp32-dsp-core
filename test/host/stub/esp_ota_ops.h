// The two firmware partitions of a device and what its bootloader knows about them. An image is good if it ends with its SHA-256, as a real one does.
#pragma once
#include <vector>
#include "esp_partition.h"
#include "utils/sha256.h"
typedef uint32_t esp_ota_handle_t;
#define OTA_WITH_SEQUENTIAL_WRITES 0xfffffffe
#ifndef CONFIG_IDF_FIRMWARE_CHIP_ID
#define CONFIG_IDF_FIRMWARE_CHIP_ID 9
#endif
enum esp_ota_img_states_t { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID };
struct HostOta {
    esp_partition_t here = { 0x10000, 0x540000 }, other = { 0xCA0000, 0x350000 };
    bool there = true, broken = false, open = false, next = false;      // there: a second one; next: it runs after the restart
    esp_ota_img_states_t state = ESP_OTA_IMG_VALID;
    int aborted = 0, kept = 0;
    std::vector<uint8_t> flash;
};
inline HostOta g_ota;
inline const esp_partition_t* esp_ota_get_running_partition() { return &g_ota.here; }
inline const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) { return g_ota.there ? &g_ota.other : nullptr; }
inline esp_err_t esp_ota_get_state_partition(const esp_partition_t*, esp_ota_img_states_t* s) { *s = g_ota.state; return ESP_OK; }
inline esp_err_t esp_ota_begin(const esp_partition_t*, size_t, esp_ota_handle_t* h) { *h = 7; g_ota.open = true; g_ota.flash.clear(); return ESP_OK; }
inline esp_err_t esp_ota_write(esp_ota_handle_t h, const void* d, size_t n) {
    if (!g_ota.open || h != 7 || g_ota.broken) return ESP_FAIL;
    g_ota.flash.insert(g_ota.flash.end(), (const uint8_t*)d, (const uint8_t*)d + n);
    return ESP_OK;
}
inline esp_err_t esp_ota_end(esp_ota_handle_t) {
    g_ota.open = false;
    const size_t n = g_ota.flash.size();
    uint8_t h[32];
    if (n < 32) return ESP_FAIL;
    Sha256().add(g_ota.flash.data(), n - 32).end(h);
    return memcmp(h, &g_ota.flash[n - 32], 32) ? ESP_FAIL : ESP_OK;
}
inline esp_err_t esp_ota_abort(esp_ota_handle_t) { g_ota.open = false; g_ota.aborted++; return ESP_OK; }
inline esp_err_t esp_ota_set_boot_partition(const esp_partition_t* p) { g_ota.next = p == &g_ota.other; return ESP_OK; }
inline esp_err_t esp_ota_mark_app_valid_cancel_rollback() { g_ota.kept++; g_ota.state = ESP_OTA_IMG_VALID; return ESP_OK; }
inline esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot() { return ESP_OK; }

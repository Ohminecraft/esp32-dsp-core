// NVS in memory: g_nvs[namespace][key]
#pragma once
#include <map>
#include <mutex>
#include <stdio.h>
#include <string>
#include <string.h>
#include <vector>
#include <nvs_flash.h>

typedef std::map<std::string, std::vector<uint8_t>> Space;
static std::map<std::string, Space> g_nvs;
static std::vector<std::string> g_open;                      // handle - 1 = index
static size_t g_nvsFree = 1000000;                           // what still fits: a new blob is written before the old one goes
static std::recursive_mutex g_nvsLock;
static void (*g_nvsReading)() = nullptr;                     // called while a blob is read
#define NVS_ONE_AT_A_TIME std::lock_guard<std::recursive_mutex> one(g_nvsLock)
static bool valid(nvs_handle_t h) { return h > 0 && h <= g_open.size(); }
esp_err_t nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) {
    NVS_ONE_AT_A_TIME;
    if (mode == NVS_READONLY && !g_nvs.count(ns)) return ESP_ERR_NVS_NOT_FOUND;
    g_nvs[ns]; g_open.push_back(ns); *h = (nvs_handle_t)g_open.size(); return ESP_OK;
}
esp_err_t nvs_open_from_partition(const char*, const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) { return nvs_open(ns, mode, h); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) {
    if (g_nvsReading) g_nvsReading();
    NVS_ONE_AT_A_TIME;
    if (!valid(h)) return ESP_ERR_NVS_INVALID_HANDLE;
    Space& s = g_nvs[g_open[h - 1]];
    if (!s.count(key)) return ESP_ERR_NVS_NOT_FOUND;
    const std::vector<uint8_t>& v = s[key];
    if (out && *len < v.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    if (out) memcpy(out, v.data(), v.size());
    *len = v.size(); return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* d, size_t n) {
    NVS_ONE_AT_A_TIME;
    if (!valid(h)) return ESP_ERR_NVS_INVALID_HANDLE;
    if (n > g_nvsFree) return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    g_nvs[g_open[h - 1]][key].assign((const uint8_t*)d, (const uint8_t*)d + n); return ESP_OK;
}
esp_err_t nvs_get_u8(nvs_handle_t h, const char* key, uint8_t* out) { size_t n = 1; return nvs_get_blob(h, key, out, &n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char* key, uint8_t v) { return nvs_set_blob(h, key, &v, 1); }
esp_err_t nvs_get_u16(nvs_handle_t h, const char* key, uint16_t* out) { size_t n = 2; return nvs_get_blob(h, key, out, &n); }
esp_err_t nvs_set_u16(nvs_handle_t h, const char* key, uint16_t v) { return nvs_set_blob(h, key, &v, 2); }
esp_err_t nvs_get_u32(nvs_handle_t h, const char* key, uint32_t* out) { size_t n = 4; return nvs_get_blob(h, key, out, &n); }
esp_err_t nvs_set_u32(nvs_handle_t h, const char* key, uint32_t v) { return nvs_set_blob(h, key, &v, 4); }
esp_err_t nvs_erase_key(nvs_handle_t h, const char* key) { NVS_ONE_AT_A_TIME; return !valid(h) ? ESP_ERR_NVS_INVALID_HANDLE : g_nvs[g_open[h - 1]].erase(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
esp_err_t nvs_flash_init_partition(const char*) { return ESP_OK; }
esp_err_t nvs_flash_erase_partition(const char*) { return ESP_OK; }

// All preset slots as text lines, up to "end"
static void writeSlots(FILE* f) {
    for (auto& ns : g_nvs) if (ns.first.compare(0, 7, "preset_") == 0) for (auto& k : ns.second) {
        fprintf(f, "%s %s ", ns.first.c_str(), k.first.c_str());
        for (uint8_t b : k.second) fprintf(f, "%02x", b);
        fprintf(f, "\n");
    }
    fprintf(f, "end\n");
}
static bool readSlots(FILE* f) {
    static char ns[16], key[16], hex[20000];
    g_nvs.clear();
    while (fscanf(f, "%15s", ns) == 1) {
        if (!strcmp(ns, "end")) return true;
        if (fscanf(f, "%15s %19999s", key, hex) != 2) break;
        std::vector<uint8_t>& v = g_nvs[ns][key];
        unsigned b;
        for (const char* p = hex; sscanf(p, "%2x", &b) == 1; p += 2) v.push_back((uint8_t)b);
    }
    return false;
}

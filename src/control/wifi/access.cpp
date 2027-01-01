/**
 * @file access.cpp
 */
#include "access.h"
#include <string.h>
#include <esp_random.h>
#include <nvs.h>
#include "config.h"
#include "../uart_protocol.h"
#include "../../utils/sha256.h"

#define TAG "WEB"

Access g_access;

static constexpr uint8_t  TRIES    = 5;                 // wrong ones until the wait gets long
static constexpr uint32_t WAIT_MS  = 2000, LONG_MS = 30000;
static const char* const  SPACE = "access", * const ENTRY = "key";

void Access::begin() {
    uint8_t d[SALT + KEY];
    size_t n = sizeof(d);
    nvs_handle_t h;
    if (nvs_open(SPACE, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, ENTRY, d, &n) == ESP_OK && n == sizeof(d)) {
        memcpy(_salt, d, SALT);
        memcpy(_key, d + SALT, KEY);
        _set = true;
    }
    nvs_close(h);
}

bool Access::store(const uint8_t* saltAndKey) {
    nvs_handle_t h;
    if (nvs_open(SPACE, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t e = saltAndKey ? nvs_set_blob(h, ENTRY, saltAndKey, SALT + KEY) : nvs_erase_key(h, ENTRY);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e == ESP_OK;
}

Access::App* Access::find(uint32_t id) {
    for (App& a : _app) if (a.id == id) return &a;
    return nullptr;
}

void Access::joined(uint32_t app) {
    std::lock_guard<std::mutex> lock(_lock);
    App* a = find(0);                                   // a free place
    if (!a) return;                                     // it stays locked if there is a password
    a->id = app;
    a->open = !_set;
    a->tell = false;
    esp_fill_random(a->random, RANDOM);
}

void Access::left(uint32_t app) {
    std::lock_guard<std::mutex> lock(_lock);
    if (App* a = find(app)) *a = App();
}

bool Access::may(uint32_t app) {
    if (!_set) return true;
    std::lock_guard<std::mutex> lock(_lock);
    const App* a = app ? find(app) : nullptr;
    return app == USB || (a && a->open);
}

bool Access::takeLocked(uint32_t app) {
    std::lock_guard<std::mutex> lock(_lock);
    App* a = find(app);
    if (!a || !a->tell) return false;
    a->tell = false;
    return true;
}

size_t Access::knock(uint32_t app, uint8_t cmd, const uint8_t* data, size_t len, uint8_t out[REPORT], uint32_t nowMs) {
    std::lock_guard<std::mutex> lock(_lock);
    App* a = find(app);
    if (!a) return 0;
    uint32_t left = nowMs - _waitFrom < _waitMs ? _waitMs - (nowMs - _waitFrom) : 0;
    if (cmd == CMD_ACCESS && len == 1 + KEY && data[0] == 1 && !left) {
        uint8_t want[Sha256::SIZE], wrong = 0;
        Sha256::hmac(_key, KEY, a->random, RANDOM, want);
        for (size_t i = 0; i < sizeof(want); i++) wrong |= want[i] ^ data[1 + i];
        esp_fill_random(a->random, RANDOM);             // each one counts once
        if (!wrong) {
            a->open = true;
            _wrong = 0;
            _waitMs = 0;
            out[0] = 2;
            return 1;
        }
        if (_wrong < 255) _wrong++;
        _waitFrom = nowMs;
        left = _waitMs = _wrong >= TRIES ? LONG_MS : WAIT_MS;
        LOG_WARN(TAG, "Wrong password (%u in a row)", _wrong);
    }
    out[0] = 1;
    out[1] = (uint8_t)((left + 999) / 1000);
    memcpy(out + 2, _salt, SALT);
    memcpy(out + 2 + SALT, a->random, RANDOM);
    return REPORT;
}

void Access::command(uint32_t from, const uint8_t* data, size_t len, UartProtocol& uart) {
    const uint8_t what = len ? data[0] : 0;
    if (what == 2 || what == 3) {
        const bool on = what == 2, ok = len == (on ? 1 + SALT + KEY : 1) && (on || _set ? store(on ? data + 1 : nullptr) : true);
        if (ok) {
            std::lock_guard<std::mutex> lock(_lock);
            if (on) {
                memcpy(_salt, data + 1, SALT);
                memcpy(_key, data + 1 + SALT, KEY);
            }
            _wrong = 0;
            _waitMs = 0;
            for (App& a : _app) if (a.id) { a.tell = on && a.id != from && (a.open || !_set); a.open = !on || a.id == from; }
            _set = on;
        }
        uart.sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
    }
    report(uart);
}

void Access::report(UartProtocol& uart) const {
    const uint8_t state = _set ? 2 : 0;                 // who hears this is logged in
    uart.sendFrame(CMD_ACCESS_REPORT, MODULE_ID_SYSTEM, &state, 1);
}

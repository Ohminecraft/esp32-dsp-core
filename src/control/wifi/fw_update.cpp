/**
 * @file fw_update.cpp
 */
#include "fw_update.h"
#include <algorithm>
#include <Arduino.h>
#include <string.h>
#include "config.h"
#include "../uart_protocol.h"
#include "../../utils/firmware_info.h"
#include "../../utils/psram.h"

#define TAG "UPDATE"

FwUpdate g_update;

// The Arduino core would accept a new firmware before setup(): service() does it later. Weak there
#ifndef ONLY_SERIAL
extern "C" bool verifyRollbackLater() { return true; }
#endif

static uint32_t u32(const uint8_t* d) { return d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16 | (uint32_t)d[3] << 24; }

void FwUpdate::begin() {
    _part = esp_ota_get_next_update_partition(nullptr);             // none in the partition table of 2.0
    esp_ota_img_states_t s;
    _trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY;
    if (_trial) LOG_INFO(TAG, "New firmware, on trial");
}

void FwUpdate::command(uint32_t from, const uint8_t* data, size_t len, UartProtocol& uart) {
    const uint8_t what = len ? data[0] : 0;
    if (what == 1) {
        std::lock_guard<std::mutex> lock(_lock);
        const uint32_t size = len == 5 ? u32(data + 1) : 0;
        uint8_t e = NONE;
        if (_busy || _trial || !from || !size) e = STOPPED;         // somebody else does it, or the blocks could not come
        else if (!_part) e = NO_ROOM;
        else if (size > _part->size) e = TOO_LARGE;
        else if (!(_buf = (uint8_t*)psramOrInternal(AHEAD * BLOCK))) e = NO_MEMORY;
        if (!_busy) _error = e;
        if (e == NONE) {
            _from = from;
            _size = size;
            _got = _written = 0;
            _heardMs = millis();
            _stop = false;
            _state = RUNNING;
            _busy = true;
        }
        uart.sendAck(MODULE_ID_SYSTEM, e == NONE ? 0 : 1);
    } else if (what == 2) {
        if (takes(from)) _stop = true;
        uart.sendAck(MODULE_ID_SYSTEM, 0);
        return;                                                     // the report comes when it has stopped
    }
    report(uart);
}

void FwUpdate::block(uint32_t from, const uint8_t* data, size_t len) {
    if (len < 5 || !takes(from)) return;
    std::lock_guard<std::mutex> lock(_lock);
    const uint32_t at = u32(data), n = (uint32_t)len - 4;
    if (!_buf || at != _got || n != std::min((uint32_t)BLOCK, _size - at) || _got - _written > (AHEAD - 1) * BLOCK) return;       // the app gives up when nothing is confirmed
    memcpy(_buf + at / BLOCK % AHEAD * BLOCK, data + 4, n);
    _heardMs = millis();
    _got = at + n;
}

uint8_t FwUpdate::check(const uint8_t* head, size_t len) const {
    FirmwareInfo is;
    if (len < 0x120 + sizeof(is) || head[0] != 0xE9) return NOT_FIRMWARE;
    memcpy(&is, head + 0x120, sizeof(is));
    if (memcmp(is.magic, FirmwareInfo::own.magic, sizeof(is.magic))) return NOT_FIRMWARE;
    if ((head[12] | head[13] << 8) != CONFIG_IDF_FIRMWARE_CHIP_ID) return OTHER_CHIP;
    return is.dataFormat == FirmwareInfo::own.dataFormat ? NONE : OTHER_FORMAT;
}

void FwUpdate::finish(uint8_t error, UartProtocol& uart) {
    if (_open) esp_ota_abort(_ota);
    _open = false;
    {
        std::lock_guard<std::mutex> lock(_lock);
        PSRAM_FREE(_buf);
        _buf = nullptr;
        _error = error;
        _state = error == NONE ? DONE : IDLE;
        if (error != NONE) _busy = false;                           // else silent until the restart
    }
    if (error == NONE) LOG_INFO(TAG, "Firmware stored, %lu bytes", (unsigned long)_size);
    else               LOG_WARN(TAG, "Not installed (%u), %lu of %lu bytes", error, (unsigned long)_written.load(), (unsigned long)_size);
    report(uart);
}

FwUpdate::Action FwUpdate::service(bool silent, bool wifiGood, uint32_t nowMs, UartProtocol& uart) {
    if (_trial && !_busy) {
        if (_passing) {
            if (!silent) return NOTHING;
            const esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
            _trial = _passing = false;
            LOG_INFO(TAG, "New firmware kept (%d)", (int)e);
            report(uart);
        } else if (wifiGood) _passing = nowMs >= GOOD_MS;
        else if (nowMs >= TRIAL_MS) return GO_BACK;
        return NOTHING;
    }
    if (_state != RUNNING) return NOTHING;
    if (_stop || nowMs - _heardMs >= GONE_MS) { finish(STOPPED, uart); return NOTHING; }
    if (!silent) return NOTHING;
    const uint32_t at = _written, n = _got - at < BLOCK ? _got - at : BLOCK;
    if (!n) return NOTHING;
    const uint8_t* block = _buf + at / BLOCK % AHEAD * BLOCK;
    if (!at) {
        if (const uint8_t e = check(block, n)) { finish(e, uart); return NOTHING; }
        if (esp_ota_begin(_part, OTA_WITH_SEQUENTIAL_WRITES, &_ota) != ESP_OK) { finish(BAD_FLASH, uart); return NOTHING; }
        _open = true;
    }
    if (esp_ota_write(_ota, block, n) != ESP_OK) { finish(BAD_FLASH, uart); return NOTHING; }
    _heardMs = nowMs;
    _written = at + n;
    if (_written < _size) { report(uart); return NOTHING; }
    _open = false;                                                  // also when this fails
    if (esp_ota_end(_ota) != ESP_OK) { finish(DAMAGED, uart); return NOTHING; }
    if (esp_ota_set_boot_partition(_part) != ESP_OK) { finish(BAD_FLASH, uart); return NOTHING; }
    finish(NONE, uart);
    return RESTART;
}

void FwUpdate::report(UartProtocol& uart) const {
    uint8_t p[12] = { _state, _error, (uint8_t)AHEAD, 0 };
    const uint32_t v[2] = { _written, _part ? _part->size : 0 };
    for (int i = 0; i < 8; i++) p[4 + i] = (uint8_t)(v[i / 4] >> (8 * (i % 4)));
    uart.sendFrame(CMD_UPDATE_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
}

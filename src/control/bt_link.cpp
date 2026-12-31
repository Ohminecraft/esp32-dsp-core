/** @file bt_link.cpp — see bt_link.h */
#include "bt_link.h"

#include <Arduino.h>
#include <nvs.h>
#include <string.h>

#include "config.h"
#include "sys_cmd.h"
#include "uart_protocol.h"

#ifndef AT_CMD_BT_DEVICE
#define AT_CMD_BT_DEVICE    "AT+GRBN"
#endif
#ifndef AT_ANSWER_BT_DEVICE
#define AT_ANSWER_BT_DEVICE "+REMOTE_NAME"
#endif

BtLink g_btLink;

namespace {
constexpr uint32_t ASK_MS     = 1000;           // from one question to the next
constexpr uint32_t CONFIRM_MS = 200;            // the device seems to be gone: ask again
constexpr uint32_t HURRY_MS   = 300;            // music without a device: one has just connected
constexpr uint32_t HOLD_MS    = 3000;           // ... but it does not wait longer than this for the answer
constexpr uint32_t QUIET_MS   = 150;            // the module says no more: the answer is complete
constexpr uint32_t WAIT_MS    = 1000;           // longest time for an answer
constexpr uint8_t  GONE       = 2;              // answers without a device in a row

constexpr uint16_t MAGIC = 0x4254;
struct Blob { uint16_t magic; char query[BtLink::MAX_TEXT + 1], connected[BtLink::MAX_TEXT + 1]; };      // empty = the text above

const char* orElse(const char* own, const char* factory) { return own[0] ? own : factory; }
}

void BtLink::begin(bool switchedOn) {
    Blob b = {};
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(b);
        if (nvs_get_blob(h, "btlink", &b, &len) != ESP_OK || len != sizeof(b) || b.magic != MAGIC) memset(&b, 0, sizeof(b));
        nvs_close(h);
    }
    std::lock_guard<std::mutex> lock(_lock);
    memcpy(_query, b.query, MAX_TEXT);
    memcpy(_connected, b.connected, MAX_TEXT);
    _state  = switchedOn ? NONE : UNKNOWN;
    _shown  = NOT_ASKED;
    _misses = 0;
    _event  = 0;
    _letIn  = false;
    _noMusicMs = millis();
}

bool BtLink::setText(uint8_t key, const uint8_t* text, size_t n) {
    if ((key != SYS_TEXT_BT_QUERY && key != SYS_TEXT_BT_CONNECTED) || n < 1 || n > MAX_TEXT) return false;
    for (size_t i = 0; i < n; i++) if (text[i] < 0x20 || text[i] == 0x7F) return false;
    Blob b = {};
    {
        std::lock_guard<std::mutex> lock(_lock);
        char* to = key == SYS_TEXT_BT_QUERY ? _query : _connected;
        memset(to, 0, MAX_TEXT + 1);
        memcpy(to, text, n);
        _state  = UNKNOWN;                      // what the new question finds is not news
        _misses = 0;
        b.magic = MAGIC;
        memcpy(b.query, _query, sizeof(b.query));
        memcpy(b.connected, _connected, sizeof(b.connected));
    }
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) == ESP_OK) { nvs_set_blob(h, "btlink", &b, sizeof(b)); nvs_commit(h); nvs_close(h); }
    return true;
}

void BtLink::defaults() {
    {
        std::lock_guard<std::mutex> lock(_lock);
        _query[0] = _connected[0] = 0;
        _state  = UNKNOWN;
        _misses = 0;
    }
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) == ESP_OK) { nvs_erase_key(h, "btlink"); nvs_commit(h); nvs_close(h); }
}

void BtLink::report(UartProtocol& uart) {
    char texts[2][MAX_TEXT + 1];
    float shown;
    {
        std::lock_guard<std::mutex> lock(_lock);
        strcpy(texts[0], orElse(_query, AT_CMD_BT_DEVICE));
        strcpy(texts[1], orElse(_connected, AT_ANSWER_BT_DEVICE));
        shown = (float)_shown;
    }
    for (uint8_t i = 0; i < 2; i++) {
        uint8_t p[1 + MAX_TEXT] = { (uint8_t)(SYS_TEXT_BT_QUERY + i) };
        const size_t n = strlen(texts[i]);
        memcpy(p + 1, texts[i], n);
        uart.sendFrame(CMD_SYS_TEXT_REPORT, MODULE_ID_SYSTEM, p, (uint16_t)(1 + n));
    }
    uint8_t p[5] = { SYS_KEY_BT_DEVICE };
    memcpy(p + 1, &shown, 4);
    uart.sendFrame(CMD_SYS_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
}

bool BtLink::due(bool wanted, bool quiet) {
    std::lock_guard<std::mutex> lock(_lock);
    if (_asking) return false;
    if (!wanted) { _state = UNKNOWN; _shown = NOT_ASKED; _misses = 0; return false; }
    const bool confirm = _state == CONNECTED && _misses;
    if (_state == CONNECTED && !quiet && !confirm) return false;
    return confirm ? millis() - _doneMs >= CONFIRM_MS : millis() - _askedMs >= (_state == NONE && !quiet && !_letIn ? HURRY_MS : ASK_MS);
}

void BtLink::copyQuery(char out[MAX_TEXT + 1]) {
    std::lock_guard<std::mutex> lock(_lock);
    strcpy(out, orElse(_query, AT_CMD_BT_DEVICE));
}

void BtLink::asked() {
    std::lock_guard<std::mutex> lock(_lock);
    _asking = true;
    _any = _found = false;
    _len = 0;
    _askedMs = _heardMs = millis();
}

/** One line of the answer. */
void BtLink::line() {
    _line[_len] = 0;
    if (_len && strcmp(_line, orElse(_query, AT_CMD_BT_DEVICE)) != 0) {        // some modules repeat the command
        _any = true;
        if (strstr(_line, orElse(_connected, AT_ANSWER_BT_DEVICE))) _found = true;
    }
    _len = 0;
}

void BtLink::received(const uint8_t* d, size_t n) {
    std::lock_guard<std::mutex> lock(_lock);
    if (n) _heardMs = millis();
    for (; n; n--, d++) {
        if (*d == '\r' || *d == '\n') line();
        else if (*d && _len < sizeof(_line) - 1) _line[_len++] = (char)*d;     // the end of a long line does not matter
    }
}

bool BtLink::answered() {
    std::lock_guard<std::mutex> lock(_lock);
    if (!_asking) return false;
    const uint32_t now = millis();
    const bool late = now - _askedMs >= WAIT_MS;
    if (!late && (now - _heardMs < QUIET_MS || (!_any && !_len))) return false;
    line();                                     // one without an end
    if (!_any && !late) return false;           // only the command so far
    _asking = false;
    _doneMs = now;
    if (!_any) { _shown = NO_ANSWER; return true; }
    if (_found) {
        if (_state == NONE) _event = 1;
        _state  = CONNECTED;
        _shown  = DEVICE;
        _misses = 0;
    } else if (_state != CONNECTED || ++_misses >= GONE) {
        if (_state == CONNECTED) _event = -1;
        _state  = NONE;
        _shown  = NO_DEVICE;
        _misses = 0;
    }
    return true;
}

bool BtLink::holdsMusic(bool music) {
    std::lock_guard<std::mutex> lock(_lock);
    const uint32_t now = millis();
    if (_state != NONE) _letIn = false;
    if (_state != NONE || !music) _noMusicMs = now;
    if (_state != NONE) return false;
    if (music && (_shown == NO_ANSWER || now - _noMusicMs >= HOLD_MS)) _letIn = true;
    return !_letIn && _shown != NO_ANSWER;
}

bool BtLink::waiting() {
    std::lock_guard<std::mutex> lock(_lock);
    return _shown == NO_DEVICE;
}

int BtLink::takeEvent() {
    std::lock_guard<std::mutex> lock(_lock);
    const int e = _event;
    _event = 0;
    return e;
}

/**
 * @file access.h
 * @brief Password for the apps that come over WiFi: until it has logged in, an app hears nothing and every command of it is refused.
 *        USB needs none: who has the cable has the device, and it is the way back when the password is forgotten.
 *
 * The password never leaves the app. It makes a key out of it (js/access.js: PBKDF2, HMAC-SHA256, with the salt), and the device stores salt and
 * key. To log in, the app proves that it has the key: HMAC-SHA256 of 16 random bytes that the device gives each time. An app keeps the key,
 * that is how it is remembered; a new password has another salt, so all of them have to ask again. There is no TLS on the device: who can
 * record the network while a password is being set can use what was recorded.
 *
 *  app -> device  CMD_ACCESS         [0] ask | [1][proof 32] | [2][salt 8][key 32] set | [3] no password
 *  device -> app  CMD_ACCESS_REPORT  [0] there is no password | [1][wait s u8][salt 8][random 16] log in first | [2] logged in
 *                                    also in every GET_ALL_STATE dump. [1] goes to that app alone, as the answer to whatever it sends
 */
#pragma once
#include <mutex>
#include <stddef.h>
#include <stdint.h>

class UartProtocol;

#define CMD_ACCESS         0x75
#define CMD_ACCESS_REPORT  0x76

class Access {
public:
    static constexpr size_t SALT = 8, KEY = 32, RANDOM = 16, REPORT = 2 + SALT + RANDOM;
    static constexpr uint32_t USB = 0;                  // in place of the number of a WebSocket client, which starts with 1

    void begin();                                       // from the flash
    bool isSet() const { return _set; }

    // ── An app at the WebSocket, by its number ──
    void joined(uint32_t app);
    void left(uint32_t app);
    bool may(uint32_t app);                             // any task. It is logged in, or there is no password
    /** An app that may not has sent something: the report for it, its length. It may be logged in afterwards. */
    size_t knock(uint32_t app, uint8_t cmd, const uint8_t* data, size_t len, uint8_t out[REPORT], uint32_t nowMs);
    /** Another app or the CLI has set a password: true once for each app that has to log in now. */
    bool takeLocked(uint32_t app);

    /** CMD_ACCESS of somebody who may. */
    void command(uint32_t from, const uint8_t* data, size_t len, UartProtocol& uart);
    void report(UartProtocol& uart) const;

private:
    struct App { uint32_t id = 0; bool open = false, tell = false; uint8_t random[RANDOM]; };
    static constexpr size_t APPS = 12;                  // the server lets 8 stay

    App        _app[APPS];
    std::mutex _lock;
    volatile bool _set = false;
    uint8_t    _salt[SALT] = {}, _key[KEY] = {};
    uint8_t    _wrong = 0;                              // in a row, whoever it was
    uint32_t   _waitFrom = 0, _waitMs = 0;

    App* find(uint32_t id);
    bool store(const uint8_t* saltAndKey);              // nullptr: no password
};

extern Access g_access;

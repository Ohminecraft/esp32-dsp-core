/**
 * @file fw_update.h
 * @brief Installs a firmware that an app sends over WiFi, a phone too. It goes into the partition that is not running, so until the last byte
 *        is there and checked nothing changes, and a firmware that does not start well gives way to the one before it.
 *
 *  app -> device  CMD_UPDATE         [0] ask | [1][bytes u32] begin | [2] stop                              ACK 0 = accepted
 *  app -> device  CMD_UPDATE_DATA    [offset u32][4096 bytes, the last time fewer]                          WebSocket only, one message
 *  device -> app  CMD_UPDATE_REPORT  [state][error][blocks that may be on their way][0][bytes written u32][room u32]
 *                                    after each block, and in every GET_ALL_STATE dump. Room 0: the partition table is an older one
 *
 * Erasing and writing stop both cores again and again, so the output is silent meanwhile, as for SoundPlayer: writing(). Only the control task
 * touches the flash. After the restart the firmware is on trial: the bootloader goes back to the old one if it crashes, and service() does so if
 * WiFi does not run, since there may be no other way to this device.
 */
#pragma once
#include <atomic>
#include <mutex>
#include <stddef.h>
#include <stdint.h>
#include <esp_ota_ops.h>

class UartProtocol;

#define CMD_UPDATE         0x77
#define CMD_UPDATE_REPORT  0x78
#define CMD_UPDATE_DATA    0x79

class FwUpdate {
public:
    enum State  : uint8_t { IDLE, RUNNING, DONE };                  // DONE: it restarts now
    enum Error  : uint8_t { NONE, NO_ROOM, TOO_LARGE, NOT_FIRMWARE, OTHER_CHIP, OTHER_FORMAT, NO_MEMORY, BAD_FLASH, DAMAGED, STOPPED };
    enum Action : uint8_t { NOTHING, RESTART, GO_BACK };            // what the caller does, with the output muted

    static constexpr size_t   BLOCK   = 4096;
    static constexpr uint32_t GONE_MS = 15000;                      // without a block for so long: the app is gone
    static constexpr uint32_t GOOD_MS = 15000, TRIAL_MS = 120000;   // after the start: when it may pass, when it has failed

    void begin();                                                   // control task, before anything else here
    bool writing() const { return _busy || _passing; }              // the output has to be silent
    bool takes(uint32_t app) const { return _busy && app == _from; }

    void command(uint32_t from, const uint8_t* data, size_t len, UartProtocol& uart);
    void block(uint32_t from, const uint8_t* data, size_t len);     // payload of CMD_UPDATE_DATA
    void left(uint32_t app) { if (takes(app)) _stop = true; }
    void report(UartProtocol& uart) const;

    /** Control task, always. silent: the output is. wifiGood: WiFi runs, or is not wanted */
    Action service(bool silent, bool wifiGood, uint32_t nowMs, UartProtocol& uart);

private:
#ifdef CONFIG_SPIRAM
    static constexpr uint32_t AHEAD = 8;
#else
    static constexpr uint32_t AHEAD = 2;
#endif
    const esp_partition_t* _part = nullptr;
    esp_ota_handle_t _ota = 0;
    bool             _open = false;                                 // _ota is
    std::atomic<bool> _busy{false}, _stop{false};
    bool             _trial = false, _passing = false;
    volatile uint8_t _state = IDLE, _error = NONE;
    uint32_t         _from = 0, _size = 0;
    std::atomic<uint32_t> _got{0}, _written{0}, _heardMs{0};        // bytes; _got - _written wait in _buf
    uint8_t*         _buf = nullptr;                                // AHEAD blocks, a ring
    std::mutex       _lock;                                         // _buf comes and goes

    uint8_t check(const uint8_t* head, size_t len) const;
    void    finish(uint8_t error, UartProtocol& uart);
};

extern FwUpdate g_update;

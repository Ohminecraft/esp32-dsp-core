/**
 * @file wifi_switch.h
 * @brief Starts WiFi only if enough internal RAM stays for the audio, and switches it off again if not.
 *
 * The WiFi driver, lwIP and the web server take 50 to 60 KB of internal RAM (an estimate, the log says what it really was). Started first,
 * as up to December 2026, they left nothing for the blocks of the preset, the I2S buffers and the tasks: no sound, no serial port. So WiFi
 * comes last, on the control task, and has to do with what is left. No Arduino code in here: test/host/test_system.cpp.
 */
#ifndef WIFI_SWITCH_H
#define WIFI_SWITCH_H

#include <stddef.h>

struct WifiSwitch {
    static constexpr size_t BEFORE_DRIVER = 48 * 1024;      // bytes free, or the driver is not started
    static constexpr size_t BEFORE_SERVER = 24 * 1024;      // left behind the driver, or it is stopped again: the server and mDNS take about half

    /** `parts`: size_t freeBytes(), bool driver(), void server(), void off(). false: WiFi is off. */
    template <class Parts> static bool start(Parts& parts) {
        if (parts.freeBytes() < BEFORE_DRIVER) return false;
        if (parts.driver() && parts.freeBytes() >= BEFORE_SERVER) { parts.server(); return true; }
        parts.off();
        return false;
    }
};

#endif

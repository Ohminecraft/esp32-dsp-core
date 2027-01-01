/**
 * @file firmware_info.h
 * @brief What this firmware is: version, build, variant. The app offers updates by it, and decides what an update would lose.
 *
 *  app -> device  CMD_FIRMWARE_GET      no payload
 *  device -> app  CMD_FIRMWARE_REPORT   [data format u16][build u32][version][0][variant]       also in every GET_ALL_STATE dump
 *
 * The record itself lies behind the description that ESP-IDF puts at the start of every firmware: at 0x120 of firmware.bin, 0x10120 of
 * the flash. So the app can also read it from a file, and with the bootloader from a device whose firmware does not run.
 */
#pragma once
#include <stdint.h>

class UartProtocol;

#define CMD_FIRMWARE_GET     0x6C
#define CMD_FIRMWARE_REPORT  0x6D

struct FirmwareInfo {
    /**
     * Raise it only when presets or settings stored by older firmware cannot be used any more (a conversion when they are loaded is always
     * better). The app then lets nobody go from one number to the other without erasing the flash, and offers to save both before.
     */
    static constexpr uint16_t DATA_FORMAT = 1;

    /** setup() takes the hold off the pins in quiet_pins.h. For firmware without it the app does that after installing, or it would stay silent. */
    static constexpr uint32_t FREES_PINS = 1;
    /** It takes the next firmware over WiFi (fw_update.h). The app sends no other one that way: there would be no way back without USB. */
    static constexpr uint32_t OVER_WIFI = 2;

    char     magic[8];          // "DSPCORE"
    uint16_t size;              // of this record: append only
    uint16_t dataFormat;
    uint32_t build;             // number of the run of GitHub Actions, 0 = built elsewhere
    char     version[16];       // FIRMWARE_VERSION
    char     variant[32];       // environment of platformio.ini
    uint32_t can;               // FREES_PINS, OVER_WIFI

    static const FirmwareInfo own;
    static void report(UartProtocol& uart);
};
static_assert(sizeof(FirmwareInfo) == 68, "the app reads it from the flash");

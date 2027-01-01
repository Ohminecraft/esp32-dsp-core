/**
 * @file firmware_info.cpp
 */
#include "firmware_info.h"
#include <string.h>
#include "../control/uart_protocol.h"
#include "config.h"

// Both from scripts/firmware_info.py
#ifndef FIRMWARE_BUILD
#define FIRMWARE_BUILD 0
#endif
#ifndef FIRMWARE_VARIANT
#define FIRMWARE_VARIANT "unknown"
#endif
static_assert(sizeof(FIRMWARE_VERSION) <= sizeof(FirmwareInfo::version) && sizeof(FIRMWARE_VARIANT) <= sizeof(FirmwareInfo::variant), "too long");

#ifdef ONLY_SERIAL
#define CAN FREES_PINS
#else
#define CAN FREES_PINS | OVER_WIFI
#endif

#ifdef ESP_PLATFORM
#define AT_THE_START __attribute__((section(".rodata_custom_desc"), used))
#else
#define AT_THE_START
#endif

const FirmwareInfo FirmwareInfo::own AT_THE_START = { "DSPCORE", sizeof(FirmwareInfo), DATA_FORMAT, FIRMWARE_BUILD, FIRMWARE_VERSION, FIRMWARE_VARIANT, CAN };

void FirmwareInfo::report(UartProtocol& uart) {
    uint8_t p[6 + sizeof(own.version) + sizeof(own.variant)] = {
        (uint8_t)own.dataFormat, (uint8_t)(own.dataFormat >> 8),
        (uint8_t)own.build, (uint8_t)(own.build >> 8), (uint8_t)(own.build >> 16), (uint8_t)(own.build >> 24) };
    size_t n = 6;
    memcpy(p + n, own.version, strlen(own.version) + 1);
    n += strlen(own.version) + 1;
    memcpy(p + n, own.variant, strlen(own.variant));
    n += strlen(own.variant);
    uart.sendFrame(CMD_FIRMWARE_REPORT, MODULE_ID_SYSTEM, p, (uint16_t)n);
}

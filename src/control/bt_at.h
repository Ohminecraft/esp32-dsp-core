/**
 * bt_at.h — Serial passthrough to the Bluetooth module's AT-command UART (Serial2).
 *
 * Compiled only when USING_AT_COMMAND_FOR_BT is defined. The control app gets a "BT Passthrough"
 * tab with a command box and a log; this class is the bridge:
 *
 *   app -> device : CMD_BT_AT_SEND  (module SYSTEM)  payload = raw bytes (1..UART_MAX_DATA_LEN),
 *                                                    written to Serial2 unchanged. The app appends
 *                                                    the line terminator it was told to use.
 *                                                    Empty payload = "report capability".
 *   device -> app : CMD_BT_AT_RX    (module SYSTEM)  payload = [direction][bytes...]
 *                                                    direction 0 = bytes received from the BT module
 *   device -> app : CMD_REPORT_BT_AT(module SYSTEM)  payload = [1][baud u32 LE]  passthrough present
 *                                                             [0]                 passthrough absent
 *                   sent inside every GET_ALL_STATE dump, so the app only shows the tab on firmware
 *                   built with USING_AT_COMMAND_FOR_BT.
 *
 * Everything runs on the control task (Core 0). Nothing here touches the audio path.
 * The pin / baud macros (AT_CMD_BAUD, AT_RX_PIN, AT_TX_PIN) come from the project's config.
 */
#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <stddef.h>
#include "config.h"
#include "pin_config.h"
#include "uart_protocol.h"

#ifndef CMD_BT_AT_SEND
#define CMD_BT_AT_SEND    0x50
#endif
#ifndef CMD_BT_AT_RX
#define CMD_BT_AT_RX      0x51
#endif
#ifndef CMD_REPORT_BT_AT
#define CMD_REPORT_BT_AT  0x52
#endif

#ifdef USING_AT_COMMAND_FOR_BT

class BtAt {
public:
    /** Open Serial2 (idempotent: the display and main may both call it). */
    static void begin();

    /** Write raw bytes to the BT module. Returns the number of bytes written. */
    static size_t write(const uint8_t* data, size_t len);

    /** Forward whatever the BT module sent to the app (bounded work per call). Control task only. */
    static void poll(UartProtocol& uart);

    /** Tell the app the passthrough exists (and at which baud rate). */
    static void reportCapability(UartProtocol& uart);
};

#endif  // USING_AT_COMMAND_FOR_BT

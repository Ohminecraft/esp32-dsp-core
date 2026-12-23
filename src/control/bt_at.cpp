/**
 * bt_at.cpp — see bt_at.h
 */
#include "bt_at.h"

#ifdef USING_AT_COMMAND_FOR_BT

#include "../utils/debug_log.h"

#ifndef AT_CMD_BAUD
#define AT_CMD_BAUD 115200
#endif

static const char* TAG = "BTAT";
static bool s_started = false;

// One RX frame carries 1 direction byte + up to (UART_MAX_DATA_LEN - 1) payload bytes
static const size_t   RX_CHUNK          = UART_MAX_DATA_LEN - 1;
// Bound the work done per control-loop iteration so a chatty module cannot starve the control task
static const uint8_t  MAX_FRAMES_PER_POLL = 4;

void BtAt::begin() {
    if (s_started) return;
    Serial2.setRxBufferSize(1024);   // must be set before begin()
    Serial2.begin(AT_CMD_BAUD, SERIAL_8N1, AT_RX_PIN, AT_TX_PIN);
    s_started = true;
    LOG_INFO(TAG, "AT passthrough UART ready (%d baud)", (int)AT_CMD_BAUD);
}

size_t BtAt::write(const uint8_t* data, size_t len) {
    if (!data || len == 0) return 0;
    begin();
    return Serial2.write(data, len);
}

void BtAt::poll(UartProtocol& uart) {
    if (!s_started) return;
    uint8_t frame[1 + RX_CHUNK];
    frame[0] = 0;   // direction: received from the BT module
    for (uint8_t i = 0; i < MAX_FRAMES_PER_POLL; i++) {
        int avail = Serial2.available();
        if (avail <= 0) break;
        size_t n = (size_t)avail < RX_CHUNK ? (size_t)avail : RX_CHUNK;
        n = Serial2.readBytes(frame + 1, n);      // data is already buffered: returns immediately
        if (n == 0) break;
        uart.sendFrame(CMD_BT_AT_RX, MODULE_ID_SYSTEM, frame, (uint16_t)(n + 1));
    }
}

void BtAt::reportCapability(UartProtocol& uart) {
    const uint32_t baud = (uint32_t)AT_CMD_BAUD;
    uint8_t p[5] = { 1, (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24) };
    uart.sendFrame(CMD_REPORT_BT_AT, MODULE_ID_SYSTEM, p, sizeof(p));
}

#endif  // USING_AT_COMMAND_FOR_BT

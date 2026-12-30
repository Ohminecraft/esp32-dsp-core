/**
 * @file uart_protocol.cpp
 * @brief UART protocol implementation
 */

#include "uart_protocol.h"
#include <ESPAsyncWebServer.h>
#include "pin_config.h"
#if defined(USE_BUILTIN_SERIAL) && ARDUINO_USB_MODE && __has_include(<hal/usb_serial_jtag_ll.h>)    // the USB port of the ESP32-S3
#include <hal/usb_serial_jtag_ll.h>
#define UART_IS_USB
#endif

void UartProtocol::init(uint32_t baud) {
    //Serial2.begin(baud, SERIAL_8N1, UART_CONTROL_RX_PIN, UART_CONTROL_TX_PIN);
    #ifndef USE_BUILTIN_SERIAL
    UART.setPins(UART_CONTROL_RX_PIN, UART_CONTROL_TX_PIN);
    #endif

    UART.setRxBufferSize(4096);   // before begin(). The USB port drops what does not fit (256 by default); the app sends up to 2.3 KB of a sound ahead
    UART.begin(115200);
    #ifdef UART_IS_USB
    // The port goes on through a restart or a crash. What the computer sent meanwhile waits in it, begin() has cleared the interrupt for it
    // (Arduino core 4.0.0, arduino-esp32 issue 13137), and the port refuses everything else until it is read.
    uint8_t old[64];
    usb_serial_jtag_ll_read_rxfifo(old, sizeof(old));
    #endif
    if (!_txMux) _txMux = xSemaphoreCreateRecursiveMutex();
    resetParser();
}

static uint32_t timeCheckSerialConnected = millis();

bool UartProtocol::poll() {
    if (millis() - timeCheckSerialConnected > 3000) { // Is possible because app always send packet every 1-2 second, if not, it means UART is not connected to a host
        timeCheckSerialConnected = millis();
        appConnected = false;
    }
    while (UART.available()) {
        uint8_t byte = UART.read();
        switch (_state) {
            case WAIT_SYNC1:
                if (byte == UART_SYNC_BYTE_1) _state = WAIT_SYNC2;
                break;

            case WAIT_SYNC2:
                if (byte == UART_SYNC_BYTE_2) {
                    _state = WAIT_CMD;
                    _calcCrc = 0;
                } else {
                    resetParser();
                }
                break;

            case WAIT_CMD:
                _cmd.cmd = byte;
                _calcCrc ^= byte;
                _state = WAIT_MODULE;
                break;

            case WAIT_MODULE:
                _cmd.moduleId = byte;
                _calcCrc ^= byte;
                _state = WAIT_LEN_LOW;
                break;

            case WAIT_LEN_LOW:
                _cmd.dataLen = byte;
                _calcCrc ^= byte;
                _state = WAIT_LEN_HIGH;
                break;

            case WAIT_LEN_HIGH:
                _cmd.dataLen |= ((uint16_t)byte << 8);
                _calcCrc ^= byte;
                if (_cmd.dataLen > UART_MAX_DATA_LEN) {
                    resetParser();  // Invalid length
                } else if (_cmd.dataLen == 0) {
                    _state = WAIT_CRC;

                } else {
                    _dataIndex = 0;
                    _state = WAIT_DATA;

                }
                break;

            case WAIT_DATA:
                _cmd.data[_dataIndex++] = byte;
                _calcCrc ^= byte;
                if (_dataIndex >= _cmd.dataLen) {
                    _state = WAIT_CRC;
                }
                break;

            case WAIT_CRC:
                if (byte == _calcCrc) {
                    _cmd.valid = true;
                    resetParser();
                    appConnected = true;  // Mark UART as connected to a host
                    timeCheckSerialConnected = millis();
                    return true;  // Valid command received
                } else {
                    _cmd.valid = false;
                    resetParser();  // CRC mismatch
                }
                break;
        }
    }

    return false;
}

void UartProtocol::resetParser() {
    _state = WAIT_SYNC1;
    _dataIndex = 0;
    _calcCrc = 0;
}

uint8_t UartProtocol::calcCRC8(const uint8_t* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
    }
    return crc;
}

void UartProtocol::sendFrame(uint8_t cmd, uint8_t moduleId, const uint8_t* data, uint16_t dataLen) {
    uint8_t header[6];
    header[0] = UART_SYNC_BYTE_1;
    header[1] = UART_SYNC_BYTE_2;
    header[2] = cmd;
    header[3] = moduleId;
    header[4] = dataLen & 0xFF;
    header[5] = (dataLen >> 8) & 0xFF;

    if (_txMux) xSemaphoreTakeRecursive(_txMux, portMAX_DELAY);   // one frame at a time on the wire and in the batch
    UART.write(header, 6);

    uint8_t crc = cmd ^ moduleId ^ header[4] ^ header[5];

    if (data && dataLen > 0) {
        UART.write(data, dataLen);
        for (uint16_t i = 0; i < dataLen; i++) {
            crc ^= data[i];
        }
    }

    UART.write(crc);

    // ── Dual output: broadcast to WebSocket clients ────────────────────────
    #ifndef ONLY_SERIAL
    if (_ws && _ws->count() > 0) {
        size_t totalLen = 7 + dataLen; 
        
        if (_isBatching) {
            // If new frame won't fit, flush the current batch first
            if (_batchSize + totalLen > BATCH_CAPACITY) {
                _ws->binaryAll(_batchBuf, _batchSize);
                _batchSize = 0;
            }
            
            // Append to batch buffer
            memcpy(_batchBuf + _batchSize, header, 6);
            if (data && dataLen > 0) memcpy(_batchBuf + _batchSize + 6, data, dataLen);
            _batchBuf[_batchSize + 6 + dataLen] = crc;
            _batchSize += totalLen;
        } else {
            // Send single frame safely without alloca
            uint8_t frameBuf[128]; // Max frame is 7+64 = 71
            if (totalLen <= sizeof(frameBuf)) {
                memcpy(frameBuf, header, 6);
                if (data && dataLen > 0) memcpy(frameBuf + 6, data, dataLen);
                frameBuf[6 + dataLen] = crc;
                _ws->binaryAll(frameBuf, totalLen);
            }
        }
    }
    #endif
    if (_txMux) xSemaphoreGiveRecursive(_txMux);
}

bool UartProtocol::txReady() const {
    #ifndef ONLY_SERIAL
    if (_ws && _ws->count() > 0) return _ws->availableForWriteAll();
    #endif
    return true;
}

void UartProtocol::startBatch() {
    if (_txMux) xSemaphoreTakeRecursive(_txMux, portMAX_DELAY);   // held until endBatch(): other tasks wait, frames are not mixed
    _isBatching = true;
    _batchSize = 0;
}

void UartProtocol::endBatch() {
    if (_isBatching && _ws && _ws->count() > 0 && _batchSize > 0) {
        _ws->binaryAll(_batchBuf, _batchSize);
    }
    _isBatching = false;
    _batchSize = 0;
    if (_txMux) xSemaphoreGiveRecursive(_txMux);
}

void UartProtocol::sendAck(uint8_t moduleId, uint8_t status, const uint8_t* data, uint16_t dataLen) {
    uint8_t buf[UART_MAX_DATA_LEN + 1];
    buf[0] = status;
    if (data && dataLen > 0) {
        memcpy(buf + 1, data, dataLen);
    }
    sendFrame(CMD_ACK_RESPONSE, moduleId, buf, dataLen + 1);
}

void UartProtocol::sendError(uint8_t errorCode) {
    sendFrame(CMD_ERROR, 0x00, &errorCode, 1);
}

/**
 * @file uart_protocol.h
 * @brief UART command parser for real-time DSP parameter control
 *
 * Frame format: | SYNC(2B) | CMD(1B) | MODULE(1B) | LEN(2B LE) | DATA(NB) |
 * CRC8(1B) | Uses Serial2 (GPIO16 RX, GPIO17 TX)
 */

#ifndef UART_PROTOCOL_H
#define UART_PROTOCOL_H

#include "config.h"
#include "utils/debug_log.h"
#include <Arduino.h>

// Forward declaration — avoids pulling in full ESPAsyncWebServer in this header
class AsyncWebSocket;
class AsyncWebSocketClient;

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#ifndef ONLY_SERIAL
#include "wifi/ws_outbox.h"
#endif

#ifdef USE_BUILTIN_SERIAL
#define UART Serial
#else
#define UART Serial0
#endif

// Maximum data payload
#define UART_MAX_DATA_LEN 64

// CMD_SET_PARAM: the same for every type of block that has filters. Value: FilterForm
#define PARAM_FILTER_FORM 0x40
// The first hidden parameter of a block (dsp_blocks.h), then the others in the order of BlockParams. Only the CLI of the app has them
#define PARAM_HIDDEN      0x50
// Parameters of the Compander besides 0 to 6. Point k of its curve, 0 to 4: + 4 * k + (0 on, 1 level, 2 gain, 3 width of the
// knee). The first point is always on, and its level is parameter 0.
#define PARAM_COMP_RMS          0x10
#define PARAM_COMP_AVERAGE      0x11
#define PARAM_COMP_GAIN_ATTACK  0x12
#define PARAM_COMP_GAIN_RELEASE 0x13
#define PARAM_COMP_MAKEUP       0x14
#define PARAM_COMP_KNEE         0x20
// Meter of a Bass Enhancer: level of its band dBFS f32, what is added to it dB f32
#define CMD_REPORT_BASSENH 0x62
// Meter of a Limiter: true peak that comes in dB f32, its gain dB f32
#define CMD_REPORT_LIMITER 0x63
// Meter of a Loudness block: momentary, short-term and integrated LUFS, what is added at 20 Hz dB, f32 each. -96 = nothing yet
#define CMD_REPORT_LOUDNESS 0x64
// Meter of a Leveler: loudness of the music in the last 3 s at volume 0 dB LUFS f32 (-96 = nothing yet), its gain dB f32
#define CMD_REPORT_LEVELER 0x72

struct UartCommand {
  uint8_t cmd;
  uint8_t moduleId;
  uint16_t dataLen;
  uint8_t data[UART_MAX_DATA_LEN];
  bool valid;
};

class UartProtocol {
public:
  /**
   * Initialize UART2 for control communication.
   * @param baud Baud rate (default UART_CONTROL_BAUD = 115200)
   */
  void init(uint32_t baud = UART_CONTROL_BAUD);

  /**
   * Poll for incoming commands (non-blocking).
   * Call this from the control task loop.
   * @return true if a complete valid command was received
   */
  bool poll();

  /**
   * Get the last received command.
   * @return Reference to the last received UartCommand
   */
  const UartCommand &getCommand() const { return _cmd; }

  /**
   * Send an ACK response.
   * @param moduleId Module ID being responded to
   * @param status 0=OK, non-zero=error
   * @param data Optional response data
   * @param dataLen Length of response data
   */
  void sendAck(uint8_t moduleId, uint8_t status, const uint8_t *data = nullptr,
               uint16_t dataLen = 0);

  /**
   * Send an error response.
   * @param errorCode Error code to send
   */
  void sendError(uint8_t errorCode);

  /**
   * Send arbitrary frame upstream.
   * If a WebSocket has been registered via setWebSocket(), the frame is
   * broadcast to all WS clients in addition to Serial2.
   * @param cmd Command ID
   * @param moduleId Module ID
   * @param data Pointer to data buffer (can be nullptr if dataLen=0)
   * @param dataLen Length of data buffer (max UART_MAX_DATA_LEN)
   */
  void sendFrame(uint8_t cmd, uint8_t moduleId, const uint8_t *data,
                 uint16_t dataLen);

  /**
   * Register an AsyncWebSocket for dual output.
   * After this call, every sendFrame() also broadcasts to WS clients.
   * @param ws Pointer to the AsyncWebSocket instance (owned by DspWebServer)
   * @param may Which client may hear it, by its number. nullptr: all of them
   */
  void setWebSocket(AsyncWebSocket* ws, bool (*may)(uint32_t) = nullptr) { _ws = ws; _may = may; }

  /** false while much waits for a WebSocket client (the log stream waits instead of piling up). */
  bool txReady() const;

  /** Sends what waits for the WebSocket clients, see ws_outbox.h. Often, on the control task. */
  void pumpWs();

  /**
   * Frames that belong together: other tasks wait, and on the WebSocket they go in as few messages as possible.
   */
  void startBatch();

  /** Ends it. */
  void endBatch();

  /**
   * Check if the UART is connected to a host (i.e., if any commands have been received).
   * @return true if UART is connected, false otherwise
   */
  bool isSerialConnected() const { return appConnected; }

private:
  UartCommand _cmd;

  enum ParseState {
    WAIT_SYNC1,
    WAIT_SYNC2,
    WAIT_CMD,
    WAIT_MODULE,
    WAIT_LEN_LOW,
    WAIT_LEN_HIGH,
    WAIT_DATA,
    WAIT_CRC
  };

  ParseState _state = WAIT_SYNC1;
  uint16_t _dataIndex = 0;
  uint8_t _calcCrc = 0;

  bool appConnected = false;  // true if UART connected to a host

  // Optional WebSocket for dual output (nullptr = Serial2 only)
  AsyncWebSocket* _ws = nullptr;
  bool (*_may)(uint32_t) = nullptr;

  // Batching support
  SemaphoreHandle_t _txMux = nullptr;   // sendFrame() is used by the control task and by the async_tcp (WebSocket) task
  bool _isBatching = false;
  #ifndef ONLY_SERIAL
  WsOutbox _outbox;
  void pumpOutbox();
  #endif

  void resetParser();
  uint8_t calcCRC8(const uint8_t *data, size_t len);
};

#endif // UART_PROTOCOL_H

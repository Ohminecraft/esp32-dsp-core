/**
 * @file web_server.h
 * @brief AsyncWebServer + WebSocket bridge for ESP32 DSP Core
 *
 * - Serves web UI embedded in firmware as gzip PROGMEM (include/embedded_ui.h).
 *   Generated automatically by sync_web_ui.py before each build/upload.
 *   Zero SPI flash bus usage during serving — no audio glitches on fetch.
 * - WebSocket endpoint /ws speaks the same binary frame protocol as UART
 * - REST API:
 *     GET  /api/info         — device info JSON
 *     GET  /api/wifi/scan    — trigger scan (returns empty, poll for results)
 *     POST /api/wifi/sta     — set STA mode  { ssid, pass, ip (opt) }
 *     POST /api/wifi/ap      — switch to AP mode
 */

#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <Arduino.h>
#include <atomic>
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include "wifi_manager.h"
#include "../uart_protocol.h"
#include "../param/param_controller.h"
#include "access.h"
#include "fw_update.h"

#include "utils/psram.h"  // psram_alloc(), PSRAM_FREE()

class DspWebServer {
public:
    /**
     * Initialise and start the web server.
     * Must be called after WiFiManager::init() and SPIFFS.begin().
     *
     * @param wifi       Pointer to the WiFiManager instance
     * @param uart       Pointer to UartProtocol (for dual-output sendFrame)
     * @param paramCtrl  Pointer to ParamController (handles incoming WS commands)
     */
    void init(WiFiManager* wifi, UartProtocol* uart, ParamController* paramCtrl);

    /**
     * Stop the web server
     */
    void deinit();

    /**
     * Call from the control task loop (optional cleanup tick).
     * ESPAsyncWebServer is fully async, so this is mainly for WS housekeeping.
     */
    void loop();

    /** Number of currently connected WebSocket clients */
    uint8_t getClientCount() const;

    /** true if at least one WS client is connected */
    bool isWsConnected() const;

private:
    AsyncWebServer  _server{80};
    AsyncWebSocket  _ws{"/ws"};

    WiFiManager*    _wifi      = nullptr;
    UartProtocol*   _uart      = nullptr;
    ParamController* _paramCtrl = nullptr;

    // A message that comes in several pieces, as the blocks of a firmware do: one at a time, from the client _rxFrom
    static constexpr size_t RX_MAX = 7 + 4 + FwUpdate::BLOCK;
    uint8_t* _rx = nullptr;
    size_t   _rxLen = 0;
    uint32_t _rxFrom = 0;               // 0 = none
    bool     _routed = false;           // handlers are registered

    std::atomic<int> _wsClients{0};     // up in the network task, down in the control task (loop())

    // Frame parser per-client state
    // (reuse UartProtocol's existing parser logic via a helper)
    void _onWsEvent(AsyncWebSocket* server, AsyncWebSocketClient* client,
                    AwsEventType type, void* arg, uint8_t* data, size_t len);

    void _setupRoutes();
    void _setupWebSocket();

    void _collect(const AwsFrameInfo& info, const uint8_t* data, size_t len, AsyncWebSocketClient* client);

    /** Tells a client that has not logged in what it needs for that. */
    void _knock(AsyncWebSocketClient* client, uint8_t cmd = 0, const uint8_t* data = nullptr, size_t len = 0);

    // Each WS message is one whole frame
    void _processWsFrame(const uint8_t* data, size_t len,
                         AsyncWebSocketClient* client);
};

#endif // WEB_SERVER_H
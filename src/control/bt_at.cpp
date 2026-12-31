/**
 * bt_at.cpp — see bt_at.h
 */
#include "bt_at.h"

#ifdef USING_AT_COMMAND_FOR_BT

#include <mutex>
#include <string.h>

#include "../audio/sound_player.h"
#include "../utils/debug_log.h"
#include "bt_link.h"
#include "system_control.h"

#ifndef AT_CMD_BAUD
#define AT_CMD_BAUD 115200
#endif

static const char* TAG = "BTAT";
static bool s_started = false;

// One RX frame carries 1 direction byte + up to (UART_MAX_DATA_LEN - 1) payload bytes
static const size_t   RX_CHUNK          = UART_MAX_DATA_LEN - 1;
// Bound the work done per control-loop iteration so a chatty module cannot starve the control task
static const uint8_t  MAX_FRAMES_PER_POLL = 4;
static const uint32_t USER_MS           = 3000;     // after a command of the app: what comes is for the app, do not ask

// Commands of the app that came while the module was being asked
static std::mutex    s_lock;
static bool          s_asking = false;
static uint8_t       s_held[512];
static size_t        s_heldLen = 0;
static bool          s_user = false;                // there was a command of the app, at s_userMs
static uint32_t      s_userMs = 0;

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
    std::lock_guard<std::mutex> lock(s_lock);
    s_user   = true;
    s_userMs = millis();
    if (s_asking && s_heldLen + len <= sizeof(s_held)) {
        memcpy(s_held + s_heldLen, data, len);
        s_heldLen += len;
        return len;
    }
    if (s_heldLen) Serial2.write(s_held, s_heldLen);    // more than fits: do not wait any longer
    s_heldLen = 0;
    return Serial2.write(data, len);
}

void BtAt::poll(UartProtocol& uart) {
    if (!s_started) return;
    uint8_t frame[1 + RX_CHUNK];
    if (s_asking) {                                 // the answer to our own question
        while (Serial2.available() > 0) {
            const size_t n = Serial2.readBytes(frame, std::min<size_t>(Serial2.available(), sizeof(frame)));
            if (n == 0) break;
            g_btLink.received(frame, n);
        }
        if (!g_btLink.answered()) return;
        std::lock_guard<std::mutex> lock(s_lock);
        s_asking = false;
        if (s_heldLen) { Serial2.write(s_held, s_heldLen); s_userMs = millis(); }
        s_heldLen = 0;
        return;
    }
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

void BtAt::watch(SoundPlayer& sounds, bool running) {
    static SoundCue cue;
    static PairingCue pairing;
    static bool held = false;                   // the music waits for the sound of the device that it comes from
    if (sounds.writing()) return;
    const bool wanted = sounds.has(SOUND_CONNECT) || sounds.has(SOUND_DISCONNECT) || sounds.has(SOUND_PAIRING);
    g_system.needLevel(wanted);
    if (s_started && g_btLink.due(wanted, !g_system.musicPlaying())) {
        char line[BtLink::MAX_TEXT + 3];
        g_btLink.copyQuery(line);
        strcat(line, "\r\n");
        std::lock_guard<std::mutex> lock(s_lock);
        if (!s_user || millis() - s_userMs >= USER_MS) {
            s_user   = false;
            s_asking = true;
            g_btLink.asked();
            Serial2.write((const uint8_t*)line, strlen(line));
        }
    }
    if (const int e = g_btLink.takeEvent()) {
        LOG_INFO(TAG, "Bluetooth device %s", e > 0 ? "connected" : "disconnected");
        cue.set(e > 0 ? SOUND_CONNECT : SOUND_DISCONNECT);
    }
    const bool waiting = sounds.has(SOUND_PAIRING) && g_btLink.waiting() && g_system.bluetoothHeard();
    if (pairing.due(waiting, running && cue.idle() && !sounds.playing(), g_system.pairingS() * 1000UL)) cue.set(SOUND_PAIRING);
    cue.service(sounds, running);
    held = sounds.has(SOUND_CONNECT) && (g_btLink.holdsMusic(g_system.musicPlaying()) || (held && cue.has(SOUND_CONNECT)));
    g_system.holdBluetooth(held);
}

void BtAt::reportCapability(UartProtocol& uart) {
    const uint32_t baud = (uint32_t)AT_CMD_BAUD;
    uint8_t p[5] = { 1, (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24) };
    uart.sendFrame(CMD_REPORT_BT_AT, MODULE_ID_SYSTEM, p, sizeof(p));
}

#endif  // USING_AT_COMMAND_FOR_BT

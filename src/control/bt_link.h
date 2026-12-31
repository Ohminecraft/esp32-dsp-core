/**
 * @file bt_link.h
 * @brief Is a device connected to the Bluetooth module? Found out with an AT command, for the sounds of connecting,
 *        disconnecting and waiting for a device.
 *
 * The module says nothing by itself, so it is asked: once per second while no device is connected, and while one is, only as
 * long as no music plays. The command and the text that its answer has when a device is connected are settings, because the
 * firmware of every module has its own:
 *   AT+GRBN  ->  +REMOTE_NAME1=<name> ... a device is connected     +ERR=1  no device
 * An answer without that text means no device; while one was connected, it has to come twice in a row. No answer at all changes
 * nothing. More devices than one count as one.
 *
 * It also says when the music of the module has to wait, so that the sound for a device that connects is heard before its music.
 *
 * Knows no UART and no sounds: bt_at.cpp brings all of it together.
 */
#ifndef BT_LINK_H
#define BT_LINK_H

#include <mutex>
#include <stddef.h>
#include <stdint.h>

class UartProtocol;

class BtLink {
public:
    static constexpr size_t MAX_TEXT = 48;
    enum Shown : uint8_t { NOT_ASKED = 0, NO_DEVICE = 1, DEVICE = 2, NO_ANSWER = 3 };       // SYS_KEY_BT_DEVICE

    /** switchedOn: no device was connected before, so one that is there already is new. After a restart it is not. */
    void begin(bool switchedOn);

    // ── any task of core 0 ──
    bool setText(uint8_t key, const uint8_t* text, size_t n);       // SysText; stored. false: unknown key, empty, too long, control characters
    void defaults();
    void report(UartProtocol& uart);
    uint8_t shown() const { return _shown; }                                // Shown

    // ── control task ──
    bool due(bool wanted, bool quiet);          // time to ask? wanted: somebody wants to know. quiet: no music plays
    void copyQuery(char out[MAX_TEXT + 1]);
    void asked();                               // the command was sent
    void received(const uint8_t* d, size_t n);  // what the module sent since
    bool answered();                            // true once: the answer is complete, or none came
    int  takeEvent();                           // +1 connected, -1 disconnected, 0 nothing new
    bool waiting();                             // the module said that no device is there
    /** Call often. music: the module plays something. true: keep it silent, no device was there, so the sound for this one comes first.
     *  Not for long: if the module still says after a moment that there is none, the music is let in, until a device has come and gone. */
    bool holdsMusic(bool music);

private:
    enum State : uint8_t { UNKNOWN, NONE, CONNECTED };
    void line();

    std::mutex _lock;
    char     _query[MAX_TEXT + 1] = {}, _connected[MAX_TEXT + 1] = {};
    State    _state = UNKNOWN;
    uint8_t  _shown = NOT_ASKED;
    uint8_t  _misses = 0;                       // answers without a device in a row
    int8_t   _event = 0;
    bool     _asking = false, _any = false, _found = false, _letIn = false;
    uint32_t _askedMs = 0, _heardMs = 0, _doneMs = 0, _noMusicMs = 0;
    char     _line[128] = {};
    size_t   _len = 0;
};

extern BtLink g_btLink;

#endif // BT_LINK_H

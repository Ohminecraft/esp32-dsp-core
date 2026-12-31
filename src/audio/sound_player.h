/**
 * @file sound_player.h
 * @brief The user's own sounds for switching on and off, for a Bluetooth device that connects or disconnects or is waited for, and for
 *        the source that was picked (sys.source): stored in the partition "sounds". And short tones that the firmware
 *        makes itself: they say what the encoder changes now.
 *
 * They are added to the main output, behind all effects (wish of the user, 2026-12-31): volume, preset and graph do not change them, only
 * their own levels do. No crossover and no Limiter holds for them, so the sub gets none. The music goes on under them, 20 dB lower for the
 * source, for waiting and the tones, else only so much that both together stay below full scale. When switching off it fades out and does
 * not come back.
 *
 * Stored: 16-bit PCM at 48 kHz, one or two channels, at most 5 s, 1 MB for each. The app converts the file. The header is written last,
 * so a header that is there means that the sound is complete.
 * A new sound is collected in PSRAM first. Erasing and writing stop both cores again and again: the output has to be silent then, see
 * writing() and service(). Without that partition or without PSRAM there are no sounds (ESP32 with 4 MB).
 *
 * Commands, module SYSTEM:
 *  app -> device  CMD_SOUND       [0]                                 list
 *                                 [1][slot][channels][frames u32]     a new sound follows
 *                                 [2][slot][CRC-32 u32]               all of it was sent: store it
 *                                 [3][slot]                           play
 *                                 [4][slot]                           remove
 *                                 each: ACK 0 = accepted, 1 = refused
 *  app -> device  CMD_SOUND_DATA  [offset u32][up to 60 bytes]        no ACK
 *  device -> app  CMD_SOUND_REPORT  [0][slot][channels][frames u32]   for each slot, 0 frames = none; also in every GET_ALL_STATE dump
 *                                   [1][bytes u32]                    what has arrived without a gap: every SOUND_ACK_BYTES, at the end,
 *                                                                     and when something comes that does not follow it
 *                                   [2][SoundResult]                  stored or removed
 */
#ifndef SOUND_PLAYER_H
#define SOUND_PLAYER_H

#include <atomic>
#include <mutex>
#include <stddef.h>
#include <stdint.h>
#include <esp_partition.h>

class UartProtocol;
struct UartCommand;

#define CMD_SOUND        0x65
#define CMD_SOUND_DATA   0x66
#define CMD_SOUND_REPORT 0x67

enum SoundSlot : uint8_t { SOUND_STARTUP = 0, SOUND_SHUTDOWN = 1, SOUND_CONNECT = 2, SOUND_DISCONNECT = 3,
                           SOUND_SOURCE = 4,        // Bluetooth, 5 = AUX
                           SOUND_PAIRING = 6,       // no Bluetooth device is there: again and again until one comes
                           SOUND_SLOTS = 7,         // up to here they are stored, from here on made by the firmware
                           SOUND_BASS = 7, SOUND_MID = 8, SOUND_TREBLE = 9, SOUND_VOLUME = 10, SOUND_COUNT = 11 };
enum SoundResult : uint8_t { SOUND_OK = 0, SOUND_BAD_CRC = 1, SOUND_BAD_FLASH = 2 };

constexpr uint32_t SOUND_RATE      = 48000;
constexpr uint32_t SOUND_ACK_BYTES = 960;           // 16 frames of data
constexpr uint32_t SOUND_MAX_FRAMES = 5 * SOUND_RATE;

class SoundPlayer {
public:
    bool begin(bool secondInput);           // false: there is no room for sounds on this device
    bool available() const { return _available; }
    bool forSource() const { return _forSource; }                   // there are two sources
    bool has(uint8_t slot) const { return slot < SOUND_SLOTS && _sound[slot].pcm; }

    // ── any task of core 0 ──
    void command(const UartCommand& cmd, UartProtocol& uart);
    void report(UartProtocol& uart);
    bool play(uint8_t slot, bool stopMusic = false);     // stopMusic: the music fades out before it and does not come back. false: no such sound
    bool playing() const { return _request >= 0 || _playing; }
    void setLevel(uint8_t slot, float db);
    void abort();                           // only while the audio task is parked

    // ── control task ──
    bool writing() const { return _state != IDLE; }      // the output has to be silent
    void service(bool silent, UartProtocol& uart);       // one step of storing or removing

    // ── audio task ──
    void mix(float* io, size_t frames, uint32_t rate, float* sub = nullptr);    // the main output, interleaved stereo; sub: the block of the sub, where only the music gets lower

private:
    enum State : uint8_t { IDLE, ERASE, WRITE, CHECK };
    struct Header { uint32_t magic; uint16_t version, channels; uint32_t frames, crc; };
    struct Sound { const int16_t* pcm = nullptr; uint32_t frames = 0; uint8_t channels = 0; esp_partition_mmap_handle_t map = 0; };

    bool exists(uint8_t slot) const { return slot < SOUND_SLOTS && (_forSource || (slot != SOUND_SOURCE && slot != SOUND_SOURCE + 1)); }
    void open(uint8_t slot);
    void close(uint8_t slot);
    void dropUpload();
    void finish(SoundResult r, UartProtocol& uart);

    const esp_partition_t* _part = nullptr;
    bool _available = false, _forSource = false;
    Sound _sound[SOUND_SLOTS];
    volatile float _level[SOUND_COUNT] = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    float _levelDb[SOUND_COUNT] = {};

    // a new sound
    std::mutex _uploadLock;                 // only for moments, never while the flash is written
    uint8_t*   _buf = nullptr;
    uint8_t    _slot = 0;
    Header     _head = {};
    uint32_t   _bytes = 0, _got = 0, _lastMs = 0, _done = 0, _eraseEnd = 0;
    bool       _reported = false;           // a gap is reported once
    volatile State _state = IDLE;

    // playing
    std::atomic<int>  _request{-1};         // slot, + 256 = without the music
    std::atomic<bool> _playing{false};
    int      _now = -1;                     // audio task from here on
    uint32_t _lead = 0;                     // frames until it starts
    uint64_t _pos = 0;                      // in frames of the sound, 32.32
    int      _next = -1;                    // takes over as soon as the one before it has faded out
    float    _cut = 1.0f;                   // that fade
    uint32_t _phase = 0;                    // of a tone
    float    _music = 1.0f, _musicTo = 1.0f;        // gain of the music now, and where it goes; 0 = for good
};

extern SoundPlayer g_sounds;

/** Plays a sound for something that happened, switching on too. A phone that connects may change the sample rate: what the mute and the
 *  restart cut off is played again, from its start, when the output is back. Control task. */
class SoundCue {
public:
    void set(uint8_t slot);                         // replaces one that is still waiting, and SOUND_PAIRING also while it plays
    bool idle() const { return _slot < 0; }
    bool has(uint8_t slot) const { return _slot == slot; }          // this one waits or plays
    void service(SoundPlayer& sounds, bool running);        // running: the output is not muted and the audio not being restarted

private:
    int      _slot = -1;
    bool     _started = false, _again = false;
    uint32_t _setMs = 0, _runsMs = 0;
};

/** When SOUND_PAIRING is due: a moment after a device is missing and nothing else is heard any more, then again and again. Nobody comes
 *  within 3 minutes: no more until the next time, or the sound would go on for days and keep the automatic off away. Control task. */
class PairingCue {
public:
    bool due(bool waiting, bool free, uint32_t everyMs);    // free: the output is running and no sound is playing; everyMs from its end to its next start, 0 = once

private:
    bool     _played = false, _over = false;
    uint32_t _sinceMs = 0, _busyMs = 0;
};

/** Plays the sound of the source that was picked, whoever picked it: app, CLI or encoder. None for both together. Control task. */
class SourceCue {
public:
    void service(SoundPlayer& sounds, uint8_t source, bool heard);      // heard: there is a choice, and the output is running

private:
    int _last = -1;
};

#endif // SOUND_PLAYER_H

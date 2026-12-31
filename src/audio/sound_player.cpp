/** @file sound_player.cpp — see sound_player.h */
#include "sound_player.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <math.h>
#include <string.h>

#include "../control/uart_protocol.h"

SoundPlayer g_sounds;

namespace {
constexpr uint32_t MAGIC      = 0x444E5344;     // "DSND"
constexpr uint32_t BLOCK      = 0x10000;        // what the flash erases fastest
constexpr uint32_t SECTOR     = 0x1000;
constexpr uint32_t SLOT_BYTES = 0x100000;
constexpr uint32_t PCM_AT     = 256;            // behind the header
constexpr uint32_t WRITE_STEP = 0x4000;
constexpr uint32_t LET_GO_MS  = 50;             // the audio task looks at writing() in every block, 6 ms at most
constexpr uint32_t GIVE_UP_MS = 30000;          // a transfer that stopped
constexpr uint32_t CUE_WAIT_MS = 300;           // a phone that connects may change the sample rate at once
constexpr uint32_t CUE_LATE_MS = 15000;         // nobody knows any more what a sound belongs to
constexpr uint32_t PAIRING_AFTER_MS = 3000;     // a phone that was there before comes back by itself
constexpr uint32_t PAIRING_END_MS   = 180000;
constexpr uint32_t EDGE       = SOUND_RATE / 200;   // 5 ms fade at both ends of a sound
constexpr float    CUT_PER_S  = 100.0f;         // 10 ms: a sound that the next one replaces
constexpr float    DUCKED     = 0.1f;           // the music under the sounds from SOUND_SOURCE on: -20 dB
constexpr float    SLOW_PER_S = 4.0f, FAST_PER_S = 50.0f;       // the music: 250 ms out at switching off and always back in, 20 ms down for a sound

// They fade away like a bell, so they are short without a click. High ones are heard better: the levels make up for that
struct Tone { uint16_t hz, ms; uint8_t times; float level; };
constexpr Tone TONES[SOUND_COUNT - SOUND_SLOTS] = { { 250, 240, 1, 1.0f }, { 1000, 240, 1, 0.5f }, { 4000, 240, 1, 0.35f }, { 500, 120, 2, 0.7f } };

static_assert(PCM_AT + SOUND_MAX_FRAMES * 4 <= SLOT_BYTES, "the longest sound does not fit into a slot");

// The partition grew downwards for the last one: the others stay where they were in the flash
constexpr uint32_t placeOf(uint8_t slot) { return (slot + 1) % SOUND_SLOTS * SLOT_BYTES; }

uint32_t u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; }      // little-endian on both ends
}

// ── Flash ───────────────────────────────────────────────────────────────────

bool SoundPlayer::begin(bool secondInput) {
    _part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "sounds");
    if (!_part || SOUND_SLOTS * SLOT_BYTES > _part->size) return false;
    _available = true;
    _forSource = secondInput;
    for (uint8_t s = 0; s < SOUND_SLOTS; s++) if (exists(s)) open(s);
    return true;
}

/** Makes a stored sound readable like memory, if there is one. */
void SoundPlayer::open(uint8_t slot) {
    Header h;
    if (esp_partition_read(_part, placeOf(slot), &h, sizeof(h)) != ESP_OK) return;
    if (h.magic != MAGIC || h.version != 1 || h.channels < 1 || h.channels > 2 || !h.frames || h.frames > SOUND_MAX_FRAMES) return;
    const void* p = nullptr;
    Sound& s = _sound[slot];
    if (esp_partition_mmap(_part, placeOf(slot), PCM_AT + h.frames * h.channels * 2, ESP_PARTITION_MMAP_DATA, &p, &s.map) != ESP_OK) return;
    s.pcm      = (const int16_t*)((const uint8_t*)p + PCM_AT);
    s.frames   = h.frames;
    s.channels = (uint8_t)h.channels;
}

void SoundPlayer::close(uint8_t slot) {
    if (_sound[slot].pcm) esp_partition_munmap(_sound[slot].map);
    _sound[slot] = Sound();
}

void SoundPlayer::dropUpload() {
    heap_caps_free(_buf);
    _buf = nullptr;
}

void SoundPlayer::finish(SoundResult r, UartProtocol& uart) {
    dropUpload();
    _state = IDLE;
    const uint8_t p[2] = { 2, r };
    uart.sendFrame(CMD_SOUND_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
    report(uart);
}

void SoundPlayer::service(bool silent, UartProtocol& uart) {
    if (_state == IDLE) {
        if (!_buf) return;
        std::lock_guard<std::mutex> lock(_uploadLock);
        if (_state == IDLE && millis() - _lastMs > GIVE_UP_MS) dropUpload();
        return;
    }
    if (!silent || millis() - _lastMs < LET_GO_MS) return;

    const uint32_t at = placeOf(_slot);
    if (_state == ERASE) {
        if (_done == 0) {
            if (_buf && esp_rom_crc32_le(0, _buf, _bytes) != _head.crc) return finish(SOUND_BAD_CRC, uart);
            close(_slot);
            _eraseEnd = _buf ? (PCM_AT + _bytes + SECTOR - 1) / SECTOR * SECTOR : SECTOR;       // without its header a sound is gone
        }
        const uint32_t n = _eraseEnd - _done < BLOCK ? _eraseEnd - _done : BLOCK;
        if (esp_partition_erase_range(_part, at + _done, n) != ESP_OK) return finish(SOUND_BAD_FLASH, uart);
        _done += n;
        if (_done < _eraseEnd) return;
        if (!_buf) return finish(SOUND_OK, uart);
        _done = 0;
        _state = WRITE;
    } else if (_state == WRITE) {
        const uint32_t n = _bytes - _done < WRITE_STEP ? _bytes - _done : WRITE_STEP;
        if (esp_partition_write(_part, at + PCM_AT + _done, _buf + _done, n) != ESP_OK) return finish(SOUND_BAD_FLASH, uart);
        _done += n;
        if (_done < _bytes) return;
        if (esp_partition_write(_part, at, &_head, sizeof(_head)) != ESP_OK) return finish(SOUND_BAD_FLASH, uart);
        _state = CHECK;
    } else {
        open(_slot);
        const Sound& s = _sound[_slot];
        if (s.pcm && memcmp(s.pcm, _buf, _bytes) == 0) return finish(SOUND_OK, uart);
        close(_slot);
        esp_partition_erase_range(_part, at, SECTOR);
        finish(SOUND_BAD_FLASH, uart);
    }
}

// ── Commands ────────────────────────────────────────────────────────────────

void SoundPlayer::report(UartProtocol& uart) {
    for (uint8_t i = 0; i < SOUND_SLOTS && _available; i++) {
        if (!exists(i)) continue;
        uint8_t p[7] = { 0, i, _sound[i].channels };
        memcpy(&p[3], &_sound[i].frames, 4);
        uart.sendFrame(CMD_SOUND_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
    }
}

void SoundPlayer::command(const UartCommand& cmd, UartProtocol& uart) {
    const uint8_t* d = cmd.data;
    std::unique_lock<std::mutex> lock(_uploadLock);

    if (cmd.cmd == CMD_SOUND_DATA) {
        if (cmd.dataLen <= 4 || !_buf || _state != IDLE) return;
        const uint32_t n = cmd.dataLen - 4;
        _lastMs = millis();
        bool tell;
        if (u32(d) == _got && n <= _bytes - _got) {
            memcpy(_buf + _got, d + 4, n);
            _got += n;
            _reported = false;
            tell = _got % SOUND_ACK_BYTES == 0 || _got == _bytes;
        } else {
            tell = !_reported;
            _reported = true;
        }
        if (!tell) return;
        uint8_t p[5] = { 1 };
        memcpy(&p[1], &_got, 4);
        lock.unlock();
        uart.sendFrame(CMD_SOUND_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
        return;
    }

    const uint8_t op = cmd.dataLen ? d[0] : 0xFF;
    const uint8_t slot = cmd.dataLen >= 2 ? d[1] : 0xFF;
    bool ok = available() && (op == 0 || (exists(slot) && _state == IDLE));
    if (ok) switch (op) {
        case 0: break;
        case 1: {
            const uint32_t frames = cmd.dataLen >= 7 ? u32(d + 3) : 0;
            const uint8_t channels = cmd.dataLen >= 7 ? d[2] : 0;
            ok = channels >= 1 && channels <= 2 && frames >= 1 && frames <= SOUND_MAX_FRAMES;
            if (!ok) break;
            dropUpload();
            _bytes = frames * channels * 2;
            _buf = (uint8_t*)heap_caps_malloc(_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            _head = { MAGIC, 1, channels, frames, 0 };
            _slot = slot;
            _got = 0;
            _reported = false;
            _lastMs = millis();
            ok = _buf != nullptr;
            break;
        }
        case 2:
            ok = cmd.dataLen >= 6 && _buf && slot == _slot && _got == _bytes;
            if (!ok) break;
            _head.crc = u32(d + 2);
            _lastMs = millis();
            _done = 0;
            _state = ERASE;
            break;
        case 3:
            ok = play(slot);
            break;
        case 4:
            dropUpload();
            _slot = slot;
            _lastMs = millis();
            _done = 0;
            _state = ERASE;
            break;
        default:
            ok = false;
    }
    lock.unlock();
    uart.sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
    if (op == 0) report(uart);
}

// ── Playing ─────────────────────────────────────────────────────────────────

void SoundPlayer::setLevel(uint8_t slot, float db) {
    if (slot >= SOUND_COUNT || db == _levelDb[slot]) return;
    _levelDb[slot] = db;
    _level[slot] = powf(10.0f, db / 20.0f);
}

bool SoundPlayer::play(uint8_t slot, bool stopMusic) {
    if (slot >= SOUND_COUNT || writing() || (slot < SOUND_SLOTS && !_sound[slot].pcm)) return false;
    _playing = true;
    _request = slot | (stopMusic ? 256 : 0);
    return true;
}

void SoundPlayer::abort() {
    _request = -1;
    _playing = false;
    _now = _next = -1;
    _cut = _music = _musicTo = 1.0f;
}

void IRAM_ATTR SoundPlayer::mix(float* io, size_t frames, uint32_t rate, float* sub) {
    if (writing()) {                                // its memory is about to go away
        if (_now >= 0 || _next >= 0 || _playing) { _now = _next = -1; _request = -1; _playing = false; }
        _cut = 1.0f;
        if (_musicTo > 0.0f) _musicTo = 1.0f;
        return;
    }
    if (_request >= 0) _playing = true;             // the sound before it may have ended since play()
    const int request = _request.exchange(-1);
    if (request >= 0) {
        _next    = request & 255;
        _musicTo = request >= 256 ? 0.0f : _next >= SOUND_SOURCE ? DUCKED : fmaxf(DUCKED, 1.0f - _level[_next]);
    }
    if (_next >= 0 && (_now < 0 || _lead || _cut <= 0.0f)) {
        _now   = _next;
        _next  = -1;
        _cut   = 1.0f;
        _lead  = _now < SOUND_SLOTS ? rate * 3 / 10 : rate / 20;    // the amplifier wakes up, the music fades out; a tone answers a click
        _pos   = 0;
        _phase = 0;
    }
    if (_now < 0 && _music == 1.0f && _musicTo == 1.0f) return;

    const bool     isTone = _now >= SOUND_SLOTS;
    const Tone     tone   = isTone ? TONES[_now - SOUND_SLOTS] : Tone();
    const Sound    s      = _now >= 0 && !isTone ? _sound[_now] : Sound();
    const uint32_t ring   = tone.ms * (SOUND_RATE / 1000);
    const uint32_t length = isTone ? tone.times * ring : s.frames;
    const float    level  = _now < 0 ? 0.0f : isTone ? _level[_now] * tone.level : _level[_now] / 32768.0f;
    const uint32_t turn   = (uint32_t)(((uint64_t)tone.hz << 32) / rate);
    const uint64_t step   = ((uint64_t)SOUND_RATE << 32) / rate;
    const int      right  = s.channels == 2 ? 1 : 0;
    const float    up     = SLOW_PER_S / (float)rate;
    const float    down   = (_musicTo > 0.0f ? FAST_PER_S : SLOW_PER_S) / (float)rate;
    const float    cut    = _next >= 0 ? CUT_PER_S / (float)rate : 0.0f;
    for (size_t i = 0; i < frames; i++, io += 2) {
        if (_music != _musicTo) _music = _music < _musicTo ? fminf(_musicTo, _music + up) : fmaxf(_musicTo, _music - down);
        if (_music != 1.0f) {
            io[0] *= _music;
            io[1] *= _music;
            if (sub) { sub[2 * i] *= _music; sub[2 * i + 1] *= _music; }
        }
        if (_now < 0) continue;
        if (_lead) { _lead--; continue; }
        const uint32_t at = (uint32_t)(_pos >> 32);
        if (at >= length) {
            _now = -1;
            _playing = _next >= 0;
            if (_next < 0 && _musicTo > 0.0f) _musicTo = 1.0f;
            continue;
        }
        _cut = fmaxf(0.0f, _cut - cut);
        if (isTone) {                               // sine from parabolas, 0.1 % distortion
            const uint32_t k    = at % ring;
            const float    fall = 1.0f - (float)k / (float)ring, x = (float)(int32_t)_phase * (1.0f / 2147483648.0f), y = 4.0f * x * (1.0f - fabsf(x));
            const float    v    = level * _cut * fall * fall * (k < EDGE ? (float)k / (float)EDGE : 1.0f) * (y + 0.225f * (y * fabsf(y) - y));
            io[0] += v;
            io[1] += v;
            _phase += turn;
            _pos   += step;
            continue;
        }

        // Cubic through the two samples on each side: 48 kHz to the rate of the DSP. At 48 kHz it is the sample itself
        const float t = (float)(uint32_t)_pos * (1.0f / 4294967296.0f);
        const uint32_t edge = at < s.frames - 1 - at ? at : s.frames - 1 - at;
        const float gain = (edge < EDGE ? level * (float)edge / (float)EDGE : level) * _cut;
        const int16_t* p = s.pcm + (size_t)at * s.channels;
        for (int c = 0; c < 2; c++) {
            const int16_t* q = p + (c ? right : 0);
            const float a = at ? q[-(int)s.channels] : 0.0f, b = q[0];
            const float d = at + 1 < s.frames ? q[s.channels] : 0.0f, e = at + 2 < s.frames ? q[2 * s.channels] : 0.0f;
            io[c] += gain * (b + 0.5f * t * (d - a + t * (2.0f * a - 5.0f * b + 4.0f * d - e + t * (3.0f * (b - d) + e - a))));
        }
        _pos += step;
    }
}

// ── Cue ─────────────────────────────────────────────────────────────────────

void SoundCue::set(uint8_t slot) {
    _again   = _started && _slot == SOUND_PAIRING;  // over it
    _slot    = slot;
    _started = false;
    _setMs   = millis();
}

void SoundCue::service(SoundPlayer& sounds, bool running) {
    const uint32_t now = millis();
    if (!running) _runsMs = now;
    if (_slot < 0) return;
    if (!running) {                                 // cut off, perhaps still running where nobody hears it
        if (_started) { _started = false; _again = true; }
    } else if (_started) {
        if (!sounds.playing()) _slot = -1;
        return;
    }
    if (now - _setMs > CUE_LATE_MS) { _slot = -1; return; }
    if (!running || now - _runsMs < CUE_WAIT_MS || now - _setMs < CUE_WAIT_MS) return;
    if (!_again && sounds.playing()) return;        // another sound comes to its end first
    if (sounds.play((uint8_t)_slot)) _started = true;
    else _slot = -1;
}

bool PairingCue::due(bool waiting, bool free, uint32_t everyMs) {
    const uint32_t now = millis();
    if (!waiting) { _played = _over = false; _sinceMs = _busyMs = now; return false; }
    if (now - _sinceMs > PAIRING_END_MS) _over = true;
    if (!free) _busyMs = now;
    if (!free || _over || (_played && !everyMs) || now - _busyMs < (_played ? everyMs : PAIRING_AFTER_MS)) return false;
    _played = true;
    return true;
}

void SourceCue::service(SoundPlayer& sounds, uint8_t source, bool heard) {
    if (_last >= 0 && source != _last && heard && source < 2) sounds.play((uint8_t)(SOUND_SOURCE + source));
    _last = source;
}

/** @file test_signal.cpp — see test_signal.h */
#include "test_signal.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>

#include "../control/uart_protocol.h"
#include "../utils/audio_cmd_queue.h"
#include "../utils/fixed_math.h"

TestSignal g_test;

namespace {
constexpr float FADE_PER_S = 50.0f;             // 20 ms
constexpr float PINK_LEVEL = 0.4012232f;        // the noise below with the power of a sine of 1

/** Sine of a phase, 2^32 = one turn. Error below 1e-7. */
inline float sineOf(uint32_t phase) {
    int32_t p = (int32_t)phase;
    if (p > 0x40000000 || p < -0x40000000) p = (int32_t)(0x80000000u - phase);        // sin(pi - x) = sin(x)
    const float x = (float)p * (1.0f / 2147483648.0f), z = x * x;                     // in half turns
    return x * (3.14159265f + z * (-5.16771278f + z * (2.55016404f + z * (-0.59926453f + z * (0.08214589f - 0.00737043f * z)))));
}
}

// ── Core 0 ──────────────────────────────────────────────────────────────────

bool TestSignal::valid(const Order& o, bool subOn) {
    const auto hz = [](float f) { return f >= HZ_MIN && f <= HZ_MAX; };               // false for NaN
    if (o.kind < SINE || o.kind > SWEEP || o.out > SUB || o.behind > 1) return false;
    if (o.out == SUB && (!o.behind || !subOn)) return false;
    if (!(o.db >= LEVEL_MIN && o.db <= (o.kind == PINK ? PINK_MAX : LEVEL_MAX))) return false;
    if ((o.kind != PINK && !hz(o.from)) || (o.kind == SWEEP && !hz(o.to))) return false;
    return o.ms >= MS_MIN && o.ms <= MS_MAX;
}

void TestSignal::give(const Plan& p, AudioCmdQueue* audio) {
    struct Give { TestSignal* t; Plan p; void operator()() { t->_next = p; t->_waiting = true; t->_leftMs = p.ms; t->_running = p.kind != OFF; } } f{ this, p };
    if (audio) audio->runSync(f); else f();
}

void TestSignal::stop(AudioCmdQueue* audio) { if (running()) give(Plan(), audio); }

void TestSignal::command(const UartCommand& cmd, UartProtocol& uart, AudioCmdQueue* audio, bool subOn) {
    if (cmd.dataLen) {
        Order o;
        bool ok = true;
        if (cmd.data[0] == OFF) stop(audio);
        else {
            ok = cmd.dataLen >= sizeof(o) && _clock;
            if (ok) { memcpy(&o, cmd.data, sizeof(o)); ok = valid(o, subOn); }
            if (ok) {
                Plan p{ o.kind, o.out, o.behind, powf(10.0f, o.db / 20.0f), o.from, 0.0f, o.ms };
                if (o.kind == PINK)  p.level *= PINK_LEVEL;
                if (o.kind == SWEEP) p.spanDb = 20.0f * log10f(o.to / o.from);
                { std::lock_guard<std::mutex> lock(_lock); _order = o; }
                give(p, audio);
            }
        }
        uart.sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
    }
    report(uart);
}

void TestSignal::report(UartProtocol& uart) {
    Order o;
    _told = running();
    if (_told) { std::lock_guard<std::mutex> lock(_lock); o = _order; o.ms = _leftMs; }
    uart.sendFrame(CMD_TEST_REPORT, MODULE_ID_SYSTEM, (const uint8_t*)&o, sizeof(o));
}

void TestSignal::service(UartProtocol& uart, bool clock) {
    _clock = clock;
    if (_told && !running()) report(uart);
}

void TestSignal::abort() {
    _now = _next = Plan();
    _waiting = false;
    _gain = 0.0f;
    _music[0] = _music[1] = 1.0f;
    _running = 0;
}

// ── Audio task ──────────────────────────────────────────────────────────────

/** One sample at full level. */
inline float TestSignal::next(uint32_t turn) {
    if (_now.kind != PINK) {
        const float v = sineOf(_phase);
        _phase += turn;
        return v;
    }
    // White noise through the filter of Paul Kellet: within 0.05 dB of -3 dB per octave from 20 Hz on, at all three rates
    _random = _random * 1664525u + 1013904223u;
    const float w = (float)(int32_t)_random * (1.0f / 2147483648.0f);
    _pink[0] = 0.99886f * _pink[0] + 0.0555179f * w;
    _pink[1] = 0.99332f * _pink[1] + 0.0750759f * w;
    _pink[2] = 0.96900f * _pink[2] + 0.1538520f * w;
    _pink[3] = 0.86650f * _pink[3] + 0.3104856f * w;
    _pink[4] = 0.55000f * _pink[4] + 0.5329522f * w;
    _pink[5] = -0.7616f * _pink[5] - 0.0168980f * w;
    const float v = _pink[0] + _pink[1] + _pink[2] + _pink[3] + _pink[4] + _pink[5] + 0.115926f * _white + 0.5362f * w;
    _white = w;
    return v;
}

/** One block at one of the two places: the music gives way, and the signal comes in if it belongs here. */
void TestSignal::work(int place, float* a, float* b, size_t frames, uint32_t rate) {
    const float perHz = 4294967296.0f / (float)rate, fade = FADE_PER_S / (float)rate;
    if (place == 0 && _waiting && _gain <= 0.0f) {
        _now     = _next;
        _waiting = false;
        _pos     = 0;
        _phase   = 0;
        _turn    = _now.from * perHz;
    }

    const bool  mine = _now.kind != OFF && _now.behind == place;
    const float musicTo = mine || (_waiting && _next.kind != OFF && _next.behind == place) ? 0.0f : 1.0f;
    if (_music[place] != 1.0f || musicTo != 1.0f) {
        float m = _music[place];
        for (size_t i = 0; i < 2 * frames; i += 2) {
            m = m < musicTo ? fminf(musicTo, m + fade) : fmaxf(musicTo, m - fade);
            a[i] *= m; a[i + 1] *= m;
            if (b) { b[i] *= m; b[i + 1] *= m; }
        }
        _music[place] = m;
    }
    if (!mine) return;

    // The frequency of a sweep is calculated for the end of each block and goes there in a straight line
    const uint32_t length = (uint32_t)((uint64_t)_now.ms * rate / 1000);
    const uint32_t end    = _pos + frames < length ? _pos + (uint32_t)frames : length;
    const float    half   = _now.kind == SWEEP ? exact_db_to_gain(0.5f * _now.spanDb * ((float)end / (float)length)) : 1.0f;      // of the way: that function ends at 40 dB
    const float    turnTo = _now.from * half * half * perHz;
    const float    turnBy = (turnTo - _turn) / (float)frames;
    float* const   out    = _now.out == SUB ? b : a;
    const bool     left   = _now.out != RIGHT, right = _now.out != LEFT;
    for (size_t i = 0; i < 2 * frames; i += 2) {
        const float to = _waiting || _pos >= length ? 0.0f : 1.0f;
        _gain = _gain < to ? fminf(to, _gain + fade) : fmaxf(to, _gain - fade);
        _pos++;
        const float v = _now.level * _gain * next((uint32_t)(int32_t)_turn);
        _turn += turnBy;
        if (!out) continue;
        if (left)  out[i]     += v;
        if (right) out[i + 1] += v;
    }
    _turn = turnTo;
    _leftMs = _waiting ? _next.ms : (uint32_t)((uint64_t)(length > _pos ? length - _pos : 0) * 1000 / rate);
    if (_gain <= 0.0f && !_waiting) { _now = Plan(); _running = 0; }
}

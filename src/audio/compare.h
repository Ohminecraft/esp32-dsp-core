/**
 * @file compare.h
 * @brief Two settings of the device, A and B, heard at the same loudness.
 *
 * The app keeps both and sends the one that is wanted; here is only what the ear needs for a fair comparison, because of two settings the
 * louder one nearly always sounds better. In front of the effects and behind them the loudness is measured (BS.1770, k_meter.h), main and sub
 * together. What a setting adds to the music is kept for A and for B, and the one that adds more is lowered to the other, both outputs alike. It is
 * never raised. The volume of the device (MM Param Gain) does not count. What is known of the setting that does not run stays, so changing back is
 * right at once; a setting that was never heard is known after 0.6 s of music. An edit has the running one measured anew.
 *
 * While the app sends the other setting it asks for silence, so that nobody hears half of it. Nothing is stored. It ends when the app says so or has
 * said nothing for 10 s.
 *
 * Commands, module SYSTEM:
 *  app -> device  CMD_COMPARE         no payload       report; to be sent at least every few seconds
 *                                     [slot][flags]    slot: 0 end, 1 A runs from now on, 2 B; flags: 1 silence, until the next command but at most
 *                                                      5 s; 2 these are other settings than before. ACK 0, or 1 = refused
 *  device -> app  CMD_COMPARE_REPORT  [slot][known: bit 0 A, bit 1 B][0][0][A adds dB f32][B adds dB f32][lowered by dB f32, 0 or less].
 *                                     After each command, and in every GET_ALL_STATE dump
 */
#ifndef COMPARE_H
#define COMPARE_H

#include <atomic>
#include <stddef.h>
#include <stdint.h>

#include "../effects/helper/k_meter.h"

class UartProtocol;
struct UartCommand;
class AudioCmdQueue;
struct SharedScratchpad;

#define CMD_COMPARE        0x73
#define CMD_COMPARE_REPORT 0x74

class Compare {
public:
    enum : uint8_t { OFF = 0, A = 1, B = 2 };
    enum : uint8_t { HUSH = 1, NEW = 2 };               // flags

    static constexpr float    TRIM_MAX = 24.0f;         // dB
    static constexpr uint32_t ALONE_MS = 10000;         // so long without the app

    // ── control task ──
    void command(const UartCommand& cmd, UartProtocol& uart, AudioCmdQueue* audio, int32_t rate);
    void report(UartProtocol& uart);
    void service(AudioCmdQueue* audio);                 // ends it when the app is gone
    void touched() { _edited.store(true, std::memory_order_relaxed); }         // a setting of the effects changes
    void restart(int32_t rate);                         // only while the audio task is parked
    bool running() const { return _slot.load(std::memory_order_relaxed) != OFF; }

    // ── audio task, both once per block. pad: its work buffers, free in front of the effects and behind them ──
    /** In front of the effects. aux: the block of the second input, or nullptr. volume: gain of MM Param Gain. */
    void input(const float* in, const float* aux, size_t frames, SharedScratchpad& pad, float volume) { if (running()) measure(in, aux, frames, pad, volume); }
    /** Behind them. sub: the block of the sub (interleaved stereo), or nullptr while that output is off. settled: no other graph is taking over. */
    void output(float* main, float* sub, size_t frames, SharedScratchpad& pad, bool settled) { if (running() || _gain != 1.0f) work(main, sub, frames, pad, settled); }

private:
    struct Slot { float in = 0.0f, out = 0.0f; int steps = 0; };               // power, the last 20 s count most

    void give(uint8_t slot, uint8_t flags, AudioCmdQueue* audio, int32_t rate);
    void measure(const float* in, const float* aux, size_t frames, SharedScratchpad& pad, float volume);
    void work(float* main, float* sub, size_t frames, SharedScratchpad& pad, bool settled);
    void step(float out, bool settled);

    uint32_t _heard = 0;                                // control task: when the app last said something

    std::atomic<uint8_t> _slot{OFF}, _known{0};
    std::atomic<float>   _adds[2] = {}, _trimDb{0.0f};
    std::atomic<bool>    _edited{false};

    // audio task
    KMeter   _in, _main, _sub;
    Slot     _slots[2];
    float    _power = 0.0f, _subPower = 0.0f;           // of the last 100 ms
    float    _volume = 1.0f, _volumeBefore = 1.0f;
    int      _wait = 0;                                 // steps that are not counted yet
    int32_t  _rate = 48000, _hushLeft = 0;              // frames
    float    _gain = 1.0f, _wanted = 1.0f;
};

extern Compare g_compare;

#endif // COMPARE_H

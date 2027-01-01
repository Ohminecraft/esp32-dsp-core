/**
 * @file test_signal.h
 * @brief Signals for checking wires and speakers and for measuring: a sine, pink noise and a logarithmic sweep.
 *
 * They take the place of the music: in front of the effects, where they go through volume, effects and crossover like music, or behind
 * them, straight to one of the outputs. The sub has only the second way. The music fades out in 20 ms and comes back in the same time.
 * A signal ends by itself after its time, a sweep after one pass, all of them when the audio restarts (clock lost, another sample rate).
 * Nothing is stored.
 *
 * The level is that of a sine in dBFS (peak). Pink noise has the same power as a sine of that level; its peaks are up to 12 dB higher, so it
 * is allowed up to -12 dB.
 *
 * Commands, module SYSTEM:
 *  app -> device  CMD_TEST         no payload       report
 *                                  [0]              stop
 *                                  [kind][out][behind][0][level dB f32][from Hz f32][to Hz f32][time ms u32]
 *                                                   ACK 0 = started, 1 = refused: out of range, no clock, or no such output
 *  device -> app  CMD_TEST_REPORT  the same 20 bytes, kind 0 = none, time = what is left. After each command, when a signal has ended,
 *                                  and in every GET_ALL_STATE dump
 */
#ifndef TEST_SIGNAL_H
#define TEST_SIGNAL_H

#include <atomic>
#include <mutex>
#include <stddef.h>
#include <stdint.h>

class UartProtocol;
struct UartCommand;
class AudioCmdQueue;

#define CMD_TEST        0x70
#define CMD_TEST_REPORT 0x71

class TestSignal {
public:
    enum Kind : uint8_t { OFF = 0, SINE = 1, PINK = 2, SWEEP = 3 };
    enum Out  : uint8_t { BOTH = 0, LEFT = 1, RIGHT = 2, SUB = 3 };

    static constexpr float    LEVEL_MIN = -80.0f, LEVEL_MAX = 0.0f, PINK_MAX = -12.0f;
    static constexpr float    HZ_MIN = 10.0f, HZ_MAX = 22000.0f;
    static constexpr uint32_t MS_MIN = 100, MS_MAX = 600000;

    // ── any task of core 0 ──
    void command(const UartCommand& cmd, UartProtocol& uart, AudioCmdQueue* audio, bool subOn);
    void report(UartProtocol& uart);
    void stop(AudioCmdQueue* audio);
    bool running() const { return _running.load(std::memory_order_relaxed); }

    // ── control task ──
    void service(UartProtocol& uart, bool clock);       // tells the app when a signal has ended. clock: audio runs
    void abort();                                       // only while the audio task is parked

    // ── audio task, both once per block ──
    /** In front of the effects. aux: the block of the second input, or nullptr. */
    void input(float* in, float* aux, size_t frames, uint32_t rate) { if (busy()) work(0, in, aux, frames, rate); }
    /** Behind them. sub: the block of the sub (interleaved stereo), or nullptr while that output is off. */
    void output(float* main, float* sub, size_t frames, uint32_t rate) { if (busy()) work(1, main, sub, frames, rate); }

private:
    struct Order {                                      // as on the wire
        uint8_t  kind = OFF, out = BOTH, behind = 0, spare = 0;
        float    db = 0.0f, from = 0.0f, to = 0.0f;
        uint32_t ms = 0;
    };
    static_assert(sizeof(Order) == 20, "the payload of CMD_TEST");
    struct Plan { uint8_t kind = OFF, out = BOTH, behind = 0; float level = 0.0f, from = 0.0f, spanDb = 0.0f; uint32_t ms = 0; };       // spanDb: 6.02 for each octave of a sweep

    static bool valid(const Order& o, bool subOn);
    void give(const Plan& p, AudioCmdQueue* audio);

    // core 0
    std::mutex _lock;                                   // for _order
    Order      _order;
    bool       _clock = true, _told = false;

    // audio task
    bool  busy() const { return _now.kind != OFF || _waiting || _music[0] != 1.0f || _music[1] != 1.0f; }
    void  work(int place, float* a, float* b, size_t frames, uint32_t rate);
    float next(uint32_t turn);

    std::atomic<uint32_t> _running{0}, _leftMs{0};
    Plan     _now, _next;
    bool     _waiting = false;                          // _next takes over as soon as _now has faded out
    float    _gain = 0.0f;                              // fade of the signal
    float    _music[2] = { 1.0f, 1.0f };                // of the music in front of the effects, and behind them
    uint32_t _pos = 0;                                  // frames
    uint32_t _phase = 0;                                // 2^32 = one turn
    float    _turn = 0.0f;                              // of it per frame, at the end of the block before
    uint32_t _random = 1;
    float    _pink[6] = {}, _white = 0.0f;
};

extern TestSignal g_test;

#endif // TEST_SIGNAL_H

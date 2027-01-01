/**
 * @file audio_cmd_queue.h
 * @brief Core 0 -> audio task (Core 1) command queue.
 *
 * WHY
 *   Parameter setters (setBand(), setEnabled()->reset(), setLookahead(), ...)
 *   redesign filters, memset state and re-allocate delay lines. They used to run
 *   on the control/WiFi/display tasks (Core 0) while the audio task (Core 1) was
 *   inside process(): torn coefficients, state wiped mid-sample, scratchpad
 *   overwritten. This queue makes the audio task the only thread that mutates
 *   live DSP state.
 *
 * MODEL
 *   - Many producers (control task, async_tcp, display)  ->  one consumer (audio task).
 *   - Producers are serialised by a tiny spin lock (they are non-RT and may wait).
 *   - The consumer NEVER blocks: drain() is one atomic load when idle, and a
 *     bounded number of commands / bounded time per frame otherwise.
 *   - post()    : fire and forget (payload is copied into the slot).
 *   - runSync() : run a callable on the audio task and wait for completion
 *                 (used when the caller must see the result, e.g. LOAD_PRESET).
 *   - Idle fallback: if the consumer has not called drain() for STALL_US
 *     (clock absent, pipeline reinit, task suspended, not started yet) the
 *     producer applies the command itself, in order, under the same drain lock.
 *     That is exactly the pre-queue behaviour, so nothing can dead-lock.
 *
 * Header only so it can be compiled and tested on the host (-DAQ_HOST).
 */
#ifndef AUDIO_CMD_QUEUE_H
#define AUDIO_CMD_QUEUE_H

#include <stdint.h>
#include <string.h>
#include <atomic>

#ifdef AQ_HOST
  #include <chrono>
  #include <thread>
  static inline uint32_t aq_micros() {
      return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
          std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  static inline void  aq_yield()   { std::this_thread::sleep_for(std::chrono::microseconds(300)); }
  inline void* aq_task_id() { static thread_local char t; return &t; }
#else
  #include <Arduino.h>
  #include "freertos/FreeRTOS.h"
  #include "freertos/task.h"
  static inline uint32_t aq_micros() { return (uint32_t)micros(); }
  static inline void     aq_yield()  { vTaskDelay(1); }
  static inline void*    aq_task_id(){ return (void*)xTaskGetCurrentTaskHandle(); }
#endif

typedef void (*AqFn)(void* ctx, const uint8_t* payload, uint16_t len);

class AudioCmdQueue {
public:
    static constexpr uint32_t N            = 32;      // slots (power of two not required)
    static constexpr uint16_t PAYLOAD_MAX  = 72;
    // Tunables (public so host tests on slow, instrumented builds can relax them).
    uint32_t stallUs       = 100000;  // consumer silent this long => audio considered idle (>> frame period, 5-12 ms)
    uint32_t syncTimeoutUs = 150000;  // runSync(): give up waiting, cancel the slot and run inline
    uint32_t fullWaitUs    = 50000;   // post(): how long to wait for a free slot while audio is alive

    // Per-frame bounds for the audio task.
    uint8_t  maxPerFrame = 8;
    uint32_t budgetUs    = 1500;

    // ── consumer (audio task) ────────────────────────────────────────────────
    // Call once per loop iteration BEFORE the blocking I2S read. Never blocks.
    uint32_t drain() {
        _lastDrainUs.store(aq_micros(), std::memory_order_relaxed);
        _everDrained.store(true, std::memory_order_relaxed);
        if (_ring[_head.load(std::memory_order_relaxed) % N].state.load(std::memory_order_acquire) == FREE)
            return 0;                                        // fast path: nothing queued
        if (_draining.exchange(true, std::memory_order_acquire)) return 0;   // someone else is applying
        const uint32_t t0 = aq_micros();
        const uint32_t n  = drainLocked(maxPerFrame, budgetUs);
        const uint32_t dt = aq_micros() - t0;
        if (dt > _maxDrainUs.load(std::memory_order_relaxed)) _maxDrainUs.store(dt, std::memory_order_relaxed);
        _draining.store(false, std::memory_order_release);
        return n;
    }

    // ── producers (non-RT tasks) ─────────────────────────────────────────────
    // Queue a command. payload (<= PAYLOAD_MAX) is copied. Returns false if the
    // queue stayed full for FULL_WAIT_US while the audio task was alive.
    bool post(AqFn fn, void* ctx, const void* payload, uint16_t len) {
        if (len > PAYLOAD_MAX) return false;
        Guard g(this);
        if (audioIdle()) { runDirect(fn, ctx, (const uint8_t*)payload, len); return true; }
        uint32_t ticket;
        if (!enqueue(fn, ctx, payload, len, ticket)) {
            if (audioIdle()) { runDirect(fn, ctx, (const uint8_t*)payload, len); return true; }
            _dropped.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        return true;
    }

    // Run f() on the audio task and wait until it finished (or ran inline when idle).
    template <class F>
    bool runSync(F& f) {
        AqFn tramp = [](void* c, const uint8_t*, uint16_t) { (*static_cast<F*>(c))(); };
        Guard g(this);
        if (audioIdle()) { runDirect(tramp, &f, nullptr, 0); return true; }
        uint32_t ticket;
        if (!enqueue(tramp, &f, nullptr, 0, ticket)) { runDirect(tramp, &f, nullptr, 0); return true; }
        const uint32_t t0 = aq_micros();
        bool cancelTried = false;
        while ((int32_t)(_head.load(std::memory_order_acquire) - ticket) <= 0) {
            if (!cancelTried && (aq_micros() - t0) > syncTimeoutUs) {
                cancelTried = true;
                uint32_t exp = READY;
                if (_ring[ticket % N].state.compare_exchange_strong(exp, CANCELED, std::memory_order_acq_rel)) {
                    runDirect(tramp, &f, nullptr, 0);       // consumer will skip the CANCELED slot
                    _syncFallbacks.fetch_add(1, std::memory_order_relaxed);
                    return true;
                }
                // else: consumer is already running it -> keep waiting, it is short.
            }
            aq_yield();
        }
        return true;
    }

    // Run f() on the calling task while the audio task is parked. Commands of other tasks wait until it
    // is done instead of being applied in between. f() must not use the queue.
    template <class F>
    void exclusive(F& f) { Guard g(this); f(); }

    // Barrier: returns after everything queued before it has been applied.
    bool fence() { struct N0 { void operator()() {} } n; return runSync(n); }

    // True while the calling thread is executing a queued command
    // (handlers use it to suppress Serial/WebSocket/log output on the audio task).
    bool inApply() const { return _applyTask.load(std::memory_order_relaxed) == aq_task_id(); }

    // Stats
    uint32_t getMaxDrainUs()   const { return _maxDrainUs.load(std::memory_order_relaxed); }
    uint32_t getDropped()      const { return _dropped.load(std::memory_order_relaxed); }
    uint32_t getSyncFallbacks()const { return _syncFallbacks.load(std::memory_order_relaxed); }
    uint32_t getApplied()      const { return _applied.load(std::memory_order_relaxed); }
    uint32_t takeMaxDrainUs()        { return _maxDrainUs.exchange(0, std::memory_order_relaxed); }

    // test hook
    bool audioIdlePublic() const { return audioIdle(); }
    bool drainedOnce() const { return _everDrained.load(std::memory_order_relaxed); }

private:
    enum : uint32_t { FREE = 0, FILLING = 1, READY = 2, RUNNING = 3, CANCELED = 4 };

    struct Slot {
        std::atomic<uint32_t> state{FREE};
        uint16_t len = 0;
        AqFn     fn  = nullptr;
        void*    ctx = nullptr;
        uint8_t  payload[PAYLOAD_MAX];
    };

    struct Guard {
        AudioCmdQueue* q;
        explicit Guard(AudioCmdQueue* qq) : q(qq) {
            while (q->_prodLock.exchange(true, std::memory_order_acquire)) aq_yield();
        }
        ~Guard() { q->_prodLock.store(false, std::memory_order_release); }
    };

    bool audioIdle() const {
        if (!_everDrained.load(std::memory_order_relaxed)) return true;
        // The mark first, then the clock: a mark made in between would be newer than "now", and the difference huge
        const uint32_t last = _lastDrainUs.load(std::memory_order_acquire);
        return (uint32_t)(aq_micros() - last) > stallUs;
    }

    // producer lock held
    bool enqueue(AqFn fn, void* ctx, const void* payload, uint16_t len, uint32_t& ticket) {
        const uint32_t t0 = aq_micros();
        Slot& s = _ring[_tail % N];
        while (s.state.load(std::memory_order_acquire) != FREE) {
            if ((aq_micros() - t0) > fullWaitUs || audioIdle()) return false;
            aq_yield();
        }
        s.state.store(FILLING, std::memory_order_relaxed);
        s.fn = fn; s.ctx = ctx; s.len = len;
        if (len && payload) memcpy(s.payload, payload, len);
        ticket = _tail;
        _tail++;
        s.state.store(READY, std::memory_order_release);
        return true;
    }

    // Caller holds the drain lock. Applies queued slots in order.
    uint32_t drainLocked(uint32_t maxN, uint32_t budget) {
        uint32_t n = 0;
        const uint32_t t0 = aq_micros();
        while (n < maxN) {
            Slot& s = _ring[_head.load(std::memory_order_relaxed) % N];
            uint32_t st = s.state.load(std::memory_order_acquire);
            if (st == CANCELED) {
                s.state.store(FREE, std::memory_order_release);
                _head.fetch_add(1, std::memory_order_release);
                continue;
            }
            if (st != READY) break;
            uint32_t exp = READY;
            if (!s.state.compare_exchange_strong(exp, RUNNING, std::memory_order_acq_rel)) continue;
            _applyTask.store(aq_task_id(), std::memory_order_relaxed);
            s.fn(s.ctx, s.payload, s.len);
            _applyTask.store(nullptr, std::memory_order_relaxed);
            s.state.store(FREE, std::memory_order_release);
            _head.fetch_add(1, std::memory_order_release);
            _applied.fetch_add(1, std::memory_order_relaxed);
            n++;
            if (budget && (aq_micros() - t0) > budget) break;
        }
        return n;
    }

    // Producer side, audio idle: flush the queue in order, then run this one.
    void runDirect(AqFn fn, void* ctx, const uint8_t* payload, uint16_t len) {
        const uint32_t t0 = aq_micros();
        bool owned = false;
        while (!(owned = !_draining.exchange(true, std::memory_order_acquire))) {
            if ((aq_micros() - t0) > 50000) break;       // never dead-lock: old behaviour
            aq_yield();
        }
        drainLocked(N, 0);
        uint8_t tmp[PAYLOAD_MAX];
        if (len && payload) memcpy(tmp, payload, len);
        _applyTask.store(aq_task_id(), std::memory_order_relaxed);
        fn(ctx, tmp, len);
        _applyTask.store(nullptr, std::memory_order_relaxed);
        _applied.fetch_add(1, std::memory_order_relaxed);
        if (owned) _draining.store(false, std::memory_order_release);
    }

    // NOTE: only 32-bit atomics are used (native S32C1I on Xtensa); 8/16-bit atomics fall back to
    // library calls on ESP32, which we do not want on the audio path.
    Slot                  _ring[N];
    std::atomic<uint32_t> _head{0};
    uint32_t              _tail = 0;            // protected by _prodLock
    std::atomic<uint32_t> _prodLock{0};
    std::atomic<uint32_t> _draining{0};
    std::atomic<uint32_t> _everDrained{0};
    std::atomic<uint32_t> _lastDrainUs{0};
    std::atomic<void*>    _applyTask{nullptr};
    std::atomic<uint32_t> _maxDrainUs{0};
    std::atomic<uint32_t> _dropped{0};
    std::atomic<uint32_t> _syncFallbacks{0};
    std::atomic<uint32_t> _applied{0};
};

extern AudioCmdQueue g_audioCmdQ;

#endif // AUDIO_CMD_QUEUE_H

/**
 * @file encoder.h
 * @brief Quadrature rotary encoder driver (interrupt-based, with push button)
 *
 * Usage:
 *   Encoder enc;
 *   enc.init(PIN_A, PIN_B, PIN_SW);
 *
 *   // In task loop:
 *   EncoderEvent ev;
 *   enc.poll(&ev, wantDouble);
 *   if (ev != EncoderEvent::NONE) { ... }
 *
 * Button events:
 *   SW        — single click: on release, or with wantDouble DCLICK_WINDOW_MS later if there was no 2nd press
 *   SW_DOUBLE — double click: 2nd press within DCLICK_WINDOW_MS after the release (only with wantDouble)
 *   SW_HOLD3  — held ≥ 3 s (fires once, on release or at threshold)
 *   SW_HOLD5  — held ≥ 5 s (fires once, supersedes SW_HOLD3)
 */

#pragma once

#include <Arduino.h>
#include <RotaryEncoder.h>
#include "display.h"   // for EncoderEvent
#include "config.h"

class Encoder {
public:
    /**
     * Initialise encoder on two GPIO pins + switch.
     * Attaches interrupts — call once from setup() or init task.
     *
     * @param pinA  CLK pin  (any GPIO with interrupt support)
     * @param pinB  DT  pin
     * @param sw    Switch pin (active-LOW, internal pull-up)
     */
    void init(uint8_t pinA, uint8_t pinB, uint8_t sw);

    /**
     * Poll for a pending event (non-blocking).
     * Consumes one event per call.
     *
     * @param wantDouble  a double click has a meaning now: a single click then waits for a second one
     */
    void poll(EncoderEvent* event, bool wantDouble);

    /** Steps since init(), for those who do without poll(). */
    long position() const;

private:
    uint8_t _sw;

    // ── Button state machine ──────────────────────────────────────────────────
    enum class BtnState : uint8_t {
        IDLE,
        PRESSED,        // button is currently held down
        WAIT_DCLICK,    // released once, waiting to see if a 2nd press arrives
        WAIT_RELEASE,   // 2nd press of a double click is still held
    };

    BtnState     _btnState       = BtnState::IDLE;
    unsigned long _btnPressMs    = 0;   // time of last falling edge (press)
    unsigned long _btnReleaseMs  = 0;   // time of last rising edge (release)
    bool         _holdFired      = false; // prevent repeat hold events

    // Timing constants (ms)
    static constexpr uint32_t DEBOUNCE_MS      = 40;
    static constexpr uint32_t DCLICK_WINDOW_MS = 200; // max gap between two clicks, must be well above DEBOUNCE_MS
    static constexpr uint32_t HOLD3_MS         = 3000;
    static constexpr uint32_t HOLD5_MS         = 5000;

    // Queued button event (one slot; processed next poll())
    EncoderEvent _pendingBtn = EncoderEvent::NONE;
};
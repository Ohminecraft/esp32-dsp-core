/**
 * @file encoder.cpp
 * @brief Quadrature rotary encoder driver implementation
 */

#include "encoder.h"

RotaryEncoder* encoder = nullptr;

void IRAM_ATTR checkPosition() {
    encoder->tick();
}

void Encoder::init(uint8_t pinA, uint8_t pinB, uint8_t sw) {
    _sw = sw;
    pinMode(sw, INPUT_PULLUP);

    #if defined(ENCODER_EC11_BLUEPCB)
        encoder = new RotaryEncoder(pinA, pinB, RotaryEncoder::LatchMode::FOUR3);
    #elif defined(ENCODER_EC11_BLACKPCB)
        encoder = new RotaryEncoder(pinA, pinB, RotaryEncoder::LatchMode::TWO03);
    #else
        encoder = new RotaryEncoder(pinA, pinB, RotaryEncoder::LatchMode::FOUR3);
    #endif
    attachInterrupt(digitalPinToInterrupt(pinA), checkPosition, CHANGE);
    attachInterrupt(digitalPinToInterrupt(pinB), checkPosition, CHANGE);
}

long Encoder::position() const { return encoder ? encoder->getPosition() : 0; }

void Encoder::poll(EncoderEvent* event, bool wantDouble) {
    // ── Rotary position tracking ──────────────────────────────────────────────
    static int           lastPos             = 0;
    static int           posDifference       = 0;
    static unsigned long lastEncoderMoveMs   = 0;
    static unsigned long lastRotaryEventMs   = 0; // throttle: gap after button

    unsigned long now = millis();
    int newPos = encoder->getPosition();

    if (newPos != lastPos) {
        posDifference += (newPos - lastPos);
        lastPos        = newPos;
        lastEncoderMoveMs = now;
    } else if (posDifference != 0 && now - lastEncoderMoveMs > 3) { 
        // Stale queued steps — drop them
        posDifference = 0;
    }

    // ── Deliver any queued button event first ─────────────────────────────────
    if (_pendingBtn != EncoderEvent::NONE) {
        *event       = _pendingBtn;
        _pendingBtn  = EncoderEvent::NONE;
        posDifference = 0;          // discard accidental rotation during press
        lastRotaryEventMs = now;
        return;
    }

    // ── Button state machine ──────────────────────────────────────────────────
    bool pressed = (digitalRead(_sw) == LOW);

    switch (_btnState) {

    case BtnState::IDLE:
        if (pressed) {
            if (now - _btnReleaseMs < DEBOUNCE_MS) break; // glitch
            _btnState   = BtnState::PRESSED;
            _btnPressMs = now;
            _holdFired  = false;
            // Fire SW_PRESS immediately so the display can arm timers on button-down.
            // This event does NOT replace SW / SW_DOUBLE / SW_HOLD* — those still fire
            // on release / at threshold as normal.
            _pendingBtn = EncoderEvent::SW_PRESS;
        }
        break;

    case BtnState::PRESSED:
        if (!pressed) {
            // Released — decide single vs first-of-double
            unsigned long holdDur = now - _btnPressMs;
            if (holdDur < DEBOUNCE_MS) break;   // contact bounce, not a release
            _btnReleaseMs = now;
            if (holdDur >= HOLD5_MS) {
                // Hold-5 fires on release (we already fired it while held, see below)
                // No-op here: event was already queued while pressed
            } else if (holdDur >= HOLD3_MS) {
                // Hold-3 fires on release if not already fired
                if (!_holdFired) {
                    _pendingBtn = EncoderEvent::SW_HOLD3;
                    _holdFired  = true;
                }
            } else if (wantDouble) {
                // Normal release — wait to see if double-click follows
                _btnState      = BtnState::WAIT_DCLICK;
                _pendingBtn    = EncoderEvent::SW_RELEASE;
            } else {
                _pendingBtn    = EncoderEvent::SW;
            }
            if (_btnState == BtnState::PRESSED) _btnState = BtnState::IDLE;
        } else {
            // Still held — check hold thresholds (fire once)
            unsigned long holdDur = now - _btnPressMs;
            if (!_holdFired && holdDur >= HOLD5_MS) {
                _pendingBtn = EncoderEvent::SW_HOLD5;
                _holdFired  = true;
            }
            // Note: SW_HOLD3 fires on release (lines 76-81) if duration is 3-5s
        }
        break;

    case BtnState::WAIT_DCLICK:
        if (pressed && (now - _btnReleaseMs >= DEBOUNCE_MS)) {
            // Second press arrived → double click
            _pendingBtn = EncoderEvent::SW_DOUBLE;
            _btnState   = BtnState::WAIT_RELEASE;
            _btnPressMs = now;
        } else if (now - _btnReleaseMs >= DCLICK_WINDOW_MS) {
            // Window expired — confirm single click
            _pendingBtn = EncoderEvent::SW;
            _btnState   = BtnState::IDLE;
        }
        break;

    case BtnState::WAIT_RELEASE:
        if (!pressed && now - _btnPressMs >= DEBOUNCE_MS) {
            _btnReleaseMs = now;
            _btnState     = BtnState::IDLE;
        }
        break;
    }

    // ── Deliver rotation events ───────────────────────────────────────────────
    // Suppress rotation briefly after a button event to avoid mis-clicks
    if (now - lastRotaryEventMs < 10) { 
        *event = EncoderEvent::NONE;
        return;
    }

    if (posDifference > 0) {
        *event = EncoderEvent::CW;
        posDifference--;
        lastRotaryEventMs = now;
    } else if (posDifference < 0) {
        *event = EncoderEvent::CCW;
        posDifference++;
        lastRotaryEventMs = now;
    } else {
        *event = EncoderEvent::NONE;
    }
}
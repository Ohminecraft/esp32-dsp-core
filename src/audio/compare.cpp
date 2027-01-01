/** @file compare.cpp — see compare.h */
#include "compare.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>

#include "../control/uart_protocol.h"
#include "../effects/dsp_pipeline.h"
#include "../utils/audio_cmd_queue.h"
#include "../utils/fixed_math.h"

Compare g_compare;

namespace {
constexpr int   SETTLE    = 3;                  // steps of 100 ms after a change: filters, glides and lookahead
constexpr int   ENOUGH    = 3;                  // steps until a setting is known
constexpr float KEEP      = 0.99501f;           // per step: 20 s
constexpr float QUIET     = 1e-7f;              // -70 LUFS: nothing to be learnt from
constexpr float NOTHING   = 1e-10f;             // an output that is muted
constexpr float SILENT    = 1e-4f;              // gain of MM Param Gain
constexpr float FADE_S    = 0.02f;              // from silence to full level
constexpr int   HUSH_S    = 5;

void planar(const float* x, const float* more, float* l, float* r, size_t frames) {
    for (size_t i = 0; i < frames; i++) { l[i] = x[2 * i]; r[i] = x[2 * i + 1]; }
    if (more) for (size_t i = 0; i < frames; i++) { l[i] += more[2 * i]; r[i] += more[2 * i + 1]; }
}
}

// ── Control task ────────────────────────────────────────────────────────────

void Compare::give(uint8_t slot, uint8_t flags, AudioCmdQueue* audio, int32_t rate) {
    struct Give {
        Compare* c; uint8_t slot, flags; int32_t rate;
        void operator()() {
            if (slot != OFF && !c->running()) {
                c->restart(rate);
                c->_slots[0] = c->_slots[1] = Slot();
                c->_known = 0;
            }
            if (slot != OFF && (flags & NEW)) {
                c->_slots[slot - 1] = Slot();
                c->_known = c->_known & ~slot;          // bit 0 is A, bit 1 is B
            }
            c->_slot     = slot;
            c->_hushLeft = slot != OFF && (flags & HUSH) ? HUSH_S * rate : 0;
            c->_wait     = SETTLE;
            c->_edited   = false;
        }
    } f{ this, slot, flags, rate };
    if (audio) audio->runSync(f); else f();
}

void Compare::command(const UartCommand& cmd, UartProtocol& uart, AudioCmdQueue* audio, int32_t rate) {
    _heard = millis();
    if (cmd.dataLen) {
        const bool ok = cmd.dataLen >= 2 && cmd.data[0] <= B && !(cmd.data[1] & ~(HUSH | NEW));
        if (ok) give(cmd.data[0], cmd.data[1], audio, rate);
        uart.sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
    }
    report(uart);
}

void Compare::report(UartProtocol& uart) {
    uint8_t p[16] = {};
    if (running()) {
        p[0] = _slot;
        p[1] = _known;
        const float v[3] = { p[1] & 1 ? _adds[0].load() : 0.0f, p[1] & 2 ? _adds[1].load() : 0.0f, _trimDb };
        memcpy(p + 4, v, sizeof(v));
    }
    uart.sendFrame(CMD_COMPARE_REPORT, MODULE_ID_SYSTEM, p, sizeof(p));
}

void Compare::service(AudioCmdQueue* audio) {
    if (running() && millis() - _heard > ALONE_MS) give(OFF, 0, audio, _rate);
}

void Compare::restart(int32_t rate) {
    _rate = rate;
    _in.design(rate);   _in.reset();
    _main.design(rate); _main.reset();
    _sub.design(rate);  _sub.reset();
    _power = _subPower = 0.0f;
    _wait  = SETTLE;
}

// ── Audio task ──────────────────────────────────────────────────────────────

void Compare::measure(const float* in, const float* aux, size_t frames, SharedScratchpad& pad, float volume) {
    float* const l = pad.buf1; float* const r = l + frames;
    planar(in, aux, l, r, frames);
    _volume = volume;
    _in.block(l, r, pad.buf2, pad.buf2 + frames, (int)frames, 1.0f, [this](float power) { _power = power; });
}

/** After each 100 ms: what the setting that runs adds to the music. */
void Compare::step(float out, bool settled) {
    const int   i      = _slot - 1;
    const float volume = _volume;
    const bool  steady = volume > SILENT && fabsf(volume - _volumeBefore) <= 1e-3f * volume;
    _volumeBefore = volume;
    if (_hushLeft > 0) return;                          // what is set now belongs to the other setting
    if (_edited.exchange(false)) { _slots[i] = Slot(); _wait = SETTLE; }        // the old value counts until there is a new one
    if (!settled || !steady) { _wait = SETTLE; return; }
    if (_wait > 0) { _wait--; return; }
    if (!(_power > QUIET)) return;
    if (!(out > NOTHING)) { _main.reset(); _sub.reset(); return; }              // also a NaN that has got into the filters

    Slot& s = _slots[i];
    s.in  = s.in  * KEEP + _power * volume * volume;
    s.out = s.out * KEEP + out;
    if (s.steps < ENOUGH && ++s.steps < ENOUGH) return;
    _adds[i] = 0.5f * exact_linear_to_db(s.out / s.in);
    _known   = _known | (1 << i);
}

void Compare::work(float* main, float* sub, size_t frames, SharedScratchpad& pad, bool settled) {
    if (running()) {
        float* const l = pad.buf1; float* const r = l + frames;
        if (sub) {
            planar(sub, nullptr, l, r, frames);
            _sub.block(l, r, pad.buf2, pad.buf2 + frames, (int)frames, 1.0f, [this](float power) { _subPower = power; });
        } else _subPower = 0.0f;
        planar(main, nullptr, l, r, frames);
        _main.block(l, r, pad.buf2, pad.buf2 + frames, (int)frames, 1.0f, [this, settled](float power) { step(power + _subPower, settled); });

        float trim = 0.0f;
        if (_known == 3) { const float a = _adds[0], b = _adds[1]; trim = fmaxf(-TRIM_MAX, fminf(a, b) - (_slot == A ? a : b)); }
        if (trim != _trimDb) { _trimDb = trim; _wanted = exact_db_to_gain(trim); }
    } else { _trimDb = 0.0f; _wanted = 1.0f; }

    const float want = _hushLeft > 0 ? 0.0f : _wanted;
    if (_hushLeft > 0 && (_hushLeft -= (int32_t)frames) <= 0) _wait = SETTLE;   // the app never came back to it
    if (_gain == 1.0f && want == 1.0f) return;
    const float most = (float)frames / (FADE_S * (float)_rate);
    const float to   = fminf(_gain + most, fmaxf(_gain - most, want));
    const float by   = (to - _gain) / (float)frames;
    float g = _gain;
    for (size_t i = 0; i < 2 * frames; i += 2) {
        g += by;
        main[i] *= g; main[i + 1] *= g;
        if (sub) { sub[i] *= g; sub[i + 1] *= g; }
    }
    _gain = to;
}

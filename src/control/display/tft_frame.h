/**
 * @file tft_frame.h
 * @brief The picture as it is on the TFT, in the PSRAM.
 *
 * LVGL draws a change in strips. Sent one by one they are seen to come in from top to bottom, as slowly as they are drawn. So they are
 * put in here, and when the change is complete, only the pixels that are different go to the panel, one piece right after the other.
 */
#ifndef TFT_FRAME_H
#define TFT_FRAME_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <stddef.h>

class TftFrame {
public:
    static constexpr int W = 320, H = 240;
    struct Rect { int x0, y0, x1, y1; };

    /** 150 KB. false: no PSRAM. Nobody knows what the panel shows at first, so the first time everything is different. */
    bool begin();
    bool there() const { return _px; }
    /** A rectangle that was drawn. */
    void put(int x0, int y0, int x1, int y1, const uint16_t* px);
    /** Copies the next piece for the panel, at most `room` pixels (at least a line), and counts it as sent. false: there is none. */
    bool next(Rect& r, uint16_t* to, size_t room);

private:
    static constexpr int COMMANDS = 250;                    // pixels that go in the time that it takes to begin another rectangle
    uint16_t* _px = nullptr;
    int16_t   _from[H], _to[H];                             // what is different in each line; _to < _from: nothing
};

#endif // HAS_DISPLAY
#endif // TFT_FRAME_H

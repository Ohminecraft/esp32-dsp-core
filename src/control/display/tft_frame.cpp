/** @file tft_frame.cpp — see tft_frame.h */
#include "tft_frame.h"

#ifdef HAS_DISPLAY

#include <string.h>
#include "../../utils/psram.h"

bool TftFrame::begin() {
    if (!_px) _px = (uint16_t*)PSRAM_MALLOC(W * H * sizeof(uint16_t));
    if (!_px) return false;
    memset(_px, 0, W * H * sizeof(uint16_t));
    for (int y = 0; y < H; y++) { _from[y] = 0; _to[y] = W - 1; }
    return true;
}

void TftFrame::put(int x0, int y0, int x1, int y1, const uint16_t* px) {
    const int w = x1 - x0 + 1;
    for (int y = y0; y <= y1; y++, px += w) {
        uint16_t* is = _px + y * W + x0;
        int a = 0, b = w - 1;
        while (a < w && is[a] == px[a]) a++;
        if (a == w) continue;
        while (is[b] == px[b]) b--;
        memcpy(is + a, px + a, (size_t)(b - a + 1) * sizeof(uint16_t));
        const bool clean = _to[y] < _from[y];
        if (clean || x0 + a < _from[y]) _from[y] = (int16_t)(x0 + a);
        if (clean || x0 + b > _to[y])   _to[y]   = (int16_t)(x0 + b);
    }
}

bool TftFrame::next(Rect& r, uint16_t* to, size_t room) {
    int y = 0;
    while (y < H && _to[y] < _from[y]) y++;
    if (y == H) return false;
    r = { _from[y], y, _to[y], y };
    // The lines below belong to it as long as that costs less than a rectangle of their own
    for (y++; y < H && _to[y] >= _from[y]; y++) {
        const int x0 = _from[y] < r.x0 ? _from[y] : r.x0, x1 = _to[y] > r.x1 ? _to[y] : r.x1, lines = y - r.y0;
        const int all = (x1 - x0 + 1) * (lines + 1), apart = (r.x1 - r.x0 + 1) * lines + _to[y] - _from[y] + 1;
        if ((size_t)all > room || all - apart > COMMANDS) break;
        r = { x0, r.y0, x1, y };
    }
    const size_t w = (size_t)(r.x1 - r.x0 + 1);
    for (y = r.y0; y <= r.y1; y++, to += w) { memcpy(to, _px + y * W + r.x0, w * sizeof(uint16_t)); _from[y] = 0; _to[y] = -1; }
    return true;
}

#endif // HAS_DISPLAY

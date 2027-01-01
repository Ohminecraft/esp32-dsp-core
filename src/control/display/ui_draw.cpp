/** @file ui_draw.cpp — see ui_draw.h */
#include "ui_draw.h"

#ifdef HAS_DISPLAY

#include <math.h>
#include <string.h>

namespace ui {
static lv_color_t rgb(uint32_t c) { return lv_color_hex(c); }
/** Whether any of it lies in the piece that is drawn now. LVGL would find that out as well, but only after it has made a task of it. */
static bool seen(const lv_layer_t* layer, const lv_area_t& a, int more = 0) {
    const lv_area_t& c = layer->_clip_area;
    return a.y1 - more <= c.y2 && a.y2 + more >= c.y1 && a.x1 - more <= c.x2 && a.x2 + more >= c.x1;
}

int textWidth(const lv_font_t& font, const char* s) {
    lv_point_t p;
    lv_text_get_size(&p, s, &font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return p.x;
}

int Ink::text(const lv_font_t& font, const char* s, int px, int base, uint32_t color, Align a, int maxW) const {
    char cut[64];
    int w = textWidth(font, s);
    if (maxW > 0 && w > maxW) {
        size_t n = strlen(s);
        if (n > sizeof(cut) - 4) n = sizeof(cut) - 4;
        memcpy(cut, s, n);
        do {
            while (n > 0 && ((uint8_t)cut[n - 1] & 0xC0) == 0x80) n--;      // a whole character of UTF-8
            if (n > 0) n--;
            while (n > 0 && cut[n - 1] == ' ') n--;
            memcpy(cut + n, "\xE2\x80\xA6", 4);
            w = textWidth(font, cut);
        } while (n > 0 && w > maxW);
        s = cut;
    }
    const int left = a == LEFT ? px : a == RIGHT ? px - w : px - w / 2, top = base - (font.line_height - font.base_line);
    const lv_area_t at = { x + left, y + top, x + left + w + 2, y + top + font.line_height - 1 };
    if (!seen(layer, at, 4)) return w;                      // a letter may stick out a little
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.font = &font;
    d.color = rgb(color);
    d.text = s;
    d.text_local = 1;
    lv_draw_label(layer, &d, &at);
    return w;
}

void Ink::icon(uint16_t code, int px, int cy, uint32_t color, Align a, bool big) const {
    const char s[4] = { (char)(0xE0 | code >> 12), (char)(0x80 | ((code >> 6) & 63)), (char)(0x80 | (code & 63)), 0 };
    const lv_font_t& f = big ? ui_font_icons_big : ui_font_icons;
    text(f, s, px, cy + (f.line_height + 1) / 2 - f.base_line, color, a);
}

void Ink::box(int px, int py, int w, int h, uint32_t color, int radius, uint8_t opa) const {
    const lv_area_t at = { x + px, y + py, x + px + w - 1, y + py + h - 1 };
    if (!seen(layer, at)) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = rgb(color);
    d.bg_opa = opa;
    d.radius = radius;
    lv_draw_rect(layer, &d, &at);
}

void Ink::frame(int px, int py, int w, int h, uint32_t color, int radius, int width) const {
    const lv_area_t at = { x + px, y + py, x + px + w - 1, y + py + h - 1 };
    if (!seen(layer, at)) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = 0;
    d.border_color = rgb(color);
    d.border_opa = 255;
    d.border_width = width;
    d.radius = radius;
    lv_draw_rect(layer, &d, &at);
}

void Ink::dot(int cx, int cy, int r, uint32_t color) const { box(cx - r, cy - r, 2 * r + 1, 2 * r + 1, color, LV_RADIUS_CIRCLE); }

// ── Curves: straight into the picture ──
static uint16_t to565(uint32_t c) { return (uint16_t)((c >> 8 & 0xF800) | (c >> 5 & 0x07E0) | (c >> 3 & 0x001F)); }
static inline uint16_t mix(uint32_t fgSpread, uint16_t bg, int a /* 0..32 */) {
    uint32_t b = (bg | (uint32_t)bg << 16) & 0x07E0F81F;
    b = (b + ((fgSpread - b) * (uint32_t)a >> 5)) & 0x07E0F81F;
    return (uint16_t)(b | b >> 16);
}
static uint32_t spread(uint32_t c) { const uint32_t p = to565(c); return (p | p << 16) & 0x07E0F81F; }

struct Pixels { uint8_t* row0; uint32_t stride; int x1, y1, x2, y2; };       // the clip of this call, absolute; row0 at (0, 0) of the screen
static bool pixels(lv_layer_t* layer, int x1, int y1, int x2, int y2, Pixels& p) {
    const lv_area_t& c = layer->_clip_area;
    p.x1 = LV_MAX(x1, c.x1); p.y1 = LV_MAX(y1, c.y1); p.x2 = LV_MIN(x2, c.x2); p.y2 = LV_MIN(y2, c.y2);
    if (p.x1 > p.x2 || p.y1 > p.y2 || layer->color_format != LV_COLOR_FORMAT_RGB565) return false;
    p.stride = layer->draw_buf->header.stride;
    p.row0 = layer->draw_buf->data - layer->buf_area.y1 * (int)p.stride - layer->buf_area.x1 * 2;
    return true;
}
int heightAt(const int16_t* y, int n, int step, int col) {
    const int i = col / step, r = col - i * step;
    if (i >= n - 1) return y[n - 1];
    return y[i] + (y[i + 1] - y[i]) * r / step;
}

void Ink::curve(int px, int py, int h, const Curve& c) const {
    Pixels p;
    const int left = x + px, top = y + py, w = (c.n - 1) * c.step + 1;
    if (!pixels(layer, left, top, left + w - 1, top + h - 1, p)) return;
    lv_draw_dispatch();
    const uint32_t ink = spread(c.color);
    const int fill = c.fill * 32 / 255, stride = (int)p.stride / 2;
    uint32_t in = 0x10000, out = 0;                         // deep below the line all pixels are the same
    for (int col = p.x1; col <= p.x2; col++) {
        const int at = heightAt(c.y, c.n, c.step, col - left) + top * 16;
        // At the corner of a steep edge the line goes no further than the curve itself does close by
        const int a1 = heightAt(c.y, c.n, c.step, LV_MAX(col - left - 2, 0)) + top * 16, a2 = heightAt(c.y, c.n, c.step, LV_MIN(col - left + 2, w - 1)) + top * 16;
        int up = at - LV_MIN3(at, a1, a2) + c.width16 / 2, down = LV_MAX3(at, a1, a2) - at + c.width16 / 2, r = p.y1;
        uint16_t* q = (uint16_t*)(p.row0 + col * 2) + r * stride;
        if (r * 16 - at <= down) {                                            // else the line is above the clip
            const int slope = heightAt(c.y, c.n, c.step, LV_MIN(col - left + 1, w - 1)) - heightAt(c.y, c.n, c.step, LV_MAX(col - left - 1, 0));     // over 2 px
            const float s = slope / 32.0f;
            const int half = (int)(c.width16 * 0.5f * sqrtf(1.0f + s * s));   // thickness as it is cut by this column
            up = LV_MIN(half, up); down = LV_MIN(half, down);
            const int from = LV_MAX(r, (at - up) / 16 - 1);
            for (q += (from - r) * stride, r = from; r <= p.y2; r++, q += stride) {
                const int d = r * 16 + 8 - at;                                // from the line to the middle of the pixel
                if (d > down + 8 && d > 8) break;
                int a = (d < 0 ? up + d : down - d) + 8;                      // covered by the line, of 16
                a = a < 0 ? 0 : a > 16 ? 16 : a;
                const int under = d > 8 ? 16 : d < -8 ? 0 : d + 8;            // covered by what is below it
                const int f = fill * under >> 4;
                a = LV_MAX(a * 2, f);
                if (a) *q = mix(ink, *q, a);
                else if (d > 0 && !fill) break;
            }
        }
        if (fill) for (int n = p.y2 - r + 1; n > 0; n--, q += stride) {
            const uint32_t is = *q;
            if (is != in) { in = is; out = mix(ink, (uint16_t)is, fill); }
            *q = (uint16_t)out;
        }
    }
}

void Ink::level(int px, int py, int h, const int16_t* yy, int n, int step, int down16, uint32_t color, uint8_t opa, uint8_t opaTop, int from0) const {
    static constexpr int ROWS = 240;
    Pixels p;
    const int left = x + px, top = y + py, w = (n - 1) * step + 1;
    if (!pixels(layer, left, top, left + w - 1, top + h - 1, p) || p.y2 - p.y1 >= ROWS) return;
    lv_draw_dispatch();
    const uint32_t ink = spread(color);
    const int stride = (int)p.stride / 2;
    uint8_t  part[ROWS];
    uint16_t out[ROWS];                                     // what becomes of `in` in each row: nearly all pixels below the line are the same
    uint32_t in = 0x10000;                                  // no pixel yet
    for (int r = p.y1; r <= p.y2; r++) {
        const int up = h - 1 - LV_MAX(r - top, from0), all = LV_MAX(h - 1 - from0, 1);
        part[r - p.y1] = (uint8_t)((opa + (opaTop - opa) * up / all) * 32 / 255);
    }
    for (int col = p.x1; col <= p.x2; col++) {
        const int at = heightAt(yy, n, step, col - left) + top * 16 + down16;
        int r = LV_MAX(p.y1, at / 16);
        if (r > p.y2) continue;
        uint16_t* q = (uint16_t*)(p.row0 + col * 2) + r * stride;
        for (; r <= p.y2 && (r + 1) * 16 - at < 16; r++, q += stride) *q = mix(ink, *q, part[r - p.y1] * ((r + 1) * 16 - at) >> 4);
        if (in == 0x10000 && r + 2 <= p.y2) { in = *(q + 2 * stride); for (int i = 0; i <= p.y2 - p.y1; i++) out[i] = mix(ink, (uint16_t)in, part[i]); }
        for (int i = r - p.y1, n = p.y2 - r + 1; n > 0; n--, i++, q += stride) { const uint32_t is = *q; *q = is == in ? out[i] : mix(ink, (uint16_t)is, part[i]); }
    }
}
}

#endif // HAS_DISPLAY

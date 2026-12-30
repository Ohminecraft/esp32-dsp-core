/** @file touch_setup.cpp — see touch_setup.h */
#include "touch_setup.h"

#ifdef HAS_DISPLAY

#include <Arduino.h>
#include <algorithm>
#include <math.h>
#include <nvs_flash.h>
#include "pin_config.h"
#include "../../utils/crc16.h"
#include "../../utils/debug_log.h"

#define TAG "TOUCH"

static constexpr int   W = 320, H = 240, INSET = 30;        // px
static constexpr float SPAN = 4.0f * 400.0f * 400.0f;       // of the four readings of an axis: at least 400 to each side of their middle
static constexpr float OFF = 5.0f;                          // px. One cross missed by d is d / 4 at each of them

struct Stored { uint8_t version, turned; uint16_t crc; float m[6]; };        // turned: TFT_UPSIDE_DOWN of that time
static uint16_t crcOf(const Stored& s) { return blobCrc((const uint8_t*)s.m, sizeof(s.m), blobCrc(&s.version, 2)); }

TouchSetup::Point TouchSetup::cross(int i) { return { i == 1 || i == 2 ? W - 1 - INSET : INSET, i >= 2 ? H - 1 - INSET : INSET }; }

void TouchSetup::load() {
    Stored s;
    size_t n = sizeof(s);
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READONLY, &h) != ESP_OK) return;
    const bool ok = nvs_get_blob(h, "touch", &s, &n) == ESP_OK && n == sizeof(s) && s.version == 1 && s.crc == crcOf(s);
    nvs_close(h);
    if (!ok) return;
    if (s.turned != TFT_UPSIDE_DOWN) {                      // the picture was turned since then, the panel not
        for (float& m : s.m) m = -m;
        s.m[2] += W - 1;
        s.m[5] += H - 1;
    }
    memcpy(_m, s.m, sizeof(_m));
    _known = true;
}

void TouchSetup::store() const {
    Stored s = { 1, TFT_UPSIDE_DOWN, 0, {} };
    memcpy(s.m, _m, sizeof(_m));
    s.crc = crcOf(s);
    nvs_handle_t h;
    if (nvs_open("sys", NVS_READWRITE, &h) != ESP_OK) { LOG_WARN(TAG, "not saved: nvs_open failed"); return; }
    if (nvs_set_blob(h, "touch", &s, sizeof(s)) != ESP_OK || nvs_commit(h) != ESP_OK) LOG_WARN(TAG, "not saved");
    nvs_close(h);
}

TouchSetup::Point TouchSetup::place(int rawX, int rawY) const {
    const long x = lroundf(_m[0] * rawX + _m[1] * rawY + _m[2]), y = lroundf(_m[3] * rawX + _m[4] * rawY + _m[5]);
    return { (int)constrain(x, 0, W - 1), (int)constrain(y, 0, H - 1) };
}

void TouchSetup::start() {
    _step = _n = 0;
    _wait = true;
}

static int middle(int16_t* v, int n) { std::sort(v, v + n); return v[n / 2]; }

TouchSetup::Result TouchSetup::finger(bool down, int rawX, int rawY) {
    if (down) {
        if (_wait || _n >= SKIP + MANY) return GOES_ON;
        if (_n >= SKIP) { _x[_n - SKIP] = (int16_t)rawX; _y[_n - SKIP] = (int16_t)rawY; }
        _n++;
        return GOES_ON;
    }
    const int n = _n - SKIP;
    _wait = false;
    _n = 0;
    if (n < FEW) return GOES_ON;                            // only brushed
    _raw[_step] = { middle(_x, n), middle(_y, n) };
    if (++_step < CROSSES) return GOES_ON;
    _step = 0;
    if (!fit()) return AGAIN;
    store();
    return DONE;
}

/** The plane through the four crosses with the least squares. Covers exchanged and mirrored axes, and a panel that sits askew. */
bool TouchSetup::fit() {
    float mx = 0.0f, my = 0.0f, xx = 0.0f, yy = 0.0f, xy = 0.0f, u[2][2] = {}, mid[2] = {}, m[6];
    for (const Point& p : _raw) { mx += p.x / (float)CROSSES; my += p.y / (float)CROSSES; }
    for (int i = 0; i < CROSSES; i++) {
        const float dx = _raw[i].x - mx, dy = _raw[i].y - my, to[2] = { (float)cross(i).x, (float)cross(i).y };
        xx += dx * dx; yy += dy * dy; xy += dx * dy;
        for (int k = 0; k < 2; k++) { u[k][0] += dx * to[k]; u[k][1] += dy * to[k]; mid[k] += to[k] / CROSSES; }
    }
    const float det = xx * yy - xy * xy;
    if (xx < SPAN || yy < SPAN || det < 0.5f * xx * yy) return false;
    for (int k = 0; k < 2; k++) {
        m[3 * k]     = (u[k][0] * yy - u[k][1] * xy) / det;
        m[3 * k + 1] = (u[k][1] * xx - u[k][0] * xy) / det;
        m[3 * k + 2] = mid[k] - m[3 * k] * mx - m[3 * k + 1] * my;
    }
    for (int i = 0; i < CROSSES; i++) {
        const float dx = m[0] * _raw[i].x + m[1] * _raw[i].y + m[2] - cross(i).x, dy = m[3] * _raw[i].x + m[4] * _raw[i].y + m[5] - cross(i).y;
        if (dx * dx + dy * dy > OFF * OFF) return false;
    }
    memcpy(_m, m, sizeof(_m));
    _known = true;
    LOG_INFO(TAG, "Set up: x %.4f %.4f %.1f, y %.4f %.4f %.1f", m[0], m[1], m[2], m[3], m[4], m[5]);
    return true;
}

#endif // HAS_DISPLAY

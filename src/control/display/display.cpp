/** @file display.cpp — see display.h. LVGL on the panel, the knob and the finger, the backlight, the buttons for the Bluetooth module */
#include "display.h"

#ifdef HAS_DISPLAY

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <lvgl.h>
#include <string.h>

#include "battery_monitor.h"
#include "encoder.h"
#include "menu.h"
#include "pin_config.h"
#include "st7789.h"
#include "tft_frame.h"
#include "touch.h"
#include "ui.h"
#include "../bt_at.h"
#include "../panel.h"
#include "../system_control.h"
#include "../../utils/debug_log.h"

#define TAG "TFT"

// ── Memory of LVGL ──────────────────────────────────────────────────────────
// Objects and the QR code go into the PSRAM, the internal heap belongs to the effects
extern "C" {
void  lv_mem_init(void) {}
void  lv_mem_deinit(void) {}
void* lv_malloc_core(size_t n) { return heap_caps_malloc_prefer(n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT); }
void* lv_realloc_core(void* p, size_t n) { return heap_caps_realloc_prefer(p, n, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_DEFAULT); }
void  lv_free_core(void* p) { heap_caps_free(p); }
void  lv_mem_monitor_core(lv_mem_monitor_t* m) { memset(m, 0, sizeof(*m)); }
lv_result_t lv_mem_test_core(void) { return LV_RESULT_OK; }
lv_mem_pool_t lv_mem_add_pool(void*, size_t) { return nullptr; }
void  lv_mem_remove_pool(lv_mem_pool_t) {}
}

static St7789  s_panel;
static TftFrame s_frame;
static Touch   s_touch;
static Encoder s_encoder;
static Menu    s_menu;
static Ui      s_ui;

// ── Buttons for the Bluetooth module ────────────────────────────────────────

#ifdef USING_AT_COMMAND_FOR_BT

void Menu::bluetooth(Bluetooth what) {
    static const char* const LINE[] = { AT_CMD_VOL_DOWN, AT_CMD_PAUSE, AT_CMD_VOL_UP, AT_CMD_BT_KICK };
    BtAt::write((const uint8_t*)LINE[what], strlen(LINE[what]));
}
static void beginButtons() { BtAt::begin(); }
static void serviceButtons(uint32_t) {}

#else   // pulses on pins that stand for its buttons

static constexpr struct { uint8_t pin; uint16_t ms; } BUTTON[] = {
    { TRIGGER_VOL_DOWN_GPIO_PIN, TRIGGER_VOL_DOWN_DURATION_MS }, { TRIGGER_PAUSE_GPIO_PIN, TRIGGER_PAUSE_DURATION_MS },
    { TRIGGER_VOL_UP_GPIO_PIN, TRIGGER_VOL_UP_DURATION_MS }, { TRIGGER_BT_KICK_GPIO_PIN, TRIGGER_BT_KICK_DURATION_MS },
};
static int      s_button = -1;
static uint32_t s_buttonMs = 0;

void Menu::bluetooth(Bluetooth what) {
    if (s_button >= 0) return;                              // one at a time
    s_button = what;
    s_buttonMs = millis();
    digitalWrite(BUTTON[what].pin, TRIGGER_GPIO_ACTIVE_LEVEL);
}
static void beginButtons() { for (const auto& b : BUTTON) { pinMode(b.pin, OUTPUT); digitalWrite(b.pin, !TRIGGER_GPIO_ACTIVE_LEVEL); } }
static void serviceButtons(uint32_t now) {
    if (s_button < 0 || now - s_buttonMs < BUTTON[s_button].ms) return;
    digitalWrite(BUTTON[s_button].pin, !TRIGGER_GPIO_ACTIVE_LEVEL);
    s_button = -1;
}

#endif

// ── LVGL ────────────────────────────────────────────────────────────────────

static constexpr size_t PIXELS = St7789::W * 16;            // of the drawing buffer, 10 KB. When a change is drawn, its halves take turns: one is filled while the other is sent
static uint16_t* s_buf = nullptr;
static volatile uint32_t s_sendUs = 0;
static bool s_drawn = false;                                // LVGL has drawn something in this pass

static void sendFrame() {
    const uint32_t from = micros();
    uint16_t* half = s_buf;
    bool sending = false;
    for (TftFrame::Rect r; s_frame.next(r, half, PIXELS / 2); half = half == s_buf ? s_buf + PIXELS / 2 : s_buf) {
        if (sending) s_panel.wait();
        s_panel.send(r.x0, r.y0, r.x1, r.y1, half);
        sending = true;
    }
    if (sending) s_panel.wait();
    s_sendUs = s_sendUs + (micros() - from);
}

/** LVGL has drawn a strip. Nothing goes to the panel before the whole change is there. */
static void flush(lv_display_t* d, const lv_area_t* r, uint8_t* px) {
    s_drawn = true;
    if (!s_frame.there()) { s_panel.send(r->x1, r->y1, r->x2, r->y2, (uint16_t*)px); s_panel.wait(); }
    else {
        s_frame.put(r->x1, r->y1, r->x2, r->y2, (const uint16_t*)px);
        if (lv_display_flush_is_last(d)) sendFrame();
    }
    lv_display_flush_ready(d);
}

static bool beginScreen(lv_indev_t*& finger) {
    static constexpr size_t BYTES = PIXELS * 2;
    s_buf = (uint16_t*)heap_caps_aligned_alloc(64, BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!s_buf || !s_panel.begin(BYTES)) return false;
    if (!s_frame.begin()) LOG_WARN(TAG, "No PSRAM for the picture: changes are seen as they are drawn");
    lv_init();
    lv_tick_set_cb([]() -> uint32_t { return millis(); });
    lv_display_t* d = lv_display_create(St7789::W, St7789::H);
    if (!d) return false;
    lv_display_set_flush_cb(d, flush);
    lv_display_set_buffers(d, s_buf, nullptr, BYTES, LV_DISPLAY_RENDER_MODE_PARTIAL);
    finger = lv_indev_create();
    if (!finger) return false;
    lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_mode(finger, LV_INDEV_MODE_EVENT);         // read when the panel was read
    lv_indev_set_read_cb(finger, [](lv_indev_t*, lv_indev_data_t* p) {
        p->point = { s_touch.x(), s_touch.y() };
        p->state = s_touch.pressed() ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    });
    return s_ui.begin(s_menu);
}

// ── Task ────────────────────────────────────────────────────────────────────

void Display::begin(const DisplayLinks& links) {
    static constexpr uint32_t STACK = DISPLAY_TASK_STACK_SIZE > 10240 ? DISPLAY_TASK_STACK_SIZE : 10240;       // LVGL, and settings are stored from here
    _links = links;
    pinMode(TFT_BACKLIGHT_PIN, OUTPUT);                     // dark until there is a picture
    digitalWrite(TFT_BACKLIGHT_PIN, LOW);
    if (!s_menu.begin(links, millis())) { LOG_ERROR(TAG, "No memory for the menu"); return; }
    TaskHandle_t handle = nullptr;
    if (xTaskCreatePinnedToCore(task, "Display", STACK, this, DISPLAY_TASK_PRIORITY, &handle, DISPLAY_TASK_CORE) != pdPASS) LOG_ERROR(TAG, "No memory for its task");
    _task = handle;
}

void Display::overlay() { s_menu.overlay(); }
void Display::dark() {
    _off = true;
    for (int i = 0; i < 80 && _lit; i++) vTaskDelay(pdMS_TO_TICKS(10));
}
void Display::task(void* self) { static_cast<Display*>(self)->run(); }
Display::Pace Display::takePace() {
    const uint32_t now = millis(), ms = now - _paceMs, n = _pictures;
    const Pace p = { ms ? (n * 1000 + ms / 2) / ms : 0, n ? _busyUs / n : 0, n ? _menuUs / n : 0, n ? s_sendUs / n : 0, _maxUs };
    _paceMs = now;
    _pictures = 0; _busyUs = 0; _menuUs = 0; _maxUs = 0; s_sendUs = 0;
    return p;
}
uint32_t Display::stackFree() const { return _task ? uxTaskGetStackHighWaterMark((TaskHandle_t)_task) : 0; }

void Display::run() {
    ledcAttach(TFT_BACKLIGHT_PIN, 5000, 8);
    ledcWrite(TFT_BACKLIGHT_PIN, 0);
    beginButtons();
    s_encoder.init(ENCODER_A_PIN, ENCODER_B_PIN, ENCODER_BTN_PIN);
    lv_indev_t* finger = nullptr;
    const bool screen = beginScreen(finger);
    if (_links.battery) _links.battery->begin(BATT_SDA, BATT_SCL);     // by this task, not in setup(): see i2c_bus.h
    s_touch.begin(BATT_SDA, BATT_SCL, screen);
    if (!screen) LOG_ERROR(TAG, "No memory or no SPI for the picture");       // the knob still works

    KnobGestures knob;
    knob.clicks = 1;
    knob.longHold = false;
    knob.pushTurn = false;
    knob.holdMs = 600;
    long position = s_encoder.position();
    int  light = 0;
    uint32_t lightMs = 0;

    for (;;) {
        const uint32_t now = millis();
        const long at = s_encoder.position();
        const KnobGestures::Event e = knob.update(s_encoder.pressed(), (int)(at - position), now);
        position = at;
        if (e.what == KnobGestures::TURN)        s_menu.turn(e.steps, now);
        else if (e.what == KnobGestures::CLICK1) s_menu.click(now);
        else if (e.what == KnobGestures::HOLD)   s_menu.hold(now);

        s_menu.setTouch(s_touch.setup());
        if (s_touch.poll(now) && screen && !s_menu.raw(s_touch.pressed(), s_touch.rawX(), s_touch.rawY(), now)) lv_indev_read(finger);
        if (_links.battery && _links.battery->isPresent()) _links.battery->update();     // here, not in the control task: same bus as the touch panel
        serviceButtons(now);

        const uint32_t from = micros();
        s_drawn = false;
        const bool fresh = s_menu.update(now, _app);
        const uint32_t menu = micros() - from;
        g_system.showLevel(s_menu.view().page == Page::HOME && !s_menu.view().home.spectrum);
        if (screen) {
            s_ui.setTouch(s_touch.there());
            if (fresh) s_ui.show(s_menu.view(), now);
            s_ui.tick(now);
            lv_timer_handler();
        }
        const uint32_t took = micros() - from;
        if (took > _maxUs) _maxUs = took;
        if (s_drawn) { _pictures = _pictures + 1; _busyUs = _busyUs + took; _menuUs = _menuUs + menu; }

        if (now - lightMs >= 4) {                           // comes up once there is a picture, goes down before the power does
            lightMs = now;
            const int to = !screen || _off ? 0 : s_menu.light();
            if (light != to) {
                light += light < to ? (to - light > 4 ? 4 : 1) : (light - to > 2 ? -2 : -1);
                ledcWrite(TFT_BACKLIGHT_PIN, (uint32_t)light);
            }
            _lit = light > 0;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

#endif // HAS_DISPLAY

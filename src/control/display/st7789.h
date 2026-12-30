/** @file st7789.h — the TFT (ST7789, 320 x 240) on SPI, pixels by DMA. Pins and kind of panel: TFT_* in pin_config.h */
#ifndef ST7789_H
#define ST7789_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esp_lcd_panel_io.h>

class St7789 {
public:
    static constexpr int W = 320, H = 240;

    /** Starts the panel, about 0.6 s. false: no SPI or no memory. A panel that is not there cannot be noticed. */
    bool begin(size_t maxBytes);
    /** Sends a rectangle (RGB565; its bytes are swapped in place) and returns at once. `px` must stay until wait() has returned. */
    void send(int x0, int y0, int x1, int y1, uint16_t* px);
    /** Until the pixels of the last send() have gone. */
    void wait();

private:
    void command(uint8_t cmd, const uint8_t* data = nullptr, size_t n = 0);
    static bool sent(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void* self);

    esp_lcd_panel_io_handle_t _io = nullptr;
    SemaphoreHandle_t _done = nullptr;
};

#endif // HAS_DISPLAY
#endif // ST7789_H

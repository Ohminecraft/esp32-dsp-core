/** @file st7789.cpp — see st7789.h */
#include "st7789.h"

#ifdef HAS_DISPLAY

#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_lcd_io_spi.h>
#include "pin_config.h"

static constexpr int SPI_HZ = 40000000;

enum : uint8_t { CMD_SLEEP_OUT = 0x11, CMD_NORMAL = 0x13, CMD_INVERT_OFF = 0x20, CMD_INVERT_ON = 0x21, CMD_ON = 0x29, CMD_COLUMNS = 0x2A, CMD_ROWS = 0x2B, CMD_PIXELS = 0x2C, CMD_ORIENTATION = 0x36 };

// Voltages, frame rate and gamma as in TFT_eSPI (INIT_SEQUENCE_1 of its ST7789), which this device had before: [command][n][n bytes]
static const uint8_t SETUP[] = {
    0xB6, 2, 0x0A, 0x82,
    0xB0, 2, 0x00, 0xE0,                            // 5 to 6 bits per colour
    0x3A, 1, 0x55,                                  // 16 bits per pixel
    0xB2, 5, 0x0C, 0x0C, 0x00, 0x33, 0x33,
    0xB7, 1, 0x35,
    0xBB, 1, 0x28,
    0xC0, 1, 0x0C,
    0xC2, 2, 0x01, 0xFF,
    0xC3, 1, 0x10,
    0xC4, 1, 0x20,
    0xC6, 1, 0x0F,
    0xD0, 2, 0xA4, 0xA1,
    0xE0, 14, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0E, 0x12, 0x14, 0x17,
    0xE1, 14, 0xD0, 0x00, 0x02, 0x07, 0x0A, 0x28, 0x31, 0x54, 0x47, 0x0E, 0x1C, 0x17, 0x1B, 0x1E,
};

bool IRAM_ATTR St7789::sent(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void* self) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(static_cast<St7789*>(self)->_done, &woken);
    return woken == pdTRUE;
}

void St7789::command(uint8_t cmd, const uint8_t* data, size_t n) { esp_lcd_panel_io_tx_param(_io, cmd, data, n); }

bool St7789::begin(size_t maxBytes) {
    _done = xSemaphoreCreateBinary();
    if (!_done) return false;

    spi_bus_config_t bus = {};
    bus.mosi_io_num = TFT_MOSI_PIN;
    bus.sclk_io_num = TFT_SCLK_PIN;
    bus.miso_io_num = TOUCH_MISO_PIN;               // the panel itself is never read
    bus.quadwp_io_num = bus.quadhd_io_num = -1;
    bus.max_transfer_sz = (int)maxBytes;
    if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;

    esp_lcd_panel_io_spi_config_t io = {};
    io.cs_gpio_num = (gpio_num_t)TFT_CS_PIN;
    io.dc_gpio_num = (gpio_num_t)TFT_DC_PIN;
    io.spi_mode = 3;                                // some ST7789 boards do not work with 0
    io.pclk_hz = SPI_HZ;
    io.trans_queue_depth = 4;
    io.on_color_trans_done = sent;
    io.user_ctx = this;
    io.lcd_cmd_bits = io.lcd_param_bits = 8;
    if (esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io, &_io) != ESP_OK) return false;

    if (TFT_RST_PIN >= 0) {
        pinMode(TFT_RST_PIN, OUTPUT);
        digitalWrite(TFT_RST_PIN, HIGH); delay(5);
        digitalWrite(TFT_RST_PIN, LOW);  delay(20);
        digitalWrite(TFT_RST_PIN, HIGH);
    } else {
        command(0x01);
    }
    delay(150);
    command(CMD_SLEEP_OUT); delay(120);
    command(CMD_NORMAL);
    for (size_t i = 0; i < sizeof(SETUP); i += 2 + SETUP[i + 1]) command(SETUP[i], SETUP + i + 2, SETUP[i + 1]);
    command(TFT_INVERTED ? CMD_INVERT_ON : CMD_INVERT_OFF);
    const uint8_t landscape = (TFT_UPSIDE_DOWN ? 0xA0 : 0x60) | (TFT_BGR ? 0x08 : 0x00);
    command(CMD_ORIENTATION, &landscape, 1);
    delay(120);
    command(CMD_ON);
    return true;
}

void St7789::send(int x0, int y0, int x1, int y1, uint16_t* px) {
    const size_t n = (size_t)(x1 - x0 + 1) * (size_t)(y1 - y0 + 1);
    for (size_t i = 0; i < n; i++) px[i] = __builtin_bswap16(px[i]);
    const uint8_t cols[] = { (uint8_t)(x0 >> 8), (uint8_t)x0, (uint8_t)(x1 >> 8), (uint8_t)x1 };
    const uint8_t rows[] = { (uint8_t)(y0 >> 8), (uint8_t)y0, (uint8_t)(y1 >> 8), (uint8_t)y1 };
    command(CMD_COLUMNS, cols, 4);
    command(CMD_ROWS, rows, 4);
    if (esp_lcd_panel_io_tx_color(_io, CMD_PIXELS, px, n * 2) != ESP_OK) xSemaphoreGive(_done);
}

void St7789::wait() { xSemaphoreTake(_done, pdMS_TO_TICKS(200)); }

#endif // HAS_DISPLAY

#pragma once
#include "esp_lcd_panel_io.h"
typedef int esp_lcd_spi_bus_handle_t;
struct esp_lcd_panel_io_spi_config_t {
    int cs_gpio_num, dc_gpio_num, spi_mode; unsigned pclk_hz; size_t trans_queue_depth;
    esp_lcd_panel_io_color_trans_done_cb_t on_color_trans_done; void* user_ctx; int lcd_cmd_bits, lcd_param_bits;
};
esp_err_t esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus, const esp_lcd_panel_io_spi_config_t* c, esp_lcd_panel_io_handle_t* io);

#pragma once
#include "nvs.h"
#include <stddef.h>
#include <stdint.h>
typedef struct esp_lcd_panel_io_t* esp_lcd_panel_io_handle_t;
struct esp_lcd_panel_io_event_data_t {};
typedef bool (*esp_lcd_panel_io_color_trans_done_cb_t)(esp_lcd_panel_io_handle_t, esp_lcd_panel_io_event_data_t*, void*);
esp_err_t esp_lcd_panel_io_tx_param(esp_lcd_panel_io_handle_t io, int cmd, const void* param, size_t n);
esp_err_t esp_lcd_panel_io_tx_color(esp_lcd_panel_io_handle_t io, int cmd, const void* color, size_t n);

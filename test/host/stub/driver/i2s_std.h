// Types and calls of the IDF I2S driver that audio_io.cpp uses. The calls are in test_audio_io.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "gpio.h"
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERROR_CHECK(x) ((void)(x))
typedef int gpio_num_t;
#define I2S_GPIO_UNUSED (-1)
enum { I2S_NUM_0, I2S_NUM_1 };
enum { I2S_ROLE_MASTER, I2S_ROLE_SLAVE };
enum { I2S_CLK_SRC_DEFAULT };
enum { I2S_MCLK_MULTIPLE_256 = 256 };
enum { I2S_DATA_BIT_WIDTH_32BIT = 32 };
enum { I2S_SLOT_MODE_MONO = 1, I2S_SLOT_MODE_STEREO = 2 };
enum { I2S_STD_SLOT_BOTH = 3 };
struct FakeChannel;
typedef FakeChannel* i2s_chan_handle_t;
struct i2s_event_data_t;
typedef bool (*i2s_isr_callback_t)(i2s_chan_handle_t, i2s_event_data_t*, void*);
struct i2s_event_callbacks_t { i2s_isr_callback_t on_recv, on_recv_q_ovf, on_sent, on_send_q_ovf; };
struct i2s_chan_config_t { int id, role; uint32_t dma_desc_num, dma_frame_num; bool auto_clear; };
struct i2s_std_clk_config_t { uint32_t sample_rate_hz; int clk_src; uint32_t ext_clk_freq_hz; int mclk_multiple; uint32_t bclk_div; };
struct i2s_std_slot_config_t { int data_bit_width, slot_mode, slot_mask; };
struct i2s_std_gpio_config_t { gpio_num_t mclk, bclk, ws, dout, din; struct { uint32_t mclk_inv : 1, bclk_inv : 1, ws_inv : 1; } invert_flags; };
struct i2s_std_config_t { i2s_std_clk_config_t clk_cfg; i2s_std_slot_config_t slot_cfg; i2s_std_gpio_config_t gpio_cfg; };
#define I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(bits, mode) { bits, mode, I2S_STD_SLOT_BOTH }
esp_err_t i2s_new_channel(const i2s_chan_config_t*, i2s_chan_handle_t* tx, i2s_chan_handle_t* rx);
esp_err_t i2s_del_channel(i2s_chan_handle_t);
esp_err_t i2s_channel_init_std_mode(i2s_chan_handle_t, const i2s_std_config_t*);
esp_err_t i2s_channel_reconfig_std_clock(i2s_chan_handle_t, const i2s_std_clk_config_t*);
esp_err_t i2s_channel_register_event_callback(i2s_chan_handle_t, const i2s_event_callbacks_t*, void*);
esp_err_t i2s_channel_enable(i2s_chan_handle_t);
esp_err_t i2s_channel_disable(i2s_chan_handle_t);
esp_err_t i2s_channel_preload_data(i2s_chan_handle_t, const void*, size_t, size_t*);
esp_err_t i2s_channel_read(i2s_chan_handle_t, void*, size_t, size_t*, uint32_t);
esp_err_t i2s_channel_write(i2s_chan_handle_t, const void*, size_t, size_t*, uint32_t);

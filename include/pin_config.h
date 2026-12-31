/**
 * @file pin_config.h
 * @brief GPIO pin assignments — dual target: ESP32 and ESP32-S3
 *
 * Build target is selected automatically via CONFIG_IDF_TARGET.
 * In PlatformIO, set in platformio.ini:
 *
 *   [env:esp32]
 *   board = esp32dev
 *   build_flags = -DCONFIG_IDF_TARGET_ESP32
 *
 *   [env:esp32s3]
 *   board = esp32-s3-devkitc-1
 *   build_flags = -DCONFIG_IDF_TARGET_ESP32S3
 *
 * Or if using ESP-IDF component, CONFIG_IDF_TARGET_ESP32 /
 * CONFIG_IDF_TARGET_ESP32S3 are set automatically by sdkconfig.
 *
 * ============================================================================
 * ESP32 — reserved / avoid:
 *   GPIO0        — Boot strapping (flash mode if pulled LOW)
 *   GPIO2        — Boot strapping
 *   GPIO6–11     — Internal SPI Flash
 *   GPIO12       — Boot strapping (MTDI, flash voltage)
 *   GPIO15       — Boot strapping (MTDO)
 *   GPIO25–26    — DAC1/DAC2 (silicon-fixed, conflict with analog out)
 *   GPIO34–39    — Input-only (no output capability)
 *
 * ESP32-S3 N16R8 — reserved / avoid:
 *   GPIO0        — Boot strapping
 *   GPIO3        — Boot strapping (JTAG)
 *   GPIO19–20    — USB-JTAG (Serial monitor)
 *   GPIO26–37    — SPI Flash + Octal PSRAM (N16R8 uses all of 26–37)
 *   GPIO45–46    — Boot strapping
 *   GPIO48       — Onboard RGB LED
 * ============================================================================
 */

#ifndef PIN_CONFIG_H
#define PIN_CONFIG_H

#include "config.h"

#if defined(CONFIG_IDF_TARGET_ESP32S3)
// ============================================================================
// Target: ESP32-S3 DevKitC-1 (44-pin)
// ============================================================================

// I2S Input/Output Full
#define I2S_IN_OUT_BCK_PIN         6      // BCK
#define I2S_IN_OUT_WS_PIN          4      // WS 
#define I2S_IN_OUT_DATA_OUT_PIN    5      // DOUT
#define I2S_IN_OUT_DATA_IN_PIN     7      // DIN

// I2S Output Subwoffer
#define I2S_SUB_BCK_PIN            I2S_IN_OUT_BCK_PIN      // BCK same as in/out full 
#define I2S_SUB_WS_PIN             I2S_IN_OUT_WS_PIN       // WS same as in/out full
#define I2S_SUB_DATA_OUT_PIN       15                      // DOUT
#define I2S_SUB_DATA_IN_PIN        I2S_IN_OUT_DATA_IN_PIN  // DIN

// Second input (USING_AUX_IN): BCK and WS same as in/out full
#define I2S_AUX_DATA_IN_PIN        16                      // DIN

#if defined(USE_MASTER_MODE)
#define I2S_IN_OUT_MCLK_PIN -1
#endif

// UART Control (Serial2)
// GPIO19/20 = USB-JTAG → cannot use. GPIO16/17 = I2S → shifted to GPIO1/2
#define UART_CONTROL_TX_PIN     -1       // Serial2 TX → controller RX
#define UART_CONTROL_RX_PIN     -1       // Serial2 RX ← controller TX

// RGB LED Pin (Built-In LED)
#define RGB_LED_PIN 48

// ============================================================================
#elif defined(CONFIG_IDF_TARGET_ESP32)
// ============================================================================
// Target: ESP32 DevKitC
// ============================================================================

// I2S Input/Output Full
#define I2S_IN_OUT_BCK_PIN         26      // BCK
#define I2S_IN_OUT_WS_PIN          25      // WS 
#define I2S_IN_OUT_DATA_OUT_PIN    22      // DOUT
#define I2S_IN_OUT_DATA_IN_PIN     35      // DIN

#if defined(USE_MASTER_MODE)
#define I2S_IN_OUT_MCLK_PIN 0
#endif

// I2S Output Subwoffer
#define I2S_SUB_BCK_PIN            I2S_IN_OUT_BCK_PIN      // BCK same as in/out full 
#define I2S_SUB_WS_PIN             I2S_IN_OUT_WS_PIN       // WS same as in/out full
#define I2S_SUB_DATA_OUT_PIN       -1                      // DOUT
#define I2S_SUB_DATA_IN_PIN        I2S_IN_OUT_DATA_IN_PIN  // DIN

// UART Control (Serial2)
#define UART_CONTROL_TX_PIN     17      // Serial2 TX → controller RX
#define UART_CONTROL_RX_PIN     16      // Serial2 RX ← controller TX

// ============================================================================
#else
#error "Unsupported target. Define CONFIG_IDF_TARGET_ESP32 or CONFIG_IDF_TARGET_ESP32S3 in build_flags."
#endif

// ============================================================================
// Clock Monitor (AudioSync — PCNT) — same logic for both targets
//
// Shares BCK pin with I2S input — PCNT reads only, does not drive.
// ============================================================================

#define SYNC_BCK_MONITOR_PIN    I2S_IN_OUT_BCK_PIN      // Use same BCK pin for PCNT sync detection

// ============================================================================
// I2S Port Numbers — same for both targets
// ============================================================================

#define I2S_INPUT_OUTPUT_FULL_PORT   I2S_NUM_0   // Input audio, Output full
#define I2S_OUTPUT_SUB_PORT          I2S_NUM_1   // Output Subwoffer (WIP)


// ============================================================================
// Misc Pin 
// ============================================================================

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define POWER_PIN_OUT 39
#define POWER_PIN_OFF 38

#define MUTE_PIN 8
#elif defined(CONFIG_IDF_TARGET_ESP32)
// 38, 39 and 8 cannot be used here: inputs only and SPI flash. -1 = not connected
#define POWER_PIN_OUT 33
#define POWER_PIN_OFF 27

#define MUTE_PIN 13
#endif

// ============================================================================
// TFT Display & Encoder
// ============================================================================

// TFT, ST7789 with 320 x 240 pixels on SPI. The other build switches of it: TFT_BGR and TFT_INVERTED if colours are wrong
#ifndef TFT_CS_PIN
#define TFT_CS_PIN   10
#define TFT_DC_PIN   9
#define TFT_RST_PIN  46         // -1 = not connected
#define TFT_MOSI_PIN 11
#define TFT_SCLK_PIN 12
#endif
#ifndef TFT_BGR
#define TFT_BGR 1               // 0: red and blue are exchanged
#endif
#ifndef TFT_INVERTED
#define TFT_INVERTED 0          // 1: the picture is a negative (IPS panels)
#endif
#ifndef TFT_UPSIDE_DOWN
#define TFT_UPSIDE_DOWN 0       // 1: turned by 180 degrees, with its touch panel
#endif
// Resistive touch panel (XPT2046) on the SPI of the TFT: T_CLK to TFT_SCLK_PIN, T_DIN to TFT_MOSI_PIN, T_DO and T_CS here. -1 = never there
#ifndef TOUCH_MISO_PIN
#define TOUCH_MISO_PIN 14
#endif
#ifndef TOUCH_CS_PIN
#define TOUCH_CS_PIN 17
#endif
// Capacitive one (CST816, FT6x36 or GT911) on BATT_SDA and BATT_SCL. 1: it counts from the other side
#ifndef TOUCH_FLIP_X
#define TOUCH_FLIP_X 0
#endif
#ifndef TOUCH_FLIP_Y
#define TOUCH_FLIP_Y 0
#endif

// TFT Backlight (PWM control for brightness)
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define TFT_BACKLIGHT_PIN 3
#elif defined(CONFIG_IDF_TARGET_ESP32)
#define TFT_BACKLIGHT_PIN 5
#endif

// Tone potentiometers (USING_TONE_POTS): wipers, ends to 3.3 V and GND. ADC1 only, ADC2 does not work with WiFi. -1 = not there
#ifndef POT_BASS_PIN
#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define POT_BASS_PIN   9
#define POT_MID_PIN    10
#define POT_TREBLE_PIN 3        // backlight with a TFT, which has no potentiometers
#elif defined(CONFIG_IDF_TARGET_ESP32)
#define POT_BASS_PIN   32
#define POT_MID_PIN    34
#define POT_TREBLE_PIN 36
#endif
#endif

#if defined(CONFIG_IDF_TARGET_ESP32) && !defined(ENCODER_A_PIN)     // 1 is the serial port there, 2 a strapping pin
#define ENCODER_A_PIN   18
#define ENCODER_B_PIN   23
#define ENCODER_BTN_PIN 4
#endif

// Set these to the GPIOs wired to the rotary encoder. The display UI compiles
// with the encoder disabled while the pins are left at -1.
#ifndef ENCODER_A_PIN
#define ENCODER_A_PIN 1
#endif

#ifndef ENCODER_B_PIN
#define ENCODER_B_PIN 2
#endif

#ifndef ENCODER_BTN_PIN
#define ENCODER_BTN_PIN 13
#endif

// ============================================================================
// Battery I2C Pin & Battery Charging Check Pin (INA226)
// ============================================================================

#define BATT_CHARGING -1

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define BATT_SCL 42
#define BATT_SDA 41
#elif defined(CONFIG_IDF_TARGET_ESP32)
#define BATT_SCL 19     // 41 and 42 do not exist here, 22 is the data of the DAC
#define BATT_SDA 21
#endif

// ============================================================================
// AT Command UART Pin
// ============================================================================

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#define AT_RX_PIN 21
#define AT_TX_PIN 45
#elif defined(CONFIG_IDF_TARGET_ESP32)
#define AT_RX_PIN UART_CONTROL_RX_PIN
#define AT_TX_PIN UART_CONTROL_TX_PIN
#endif

// ============================================================================
// Trigger GPIO Settings
// ============================================================================
#define TRIGGER_BT_KICK_GPIO_PIN            45      // Target GPIO to trigger
#define TRIGGER_VOL_UP_GPIO_PIN             21      // Target GPIO to trigger
#define TRIGGER_VOL_DOWN_GPIO_PIN           47      // Target GPIO to trigger
#define TRIGGER_PAUSE_GPIO_PIN              45      // Target GPIO to trigger

#endif // PIN_CONFIG_H

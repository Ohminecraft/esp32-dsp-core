/**
 * @file status_led.h
 * @brief RGB LED status indicator for ESP32-S3
 * 
 * Maps CPU usage, Heap availability, and Sample Rate to RGB colors.
 */

#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <Arduino.h>
#include "pin_config.h"

extern volatile bool g_usingWifi;

class StatusLED {
public:
    uint8_t r = 0, g = 0, b = 0;
    float phase = 0.0f;
    /**
     * Update LED color based on system metrics.
     * @param cpuUsage Percentage (0.0 - 100.0)
     * @param heapPct Percentage (0 - 100)
     * @param sampleRate Current sample rate in Hz (0 if absent)
     */
    void update(float cpuUsage, uint8_t heapPct, uint32_t sampleRate, bool is_absent) {
        // 1. WiFi Shutdown state check
        if (!g_usingWifi && is_absent) {
            // WiFi is OFF: Breathing Purple/Magenta
            phase = sin(millis() * 0.002f);
            r = (uint8_t)(40 + 40 * phase);
            g = 0;
            b = (uint8_t)(60 + 60 * phase);
        } else if (sampleRate == 0 || is_absent) {
            // No clock: Breathing Red
            phase = sin(millis() * 0.003f);
            r = (uint8_t)(60 + 60 * phase); 
            g = 0;
            b = 0;
        } else {
            int red = 0;

            // Playing: Color based on rate
            if (sampleRate <= 44100) {
                b = 150; g = 20;  // Blueish (CD Quality)
            } else if (sampleRate <= 48000) {
                g = 150; b = 20;  // Greenish (Studio)
            } else {
                g = 100; b = 200; // Cyan/Purple (High Res)
            }

            // 2. CPU Usage Warning
            // If CPU > 85%, blend in Red to indicate heavy load
            if (cpuUsage > 85.0f) {
                red = (int)((cpuUsage - 85.0f) * 15.0f); // 85->100 => 0->225 Red
                if (red > 255) red = 255;
            }
            r = (uint8_t)red;

            // 3. Heap Critical Warning
            // If Heap < 5%, flash Red rapidly
            if (heapPct < 5) {
                if ((millis() / 150) % 2) {
                    r = 255; g = 0; b = 0;
                }
            }
        }

        show();
    }

    /** This colour instead of what update() shows. */
    void set(const uint8_t rgb[3]) {
        r = rgb[0];
        g = rgb[1];
        b = rgb[2];
        show();
    }

    /**
     * Turn off LED
     */
    void off() {
        r = 0;
        g = 0;
        b = 0;
        show(true);
    }

    /**
     * Fade off LED over time (e.g. on shutdown)
     */
    void fadeOff() {
        if (r == 0 && g == 0 && b == 0) {
            off();
            return;
        }

        const uint8_t startR = r;
        const uint8_t startG = g;
        const uint8_t startB = b;
        const uint16_t durationMs = 700;
        const uint32_t startMs = millis();

        while (true) {
            const uint32_t elapsedMs = millis() - startMs;
            if (elapsedMs >= durationMs) {
                break;
            }

            const float level = 1.0f - ((float)elapsedMs / (float)durationMs);
            r = (uint8_t)((float)startR * level);
            g = (uint8_t)((float)startG * level);
            b = (uint8_t)((float)startB * level);

            show();

            vTaskDelay(pdMS_TO_TICKS(12));
        }

        off();
    }

private:
    uint8_t  _shownR = 0, _shownG = 0, _shownB = 0;
    uint32_t _shownMs = 0;

    // Write to the S3 built-in RGB LED (rgbLedWrite is part of the Arduino core). update() runs every
    // millisecond and each write blocks on the RMT, so an unchanged colour is only repeated once a second.
    void show(bool force = false) {
        const uint32_t now = millis();
        if (!force && r == _shownR && g == _shownG && b == _shownB && now - _shownMs < 1000) return;
        _shownR = r; _shownG = g; _shownB = b;
        _shownMs = now;
        #if CONFIG_IDF_TARGET_ESP32S3
        rgbLedWrite(RGB_LED_PIN, r, g, b);
        #endif
    }
};



#endif // STATUS_LED_H

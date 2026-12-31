/** @file log_buffer.cpp */
#include "log_buffer.h"
#include <freertos/FreeRTOS.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <esp_heap_caps.h>
#include "psram.h"

static char*    s_ring = nullptr;
static size_t   s_head = 0, s_count = 0;      // oldest byte, bytes stored
static uint32_t s_dropped = 0;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;   // logs come from both cores

void logBegin() {
    if (s_ring) return;
    char* ring = (char*)PSRAM_MALLOC(LOG_RING_SIZE);
    s_ring = ring ? ring : (char*)malloc(LOG_RING_SIZE);
}

void logPush(const char* s, size_t n) {
    if (!s_ring) return;
    portENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < n; i++) {
        s_ring[(s_head + s_count) % LOG_RING_SIZE] = s[i];
        if (s_count < LOG_RING_SIZE) s_count++;
        else { s_head = (s_head + 1) % LOG_RING_SIZE; s_dropped++; }
    }
    portEXIT_CRITICAL(&s_mux);
}

size_t logPop(uint8_t* out, size_t cap) {
    portENTER_CRITICAL(&s_mux);
    size_t n = (s_count < cap) ? s_count : cap;
    for (size_t i = 0; i < n; i++) out[i] = (uint8_t)s_ring[(s_head + i) % LOG_RING_SIZE];
    s_head = (s_head + n) % LOG_RING_SIZE;
    s_count -= n;
    portEXIT_CRITICAL(&s_mux);
    return n;
}

uint32_t logTakeDropped() {
    portENTER_CRITICAL(&s_mux);
    const uint32_t d = s_dropped;
    s_dropped = 0;
    portEXIT_CRITICAL(&s_mux);
    return d;
}

void logPrintf(Print* port, const char* fmt, ...) {
    char    small[160];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    const int len = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (len < 0) { va_end(ap2); return; }

    char* text = small;
    if ((size_t)len >= sizeof(small)) {                  // long line (PERF): same approach as Print::printf
        text = (char*)malloc((size_t)len + 1);
        if (!text) { va_end(ap2); return; }
        vsnprintf(text, (size_t)len + 1, fmt, ap2);
    }
    va_end(ap2);

    if (port) port->write((const uint8_t*)text, (size_t)len);
    logPush(text, (size_t)len);
    if (text != small) free(text);
}

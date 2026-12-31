#pragma once

#include <Arduino.h>

#if defined(CONFIG_SPIRAM)
  #define PSRAM_MALLOC(size) heap_caps_malloc((size), MALLOC_CAP_SPIRAM)
  #define PSRAM_FREE(p)      heap_caps_free(p)
#else
  #define PSRAM_MALLOC(size) malloc(size)
  #define PSRAM_FREE(p)      free(p)
#endif

// For what must exist: a board without PSRAM gives it from its internal RAM. Free it with PSRAM_FREE()
inline void* psramOrInternal(size_t size) {
    void* p = PSRAM_MALLOC(size);
#if defined(CONFIG_SPIRAM)
    if (!p) p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
    return p;
}

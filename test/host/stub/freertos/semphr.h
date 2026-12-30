#pragma once
typedef void* SemaphoreHandle_t;
typedef int BaseType_t;
#define pdFALSE 0
#define pdTRUE 1
inline SemaphoreHandle_t xSemaphoreCreateBinary() { return new int(0); }
inline int xSemaphoreGive(SemaphoreHandle_t s) { *(int*)s = 1; return pdTRUE; }
inline int xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t*) { return xSemaphoreGive(s); }
inline int xSemaphoreTake(SemaphoreHandle_t s, uint32_t) { const int was = *(int*)s; *(int*)s = 0; return was; }

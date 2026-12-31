#pragma once
#include "FreeRTOS.h"
typedef const char* TaskHandle_t;            // its name
inline TaskHandle_t g_runs[2] = { "ControlTask", "AudioTask" };      // set by a test
inline TaskHandle_t xTaskGetCurrentTaskHandleForCore(int core) { return g_runs[core]; }
inline char* pcTaskGetName(TaskHandle_t t) { return const_cast<char*>(t); }

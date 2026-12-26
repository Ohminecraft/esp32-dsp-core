#pragma once
#include <Arduino.h>
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_SCAN_FAILED  (-2)
struct WiFiStub { int scanComplete() { return WIFI_SCAN_FAILED; } void scanDelete() {} };
static WiFiStub WiFi;

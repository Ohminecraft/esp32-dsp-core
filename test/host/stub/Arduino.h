// Just enough of the Arduino core to build src/effects on a PC.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <algorithm>
#include <chrono>
#include <string>
#include <thread>
#include "esp_attr.h"
#include "esp_heap_caps.h"
inline uint32_t micros() {
    return (uint32_t)std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
#ifdef HOST_FAKE_TIME
extern uint32_t g_ms;                       // set by the test
inline uint32_t millis() { return g_ms; }
#else
inline uint32_t millis() { return micros() / 1000u; }
#endif
#define LOW 0
#define HIGH 1
#define OUTPUT 3
#define INPUT_PULLUP 5
#define CHANGE 3
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t level);
int digitalRead(uint8_t pin);
uint32_t analogReadMilliVolts(uint8_t pin);
#define digitalPinToInterrupt(pin) (pin)
inline void attachInterrupt(uint8_t, void (*)(), int) {}
// What the core calls when the firmware crashes (esp32-hal.h); a test calls g_panic
typedef struct { int core; const char* reason; const void* pc; bool backtrace_corrupt, backtrace_continues; unsigned int backtrace_len; unsigned int backtrace[60]; } arduino_panic_info_t;
typedef void (*arduino_panic_handler_t)(arduino_panic_info_t*, void*);
inline arduino_panic_handler_t g_panic = nullptr;
inline void set_arduino_panic_handler(arduino_panic_handler_t h, void*) { g_panic = h; }
struct Print {
    size_t write(const uint8_t*, size_t n) { return n; }
    size_t write(const char* s) { return strlen(s); }
};
struct String : std::string {
    String(const std::string& s) : std::string(s) {}
    String(const char* s) : std::string(s) {}
    explicit String(int v) : std::string(std::to_string(v)) {}
    int indexOf(char c) const { return (int)find(c); }
    int lastIndexOf(char c) const { return (int)rfind(c); }
    String substring(size_t a) const { return a < size() ? substr(a) : std::string(); }
    String substring(size_t a, size_t b) const { return a < size() ? substr(a, b - a) : std::string(); }
    long toInt() const { return atol(c_str()); }
};
using std::min;
using std::max;
#ifndef PI
#define PI 3.14159265358979f
#endif
#ifndef TWO_PI
#define TWO_PI 6.28318530717959f
#endif
template <class T, class A, class B> auto constrain(T x, A lo, B hi) { return x < lo ? (T)lo : x > hi ? (T)hi : x; }
inline bool ledcAttach(int, int, int) { return true; }
inline bool ledcWrite(int, uint32_t) { return true; }
#define SERIAL_8N1 0
struct HardwareSerial : Print {
    std::string in, out;                    // what the other end sent, and what it got
    void   setRxBufferSize(size_t) {}
    void (*onBegin)() = nullptr;            // the port of a test
    void   begin(uint32_t, int = 0, int = 0, int = 0) { if (onBegin) onBegin(); }
    int    available() { return (int)in.size(); }
    int    read() { if (in.empty()) return -1; const uint8_t b = in[0]; in.erase(0, 1); return b; }
    size_t readBytes(uint8_t* d, size_t n) { n = std::min(n, in.size()); memcpy(d, in.data(), n); in.erase(0, n); return n; }
    size_t write(const uint8_t* d, size_t n) { out.append((const char*)d, n); return n; }
    size_t write(const char* s) { return write((const uint8_t*)s, strlen(s)); }
    size_t write(uint8_t b) { return write(&b, 1); }
};
extern HardwareSerial Serial, Serial0, Serial2;
inline void (*g_cpuFreqRead)() = nullptr;                    // DspPipeline::init() reads it
struct EspStub { uint32_t getCpuFreqMHz() const { if (g_cpuFreqRead) g_cpuFreqRead(); return 240; } };
static EspStub ESP;
inline void vTaskDelay(uint32_t) {}
void delayMicroseconds(uint32_t us);
inline void delay(uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
#define pdMS_TO_TICKS(x) (x)

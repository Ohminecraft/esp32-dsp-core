/**
 * @file log_buffer.h
 * @brief RAM ring that keeps the last firmware log lines so the control app can show them (Debug tab).
 *
 * LOG_INFO/WARN/ERROR (debug_log.h) still print on the debug serial port and are also copied here.
 * The ring overwrites the oldest bytes, so boot messages are still there when the app connects shortly after.
 * The control task drains it (control/log_stream.cpp). Never call logPrintf() from the audio task.
 */
#ifndef LOG_BUFFER_H
#define LOG_BUFFER_H

#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

#ifndef LOG_RING_SIZE
#define LOG_RING_SIZE 4096
#endif

/** Allocates the ring, in the PSRAM if there is any. Once, at the start; what is logged before is not kept. */
void   logBegin();
/** printf to `port` (nullptr = no serial output) and into the ring. */
void   logPrintf(Print* port, const char* fmt, ...);
/** Raw bytes into the ring only (used by the CPU profile, which must work at every CORE_DEBUG_LEVEL). */
void   logPush(const char* s, size_t n);
/** Take up to `cap` of the oldest bytes. Returns the number of bytes copied. */
size_t logPop(uint8_t* out, size_t cap);
/** Bytes overwritten before they could be read, since the last call. */
uint32_t logTakeDropped();

#endif // LOG_BUFFER_H

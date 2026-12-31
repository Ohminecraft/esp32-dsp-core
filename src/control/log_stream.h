/**
 * @file log_stream.h
 * @brief Firmware log + per-module CPU profile sent to the control app ("Debug" tab).
 *
 * Protocol (MODULE.SYSTEM):
 *   app -> device  LOG_CONTROL [stream 0/1][profile 0/1]   repeated every few seconds; expires after 10 s
 *   device -> app  LOG_DATA    up to 64 bytes of log text (lines end with '\n'); EMPTY payload = "supported",
 *                              sent inside GET_ALL_STATE
 */
#ifndef LOG_STREAM_H
#define LOG_STREAM_H

#include <stdint.h>

#ifndef CMD_LOG_CONTROL
#define CMD_LOG_CONTROL 0x56
#endif
#ifndef CMD_LOG_DATA
#define CMD_LOG_DATA    0x57
#endif

class UartProtocol;
class DspPipeline;

/** Called by the command dispatcher (control task or async_tcp task). */
void logStreamControl(const uint8_t* data, uint16_t len);
/** `prof on` in the CLI: the [PERF] lines of the control task are printed only then. */
bool logStreamProfiling();
/** Tell the app the feature exists (part of GET_ALL_STATE). */
void logStreamReportCapability(UartProtocol& uart);
/** Call from the control task loop. */
void logStreamPoll(UartProtocol& uart, DspPipeline& pipeline, uint32_t sampleRate);

#endif // LOG_STREAM_H

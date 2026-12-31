/**
 * @file crash_record.h
 * @brief What was kept when the firmware crashed: which task, why, and where. From the RTC memory, until the power goes, else from the
 *        core dump that the chip wrote into the partition `coredump`
 *
 *  app -> device  CMD_CRASH         [0] get, [1] forget        1: ACK 0 = erased
 *  device -> app  CMD_CRASH_REPORT  [index][count][up to 60 bytes of text], [0][0] = nothing recorded
 *                                   also in every GET_ALL_STATE dump, if there is one
 *
 * The text has one line per value:
 *   task=ControlTask           the task that ran
 *   reason=<text>              only if the firmware stopped by itself (assert, abort, watchdog)
 *   cause=<number> <address>   EXCCAUSE and EXCVADDR
 *   at=<address>[ <address>]*  program counter, then who called: for addr2line with the firmware.elf of that build
 *   elf=<hex digits> <0|1>     how the SHA-256 of that firmware.elf begins; 1 = the firmware that runs now
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

class UartProtocol;

#define CMD_CRASH         0x6A
#define CMD_CRASH_REPORT  0x6B

namespace CrashRecord {
void        load();                             // once, in setup(): reads both, and keeps the next crash
void        freeRam(uint32_t bytes);            // internal RAM, once in a while: a crash is recorded with the last figure
const char* text();                             // "" = nothing recorded
void        report(UartProtocol& uart);
bool        forget();                           // erases it. A write to the flash
}

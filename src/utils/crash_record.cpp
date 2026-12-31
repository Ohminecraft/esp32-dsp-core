/** @file crash_record.cpp — see crash_record.h */
#include "crash_record.h"
#include "../control/uart_protocol.h"

#include <Arduino.h>
#include <esp_attr.h>
#include <esp_app_desc.h>
#include <esp_core_dump.h>
#include <esp_private/panic_internal.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <new>
#include <memory>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "crc16.h"

static constexpr size_t TEXT_MAX = 480;
static char* s_text = nullptr;                  // only there after a crash

static void add(const char* fmt, ...) {
    const size_t n = strlen(s_text);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_text + n, TEXT_MAX - n, fmt, ap);
    va_end(ap);
}

// Kept by the firmware itself in the RTC memory, which a restart leaves as it is: also there when no core dump was written (user, 2026-12-31)
struct Kept {
    uint32_t mark;
    char     task[16], why[100], elf[17];
    uint32_t freeRam, at[16];
    uint32_t depth;
    uint16_t crc;                               // of all in front of it
};
static constexpr uint32_t KEPT = 0x4B455054;
RTC_NOINIT_ATTR static Kept s_kept;
static char     s_elf[17];
static uint32_t s_freeRam = 0;

static uint16_t keptCrc() { return blobCrc(reinterpret_cast<const uint8_t*>(&s_kept), offsetof(Kept, crc)); }

// Called while the firmware crashes: nothing that takes memory or a lock
static void onPanic(arduino_panic_info_t* info, void*) {
    memset(&s_kept, 0, sizeof(s_kept));
    const TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(info->core);
    const char* why = g_panic_abort && g_panic_abort_details ? g_panic_abort_details : info->reason;
    strncpy(s_kept.task, t ? pcTaskGetName(t) : "?", sizeof(s_kept.task) - 1);
    strncpy(s_kept.why, why ? why : "unknown", sizeof(s_kept.why) - 1);
    memcpy(s_kept.elf, s_elf, sizeof(s_elf));
    s_kept.freeRam = s_freeRam;
    for (; s_kept.depth < 16 && s_kept.depth < info->backtrace_len; s_kept.depth++) s_kept.at[s_kept.depth] = info->backtrace[s_kept.depth];
    s_kept.mark = KEPT;
    s_kept.crc  = keptCrc();
}

static void line(char* s) { for (; *s; s++) if (*s == '\n' || *s == '\r') *s = ' '; }

static bool loadKept() {
    if (s_kept.mark != KEPT || s_kept.crc != keptCrc()) return false;
    s_text = new (std::nothrow) char[TEXT_MAX]();
    if (!s_text) return false;
    line(s_kept.why);
    s_kept.crc = keptCrc();
    add("task=%s\nreason=%s, internal RAM free: %lu\ncause=0 00000000\nat=", s_kept.task, s_kept.why, (unsigned long)s_kept.freeRam);
    for (uint32_t i = 0; i < s_kept.depth; i++) add(i ? " %08lx" : "%08lx", (unsigned long)s_kept.at[i]);
    add("\nelf=%s %d\n", s_kept.elf, strcmp(s_kept.elf, s_elf) ? 0 : 1);
    return true;
}

void CrashRecord::freeRam(uint32_t bytes) { s_freeRam = bytes; }

static void loadDump();
void CrashRecord::load() {
    if (s_text) return;
    esp_app_get_elf_sha256(s_elf, sizeof(s_elf));
    if (!loadKept()) loadDump();
    set_arduino_panic_handler(onPanic, nullptr);
}

const char* CrashRecord::text() { return s_text ? s_text : ""; }

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
static void loadDump() {
    if (esp_core_dump_image_check() != ESP_OK) return;
    std::unique_ptr<esp_core_dump_summary_t> s(new (std::nothrow) esp_core_dump_summary_t());
    if (!s || esp_core_dump_get_summary(s.get()) != ESP_OK) return;
    s_text = new (std::nothrow) char[TEXT_MAX]();
    if (!s_text) return;

    add("task=%.15s\n", s->exc_task);
    char why[120] = "";
    if (esp_core_dump_get_panic_reason(why, sizeof(why)) == ESP_OK && why[0]) {
        line(why);
        add("reason=%s\n", why);
    }
    add("cause=%lu %08lx\n", (unsigned long)s->ex_info.exc_cause, (unsigned long)s->ex_info.exc_vaddr);
    add("at=%08lx", (unsigned long)s->exc_pc);
    for (uint32_t i = 0; i < s->exc_bt_info.depth && i < 16; i++) add(" %08lx", (unsigned long)s->exc_bt_info.bt[i]);
    char mine[17] = "";
    esp_app_get_elf_sha256(mine, sizeof(mine));
    char that[17] = "";
    snprintf(that, sizeof(that), "%.*s", (int)sizeof(s->app_elf_sha256) - 1, (const char*)s->app_elf_sha256);
    const size_t n = strlen(mine) < strlen(that) ? strlen(mine) : strlen(that);     // sdkconfig says how many digits are kept
    add("\nelf=%s %d\n", that, n >= 4 && !strncmp(mine, that, n) ? 1 : 0);
}

bool CrashRecord::forget() {
    s_kept.mark = 0;
    if (esp_core_dump_image_erase() != ESP_OK) return false;
    if (s_text) s_text[0] = 0;
    return true;
}

#else
static void loadDump() {}
bool CrashRecord::forget() {
    s_kept.mark = 0;
    if (s_text) s_text[0] = 0;
    return true;
}
#endif

void CrashRecord::report(UartProtocol& uart) {
    static constexpr size_t PIECE = 60;
    const char*  t     = text();
    const size_t n     = strlen(t);
    const size_t count = (n + PIECE - 1) / PIECE;
    uint8_t p[2 + PIECE] = { 0, (uint8_t)count };
    if (!n) { uart.sendFrame(CMD_CRASH_REPORT, MODULE_ID_SYSTEM, p, 2); return; }
    uart.startBatch();
    for (size_t i = 0; i < count; i++) {
        const size_t len = n - i * PIECE < PIECE ? n - i * PIECE : PIECE;
        p[0] = (uint8_t)i;
        memcpy(&p[2], t + i * PIECE, len);
        uart.sendFrame(CMD_CRASH_REPORT, MODULE_ID_SYSTEM, p, (uint16_t)(2 + len));
    }
    uart.endBatch();
}

/** @file crash_record.cpp — see crash_record.h */
#include "crash_record.h"
#include "../control/uart_protocol.h"

#include <esp_core_dump.h>
#include <new>
#include <memory>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH && CONFIG_ESP_COREDUMP_DATA_FORMAT_ELF
#include <esp_app_desc.h>

static constexpr size_t TEXT_MAX = 480;
static char* s_text = nullptr;                  // only there after a crash

static void add(const char* fmt, ...) {
    const size_t n = strlen(s_text);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_text + n, TEXT_MAX - n, fmt, ap);
    va_end(ap);
}

void CrashRecord::load() {
    if (s_text || esp_core_dump_image_check() != ESP_OK) return;
    std::unique_ptr<esp_core_dump_summary_t> s(new (std::nothrow) esp_core_dump_summary_t());
    if (!s || esp_core_dump_get_summary(s.get()) != ESP_OK) return;
    s_text = new (std::nothrow) char[TEXT_MAX]();
    if (!s_text) return;

    add("task=%.15s\n", s->exc_task);
    char why[120] = "";
    if (esp_core_dump_get_panic_reason(why, sizeof(why)) == ESP_OK && why[0]) {
        for (char* c = why; *c; c++) if (*c == '\n' || *c == '\r') *c = ' ';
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

const char* CrashRecord::text() { return s_text ? s_text : ""; }

bool CrashRecord::forget() {
    if (esp_core_dump_image_erase() != ESP_OK) return false;
    if (s_text) s_text[0] = 0;
    return true;
}

#else
void        CrashRecord::load() {}
const char* CrashRecord::text() { return ""; }
bool        CrashRecord::forget() { return false; }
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

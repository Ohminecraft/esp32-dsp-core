// The record of a crash: kept in the RTC memory by the firmware itself, also when the chip wrote no core dump. A restart is played by load() with
// an empty s_text: the RTC memory (s_kept) stays as it is, everything else starts anew
#include "../../src/utils/crash_record.cpp"

HardwareSerial Serial, Serial0, Serial2;
uint32_t g_ms = 0;
static int fails = 0;
static void check(const char* name, bool ok) { printf("%s  crash: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

static void restart() { delete[] s_text; s_text = nullptr; s_freeRam = 0; g_panic = nullptr; g_panic_abort = false; g_panic_abort_details = nullptr; CrashRecord::load(); }
static bool has(const char* s) { return strstr(CrashRecord::text(), s) != nullptr; }
static void crash(int core, const char* reason, unsigned depth) {
    arduino_panic_info_t i{};
    i.core = core; i.reason = reason; i.backtrace_len = depth;
    for (unsigned k = 0; k < depth; k++) i.backtrace[k] = 0x42000000 + k;
    if (g_panic) g_panic(&i, nullptr);
}

int main() {
    memset(&s_kept, 0xA5, sizeof(s_kept));                      // what the RTC memory holds after a loss of power
    restart();
    check("nothing recorded after a loss of power", !*CrashRecord::text());

    CrashRecord::freeRam(1234);
    crash(0, "StoreProhibited", 3);
    restart();
    check("a crash without a core dump is recorded", has("task=ControlTask\n") && has("reason=StoreProhibited") && has("at=42000000 42000001 42000002\n"));
    check("with the internal RAM that was free", has("1234"));
    check("by this firmware", has("elf=a1b2c3d4e 1\n"));
    restart();
    check("still there after another restart", has("StoreProhibited"));

    char why[] = "abort() was called at PC 0x4037abcd on core 1\r\nsecond line";
    g_panic_abort = true; g_panic_abort_details = why;
    crash(1, "Unknown", 60);
    restart();
    check("abort(): its own text, in one line, and the task of core 1", has("task=AudioTask\n") && has("reason=abort() was called at PC 0x4037abcd on core 1  second line"));
    check("a long backtrace ends after 16 addresses", has("4200000f\n") && !has("42000010"));

    g_dump = { true, "from the flash", { "DspWorker", 0x42012345, { {}, 0, false }, "a1b2c3d4e", { 29, 0x10 } } };
    restart();
    check("the RTC memory comes first", has("task=AudioTask\n"));
    check("forget", CrashRecord::forget() && !*CrashRecord::text());
    restart();
    check("forgotten after a restart, too", !*CrashRecord::text());

    g_dump.there = true;
    restart();
    check("without a record in the RTC memory: the core dump", has("task=DspWorker\n") && has("reason=from the flash\n"));
    crash(0, nullptr, 0);
    s_kept.task[0] ^= 1;
    restart();
    check("a damaged record does not count", has("task=DspWorker\n"));
    g_runs[0] = nullptr;
    crash(0, nullptr, 0);
    restart();
    check("no task, no reason, no addresses", has("task=?\nreason=unknown") && has("at=\n"));
    static char longest[300];
    memset(longest, 'x', sizeof(longest) - 1);
    g_runs[0] = longest;
    crash(0, longest, 16);
    restart();
    check("everything as long as it can be fits", has("4200000f\n") && has("elf=a1b2c3d4e 1\n"));
    return fails ? 1 : 0;
}

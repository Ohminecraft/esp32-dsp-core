/**
 * @file sys_cmd.h
 * @brief Protocol for the runtime system settings (CLI tab of the control app), module SYSTEM.
 *
 *  app -> device  CMD_SYS_SET     [key u8][value f32]   ACK 0 = accepted, 1 = refused; followed by the reports
 *  app -> device  CMD_SYS_GET     no payload            one CMD_SYS_REPORT per key
 *  device -> app  CMD_SYS_REPORT  [key u8][value f32]   also sent inside every GET_ALL_STATE dump
 */
#ifndef SYS_CMD_H
#define SYS_CMD_H

#include <stdint.h>

#ifndef CMD_SYS_SET
#define CMD_SYS_SET     0x58
#endif
#ifndef CMD_SYS_GET
#define CMD_SYS_GET     0x59
#endif
#ifndef CMD_SYS_REPORT
#define CMD_SYS_REPORT  0x5A
#endif

enum SysKey : uint8_t {
    // settings (stored in NVS)
    SYS_KEY_MUTE_SOURCE  = 1,       // 0 off, 1 clock absent, 2 input level
    SYS_KEY_MUTE_DB      = 2,       // level threshold, dBFS peak
    SYS_KEY_MUTE_MS      = 3,       // time below the threshold before muting
    SYS_KEY_DUAL_CORE    = 4,
    SYS_KEY_OUTPUT_GUARD = 5,
    SYS_KEY_WIFI         = 6,
    SYS_KEY_RATE_MUTE_MS = 7,       // mute after a sample-rate change, 100..60000
    // actions (value ignored)
    SYS_KEY_REBOOT       = 0x70,
    SYS_KEY_DEFAULTS     = 0x71,    // drop the stored mute/dual core/guard settings (WiFi is left as it is)
    // read only
    SYS_KEY_MUTED        = 0x80,    // state of the mute pin now
    SYS_KEY_LEVEL_DB     = 0x81,    // input peak of the last few hundred ms
    SYS_KEY_MUTE_PIN     = 0x82,    // GPIO, -1 = none
    SYS_KEY_DUAL_AVAIL   = 0x83,    // dual core compiled in and worker running
    SYS_KEY_MASTER       = 0x84,    // built with USE_MASTER_MODE
    SYS_KEY_WIFI_AVAIL   = 0x85,    // 0 in ONLY_SERIAL builds
};

#endif

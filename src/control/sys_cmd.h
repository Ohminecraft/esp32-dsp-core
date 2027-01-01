/**
 * @file sys_cmd.h
 * @brief Protocol for the runtime system settings (CLI tab of the control app), module SYSTEM.
 *
 *  app -> device  CMD_SYS_SET     [key u8][value f32]   ACK 0 = accepted, 1 = refused; followed by the reports
 *  app -> device  CMD_SYS_GET     no payload            one CMD_SYS_REPORT per key
 *  device -> app  CMD_SYS_REPORT  [key u8][value f32]   also sent inside every GET_ALL_STATE dump
 *  app -> device  CMD_SYS_TEXT_SET     [SysText u8][1..48 bytes UTF-8]   ACK and reports as for CMD_SYS_SET
 *  device -> app  CMD_SYS_TEXT_REPORT  [SysText u8][text]                with the others, if the device has the setting
 *
 *  app -> device  CMD_INSTALL        no payload    the app is about to restart the chip into its bootloader: fades out, mutes and holds the pins in quiet_pins.h
 *  device -> app  CMD_INSTALL_READY  [GPIO u8]...  silent, these pins are held. Not restarted within 10 s: the music goes on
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
#define CMD_SYS_TEXT_SET     0x68
#define CMD_SYS_TEXT_REPORT  0x69
#define CMD_INSTALL          0x6E
#define CMD_INSTALL_READY    0x6F

constexpr int8_t SOUND_LEVEL_DB = -45;      // factory level of all sounds and tones of the device (chosen by the user). They go straight to the output, so 0 is as loud as it can get

enum SysText : uint8_t {
    SYS_TEXT_BT_QUERY     = 1,      // AT command that asks the Bluetooth module for the connected device (bt_link.h)
    SYS_TEXT_BT_CONNECTED = 2,      // text in its answer when there is one
    SYS_TEXT_AT1 = 3, SYS_TEXT_AT2 = 4, SYS_TEXT_AT3 = 5,       // AT commands that a gesture of the encoder can send (panel.h); reported empty = none
    SYS_TEXT_BT_VOL_UP = 6, SYS_TEXT_BT_VOL_DOWN = 7,           // one step of the volume of the Bluetooth module, for turning the encoder
};

enum SysKey : uint8_t {
    // settings (stored in NVS)
    SYS_KEY_MUTE_SOURCE  = 1,       // 0 off, 1 clock absent, 2 input level
    SYS_KEY_MUTE_DB      = 2,       // level threshold, dBFS peak
    SYS_KEY_MUTE_MS      = 3,       // time below the threshold before muting
    SYS_KEY_DUAL_CORE    = 4,
    SYS_KEY_OUTPUT_GUARD = 5,
    SYS_KEY_WIFI         = 6,
    SYS_KEY_RATE_MUTE_MS = 7,       // mute after a sample-rate change, 100..60000
    // battery monitor: only reported when an INA226 was found, stored with its other data
    SYS_KEY_BATT_CELLS   = 8,       // cells in series, 1..6
    SYS_KEY_BATT_MAH     = 9,       // capacity, 100..20000
    SYS_KEY_BATT_SHUNT   = 10,      // mOhm, 1..1000
    // power button and automatic off: only reported when the board has a power latch
    SYS_KEY_POWER_ON_MS  = 11,      // how long to hold the button to switch on, 0..10000, 0 = at once
    SYS_KEY_POWER_OFF_MS = 12,      // ... to switch off, 1000..20000
    SYS_KEY_AUTO_OFF_MIN = 13,      // minutes without music or without a clock, 0..1440, 0 = never
    // sounds for switching on and off (audio/sound_player.h): only reported when there is room for them
    SYS_KEY_STARTUP_DB   = 14,      // level at the output, -60..0 dB (SOUND_LEVEL_DB)
    SYS_KEY_SHUTDOWN_DB  = 15,
    SYS_KEY_CONNECT_DB   = 16,      // a Bluetooth device connected
    SYS_KEY_DISCONNECT_DB = 17,
    SYS_KEY_SOURCE       = 18,      // what is heard: 0 Bluetooth, 1 the second input, 2 both (only the CLI sets that); only reported with USING_AUX_IN
    // encoder of a device without a display (panel.h): only reported when it was built in
    SYS_KEY_ENC_TURN      = 19,     // Panel::Turn: 0 none, 1 volume, 2 bass, 3 mid, 4 treble, 5 sub, 6 volume of the Bluetooth module, 7 that and 1 together
    SYS_KEY_ENC_PUSH_TURN = 20,     // ... while the button is pressed
    SYS_KEY_ENC_CLICK1    = 21,     // Panel::Action: 0 none, 1 tone, 2 source, 3 preset, 4 mute, 5 WiFi, 6 to 8 AT commands
    SYS_KEY_ENC_CLICK2    = 22,
    SYS_KEY_ENC_CLICK3    = 23,
    SYS_KEY_ENC_HOLD      = 24,     // 1 s
    SYS_KEY_ENC_LONG      = 25,     // 5 s
    SYS_KEY_TONE_DB      = 26,      // level of the tones that say what the encoder changes now, -60 = none
    SYS_KEY_SOURCE_DB    = 27,      // level of the sounds for the source; only reported when there is room for them (sound_player.h)
    SYS_KEY_PAIRING_DB   = 28,      // level of the sound while no Bluetooth device is connected; this and the next one only reported when there is room for sounds
    SYS_KEY_PAIRING_S    = 29,      // seconds from its end until it comes again, 0..300, 0 = once
    // volume and tone of the device itself (TFT menu, encoder, potentiometers): only reported when it has one of them
    SYS_KEY_BASS_MIN     = 30,      // gain at the lower end, -24..0, whole dB
    SYS_KEY_BASS_MAX     = 31,      // ... at the upper end, 0..24
    SYS_KEY_MID_MIN      = 32,
    SYS_KEY_MID_MAX      = 33,
    SYS_KEY_TREBLE_MIN   = 34,
    SYS_KEY_TREBLE_MAX   = 35,
    SYS_KEY_STEP_VOLUME  = 36,      // dB of one step of the knob, 0.1..6: volume. Only with a knob, 37 only if it changes the tone
    SYS_KEY_STEP_TONE    = 37,
    SYS_KEY_STEP_SUB     = 38,
    SYS_KEY_BATT_LIMIT_V = 39,      // like 8 to 10: volts per cell from which on the limiters spare the battery, 3.6..4.2, 3.6 = never
    // actions (value ignored)
    SYS_KEY_REBOOT       = 0x70,
    SYS_KEY_DEFAULTS     = 0x71,    // drop the stored mute/dual core/guard/power/source settings (WiFi and battery are left as they are)
    // read only
    SYS_KEY_MUTED        = 0x80,    // state of the mute pin now
    SYS_KEY_LEVEL_DB     = 0x81,    // input peak of the last few hundred ms
    SYS_KEY_MUTE_PIN     = 0x82,    // GPIO, -1 = none
    SYS_KEY_DUAL_AVAIL   = 0x83,    // dual core compiled in and worker running
    SYS_KEY_MASTER       = 0x84,    // built with USE_MASTER_MODE
    SYS_KEY_WIFI_AVAIL   = 0x85,    // 0 in ONLY_SERIAL builds, 2 = switched on, but there was not enough memory to start it, else 1
    SYS_KEY_RESET_REASON = 0x86,    // why the chip started: esp_reset_reason()
    SYS_KEY_LAST_OFF     = 0x87,    // what switched it off before: SoftLatch::OffReason, 0 = not the firmware
    SYS_KEY_FIRST_CLOCK  = 0x88,    // ms after the start when the first I2S clock was reported, -1 = none yet
    SYS_KEY_BT_DEVICE    = 0x89,    // BtLink::Shown: 0 not asked, 1 no device, 2 connected, 3 the module does not answer
    SYS_KEY_AUX_DB       = 0x8A,    // peak of the second input, as SYS_KEY_LEVEL_DB; only reported with USING_AUX_IN
    SYS_KEY_BATT_LIMIT   = 0x8B,    // how much they do so now, 0..100 % of what each of them may; only reported with an INA226
};

#endif

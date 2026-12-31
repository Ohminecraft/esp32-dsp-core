# ESP32 DSP Core

Real-time stereo audio DSP firmware for ESP32-S3 (PlatformIO, Arduino framework on pioarduino, ESP-IDF APIs used directly) plus an Electron/browser control app. Owner: Nagumo.

State described here: version 2.0 of firmware and app (2026-12-28), with the effect graph. The number stands in `FIRMWARE_VERSION` (`include/config.h`), `dsp-control-app/package.json` and twice in `package-lock.json`. "v20" in this file, the docs and the tests is not 2.0: it is the last firmware before the effect graph, commit `a91c573`. The source is the authority: if this file and the code disagree, trust the code, say so, and fix this file.

## How to work here

- Reply in Vietnamese. Keep code symbols, API names and technical terms in English.
- Act as an audio DSP engineer and embedded engineer at once. Before adding an effect ask: does it give a measurable or clearly audible benefit over the current chain, and does it fit the CPU/RAM budget?
- Read the relevant code before proposing or changing anything. Do not invent files, IDs, build options, measurements or citations.
- Make the smallest change that does the job. Treat every uncommitted change as intentional user work; check `git status` and the diff first.
- Do not commit, push, change branch, or run destructive git commands (`reset --hard`, `clean`, restoring files, rebase, force) unless asked.
- `include/config.h` and `include/pin_config.h` hold the user's own board settings. Do not overwrite them; add only the define that is needed and say which.
- Never say it builds, works, or is faster unless you ran it. Keep host tests, Xtensa compile and board measurements clearly separate. The user tests on real hardware and sends logs back.
- After a change, report: files changed, protocol/NVS impact, what was tested, what was not.
- For large or risky work (architecture, CPU optimisation) show a short plan first.
- The app UI must not contain sentences explaining what a parameter means.
- `docs/` was rewritten on 2026-12-27, each file in English and Vietnamese. Keep it in step: commands and payloads in `protocol.md`, parameters, ranges and factory values in `parameter-tuning.md`, build switches in `firmware-development.md`, the UI in `usage-guide.md`. The example in `adding-effects.md` was built and tested as it stands there.
- `.agents/rules/antigravity-rtk-rules.md` asks for an `rtk` prefix on shell commands; follow it only if `rtk` is installed.

## Build

```bash
pio run -e esp32s3            # main target: ESP32-S3 N16R8 (16 MB flash, 8 MB OPI PSRAM)
pio run -e esp32              # classic ESP32, 4 MB flash (modified_4MB.csv), no PSRAM assumed
pio run -e esp32s3 -t upload
cd dsp-control-app && npm install && npm start
```

- `default_envs` is empty: always pass `-e`.
- `scripts/build_webui.py` runs before the build and bundles `dsp-control-app/` into `include/embedded_ui.h`. Edit the UI source, never the generated header.
- Flash firmware and update the app together when the protocol changes.
- A push to `dev` or `release` on GitHub publishes a pre-release or release named after `FIRMWARE_VERSION` (`.github/workflows/build.yml`), built from the environments `esp32s3_` and `esp32_` + `full`, `encoder`, `pots`, `serial`, `serial_encoder`, `serial_pots` (`VARIANTS` there). These define `RELEASE_BUILD`: WiFi, TFT, encoder, potentiometers, battery monitor (in all of them) and builtin serial then come from `platformio.ini`; all other switches still from `config.h`.
- Each variant is published as `_install.bin` (all in one, for 0x0) and `_update.bin` (firmware only, for 0x10000). `-t merged` (`scripts/merge_firmware.py`) makes the first one for any environment; flashing it empties `nvs`, the presets in `nvs2` stay.

Feature switches in `config.h` / `-D`:

| Define | Effect |
|---|---|
| `USING_SUB_OUT` | sub output and its own chain (also needs `I2S_SUB_DATA_OUT_PIN`). `SUB_OUT_CHANNELS` (`dsp_types.h`): 2, on the classic ESP32 1 |
| `USING_AUX_IN` | second input on `I2S_AUX_DATA_IN_PIN`, the block AUX IN of the effect graph (`config.h` sets it on the S3 unless `USE_MASTER_MODE`) |
| `USE_MASTER_MODE` | ESP32 is the I2S master (default: slave) |
| `USING_AT_COMMAND_FOR_BT` | AT passthrough on Serial2; also `AT_CMD_BAUD`, `AT_RX_PIN`, `AT_TX_PIN`, and `AT_CMD_BT_DEVICE`, `AT_ANSWER_BT_DEVICE` (defaults of `sys.bt_query`, `sys.bt_connected`) |
| `USING_OUTPUT_GUARD` | output guard (NaN/Inf mute + reset, peak tracking) on by default |
| `DISABLE_DUAL_CORE_DSP` | build the single-core pipeline |
| `DISABLE_PERF_LOG` | removes the `[PERF]` lines (printed only while `prof` is on); leave it undefined while investigating clicks |
| `ONLY_SERIAL` | no WiFi |
| `USING_DISPLAY`, `USING_BATTERY_MON` | TFT with encoder or touch panel, S3 only (`HAS_DISPLAY`; pins and kind of panel: `TFT_*`, `TOUCH_*` in `pin_config.h`), INA226 battery monitor |
| `USING_ENCODER`, `USING_TONE_POTS` | encoder and three tone potentiometers without a TFT (`panel.h`, `HAS_PANEL`); no effect when the TFT is in use. The user switched the encoder on in `config.h` on 2026-12-29; `run.sh` ignores both there |
| `SYS_DEFAULT_MUTE_SOURCE` / `_MUTE_DB` / `_MUTE_MS` / `_RATE_MUTE_MS` / `_DUAL_CORE` | defaults of the CLI system settings |
| `MUTE_PIN` (`pin_config.h`), `MUTE_PIN_LOGIC` (`config.h`) | mute output and the level that mutes |

Algorithm switches kept for A/B: `BQ_USE_TDF2`, `DRC_LR2_FIX`, `DYNEQ_WARM_MODE`, `ISF_SKIP_IDLE_BANK_B` (all 1).

## Hardware and audio I/O

- QCC5125 Bluetooth is the I2S clock master; the ESP32 is slave, full duplex on `I2S_NUM_0`. Output goes to a PCM5102A DAC. The sub DAC uses `I2S_NUM_1`, TX only, sharing BCLK/WS, with two channels on the S3.
- Second input (2026-12-28; reading it was tried on the user's board with a wire from GPIO 7 to 16: same level for both inputs; no ADC yet): an ADC as a slave of BCK/WS of the source, data on GPIO 16, read by the RX half of `I2S_NUM_1`. `AudioIO::readAux()` never waits and keeps one block in reserve, since the two ports end their blocks at different times. In the graph it is the block AUX IN. The port takes 16 KB of internal RAM for DMA, so it is only open while the graph has that block: `useAux()` is the wish, the next `reinit()` opens or closes it, and without enough memory goes on without it. `followSecondInput()` (`main.cpp`, Control task) restarts all ports for that, together, or the sub would be out of step with the mains. The user asked about WiFi: 80 % of the heap was in use before there was an AUX.
- 32-bit slots. `AudioIO` converts to normalized float32 and clamps on output. The audio path is float32 only.
- Supported rates: 44.1, 48 and 96 kHz, detected by `AudioSync` (PCNT on BCLK). No others.
- Buffers are interleaved stereo. `numSamples` in `process()` is the number of stereo frames, not floats.
- `DSP_FRAME_SIZE` is set in `config.h`. The reference config had 256 (classic) / 512 (S3), but the user's S3 board logs show 256: check before computing a budget. At 96 kHz, 256 frames = 2.67 ms and 512 = 5.33 ms. That is the CPU budget, not end-to-end latency.
- 8 DMA descriptors.
- As a slave the I2S clock is always set up for 96 kHz (`clockSetupRate()`), whatever the real rate: the module clock must be at least 8 x the real BCLK, and the source changes rate 1.5-2 s before `AudioSync` reports it. With the setup following the rate, 48 -> 96 kHz ran at 4 x and distorted, in that direction only (fixed; the user confirmed it on the board on 2026-12-26).
- `pin_config.h`: on the classic ESP32 the power latch is GPIO 33, the power button 27 and the mute output 13 (since 2026-12-30; 10 k to GND holds it until the firmware runs): 38 and 39 are inputs only there and 8 belongs to the flash. AT commands use GPIO 16/17 there.
- Power latch (`soft_latch.*`, 2026-12-28): the level of the latch pin is held (`gpio_hold_en`) through restarts. Off = pin low, brownout reset off, light sleep until the button; a mark in RTC memory keeps it off when it is reset meanwhile, not after the reset button. While it sleeps its USB port is gone (`showUsb()`, 2026-12-30), or a computer waits for ever for a chip that does not answer. On the user's board every switching off ended in brownout restarts: GPIO 39 (MTCK) has an internal pull-up during reset (datasheet), which switches the 2N3904 on again, and `setup()` used to set the pin low for a second. Times (system settings 11 to 13; record `power` in namespace `sys`, which also holds the settings of the sounds, the source and the knob): `sys.power_on_ms` 1000, `sys.power_off_ms` 5000 (`SHUTDOWN_COUNTDOWN_MS`), `sys.auto_off_min` 30 (`AUTO_SHUTDOWN_TIMER_MS`), which uses the level detector of the mute (`SystemControl::autoOff()`): no clock, or nothing above `mute_db`. The press that switched the device on does not count for switching off (`SoftLatch::buttonDown()`). After a full loss of power only a pull-down at the base (4.7 k) keeps it off. Not tried with a real latch yet: the user's circuit is broken.
- The user's Bluetooth module is a QCC3095 now (2026-12-28); the QCC5125 board is broken. The QCC3095 gives a clock all the time, also without a connection: 48 kHz at the start (`sys.first_clock` 2608 ms), 96 kHz with LDAC. The QCC5125 stopped its clock without a connection. So "no clock" never happens with the QCC3095, and only the level tells that nothing plays.
- Sounds for switching on and off (2026-12-28; both worked on the board by the user's account, with the partition table before this one): partition `sounds` without a file system (0x550000, 0x740000), 1 MB for each of the seven sounds, 16-bit PCM 48 kHz up to 5 s, header written last. It took the place of `app1` (there is no OTA), of the old `spiffs` and, for the seventh sound, of 1 MB of `app0`, which has 5.25 MB left. `placeOf()` puts that one in front, so the other six stayed where they were on 2026-12-30: `-t upload` writes the new table, and presets and sounds survive it. Added to the main output behind all effects (`addSounds()` in `main.cpp`, `g_sounds.mix()`) since 2026-12-31, by decision of the user, who wants them apart from the DSP: only their own level counts, not volume, preset or graph. Factory level of all sounds and tones: -45 dB (`SOUND_LEVEL_DB`, chosen by the user). The sub gets none (no low-pass there), and no Limiter comes behind them: the music gives way so far that the sum stays below full scale. Before that they went into the input; a level stored then (`F_DIRECT` in the record `power`, `TONE_DIRECT` in `panel` are missing) counts as -45 dB at most. Erasing and writing stop both cores: `writing()` keeps the output silent and pauses `AudioSync`, `service()` does one step per loop of the control task. They need a clock. On the user's board the first upload stood still (2026-12-28): the USB port (HWCDC) drops what its receive buffer does not hold, 256 bytes by default, and the app sends 2.3 KB ahead; now `UartProtocol::init()` sets 4096. Should a module without a clock at the start come back: first ask whether its firmware can give one all the time; else the ESP32 would have to drive BCK/WS itself, only after a check with the internal pull-ups and pull-downs that nobody else does, with series resistors in both wires (not done, needs the user's go).
- Sounds for a Bluetooth device that connects or disconnects (2026-12-28; works on the board by the user's account): the module says nothing by itself, so `BtLink` (`bt_link.*`, no UART in it) asks it with an AT command, once per second while no device is there, and while one is, only when the input was below `mute_db` for a second (decision of the user). A second device while the first is there has no sound; the user accepts that. Command and marker text are settings, since each module firmware has its own: `sys.bt_query` `AT+GRBN`, `sys.bt_connected` `+REMOTE_NAME` (key `btlink` in namespace `sys`; the user's module answers `+ERR=1` without a device). Two answers without the marker = gone, no answer = no change. It asks only while one of the three sounds is stored. `BtAt::watch()` brings it together: while it asks, commands of the app wait and the answer does not go to the app; after a command of the app it does not ask for 3 s. `SoundCue` plays a sound again from its start when the mute or restart of a rate change (LDAC) cut it off, for at most 15 s; since 2026-12-31 the sound for switching on goes the same way (`startCue` in `main.cpp`) and the others wait behind it. The music of a device that has just connected waits for its sound (`BtLink::holdsMusic()`, `SystemControl::gateBluetooth()` in front of the graph): while the module says that no device is there, its input is silent, music there makes the question come every 300 ms, and after 3 s without a device, or without an answer, the music is let in until a device has come and gone. A third sound (slot 6, `pairing`, 2026-12-30) is for the time without a device: `PairingCue` starts it 3 s after the last one is gone, repeats it `sys.pairing_s` (10 s, 0 = once) after its end and stops for good after 3 minutes, only while Bluetooth is the source. The module says that no device is connected, not whether it can be found.
- Noise on the user's board right at power-on (2026-12-28), before the sound for switching on: the QCC3095 gave its clock before 1.1 s, and the data line to the DAC floated until `AudioIO::init()`, after the wait of 1 s in `setup()`. Most likely that is the cause: the user hears it for a random time, too; not measured. `AudioIO::quietLines()` pulls the data lines low at the start of `setup()`; before that only 10 k from DIN to GND helps.
- Pops when the device is switched on and when the sample rate changes (two recordings of the user, 2026-12-31): four large ones of the same shape (correlation 0.94 to 0.99), 1.27 s after power-on both times, and 0.23 to 0.25 s after the clock was gone for a new rate. All of them came while the firmware sent zeros or did not run its I2S yet. The PCM5102A goes to standby without a clock and starts again when it is back (datasheet, 11.5.2): most likely that is the pop, and only a mute behind it helps. `MUTE_PIN` goes to XSMT there and `mute_source` is `level` (user), so by the code XSMT was to be low at all four. Either it is not really low (on GY-PCM5102 modules solder bridge 3 ties it to 3.3 V; the user was asked to measure it), or XSMT does not hold back that start; then the amplifier has to be muted. Small clicks, 18 to 25 dB lower, when a sound starts after silence: most likely the DAC leaves its mute for zeros. Nothing was changed for them.
- Do not change clock topology, I2S role, pins or PCM conversion as a side effect of effect work.

## Source map

```
src/main.cpp                        tasks, reinit, shutdown, PERF log
src/audio/audio_io.*                I2S, PCM conversion, TX-miss / RX-overflow counters
src/audio/audio_sync.*              clock detection
src/audio/sound_player.*            sounds for switching on and off, for Bluetooth, for waiting for a device and for the source, tones for the encoder: storing, playing, their commands
src/effects/dsp_module.h            base class of every effect
src/effects/dsp_pipeline.*          main chain, sub chain, enable masks, order, guard
src/effects/dsp_split.*, dsp_split_cfg.h   dual-core split
src/effects/dsp_graph.*             effect graph -> list of steps (compiler), block types and IDs, storage format; no Arduino code
src/effects/dsp_blocks.*            blocks created at run time, factory values, the parameters of any block as a record (presets)
src/effects/mix_input.*             one input of a mixer: gain that glides, delay line; the parameters of command 01 for mixers
src/effects/helper/biquad.*         TDF-II biquad and SVF, block kernels
src/control/param/param_controller.*  command dispatch, GET_ALL_STATE
src/control/param/preset_manager.*  presets in NVS
src/control/param/preset_v20.*      reads the preset slots of older firmware
src/control/param/settings_manager.*  other stored settings, incl. WiFi on/off
src/control/soft_latch.*            power latch and button, what switched the device off
src/control/system_control.*, sys_cmd.h   auto mute, dual core, guard, WiFi, sounds, range of the tone and steps of the knob (g_system)
src/control/panel.*                 encoder with actions that can be assigned, tone potentiometers, LED answers (devices without a TFT)
src/control/graph_control.*, graph_cmd.h, chain_cmd.h   commands for the effect graph and the chain order
src/control/bt_at.*, log_stream.*   AT passthrough, log + CPU profile
src/control/bt_link.*               is a Bluetooth device connected? asked with an AT command
src/control/display/display.*       task of the TFT: LVGL, knob, finger, backlight, battery monitor
src/control/display/menu.*          pages, focus, edits -> MenuView, a complete description of the picture. No pixels, pins or clock
src/control/display/menu_params.*, menu_curve.*   names, ranges and steps of all parameters; curves of the effects
src/control/display/ui.*, ui_draw.* draw a MenuView with LVGL, only what changed; pass a finger on to the menu
src/control/display/st7789.*, touch.*, encoder.*, fonts/   panel on SPI with DMA, touch chips on I2C or on the SPI bus of the panel, fonts (made by scripts/ui_fonts.sh)
src/control/display/i2c_bus.h       the I2C bus of battery monitor and touch panel, in place of Wire
src/control/display/touch_setup.*   four crosses for a resistive touch panel: from readings to pixels, stored
src/control/wifi/                   WiFi, web server; ws_outbox.h: what waits for the apps on WebSocket
src/utils/audio_cmd_queue.h         Core 0 -> audio task command queue
src/utils/crc16.h                   checksum of stored data
src/utils/crash_record.*            the last crash: task, reason, addresses (`crash` in the CLI), kept in the RTC memory by a panic handler, else from the core dump
unused/                             old experiments, not built
test/host/run.sh                    host tests: graph compiler, blocks, graph switching, presets, commands from several tasks, both filter forms, Compander, Bass Enhancer, DC Blocker, ISF, Limiter, Delay, Crossover, Loudness, oversampling of the Exciter, CLI, the TFT menu, its pages as LVGL draws them (pictures in build/pages), the drivers of panel and touch chips, the logic of the Schematic tab, its files and the System tab against the firmware code (need node), CPU profile, mute logic, power latch, sounds, a simulated Bluetooth module, I2S clock setup and output fades, WebSocket connection of the app, its serial port with a device that reads nothing, the USB port of the device over a restart, the start of WiFi, what is sent to an app that confirms slowly, the record of a crash; pipeline, protocol and old preset slots identical with v20. ONLY="cli swap" runs some of them, REF=<commit> compares with another version
```

App (`dsp-control-app/js/`): `app.js` (connection, WiFi, battery, presets), `protocol.js` (frames, IDs), `store.js` (connection state), `out-tabs.js` (tab bar), `schematic.js` (Schematic tab), `schem-core.js` (its decisions without a page: drawing, warnings, draft), `system-tab.js` (System tab), `sys-core.js` (what it shows for what a device reports, without a page), `block-panels.js` (settings panel by block type), `sound-file.js` (audio file of the user as 48 kHz PCM), `stretch.js` (bars that make the panel and its graphs larger), `download.js` (a text as a file for the user), `block-model.js` (what the device reported, by block ID; also used by the CLI), `graph-core.js` (effect graph: names, transfer format, edits), `block-settings.js` (settings of a block as one object, and the frames that change them), `schem-file.js` (a drawing with its settings as text), `graph-transfer.js` (sends both until the device has them), `cli-core.js` (CLI language, tables of all parameters), `link-watch.js` (does the device still answer?), `debug-log.js` (CLI tab UI and log), `eq-graph.js`, `eq-designer.js`, `drc-graph.js`, `comp-graph.js` (curve of the Compander).

## Tasks

| Task | Core | Priority | Role |
|---|---|---|---|
| Audio | 1 | max-1 | read, process, write |
| DspWorker | 0 | max-1 | stage A of the split pipeline; above the WiFi driver (max-2) |
| Control | 0 | 12 | commands, telemetry, mute |
| Display | 0 | 8 | TFT, encoder, touch panel, battery monitor (same I2C bus as a capacitive touch panel) |
| Sync | 0 | 5 | clock monitor, triggers reinit |

- `reinitPipeline()` (Sync task) and `followSecondInput()` (Control task) both park the audio task; `g_restartLock` keeps them apart.
- Reinit order in `reinitPipeline()`: wait for a preset that is being saved, `parkAudioTask()` (fades out and drains the DMA ring first, 45-100 ms), mute, I2S reinit, pipeline init with the settings that ran (`PresetManager::reinit()`; commands of other tasks wait meanwhile), resume. Never suspend or delete the audio task: it may hold an I2S driver semaphore.
- Mute on a sample-rate change (`g_system.holdMute()`, MUTE_PIN only): `AudioSync` needs 1.5-2 s to confirm a new rate (3 windows of `SYNC_DETECT_INTERVAL_MS`), so two missed reads in a row (30 ms without clock) mute at once for `AudioSync::maxDetectMs()`; after the restart at the new rate `rate_mute_ms` replaces what is left of that hold, so the whole silence is about 1.5-2 s plus `rate_mute_ms`. Same rate again, or the first clock after boot: no extra hold.
- `AudioIO` fades main and sub together over 2048 frames at every start, stop, clock gap and hold (`setOutputOn()`, `cutOutput()`, `outputDrained()`); at full level samples pass unchanged. After a restart the driver replays DMA buffers that were not sent, so `reinit()` preloads zeros into all of them.
- **Only the audio task mutates live DSP state.** Commands from Core 0 go through `AudioCmdQueue` (`post`, `runSync`, `fence`); it drains at most 8 commands or 1.5 ms per frame. Acks are sent from Core 0 by `flushResults()`.
- Added blocks can be deleted at any time. A task of Core 0 that uses one outside a queued command (reports, meters, presets, profile) holds `DspPipeline::graphLock()`. Lock order: the wire (`startBatch()`), then `graphLock()`, then the command queue. So never send a frame while holding `graphLock()` without an open batch, and never take it inside a queued command: that looks its block up by ID when it runs.
- The TFT menu edits through `Menu::onAudio()`, which waits for the queue. `test_display.cpp` fails if an edit goes another way. It takes `graphLock()` only with `try_to_lock` and skips the pass otherwise.
- WiFi starts last, on the Control task (`applyWifi()` in `main.cpp`, `WifiSwitch` in `wifi_switch.h`, 2026-12-31): 48 KB of internal RAM have to be free before its driver and 24 KB behind it, else it is switched off again, the audio goes on, and `sys.wifi`, the System tab and the TFT say "not enough memory" (key 0x85 = 2). Until then it started before the preset and the tasks and took all internal RAM: no serial port, no sound, blocks missing, LED dead (user, `esp32s3_full`). While WiFi runs, added blocks have to leave 12 KB instead of 24 (`blockHeapReserve()`). First run on the board of the user (2026-12-31): it starts, but `TX miss` 169 and `RX overflow` 168 after it, about 0.45 s at 96 kHz. Found in the code, not measured: `esp_wifi_start()` calibrates the radio in the task of the driver (priority 23, core 0), with busy waiting, while DspWorker had 20 and the audio task waits for it; besides that the radio was started twice, and the driver stored its settings in the flash each time. Now DspWorker is above it (`static_assert` in `dsp_split.cpp`), one start, `WiFi.persistent(false)` (`test_wifi.cpp`). The very first start after an erased flash still writes the calibration once.
- The Control task runs `WiFiManager::loop()` whenever WiFi is on, with or without an app: if the device does not reach its network within 10 s after boot, it opens its access point.
- Encoder and potentiometers without a TFT (`g_panel`, 2026-12-28): `Panel::poll()` on the Control task. `KnobGestures` and `TonePot` know no pins and no clock. Each gesture has an action (`sys.enc_*`), what a build cannot do counts as none and is refused. Volume and tone are the `MainMenuParam` of the TFT menu (in dB since 2026-12-30); `Panel::overlay()` lays them over every preset (load, restart, boot). One step is `sys.step_volume`, `step_tone`, `step_sub` (0.1 to 6 dB, factory 2, 1, 1), always to multiples of it (`SystemControl::turned()`), and the tone goes from `sys.bass_min` to `sys.bass_max` and so on (-24 to 24 dB, factory 16 up and down), with potentiometers and the TFT too. Both are only reported after `setKnobs()`: a device with a knob. The sub level does so only once the knob has set it, until the app sets one (`forgetSub()`). What changed is stored 3 s after the last turn and told to the app after 300 ms (`ParamController::tellBlock()`, `tellState()`). Tone from potentiometers is not stored. Volume of the Bluetooth module (`bt_volume`, or `volume_both` with MM Gain; 2026-12-29): one AT command per step, one each 50 ms, at most 16 wait. The device does not know the volume of the module, so after an end stop the two are no longer in step. Pins: S3 encoder 1, 2, 13, potentiometers 9, 10, 3; classic ESP32 18, 23, 4 and 32, 34, 36.
- TFT (rewritten on 2026-12-30 with LVGL 9.6.1 in place of TFT_eSPI; wish of the user: new look, touch if possible). Home page: the tone curve as high as the volume is, filled up to the level of the music; the knob turns the volume, a click goes on to bass, mid, treble, holding it 0.6 s opens the menu. `Menu::update()` builds a `MenuView` every 100 ms or after an input, what moves every 33 ms; `Ui::show()` compares it with its copy and invalidates parts. The curve of the home page, the box of the focus and the list glide (`Ui::tick()`, about 120 ms; texts and sound change at once, what a finger holds does not glide). Everything a page shows has to be in `MenuView`, or it will not be drawn anew (`test_screens.cpp` compares with a complete drawing). Objects of LVGL are in the PSRAM (`lv_malloc_core()` in `display.cpp`), two drawing buffers of 8 lines in internal RAM. `include/lvgl/lv_conf.h` switches off all that is not used.
- Touch: found by itself at the start, first on SPI, then on I2C. The user has a TFT with an XPT2046 (resistive, 2026-12-30): T_CLK and T_DIN on the clock and data pin of the TFT, T_DO on `TOUCH_MISO_PIN` 14, T_CS on `TOUCH_CS_PIN` 17; T_IRQ and the SDO of the TFT stay open. Without a finger it says about 0 for Z1 and 4095 for Z2, which is how it is recognised (`Touch::realSpi()`); if nothing is found, one log line says what was read. It gives no pixels: the first finger, or Settings > Touch panel, opens a page with four crosses (`TouchSetup`); what comes out is in NVS, `sys`/`touch`.
- Capacitive touch (CST816, FT6x36, GT911) on `BATT_SDA`/`BATT_SCL`; a CST816 without a finger sleeps and does not answer. An answer alone does not count, the chip has to give its ID twice (`Touch::real()`): on the board of the user, with nothing on these pins, noise was taken for a GT911 (2026-12-30). They are searched only if the pins have pull-up resistors (`I2cBus::wired()`).
- Power button and automatic off are the job of the Control task with and without a TFT; the TFT only shows them, `g_display.dark()` fades the backlight before the power goes.

### Dual core (ESP32-S3 only)

- Core 0 runs the first part of the main and sub chains on frame n; core 1 runs the rest on frame n-1. Costs one extra frame of latency.
- The split point rebalances every 64 frames from measured cycles. If a module moves from core 1 to core 0, that frame runs serially.
- `runSteps()` executes the steps of the compiled effect graph (see Signal chains). The split is a set of steps (`cutMain[k] | cutSub[j]`), not a chain index.
- Each stage has its own scratchpad and each frame its own buffers. Touch parameters, init or reset only when the worker is idle (`waitIdle()`).
- It can be switched at run time (`set sys.dualcore off`): `DspSplit::process(n, false)` then does everything on core 1, without the extra frame. The audio task uses `DspSplit` in both cases; `processFrame()` and its buffers exist only in builds without `DSP_DUAL_CORE` and in host tests (`DSP_PLAIN_PATH`).

### Internal RAM

It is the scarce thing with WiFi and TFT. The stacks come from the frame sizes in the machine code (2026-12-31): AudioTask 8 KB (needs 4.2 at most, with the commands of the queue), DspWorker 4 KB (below 1.2), async_tcp 8 KB (4.7, `CONFIG_ASYNC_TCP_STACK_SIZE`); `[PERF] Stack never used` gives the real figures. `malloc()` from 1 KB on takes PSRAM (`heap_caps_malloc_extmem_enable()` in `setup()`), so what must be internal has to ask for it with `heap_caps_malloc()`. IRAM comes out of the same RAM: `IRAM_ATTR` only for the audio path and interrupts, `controlTask()` has it no longer. The log ring is in the PSRAM (`logBegin()`). So are, since 2026-12-31, the preset tables of the ISF (6 KB each, `psramOrInternal()`) and the frame buffers that only mixers and the second input use (`DspPipeline::_more`, 12 KB; `DspFrame::buf(i)`); without memory for them the firmware refuses graphs that need them. Buffers 0 and 1, which every graph uses, stay internal. An estimate, not measured: reading a buffer from the PSRAM costs at most about 1 % of a core for each of them at 96 kHz.

## Real-time rules

In `process()` and anything it calls: no allocation, NVS, file, WiFi, Serial or log calls, no blocking lock or delay, no coefficient design, no large stack buffers, no unbounded loops. Allocate in `init()`, check the result, and define a fallback. Smooth gain-like changes. Classic ESP32 has no PSRAM to rely on.

`SharedScratchpad` has `buf1..buf5`. Current users: DRC 1-5, DynamicEQ 1-3, EQ 5 (both channels, half a buffer each; DynamicEQ contains EQs), ISF 1, 2, 5, LeftRightEQ 3-4, BassEnhancer 1-3, Loudness 1-2. Scratch contents do not survive between modules.

## Signal chains

Main (factory order): MM Param Gain, Pre EQ, Pre Gain, Compander, Exciter, Dynamic Bass, Dynamic EQ, ISF 1, EQ 1, EQ 2, Left/Right EQ, DRC, Post Gain. Without `USING_SUB_OUT`, ISF 2 sits after ISF 1.

- What runs is an effect graph (`DspGraph`: blocks and wires). The chains here are the factory graph. Fixed: IN -> MM Param Gain -> Pre EQ at the head, Post Gain before OUT, Sub Gain before OUT_SUB; only Limiters may stand between them and the output (`lockedOutput()`). The sub path is delayed where it leaves the main path (a COPY or MONO step with `align`); if it leaves at several places, through a mixer, it is delayed behind the first block that all of its ways pass. Without a Mono block on it the sub is stereo; with `SUB_OUT_CHANNELS` 1 the compiler adds one.
- AUX IN (kind 0x85, at most one, only with `USING_AUX_IN`): a second source, its buffer is only read. In front of MM Param Gain there may be one mixer that leads only there, so that both inputs go through the volume of the TFT menu. Elsewhere AUX IN can go into any mixer or be the source of the sub. `prepareGraph()` refuses it when less than 24 KB + the port would be left. `heardInputs()` says which inputs reach an output (a mixer input that is off lets nothing through): the mute by level and the automatic off count only those; `musicPlaying()`, for the Bluetooth sounds, only the first.
- Source (`sys.source` bt/aux/mix, key 18, 2026-12-28, factory bt): not in the graph. App and encoder change only between bt and aux, mix is for the CLI (decision of the user). `SystemControl::pickSource()` fades the input that was not picked to silence in front of it, within a block, so the sub follows and presets and mixers stay as they are. If the graph does not have the picked input, what it has is heard. The order in `prepareInputs()` (`main.cpp`) matters: levels of the raw inputs, then the source. The sounds of the device come only at the output, so they are heard with every source, also when the volume is at Silent or muted by the knob; they count for the mute by level through `soundPlaying()`. The app has the select Source in the bar of the Schematic tab while the graph on the device has an AUX IN; mix is only shown there, not offered. `SourceCue` plays the sound of the new source (slots 4 and 5), whoever changed it.
- Tones for the encoder (`SOUND_BASS` to `SOUND_VOLUME`, 2026-12-28): made in `SoundPlayer::mix()`, nothing stored, so also on the classic ESP32. Under them and under the sounds for the source the music is 20 dB lower (user's wish); under those for switching on and Bluetooth it goes on, lower only by what they need below full scale. A new sound lets the one before fade out in 10 ms.
- Mixer (kind 0x83, up to 4 inputs): gain, polarity and on/off belong to the wires (`GraphWire`), not to a block. The compiler makes a GAIN step of the first input and an ADD step of each other one, placed as early as possible; each has a `MixInput`, which delays it until the latest branch is there (`graphPlanDelays()`, for every block). A delay line is as long as the blocks with lookahead of the other branches can need (`GraphStep.late`): 960 frames each + one block, in PSRAM. An input with `sync` off (`GraphStep.early`, 2026-12-30, the switch Sync delay in the app) does not wait: it comes earlier than the others, which gives a comb filter if it is the same music; everything behind the mixer still counts its latency as before. Limits: `GRAPH_MAX_BUFFERS` 4 on the S3 (3 without a sub output), `GRAPH_MAX_LINES` 8; the classic ESP32 has 0 lines and refuses every mixer. Setting an input (`setMixerInput()`) compiles to the same steps, so the sound goes on.
- Each block has a type (`BlockType`: stored in presets, append only) and an ID, its address in commands, presets and the CLI. Built-in blocks have their module ID. Any number of further blocks of every type can be added, with IDs from 0x20 on that the app picks. They live on the internal heap, their lookahead lines in PSRAM if there is any; a block that would leave less than 24 KB of internal heap is refused. At most 40 effects on the S3, 22 on the classic ESP32.
- Changing the graph: Core 0 checks and compiles it and creates the new blocks (`prepareGraph()`, about 4 KB of heap besides them), the audio task takes it over (`useGraph()`), the output fades out, `serviceGraph()` switches once per block while it is silent, resets blocks that were not running, waits for the delay lines, and the output fades in. Later Core 0 deletes the blocks that were removed (`freeRetired()`). A graph that compiles to the same steps does not interrupt the sound. A built-in block that was out of the graph comes back with factory values, like a new one.
- Chain order (commands `53`-`55`, for older apps; this app does not use them) is a view of the graph and exists only while that is two plain chains with every built-in block and no added one. There the first three and the last slot are locked.
- The effect list of the TFT menu (`Menu::buildEffects()`) holds the blocks of the running graph, added ones with their names, in the order they run, what only the sub needs next, mixers last. The TFT cannot change the graph. The page of a block that leaves the graph closes.
- `DSP_MODULE_COUNT` is 14 and counts ISF 2 even when it runs in the sub chain.

Sub (`USING_SUB_OUT`): Dynamic Bass, EQ, Dynamic EQ, ISF 2, DRC, Sub Gain (locked last).

- Input is (L+R)/2, taken after Pre Gain in the factory graph (user decision of 2026-12-26). Without the Mono block both channels go to the two channels of the sub DAC. In presets saved by v20 it stays after Pre EQ, as it was there. Main EQ or DRC only affects the sub when the graph is drawn that way.
- The tap is delayed to match the lookahead latency of the main path, by at most 4800 frames.
- The enable flag of Sub Gain is the master switch; when off, the sub chain is skipped.
- Sub EQ defaults to a 4th-order Butterworth low-pass at 80 Hz, enabled.
- Sub Gain has polarity invert (param 2).

### Module IDs

| ID | Module | ID | Module |
|---|---|---|---|
| 01 | Pre Gain | 0B | ISF 1 |
| 02 | Compander | 0C | ISF 2 |
| 03 | Exciter | 0D | Pre EQ |
| 04 | Dynamic Bass | 0E | MM Param Gain |
| 05 | Dynamic EQ | 0F | (was Virtual Bass) |
| 06 | EQ 1 | 10 | Sub Gain |
| 07 | EQ 2 | 11 | Sub Dynamic Bass |
| 08 | DRC | 12 | Sub EQ |
| 09 | Post Gain | 13 | Sub Dynamic EQ |
| 0A | Left/Right EQ | 14 / 15 | Sub DRC / (was Sub Virtual Bass) |
| | | F0 | System |

0x16-0x1F are reserved for built-in blocks, 0x20-0x7F are blocks added to the graph, from 0x80 on its ports, Mono blocks, mixers and AUX IN.

Virtual Bass was removed on 2026-12-27 by decision of the user (it sounded strange and took much CPU). IDs 0x0F and 0x15, block type 6, bit 14 of the main mask and bit 5 of the sub mask are never used again: presets, drawings and files of older versions have them. `graphUnpack()` and `schem-file.js` take such a block out and connect what fed it with what it fed.

Enable-mask bits are tied to module ID, never to chain position. Use `getEnableMask()/applyEnableMask()` and the sub equivalents. Added blocks have no bit: their state is in the list of blocks (`5F`).

- Main: 0 MM Param, 1 Pre EQ, 2 Pre Gain, 3 Compander, 4 Exciter, 5 Dyn Bass, 6 Dyn EQ, 7 ISF 1, 8 ISF 2 (unused with sub), 9 EQ 1, 10 EQ 2, 11 L/R EQ, 12 DRC, 13 Post Gain.
- Sub: 0 output on, 1 Dyn Bass, 2 EQ, 3 Dyn EQ, 4 DRC, 6 ISF 2.

## Protocol (USB Serial 115200 and WebSocket)

`[AA][55][CMD][MODULE][LEN_L][LEN_H][DATA][CRC]`, CRC = XOR of CMD..DATA, max payload 64 bytes. A WebSocket message from the device may hold several frames, one to the device holds exactly one. `WsOutbox` (2026-12-31) collects what is sent in pieces of 4 KB (PSRAM, 64 KB at most) and hands on the next one only when every client has confirmed the last; one that confirms nothing for 8 s is disconnected. Never send with `binaryAll()` past it: the library sends one message per confirmation and keeps the others in the internal RAM.

| CMD | Meaning |
|---|---|
| 01-03 | set param, enable, disable |
| 04-07 | EQ band, DynEQ low band, DynEQ high band, DynEQ thresholds |
| 08-0A | save preset, load preset, get all state |
| 0B-0E | ISF preset, band, get state, config |
| 10-16 | WiFi |
| 39, 40-4D | CPU/meter/battery requests and state reports (4B enable mask, 4A current preset) |
| 50-52 | BT AT send, receive, capability |
| 53-55 | chain order set, get, report (module F0 = main, 10 = sub); report without IDs = the graph is not two plain chains |
| 56-57 | log control (expires after 10 s), log data |
| 58-5A | system setting set `[key u8][f32]`, get, report |
| 5B-5D | effect graph set (empty = factory), get, report: `[index][count][up to 60 bytes]`; refused = ACK `[1][GraphError][block]` |
| 5E-5F | list of blocks get, report: `[index][count]` and up to 12 x `[ID][type][flags: 1 = on, 2 = running][load u16, 0.1 % of one core]` |
| 60-61 | load of both cores get, report: `[core 0 u16][core 1 u16]`, 0.1 % of the time for one block, FFFF = does no audio |
| 62 | meter of a Bass Enhancer: `[level dB f32][boost dB f32]` |
| 63 | meter of a Limiter: `[true peak that comes in dB f32][gain dB f32]` |
| 64 | meter of a Loudness block: `[momentary][short-term][integrated]` LUFS and `[boost at 20 Hz dB]`, f32 each, -96 = nothing yet |
| 65-67 | sounds: order, data, report (`sound_player.h`); slots 0 on, 1 off, 2 Bluetooth connected, 3 disconnected, 4 source Bluetooth, 5 source AUX, 6 waiting for a device |
| 68-69 | system setting that is a text set, report: `[key u8][1 to 48 bytes]`, key 1 `sys.bt_query`, 2 `sys.bt_connected`, 3 to 5 `sys.at1` to `sys.at3`, 6 `sys.bt_vol_up`, 7 `sys.bt_vol_down` |
| 6A-6B | record of a crash get / forget, report (`crash_record.h`) |
| FE / FF | ACK / error |

- Numbers are little-endian. Set-param is `[param u8][value f32]`.
- The module byte is the ID of the block, added ones included. No such block, or a command for another type: ACK 1.
- Units are historical and asymmetric, so copy an existing builder/handler pair instead of guessing. EQ band gain is sent as dB*256 and Q as Q*1024, but reported as real values. DRC ratio is sent x100 and reported real. DRC param IDs differ between SET (2 fc1, 3 fc2, 4 qLp, 5 qHp) and REPORT (2 fc1, 3 qLp, 4 fc2, 5 qHp, Q as Q*1024).
- Command 01 with the ID of a mixer sets an input i of the graph in use: i gain dB, `0x10` + i inverted, `0x20` + i on, `0x30` + i sync. It is reported with the graph only. In the graph these are the gain, bit 7, bit 6 (= off) and bit 5 (= no sync) of the wire.
- Parameter `0x40` of command 01 is the filter form (0 biquad, 1 SVF) of every block with filters.
- Parameters from `0x50` on (`PARAM_HIDDEN`) are the hidden parameters of a type, numbered in the order of the `f.hidden()` lines in `dsp_blocks.cpp`. Values outside the range are limited, an unknown number or NaN is refused.
- Graph format: version 2, 3 with a table of names behind the wires, or 4 with the courses of wires that were laid by hand at the end (`GRAPH_COURSES_MAX` 512 bytes, their size in header bytes 4-5; 2026-12-30). The firmware writes the lowest version that holds everything and only stores names and courses. Flag bit 1 = this firmware keeps courses. Flag bit 0 of the header = a sub path without a Mono block is meant to be stereo; without it `graphUnpack()` adds the Mono block that older firmware played it with (`addSubMono()`, the app does the same with files of version 1).
- Queued commands are ACKed before the state dump arrives. Do not treat the first ACK as "state loaded".
- `GET_ALL_STATE` sends the built-in blocks, then the graph, then the parameters of the added blocks and the list of blocks, and an ACK at the end.
- Extend with new commands instead of changing payloads. Report new features in `GET_ALL_STATE` so the app shows them only when the firmware has them.

## NVS

- Presets: 5 slots in partition `nvs2`, one namespace per slot, one key `preset`: version, CRC-16, the graph (`graphPack()`, with the names of the blocks) and one record for each of its blocks; at most 6000 bytes, else the save is refused. v20 cannot read it.
- A record (`dsp_blocks.*`) lists the parameters of a type once, for writing and for reading. Append a new one at the end of `head()` or `item()` with its neutral value; never reorder or remove. A type or ID that the firmware does not know is skipped.
- Loading sets every block: from its record, or to factory values. An empty or damaged slot gives the factory settings; empty slots stay empty at boot. A graph the firmware cannot use (sub blocks without `USING_SUB_OUT`, no memory) is replaced by the factory graph, and the records of the built-in blocks still apply.
- Slots of older firmware (keys `blob`, `sub`, `order`, `suborder`, `graph`) are converted when they are loaded, and replaced when the user saves over them. If both kinds are in a slot, older firmware saved it last, and that counts.
- MM Param Gain at "Silent" leaves -100 dB (`setMuteGain()`, 2026-12-31): the user heard a small click there. The PCM5102A switches its output off after 1024 frames of zeros (datasheet, 9.3.2.3) and its offset makes a step. Derived from that and from a simulation in which the fade itself was clean, not measured. The other gains still mute to zero.
- Not part of a preset: MM Param Gain, the mute of Pre Gain and Post Gain, the ISF override.
- Also in `sys`: `power` (power button, sounds, source, range of the tone, steps of the knob), `btlink`, `panel` (actions of the encoder, AT texts, sub level, level of the tones), `touch` (where a resistive touch panel is pressed for which pixel; stays valid when `TFT_UPSIDE_DOWN` changes).
- System settings: namespace `sys`, key `cfg`; only values the user set override the defaults. `rate_mute_ms` uses two former padding bytes, so v20 still reads the record. Current slot: `settings`. Menu volume and tone: `main_menu_param`, four floats in dB (the 4 bytes of older firmware are converted), laid over the preset only in builds with a TFT, an encoder or potentiometers.
- Battery monitor: namespace `bat_cfg`. Its cells, capacity and shunt are system settings 8 to 10 (`sys.batt_cells`, `sys.batt_mah`, `sys.batt_shunt`), only there with an INA226; `setConfig()` hands them to the task that runs `update()`. CRITICAL (shutdown) needs `LIION_LOW_MS` = 60 s below 3.6 V per cell. Factory: 5 cells, so another pack has to be set within that minute. Why it was switched off, why it started and when the first clock came are the read-only keys 0x86 to 0x88 (`sys` in the CLI); the first is stored in namespace `latch` until the next start.
- Flash writes stall both cores; keep them away from the audio path.

## App rules

- Vanilla JS/HTML/CSS. Must keep working over Electron Serial, Electron WebSocket and in the browser from the embedded UI.
- `build_webui.py` concatenates all JS into one scope: duplicate top-level names silently overwrite each other. Use unique names or wrap the file in a function. `TWO_PI` is the only accepted duplicate.
- Tabs: Schematic, System, CLI.
- System (2026-12-30, wish of the user: too many `sys` settings for the CLI alone): every setting of `sys` except the hidden parameters of effects, the sounds, and what the device says about itself. `sysCore.layout()` decides from the reports what is shown; a new setting needs a row there, else `test_system_tab.mjs` fails. Changes are sent on release, never while something is dragged or typed: each one is a write to the flash. While the tab is shown it asks for all settings twice a second (`59`). Sounds, restart and reset are lines of the CLI (`runCliLine()`), so there is one implementation of them.
- Schematic: blocks and wires are a draft with undo, sent by Apply; switches and panels act at once. The device alone decides whether a graph is allowed, the app shows its refusal at the block. A graph that comes from elsewhere (preset, CLI) replaces the draft, and the status line says so.
- Warnings (`warnings()` and `overload()` in `schem-core.js`) stop nothing. A core is reported above 90 % until it is at 85 %.
- In the drawing: right button moves the view, wheel zooms, left button on an empty place draws a box that selects blocks, which are then moved together. Pins: blue = input, orange = output, the name shows on hover. A pin that is held for half a second changes places with the one across; the signal path stays, wires pick the nearest pins by themselves (`route()`). A finger scrolls and draws no box.
- A wire can be laid by hand (2026-12-30, wish of the user): pull a piece of it (`pull()`), or click an output, corners and the block. Its `course` is `{ from, to, at }`, never changed in place, only replaced; it is part of the draft, presets and files (`"course": "right 354 104 -16 left"`). `laid()` draws it, or says that it no longer fits: then `route()` does. Auto wire or a double click removes it, Arrange all of them. The app offers it only if the device keeps courses (`g.canLay`).
- What moves: blocks after Undo, Redo, Arrange (180 ms, `placeAll()`), the curves of an EQ when its panel is built again (200 ms), the blocks that Apply changed or the device refused. Never what somebody drags; nothing with `prefers-reduced-motion`.
- A wire goes round the blocks between its ends (`routes()`), the first inputs of a mixer come in at a side each: it has inputs on three sides, its output on the one that `flip` names. A wire is known by where it leads to, block and input (`keyOf()` in `schematic.js`): a mixer has several.
- Inputs of a mixer that the device has are set at once and change the drawing and its Undo steps alike (`draft.input()`); others wait for Apply.
- AUX IN is in the list only if the device reports `sys.aux_level` (`blockModel.hasAux()`), and only once in a drawing. `graphCore.isInput()` stands for IN and AUX IN. Arrange puts it below IN when it leads to a mixer in the first row.
- Which way a block is turned is part of the draft and of the preset: bits 6 and 7 of the number byte of a node, which only the app reads. So block numbers (`eq3`) go up to 63.
- A block can have a name (Name field, F2 or double click, `graph name`): UTF-8, at most 32 bytes, part of the draft, presets and files. The firmware only stores it. Commands and the CLI use the short names.
- The sizes of the panel and its graphs, and the gain range of the EQ graphs (3 to 48 dB up and down, one for all, default 24), belong to the browser (`localStorage`), not to the device. The limits of a band do not depend on the range; a band outside it is drawn as an arrow at the edge.
- Export and Import (`schem-file.js`): JSON with the names and units of the CLI, no IDs, the same content as a preset. An imported file is a draft with settings: its blocks are locked until Apply, Undo drops it. `graph-transfer.js` mutes both outputs, sends what differs, reads the state again and repeats until nothing differs; meanwhile presets and the CLI wait (`schematic.busy()`). Undo after Apply brings back the drawing, not the settings.
- Pre EQ, Pre Gain and Post Gain show no switch and stay on. Sub Gain keeps its switch, which turns the sub output on/off. While it is off, the blocks that only the sub needs are locked.
- Panels are built by block type, never by ID: built-in and added blocks share them. They read and write the model of `block-model.js` and are built again after every state dump.
- A complete state dump replaces the model, so nothing stays of a block or preset that it does not mention.
- Bump the `?v=` query in `index.html` when JS or CSS changes. The page in the firmware has an ETag (`UI_HTML_ETAG`, made by `build_webui.py`): the browser asks at each visit whether it is still the same. Until 2026-12-31 it was told to keep the page for 7 days.
- The window for a file is opened in the click itself (`chooseSound()`), never behind an `await`: Safari on the iPhone opens nothing later than that and sends no event. `sound ... load` asked the device first, so on the user's iPhone XS Max nothing opened and the System tab stayed locked (2026-12-31). Lock nothing until there is a file.

### CLI tab

`help [group]`, `get [group|path]`, `set <path> <value>`, `set <group|band> k=v ...`, `enable|disable <module>`, `save|load 1-5`, `graph [connect|cut <a> <b> | add <block> [before <block>] | move <block> before <block> | remove <block> | name <block> [<text>] | apply | revert | factory]`, `atcmd <AT command>`, `sound [startup|shutdown|connect|disconnect|pairing|source_bt|source_aux load|play|remove]`, `sys [defaults]`, `wifi on|off [force]`, `reboot`, `crash [forget]`, `log on|off`, `prof on|off`, `clear`.

- Every effect parameter must have a `set` command: when you add a parameter, add it to `cli-core.js`. Built-in and added blocks of one type share its table (`GROUPS`, `TYPE_GROUPS`); `test_cli_graph.mjs` sets everything that `help <group>` lists. The same tables say what a file holds: a value that the firmware keeps in steps needs `grid` (steps per unit) there.
- `graph` edits are a draft in the CLI until `graph apply`; the device alone decides whether a graph is allowed. A wire to a mixer goes to its next free input or to `mix1.in2`, and `add ... before mix1.in2` puts a block into that branch. Sub source: `graph connect <block> mono`, stereo sub: `graph remove mono`.
- Second input: `graph add mix before menu_gain`, `graph add aux`, `graph connect aux mix1`. `sys.aux_level` shows `not used` while the graph has no `aux`.
- `set mix1.in2 gain=-3 invert=on`, `set mix1.in2 off`, `set mix1.in2 sync=off`: inputs of a mixer of the graph in use. The values are read back from the graph.
- Hidden parameters (limits and times inside the effects) are CLI only, never in a panel: `get bassenh1.adv`, `set bassenh1.adv.gate -100`, `set bassenh1.adv factory`. `get <block>` shows only those that are not at the factory value. Compander, Exciter, Dynamic Bass, Dynamic EQ, ISF, Bass Enhancer and Loudness have some. A file holds them only when one was changed; one that is missing in a file has its factory value.
- Every block with filters has `<group>.filter` = `biquad` or `svf`. Points of the curve of a Compander are `comp.k1` to `comp.k5`; `comp.k1.level` is `comp.threshold`.
- `graph add eq` takes a built-in EQ that is not in the graph, else a new block with the next name: `eq3`, `comp2`, `isf3`, `lreq2`, `gain1`... It starts switched off (`gain` on) and has a group of its own: `get eq3`, `set eq3.b1 type=hp freq=40 on`, `enable eq3`. `graph` also lists what each running block needs of one core.
- `atcmd AT+VER` sends the text as typed plus CR LF to the Bluetooth module (needs `USING_AT_COMMAND_FOR_BT`). Every line the module sends, also unasked, is shown as `AT: <line>`.
- One bad value refuses the whole line. Results are echoed from values read back from the device.
- System settings (applied and stored at once, not in presets): `mute_source` off/clock/level, `mute_db`, `mute_ms`, `rate_mute_ms` (100-60000), `dualcore`, `guard`, `wifi`, with a power latch also `power_on_ms`, `power_off_ms`, `auto_off_min`, and with room for sounds `startup_db`, `shutdown_db`, `connect_db`, `disconnect_db`, `pairing_db`, `pairing_s`; with AT commands also the texts `bt_query`, `bt_connected` and the read-only `bt_device`, with a second input `source` and `source_db`, with a knob or a TFT `bass_min` to `treble_max` and `step_volume`, `step_tone`, `step_sub`, with an encoder `tone_db`, `enc_turn`, `enc_push_turn`, `enc_click1` to `enc_click3`, `enc_hold`, `enc_long` and the texts `at1` to `at3`, `bt_vol_up`, `bt_vol_down`. In master mode `clock` means `level`. Defaults: clock, -70 dBFS, 3000 ms, 3000 ms, dual core on. `mute_source off` also switches off the mute on a rate change.

## Adding an effect or parameter

A new effect is a block type that the user adds to the graph; it needs no module ID, no place in a chain and no mask bit. `docs/adding-effects.md` has all the code of a small example.

1. Module in `src/effects/`, deriving from `DspModule`: `init`, `process`, `reset`, `getName`, `getModuleId`/`setModuleId`, `BLOCK_TYPE`/`getBlockType`, `friend struct BlockParams`, `hasFilters()`/`useFilterForm()` if it has filters, and `latencySamples()` if it adds delay. The destructor frees what `init()` allocated; `init()` runs again at every sample-rate change.
2. `BlockType` in `dsp_graph.h`: append; `#include` in `dsp_pipeline.h`. The app has the same list in `graph-core.js` (`TYPE`, `TYPES`; names with small letters only).
3. `dsp_blocks.cpp`: `createBlock()`, `withType()`, and the parameters in `BlockParams` (`head()`, `item()`), which is all that presets need. Other factory values than the neutral ones: `resetBlock()`.
4. `param_controller.cpp`: set with length and range checks, report in `sendBlock()`, meter in `sendMeter()` if any.
5. App: `cli-core.js` (`TYPE_GROUPS`, `filters: true` if it has filters), `block-model.js` and `block-settings.js` if it has more than plain parameters, `block-panels.js` (`PLAIN` or a panel of its own), `schematic.js` (`PALETTE`) and `schem-core.js` (`TITLES`).
6. Tests: `test_blocks.cpp` goes through every type, but needs its setters in `edits()`, its class in `builtin()` and, if it has filters, a place in `filters()`; add the new one to `TYPES` in `test_cli_graph.mjs`. `test_schem_file.mjs` finds it by itself; more than plain parameters need an entry in its `scramble()`.
   TFT: values and name in `menu_params.cpp` (`MenuTable`, `typeName()`), a curve in `menu_curve.cpp` if it has one; `test_menu_params.cpp` and `test_display.cpp` go through all types.
7. Check: 44.1/48/96 kHz, sub on/off, dual core on/off, NaN/Inf, silence, full scale, clicks on enable/disable, preset round trip, mono compatibility for stereo effects. Compare loudness-matched.

A hidden parameter: a line `f.hidden(member, min, max, factory)` at the end of `head()`, `changed()` beside it if something must be calculated again, and an entry at the end of the `hidden({ ... })` list in `cli-core.js`; command, report and presets follow. Tests: `HIDDEN` in `test_blocks.cpp`, `test_control.cpp`, `ADV` in `test_cli_graph.mjs`.

A parameter of an existing effect: points 3 (append), 4 and 5, and `menu_params.cpp`. A new built-in block (it needs a module ID in `config.h`, an instance in `dsp_pipeline.*`, both chain layouts and a free mask bit) only if it must exist in every graph.

For research proposals give: purpose, overlap with existing modules, signal flow, sources and licences, CPU/RAM/latency estimate marked as an estimate, risks, recommendation. Priorities: psychoacoustic bass, speaker protection/limiting, loudness compensation, dynamics, then stereo; creative effects only on request.

## Performance facts (board, 96 kHz, frame 256; budget 2667 us, 2500 cycles/sample)

Measured while there was a Virtual Bass, which no longer exists.

| Version | Case | Result |
|---|---|---|
| v16, one core | Virtual Bass + Compander on | 2689 cycles/sample = 107% |
| v18, two cores | light | core 0 702 us, core 1 1226 us (max 1558) |
| v18, two cores | heavy, sub on | core 0 1519 us, core 1 2272 us (max 2545) |
| v20 + real `-O2`, two cores | Pre EQ, Compander, Exciter, Dynamic Bass, ISF 1, EQ 1, multi-band DRC; sub off | core 0 713 us, core 1 793 us (max 943), no TX miss |
| graph engine of 2026-12-26, two cores, guard on | same without Pre EQ; sub off | core 0 626 us, core 1 875 us (max 1122), no TX miss |
| graph engine of 2026-12-26, two cores, guard on | the same + Virtual Bass; sub off | core 0 899 us (max 913), core 1 914 us (max 1148), no TX miss |
| log of 2026-12-29, two cores, guard off | Compander, Bass Enhancer, Exciter, EQ 1; sub off | core 0 550 us (max 554), core 1 675 us (max 746), no TX miss, 6 s of it |
| log of 2026-12-29, two cores, guard off | the same + sub with one EQ | core 0 555 us (max 585), core 1 958 us (max 992), no TX miss; at 48 kHz (budget 5333 us) core 1 1526 us (max 1595), with `oversample` of the Exciter |

- Most expensive modules: Dynamic Bass (305 cycles/sample), ISF (260, up to 560 while it moves between presets), Exciter, Dynamic EQ.
- Host/x86 timing does not predict the S3: a "halved instruction count" EQ change barely moved cycles on the board. Decide with `prof on` and `[PERF]` logs.
- `[PERF]` lines come only with `prof on`, on the debug serial port too, so that they do not push the other logs out of the 4 KB ring. Counters are running totals since boot; maxima cover the last 2 s.
- In `[PERF]`: rising `TX miss` during playback means late output; `DAC clip` or peak > 1.0 means overload; rising max us or timeouts mean CPU/flash stalls.

## Open items

- Access point (user, 2026-12-31): some time after a device had connected, the free heap fell from 12 % over 6 % to 0 % and the firmware crashed; as a station WiFi is fine by the user's account. From the code and a simulation, not measured on the board: each frame was a WebSocket message of its own in the internal RAM, up to 512 waited per client, and one left per confirmation. With one each 120 ms, as from a phone that saves power, 260 KB would have been waiting after 20 s, now 80 bytes (`test_ws_out.cpp`). The web UI works on the iPhone XS Max of the user since (2026-12-31, no log seen). Wanted: `[PERF] Heap` with an app at the access point for some minutes. `crash` said that nothing was recorded; why the chip wrote no core dump is not known (the user's supply sagged at that time, which also caused part of the crackling). Since then the firmware keeps a record in the RTC memory, too, with the internal RAM that was free (up to 0.5 s old). It is gone with the power.
- To be confirmed on the board of the user (2026-12-31): the click at Silent is gone; `esp32s3_full` with WiFi on starts, the app connects over USB, the preset is complete. WiFi starts there (2026-12-31). Wanted: whether `TX miss` stays flat now, the line `[WIFI] Started in ... ms, TX miss ... Internal RAM free: ...` and `[PERF] Heap` and `Stack never used` with music. That WiFi needs 50 to 60 KB is an estimate, and so are the two limits. Static internal RAM of `esp32s3_full` went from 146 520 to 116 296 bytes on that day (see Internal RAM); with WiFi off about 100 KB should be free then (estimate). More to gain, each at a price (not fewer DMA buffers, see the original complaint below): the second LVGL buffer (5 KB), the port of the sub only while a sub is used (16 KB), effect code out of the IRAM (up to 30 KB, costs CPU).
- Crash of `esp32s3_full` while music played, noise first and then the restart (user, 2026-12-30): found with a log of the user of that day, three crashes 18 s apart, all in the interrupt of the I2C driver (`i2c_isr_receive_handler`). ESP-IDF 6.1.1 does not forget a reading that failed, and what is sent next lets its interrupt write to an address that is no longer valid (newer versions reset `contains_read`). The search for a touch panel did that every 0.4 s: noise on GPIO 41/42 with nothing connected looked like a GT911, and reading its number failed. And the bus was opened in `setup()` on core 1 but used on core 0, so that the interrupt could run after the call. Now `I2cBus` (`i2c_bus.h`), not `Wire`, for everything on that bus: opened by the task that uses it, opened anew after a reading that failed, no search on pins without pull-ups. Host tests with a bus that has the fault. On the board of the user: an hour of music without a crash (2026-12-30, WiFi off); not tried with WiFi, nor with an INA226 or a capacitive panel on the bus.
- After a restart from the app the device did not answer, and connecting again failed (user, 2026-12-31); after a crash the app stood at "Verifying", most likely for the same reason. The USB port of the S3 (USB Serial/JTAG) goes on through `ESP.restart()` and a crash and holds one packet of 64 bytes: what the app sends meanwhile waits in it, `HWCDC::begin()` of the Arduino core 4.0.0 clears the interrupt that tells of it (arduino-esp32 issue 13137, fixed there after 4.0.0), and the port refuses everything until it is read. `UartProtocol::init()` reads it now; that can stay with a newer core. Tested with a simulated port (`test_usb.cpp`), not on the board yet. On the app side: a write to a port that the device does not read ends after 2 s (`serial.js`), opening a port after 4 s, `link-watch.js` gives a silent connection up after 15 s and has the settings read again after a restart that the app asked for (`restarts()`). The chip stores a core dump in the partition `coredump`; `crash` shows it if there is no record in the RTC memory, `esp-coredump` with the `firmware.elf` of that build decodes it. The interrupt of the encoder is not registered as IRAM, so it waits while the flash is written.
- `hardware/` (2026-12-30): KiCad projects of a 2.1 amplifier board with BTM395 and ESP32-S3, 100 x 90 mm, two DAC versions. Checked by ERC and DRC only, never built. No hole is below 0.3 mm (2026-12-31, smaller ones cost much more at the maker): vias 0.6/0.3, and the footprints of ESP32-S3 and ES9018K2M with 0.3 mm vias are in `hardware/lib`, not those of KiCad. After moving vias compare the filled areas, too: DRC says nothing when a piece of a ground plane is cut off and dropped. 3.3 V comes from AP2112K-3.3 regulators since 2026-12-31 (the user cannot buy the AP63203WU buck): U205 for the ESP32 alone (`3V3_ESP`), U202 for the rest (`3V3`). `*-cpl.csv` is the list for an assembler, with the angles of KiCad. Its README lists what is not certain. The amplifiers are muted from PVCC, not from 3.3 V, which is gone first when the device is switched off (a pop, found on 2026-12-30). The MODE pin of the boost (HT7178) stays open until the user has checked it: do not change the boost. C310 has 2200 uF since then, C712 room for 10 to 16 mm (wish of the user; more than 220 uF there only after the load test, with C302 at 470 nF). The project files switch the silk screen checks of DRC off (`silk_overlap`). J6 `TOUCH` (T_CLK, T_CS, T_DIN, T_DO, the order of the module) stands in the middle of the board: J5 has no room for more pins between the two USB ports.
- Original complaint: after long playback the sound becomes distorted, then noisy, then recovers by itself. Root cause not confirmed on hardware. Seen after 2 to 4 hours with the Arduino core 3.x; a larger frame and more DMA buffers were the answer of the user then (2026-12-31). Likely, from the code of that time: until `3ffdb16` (2026-06-10) the input was a slave of the QCC5125 and the output a master with the clock of the ESP32, on other pins. Two clocks drift apart until a ring is empty or full; more buffers only make that take longer. Since then all ports run on one BCK/WS, so that this cannot happen in slave mode. Not known: whether it was ever heard after that change. The buffers are now only a reserve for a late audio task: 8 x 256 frames = 21 ms at 96 kHz. Keep 8.
- The code of 2.0 runs stably on the board by the user's account (2026-12-28); no log seen, and not said with which blocks. So these have no CPU figures from the board: Limiter, Delay, Crossover, Loudness, oversampling of the Exciter, DC Blocker, mixer inputs. `prof on` gives them.
- On the board by the user's account (2026-12-30): AUX IN, the encoder and the lookahead of the Bass Enhancer work, and so does the picture of the new TFT code (the panel is an ST7789).
- Never run on a board, only in host tests and builds: touch with I2C and with the XPT2046 (`[PERF] Display` gives the longest pass of the TFT and what is left of its 10 KB stack, no figures from the board yet), the sound while it waits for a device, the mute pin of the classic ESP32, ranges and steps of the knob, `sync` of the mixer inputs, the System tab, the potentiometers, the USB port that disappears while the device is switched off, wires laid by hand, the glides on the TFT, the sounds behind the DSP at -45 dB, their order after switching on and the music that waits for the sound for connecting (2026-12-31), and the fixes of 2026-12-27 to WiFi (WiFi and TFT are switched off in the user's build). On 2026-12-26 nothing was connected to the sub output yet.
- v18 still clicked in the heavy case and faintly in the light case. v19 splits the sub chain too and adds TX-miss counters. v20 in a light case ran 90 s with every counter at 0; the user reported no problem in the heavy case (sub and Virtual Bass on, 90 s, 2026-12-26), without a log. If counters stay flat and it still clicks, compare with `dualcore off`.
- Builds without errors (2026-12-31): `esp32s3` RAM 34.8 %, flash 27.5 % of its 5.25 MB; `esp32s3_full` (TFT, WiFi) RAM 35.5 %, flash 33.6 %; `esp32_full` RAM 29.1 %, flash 35.9 % of its 4 MB table. Two `pio run` at the same time delete each other's files in `.pio/build`: give each its own `PLATFORMIO_BUILD_DIR`. The Arduino core appends `-Os` after `build_flags`, so `-O2` there has no effect (checked on v20; `esp32` still builds as `-Os`); `src/` on `esp32s3` now gets a real `-O2 -fno-unroll-loops` through `build_src_flags`. Run on the board once (2026-12-26, 90 s, sub and Virtual Bass off, see the table above). The heavy case (sub on) with `-O2` is not measured yet.
- Limiter (block type 13, 2026-12-28): true peak, lookahead, for the place behind Post Gain or Sub Gain. Not in the factory graph: without one, high gain clips at the DAC. CPU, estimated from the instructions of its loops: 150-200 cycles/sample at 96 kHz, 300-400 at 48 kHz, 6-8 % of a core in both.
- Delay (type 14, 0-20 ms per channel; `latencySamples()` stays 0 on purpose, or the graph would take the delay back) and Crossover (type 15, LR4/LR8, one side per block, two EQs inside to change over without a click), 2026-12-28.
- Loudness (type 16, 2026-12-28): LUFS meter (BS.1770) and the curve of ISO 226 by three fixed filters with gliding gains; the level comes from the music in front of it, `full_scale` says how loud 0 LUFS is. Exciter `oversample` (parameter 3, factory off, so old presets sound as before): 2x at 44.1 and 48 kHz, 11 samples of latency, nothing at 96 kHz. CPU estimates from the instructions of the loops: Loudness about 200 cycles/sample (oversampling was measured, see below).
- AUX IN in the graph (2026-12-28). No log of it yet. To watch: main and sub after the port has been opened and closed, `[PERF] Second input: miss`, the heap with WiFi on. 
- `sys.source` with its sounds, the encoder with its tones, the potentiometers and the new partition table (2026-12-28). Not said by the user: whether the encoder misses steps while the Control task is busy, the noise of the ADC at the potentiometers (the hysteresis is 0.8 of 0.32 dB), the colours of the LED. The same for the Bluetooth volume of the encoder (2026-12-29): whether the QCC3095 takes `AT+VUP` every 50 ms.
- Changing sample rate keeps the graph, the settings and MM Param Gain, saved or not (2026-12-29; the user had lost an unsaved sub that way): `PresetManager::reinit()` packs them like a preset into RAM (up to 6 KB), `init()` keeps the graph and its blocks. Without memory or with more than a preset holds, it loads the slot in use again and returns false; only then the TFT menu or the panel lays its volume and tone over it. Works on the board: in the log of 2026-12-29 two changes kept 450 bytes each, the sub went on, no TX miss, free heap as before.
- Mixers: `prof on` has a line for each input (`Mixer 1 input 2`); `graph` and the list of blocks do not show them. Their two extra buffers per frame are in the PSRAM since 2026-12-31; what that costs is not measured on the board.
- CPU by the user's account (2026-12-27, no log seen): Compander about as before, SVF about 2-4 % more than biquad, Bass Enhancer about the same as Dynamic Bass or a little less. The log of 2026-12-29 says 385 cycles/sample for it (lookahead and filter form not known; Dynamic Bass 305) and 315 for the Exciter (165 before; most likely `dry` below 100 %, which takes two more filters). A second log of that day: with `oversample` the Exciter takes 860 cycles/sample at 48 kHz against 316 at 96 kHz, where it does nothing, so about 545 more; core 1 then at 24 % (max 25 %). Three rate changes in it (48 and 96 kHz) without a TX miss, silent for 4.8 s each with `rate_mute_ms` 3000. Free internal heap in it, without WiFi: 66 of 215 KB, largest block for DMA 32 KB; on 2026-12-26 it was 104 of 238 KB and 55 KB. The second sub channel needs 8 KB more internal RAM for DMA and 19 KB PSRAM.
- Bass Enhancer did not raise very quiet music (silence limit -70 dBFS, levelling for the harmonics ended at -54 dBFS). Now it does down to -90 dBFS.
- Bass Enhancer `lookahead` (parameter 6, 0 to 5 ms, factory 0, 2026-12-28): the user heard sudden bass boom. Measured on the PC: a loud note after a quiet passage came out 10 to 20 dB above its later level, and the boost took about 100 ms to go down. So a delay alone would not help: with lookahead the raise and the levelling also come down within that time, which leaves at most 3 dB; 2 ms are enough. At 0 the output is bit by bit the old one. The line needs 7.7 KB (PSRAM), always, like those of the other effects. A beat has a few dB less bass energy with it (host test, kicks every 0.5 s).
- ISF (2026-12-28): it measured (L+R)/2, so wide music read up to 3 dB low and opposite channels as silence; now the mean power of both. It goes back to a preset only 3 dB below the threshold (hidden `hysteresis`): with a beat near a threshold it was between two presets 89 % of the time, now 17 % at worst (host test).
- DC Blocker (block type 12, only as an added block, 1st order, 1 to 20 Hz): added on 2026-12-27. Besides it only a high-pass in an EQ (20 Hz and up) removes DC.
- DRC crossover type `q` (Q-controlled) still has a notch at the crossover.

## Roadmap (user's ideas, not started)

- Next, in this order: auto EQ from a measurement (first the import of a measurement file, then a sweep with a measuring microphone), long FIR (partitioned FFT, ESP32-S3 only).
- Master mode on/off at run time, with sample-rate selection **in master mode only** (decided: no DSP sample-rate setting in slave mode).
- CLI settings for battery, display, frame size, DMA count, and main mono/stereo (mono disables L/R EQ and sets I2S std to mono). `config.h` values stay as defaults.
- Second input (AUX), started 2026-12-28. The QCC3095 always gives a clock and has an MCLK pin (user), so the ADC runs on its clocks: no resampling, no second clock, wires of the DAC as they are. ADC not bought yet: PCM1808 (SCKI from MCLK, which has to be 256, 384 or 512 fs at every rate; not checked for this module) or PCM1861 (makes it from BCK). The firmware is the same for both.
  - Done: reading it, its level in the CLI, the block AUX IN (graph, presets, files, app, CLI), mute by level and automatic off, choosing the source (app, CLI, encoder).
  - Next: the user tries it on the board, then an ADC. Not there: changing over by itself to the input that plays.
  - Known: a rate change of the Bluetooth source silences AUX as well, and without power at the module there is no AUX.
- L and R as two wires of the effect graph.
- Port to pure ESP-IDF for ESP32-S31 with A2DP, LE Audio and AirPlay.
# Binary Protocol Specification

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Binary Protocol (English)

USB serial and WebSocket carry the same frames. The numbers come from `include/config.h` and the headers `*_cmd.h`, `bt_at.h` and `log_stream.h` in `src/control/`.

### 1. Frame

```
[AA][55][CMD][MODULE][LEN_L][LEN_H][DATA ...][CRC]
```

| Field | Meaning |
|---|---|
| `AA 55` | start of a frame |
| `CMD` | command, see [Commands](#3-commands) |
| `MODULE` | ID of the block the command is for, `F0` for the system |
| `LEN` | number of data bytes, low byte first. The device ignores frames with more than 64 |
| `CRC` | XOR of all bytes from `CMD` to the last data byte. `AA 55` is not included |

All numbers are little-endian. `f32` is an IEEE 754 float.

- **USB**: 115200 baud.
- **WebSocket**: `ws://<address>/ws`, binary messages. A message to the device holds exactly one frame. A message from the device can hold several, one after the other. The device sends the next message only when all apps have confirmed the last one, and closes a connection that confirms nothing for 8 seconds.

Examples:

```
AA 55 0A F0 00 00 FA                      ask for the whole state
AA 55 01 02 05 00 00 00 00 A0 C1 67       Compander: threshold (parameter 0) = -20.0 dB
```

### 2. Answers

- `FE` = ACK. The module is that of the command, the data is `[status]`: 0 = done, anything else = refused. Some commands add data after the status.
- `FF` = error. The module is 0, the data is `[code]`: `03` payload not usable (WiFi), `04` unknown DRC parameter, `10` WiFi not running.
- Commands that change an effect wait in a queue for the audio task. The ACK is sent when they have been applied.
- A block that does not exist, or a command that does not fit its type, is answered with ACK 1. Commands the firmware does not know get no answer.
- The encoder of a device without a display can change things at any time: the device then sends the changed block, the system settings, or the whole state after a change of preset, without being asked.
- A state dump ends with ACK 0 of module `F0`. ACKs of earlier commands come before the dump, so the first ACK does not mean that the state is complete.

### 3. Commands

The answer is an ACK if nothing else is said.

#### Effects (module = block ID)

| CMD | Name | Data |
|---|---|---|
| `01` | SET_PARAM | `[parameter u8][value f32]`, see [Parameters](#4-parameters-of-command-01) |
| `02` / `03` | ENABLE / DISABLE_MODULE | none |
| `04` | SET_EQ_BAND | EQ band, see below |
| `05` / `06` | SET_DYNEQ_LOW / HIGH_BAND | EQ band of the low / high EQ of a Dynamic EQ |
| `07` | SET_DYNEQ_THRESH | 6 x f32: `[low dB][normal dB][high dB][attack ms][release ms][lookahead ms]` |
| `0B` | SET_ISF_PRESET | `[preset 0-9][threshold dB f32][pregain dB f32]` |
| `0C` | SET_ISF_BAND_PARAMS | `[preset 0-9][band 0-9][enabled][type][frequency Hz f32][gain dB x 256 f32][Q x 1024 f32]` |
| `0D` | GET_ISF_STATE | none. Answer: `41` |
| `0E` | SET_ISF_CONFIG | `[number of presets u8][RMS window ms f32][slew ms f32][override dB f32][lookahead ms f32]`, override -9999 = follow the signal |
| `49` | GET_MODULE_METER | module `F0`, `[block ID]`. Answer: `45` to `48`, `62` to `64` or `72`, or nothing while the block does not run |

An EQ band has 19 bytes: `[pregain dB f32][band u8][enabled u8][type u8][frequency Hz f32][gain f32][Q f32]`.

- To the device the gain is dB x 256 and Q is Q x 1024. Reports have real values.
- Band 0-9. In a Left/Right EQ bit 7 selects the right channel (`80`-`89`).
- Types: 0 peaking, 1 low shelf, 2 high shelf, 3 low pass, 4 high pass, 5 band pass, 6 notch, 7 low pass 1st order, 8 high pass 1st order, 9 / 10 Butterworth low pass / high pass, 11 / 12 Bessel, 13 / 14 Chebyshev, 15 all-pass.
- The byte with the type has the type in bits 0-4. For types 9 to 14, bits 5-7 are the slope: 0 = 12, 1 = 24, 2 = 36, 3 = 48 dB per octave. For all others, and in a Dynamic EQ or an ISF, these bits are 0. The reports have the same byte.
- Types 13 and 14 have their ripple in dB (0.1 to 3) in the place of Q, with the same factor. Types 9 to 12 do not use Q.
- A type that does not exist, a slope where there is none, or one there is no room for (classic ESP32) gets ACK 1, and the band stays as it was. Types 9 to 15 are only there if bit 3 of the flags in the [graph](#7-graph-format) is set.

#### Reports of effects

In a state dump the device sends `01` and `04` to `07` itself, with the values the block has. Further reports:

| CMD | Name | Data |
|---|---|---|
| `41` | REPORT_ISF | `[instance u8][level dB f32][index f32][lookahead ms f32][from u8][to u8][number of presets u8]`. Instance 0 = ISF 1, 1 = ISF 2, otherwise the block ID. The index is the place between two presets, from and to are these presets |
| `42` | REPORT_ISF_CONFIG | `[instance][RMS window ms f32][slew ms f32][lookahead ms f32]` |
| `43` | REPORT_ISF_PRESET | `[preset][threshold dB f32][pregain dB f32]` |
| `44` | REPORT_ISF_BAND_PER_PRESET | as `0C`, gain and Q as real values |
| `45` | REPORT_DYNBASS | `[bass level dB f32][zone f32]`, zone 1 = boost, 0 = neutral, -1 = protect |
| `46` | REPORT_DYNEQ | `[level dB f32][share of the low EQ f32][share of the high EQ f32]` |
| `47` | REPORT_COMPANDER | `[envelope, linear f32][gain dB f32]`, the gain without the make-up gain |
| `48` | REPORT_DRC | 4 x f32, gain in dB of the bands 0 to 3 |
| `62` | REPORT_BASSENH | `[bass level dB f32][boost dB f32]` of a Bass Enhancer |
| `63` | REPORT_LIMITER | `[true peak that comes in dB f32][gain dB f32, 0 or less]` of a Limiter |
| `64` | REPORT_LOUDNESS | `[momentary LUFS f32][short-term LUFS f32][integrated LUFS f32][boost at 20 Hz dB f32]` of a Loudness block, -96 = nothing measured yet |
| `72` | REPORT_LEVELER | `[loudness of the last 3 s without the gain, LUFS f32][gain dB f32]` of a Leveler, -96 = nothing measured yet |

#### State and presets (module `F0`)

| CMD | Name | Data |
|---|---|---|
| `08` | SAVE_PRESET | `[slot 0-4]` |
| `09` | LOAD_PRESET | `[slot 0-4]`. Answer: the whole state as for `0A`, or ACK 1 |
| `0A` | GET_ALL_STATE | none. Answer: all reports, then ACK 0 |
| `4A` | CURRENT_PRESET_INDEX | only from the device, in the state dump: `[slot]` |
| `4B` | REPORT_ENABLE_MASK | only from the device, in the state dump. Module `F0`: main blocks, u16. Module `10`: sub blocks, u8 |

Bits of the main mask: 0 MM Gain, 1 Pre EQ, 2 Pre Gain, 3 Compander, 4 Exciter, 5 Dynamic Bass, 6 Dynamic EQ, 7 ISF 1, 8 ISF 2 (not used with a sub output), 9 EQ 1, 10 EQ 2, 11 Left/Right EQ, 12 DRC, 13 Post Gain.
Bits of the sub mask: 0 sub output, 1 Dynamic Bass, 2 EQ, 3 Dynamic EQ, 4 DRC, 6 ISF 2.
Added blocks have no bit. Their state is in the list of blocks (`5F`).

#### Effect graph (module `F0`)

| CMD | Name | Data |
|---|---|---|
| `5B` | SET_GRAPH | one part of a graph: `[index][number of parts][up to 60 bytes]`, in order from index 0, see [Graph format](#7-graph-format). No data = the factory graph. Every part gets an ACK. A refused graph changes nothing: ACK `[1][error][block ID or FF]` |
| `5C` / `5D` | GET / REPORT_GRAPH | the graph in parts like those of `5B` |
| `5E` / `5F` | GET / REPORT_BLOCKS | `[index][number of parts]` and up to 12 x `[block ID][type][flags][load u16]`. Flags: bit 0 = switched on, bit 1 = running. Load in 0.1 % of one core |
| `60` / `61` | GET / REPORT_CORE_LOAD | `[core 0 u16][core 1 u16]`, time for one block in 0.1 % of the time there is. `FFFF` = this core does no audio |
| `65` | SOUND | `[0]` list, `[1][slot][channels][frames u32]` a new sound follows, `[2][slot][CRC-32 u32]` store it, `[3][slot]` play, `[4][slot]` remove. Slot 0 = switching on, 1 = off, 2 = Bluetooth device connected, 3 = disconnected, 4 = source changed to Bluetooth, 5 = to the second input, 6 = no Bluetooth device connected. ACK 0 or 1 |
| `66` | SOUND_DATA | `[offset u32][up to 60 bytes]`, no ACK. At most 1920 bytes ahead of the last report: the receive buffer of the device holds 4096 bytes, and USB drops the rest. 16-bit PCM, 48 kHz, 1 or 2 channels, at most 240000 frames |
| `67` | SOUND_REPORT | `[0][slot][channels][frames u32]` what is stored, 0 frames = nothing, also in a state dump. Without a second input slots 4 and 5 are missing. `[1][bytes u32]` received without a gap, every 960 bytes and at a gap. `[2][result]` stored or removed: 0 done, 1 wrong checksum, 2 flash error |

After a graph was accepted, the device reports it, the parameters of the blocks that are new in it and the list of blocks.

`53` SET, `54` GET and `55` REPORT_CHAIN_ORDER are for older apps: the graph as a list of block IDs (module `F0` = main, `10` = sub for `53` and `54`). `55` is `[locked at the start][locked at the end][IDs]`, without IDs if the graph is not two plain chains.

#### System (module `F0`)

| CMD | Name | Data |
|---|---|---|
| `39` / `40` | GET / SEND_REPORT_CPU_USAGE | `[load u16, 0.1 %][free heap % u8][sample rate Hz u32, 0 = no clock]` |
| `4C` / `4D` | GET / REPORT_BATTERY | `[present][state][charge % f32][voltage f32][current mA f32][used mAh f32][capacity mAh f32]`, state 0 = normal, 1 = warning, 2 = critical, 3 = charging |
| `56` / `57` | LOG_CONTROL / LOG_DATA | `[log 0/1][CPU profile 0/1]`, ends by itself after 10 s, so repeat it. The answer is text; an empty `57` in the state dump = supported |
| `58` / `59` / `5A` | SYS_SET / GET / REPORT | `[key u8][value f32]`, see [System settings](#6-system-settings). `58` is answered with an ACK and all settings |
| `6A` / `6B` | CRASH / CRASH_REPORT | `[0]` get, `[1]` forget (ACK 0 = erased, then the report). Report: `[index][count][up to 60 bytes of text]`, `[0][0]` = nothing recorded. The text has the lines `task=`, `reason=` (in a record of the RTC memory always, with the internal RAM that was free; in one of the core dump only for an assert or a watchdog), `cause=<EXCCAUSE> <EXCVADDR>` (only from the core dump, else 0), `at=<program counter> <callers>` and `elf=<first digits of the SHA-256 of firmware.elf> <1 = the firmware that runs now>`. Also part of a state dump if there is a record |
| `68` / `69` | SYS_TEXT_SET / REPORT | `[key u8][1 to 48 bytes]`, a setting that is a text without control characters. Key 1 = AT command that asks for the connected device, 2 = text that its answer has when there is one. `68` is answered like `58`. Reported with the other settings, only by a device that can ask and store sounds. Keys 3 to 5 = AT commands for the encoder, only reported with keys 19 to 25, without text = none. Keys 6 and 7 = AT commands for one step of the Bluetooth volume up and down, reported with them |
| `6C` / `6D` | FIRMWARE_GET / REPORT | `[data format u16][build u32][version][0][variant]`, also part of a state dump. Version as in `2.0`, variant = the environment of `platformio.ini`. Build = number of the build on GitHub, 0 = built elsewhere. If the data format of two versions differs, the flash has to be erased between them. Firmware up to build 67 does not answer |
| `6E` / `6F` | INSTALL / INSTALL_READY | without data: the app is about to restart the chip into its bootloader. The output fades out, the mute output and the data lines go low and are held there. Then the answer `[GPIO u8]...`: the pins that are held. If the chip is not restarted within 10 s, the sound comes back. No ACK. Firmware up to build 69 does not know it |
| `70` / `71` | TEST / TEST_REPORT | a signal in place of the music: `[kind][output][place][0][level dB f32][from Hz f32][to Hz f32][time ms u32]`. Kind 1 = sine (only the first frequency counts), 2 = pink noise, 3 = sweep. Output 0 = left and right, 1 = left, 2 = right, 3 = sub. Place 0 = in front of the effects, 1 = behind them, straight to the output; the sub only takes 1. Level -80 to 0, pink noise to -12; 10 to 22000 Hz; 100 to 600000 ms. `[0]` stops it, no data = only the report. ACK 1 = refused, also without a clock. Report: the same 20 bytes, kind 0 = none, the time is what is left. After each command, when a signal has ended, and in a state dump |
| `73` / `74` | COMPARE / COMPARE_REPORT | two settings at the same loudness, see [Comparing two settings](#8-comparing-two-settings). `[slot][flags]`, answered with an ACK and the report; no data = only the report. Report: `[slot][known: bit 0 = A, bit 1 = B][0][0][A adds dB f32][B adds dB f32][lowered by dB f32, 0 or less]`, also part of a state dump |
| `75` / `76` | ACCESS / ACCESS_REPORT | the password for apps that come over WiFi, see [Password](#9-password). `[0]` ask, `[1][proof, 32 bytes]` log in, `[2][salt, 8 bytes][key, 32 bytes]` set one, `[3]` none any more. Report: `[0]` there is none, `[1][wait s u8][salt, 8 bytes][random, 16 bytes]` log in first, `[2]` there is one and this app is in. Also part of a state dump. Not in a build with `ONLY_SERIAL` |
| `77` / `78` / `79` | UPDATE / REPORT / DATA | firmware over WiFi, see [Firmware over WiFi](#10-firmware-over-wifi). `77`: `[0]` ask, `[1][size u32]` begin, `[2]` stop. Report: `[state][error][blocks ahead][0][written u32][room u32]`, room 0 = needs one installation over USB first. `79`: `[offset u32][up to 4096 bytes]`, only over WebSocket. Not in a build with `ONLY_SERIAL` |
| `50` | BT_AT_SEND | bytes for the Bluetooth module, unchanged, without ACK. No data = ask for `52` |
| `51` | BT_AT_RX | `[0][bytes from the Bluetooth module]` |
| `52` | REPORT_BT_AT | `[1][baud rate u32]`, or `[0]` if the firmware was built without it |

#### WiFi (module `F0`)

Without WiFi (`ONLY_SERIAL`, or switched off since the start) the device answers with an error.

| CMD | Name | Data |
|---|---|---|
| `10` | WIFI_SCAN | none. ACK `FF` = scanning, ask again. When it is done: one frame `[index][count][RSSI i8][encrypted][name]` per network (up to 20), then ACK 0 |
| `11` | WIFI_SET_STA | `[length][name][length][password][IP u32, optional, 0 = DHCP]`. Once connected, the device saves the preset and restarts after 5 s |
| `12` / `16` | WIFI_SET_AP / CLEAR_STA | none. Forget the network and open the access point |
| `13` | WIFI_GET_STATUS | `[1 = in a network, 2 = access point][IP, 4 bytes][RSSI i8][length][name]`, two zero bytes without WiFi. Also sent when the state changes |
| `14` | WIFI_GET_CONFIG | `[length][AP name][length][AP password][network stored 0/1][length][name][length][password]`. Can be longer than 64 bytes |
| `15` | WIFI_SET_AP_CONFIG | `[length][name][length][password]`, password empty or at least 8 characters |

Passwords are sent in clear text.

### 4. Parameters of command 01

Values are in the unit shown. Where `SET` and `REPORT` differ, both are given.

| Type | Parameters |
|---|---|
| Gain | 0 gain dB, 1 mute, 2 mono, 3 invert (only added blocks). Sub Gain: 2 = invert |
| Compander | 0 threshold dB (the level of point 0), 1 ratio below x 100, 2 ratio above x 100, 3 attack ms, 4 release ms, 5 pregain (linear factor), 6 lookahead ms, `10` detector (0 peak, 1 RMS: average magnitude), `11` average time ms, `12` gain attack ms, `13` gain release ms, `14` make-up gain dB. Times can have a fraction |
| Compander, point k of the curve | `20` + 4 k + (0 on, 1 level dB, 2 gain dB, 3 width of the knee dB), k = 0 to 4. Point 0 is always on and its level is parameter 0: `20` and `21` are refused |
| Exciter | 0 cutoff Hz, 1 dry %, 2 wet %, 3 oversampling |
| Dynamic Bass | 0 cutoff Hz, 1 boost dB, 2 enhanced, 3 boost threshold dB, 4 neutral threshold dB, 5 clip threshold dB, 6 clip attack ms, 7 clip release ms, 8 lookahead ms |
| Bass Enhancer | 0 strength %, 1 low-pass corner Hz, 2 high-pass corner Hz, 3 harmonics % (0-100), 4 crossover Hz, 5 balance %, 6 lookahead ms (0-5) |
| DC Blocker | 0 corner Hz (1-20, can have a fraction) |
| Limiter | 0 ceiling dBTP (-24 to 0), 1 release ms (10-2000), 2 lookahead ms (0.5-5), 3 low battery cut dB (0-24) |
| Delay | 0 left ms, 1 right ms (0-20) |
| Crossover | 0 ways (2, 3), 1 link (0, 1), `02`-`05` frequency Hz (20-20000) of the edges, `06`-`09` their filters, `0A`-`0C` gain dB (-24 to 24) of low, mid and high, `0D`-`0F` whether they are inverted. Edges: upper end of low, lower end of the next band, upper end of mid, lower end of high. With link a value for one edge also sets the other one of its point. Filters: 0 to 2 Linkwitz-Riley 12, 24, 48 dB per octave, 3 to 5 Butterworth 12, 18, 24, 6 and 7 Bessel 12, 24 |
| Loudness | 0 strength %, 1 level at 0 LUFS in dB SPL (70-120), 2 reference level phon (60-90), 3 largest boost dB (0-20) |
| Leveler | 0 target LUFS (-40 to -8), 1 largest boost dB (0-20), 2 largest cut dB (0-24), 3 response time s (1-60) |
| Stereo Width | 0 width % (0-200), 1 mono bass Hz (0-500, 0 = off), 2 3D % (0-100), 3 speaker spacing cm (5-100), 4 listening distance cm (30-500) |
| DRC, common | 0 mode (0 full, 1 two bands, 2 three bands), 1 crossover (0 Butterworth 1st order, 1 Linkwitz-Riley 2nd, 2 Linkwitz-Riley 4th, 3 Q-controlled 2nd) |
| DRC, common, SET | 2 frequency 1 Hz, 3 frequency 2 Hz, 4 Q 1, 5 Q 2 |
| DRC, common, REPORT | 2 frequency 1 Hz, 3 Q 1 x 1024, 4 frequency 2 Hz, 5 Q 2 x 1024 |
| Mixer, input i | i gain -60 to 24 dB, `10` + i inverted, `20` + i on, `30` + i waits for the inputs that come later because of a lookahead, i = 0 to 3. Only for an input with a wire |
| Every type with filters | `40` how they are calculated: 0 biquad, 1 SVF. All types but Gain and Compander |
| Hidden parameters, from `50` on | in the order of the [table](./parameter-tuning.md#hidden-parameters): Compander `50` max_gain, `51` max_cut, `52` glide, `53` measure (0 classic, 1 exact), `54` hold. DRC `50` measure, `51` hold. Exciter `50` bass_freq, `51` drive. Dynamic Bass `50` quiet_ratio, `51` quiet_max, `52` punch, `53` protect_freq, `54` slope, `55` rms, `56` guard_release, `57` ceiling, `58` zone_gap. Dynamic EQ `50` rms. ISF `50` hysteresis. Bass Enhancer `50` gate, `51` start, `52` max_raise, `53` harm_gain, `54` rise, `55` fall, `56` guard_release, `57` ceiling, `58` average, `59` raise_time, `5A` change, `5B` knee, `5C` floor. Crossover `50` lr24_q, `51` lr48_q1, `52` lr48_q2. Loudness `50` average, `51` gate, `52` low_hz, `53` mid_hz, `54` treble_hz, `55` treble_q, `56` per_phon, `57` offset, `58` low_gain, `59` mid_gain, `5A` treble_gain. Leveler `50` gate, `51` jump, `52` gap, `53` rise, `54` fall, `55` peak_fall. Stereo Width `50` mono_q, `51` 3d_max, `52` 3d_low, `53` head. The warning in front of some of them comes from the app, the device takes every value in its range. Values outside the range are limited, a number that the type does not have is refused |
| DRC, band b | `20` + 8 b + (0 threshold dB, 1 ratio, 2 attack ms, 3 release ms, 4 pregain dB, 5 lookahead ms). SET takes the ratio x 100, REPORT has the real one |

Parameter numbers from `10` on are hexadecimal.
The values of a mixer belong to the wires of the graph: they are not reported on their own, but with the graph (`5D`).
DRC bands: b = 0 in full mode; 1 low, 2 high with two bands; 1 low, 2 mid, 3 high with three.
Apart from `40` and the hidden parameters, EQ, Left/Right EQ, Dynamic EQ and ISF have commands of their own. MM Gain belongs to the TFT menu or the encoder and refuses `01`.
Ranges and factory values: [Parameters](./parameter-tuning.md).

### 5. Block IDs

| ID | Block | ID | Block |
|---|---|---|---|
| `01` | Pre Gain | `0C` | ISF 2 |
| `02` | Compander | `0D` | Pre EQ |
| `03` | Exciter | `0E` | MM Gain |
| `04` | Dynamic Bass | `0F` | none, see below |
| `05` | Dynamic EQ | `10` | Sub Gain |
| `06` | EQ 1 | `11` | Sub Dynamic Bass |
| `07` | EQ 2 | `12` | Sub EQ |
| `08` | DRC | `13` | Sub Dynamic EQ |
| `09` | Post Gain | `14` | Sub DRC |
| `0A` | Left/Right EQ | `15` | none, see below |
| `0B` | ISF 1 | `F0` | System |

`16`-`1F` are reserved. `20`-`7F` are blocks added to the graph; the app picks the IDs. `80`-`FE` are ports, Mono blocks and mixers inside a graph.

Firmware before this one had a Virtual Bass. Its numbers are not used again: blocks `0F` and `15`, effect kind 6, bit 14 of the main mask and bit 5 of the sub mask. The device takes such a block out of every graph it receives or loads, and connects what came before it with what came after it. Commands for `0F` and `15` get ACK 1.

### 6. System settings

| Key | Setting | Values |
|---|---|---|
| 1 | mute source | 0 off, 1 no clock, 2 input level |
| 2 | mute level | -96 to 0 dBFS |
| 3 | mute time | 100 to 600000 ms below the level |
| 4 | both cores | 0 / 1 |
| 5 | output guard | 0 / 1 |
| 6 | WiFi | 0 / 1 |
| 7 | mute after a rate change | 100 to 60000 ms |
| 8 / 9 / 10 | battery: cells in series, capacity, shunt | 1 to 6, 100 to 20000 mAh, 1 to 1000 mOhm. Only reported when there is an INA226, refused without one |
| 11 / 12 | hold the power button to switch on, to switch off | 0 to 10000 ms, 1000 to 20000 ms. Only reported when the board has a power latch, like 13 |
| 13 | switch off without music or clock | 0 to 1440 minutes, 0 = never |
| 14 / 15 / 16 / 17 | level of the sound for switching on, off, Bluetooth device connected, disconnected | -60 to 0 dB at the main output, behind the effects. Only reported when the device can store sounds |
| 18 | what is heard | 0 Bluetooth (factory), 1 second input, 2 both. Only reported by firmware with a second input |
| 19 / 20 | encoder: turned, turned while pressed | 0 none, 1 volume, 2 bass, 3 mid, 4 treble, 5 sub, 6 volume of the Bluetooth module, 7 that and 1 together. Like 21 to 25 only reported with an encoder and no display; what the firmware cannot do is refused |
| 21 / 22 / 23 / 24 / 25 | encoder: one, two, three clicks, held 1 s, 5 s | 0 none, 1 tone, 2 source, 3 next preset, 4 mute, 5 WiFi, 6 to 8 AT command 1 to 3 |
| 26 | level of the tones that say what the encoder changes now | -60 to 0 dB, -60 = none. Not with tone potentiometers |
| 27 | level of the sounds for the source | -60 to 0 dB. Only reported when the device can store them |
| 28 | level of the sound while no Bluetooth device is connected | -60 to 0 dB. Like 29 only reported when the device can store sounds |
| 29 | from the end of that sound to its next start | 0 to 300 s, 0 = only once |
| 30 / 31, 32 / 33, 34 / 35 | lowest and highest gain of bass, mid, treble at a knob of the device | -24 to 0 dB, 0 to 24 dB, whole numbers. Only reported by a device with an encoder, tone potentiometers or a display |
| 36 / 37 / 38 | one step of the encoder: volume, tone, sub level | 0.1 to 6 dB. Only reported by a device with an encoder or a display |
| 39 | battery: volts per cell from which on the Limiters lower their ceiling | 3.6 to 4.2 V, 3.6 = never. Reported and refused like 8 to 10 |
| `70` | restart | value ignored |
| `71` | forget the stored settings, except WiFi and battery | value ignored |
| `80`-`85` | read only | muted now, input level dBFS, GPIO of the mute output (-1 = none), two cores available, master mode, WiFi: 0 not in this firmware, 1 available, 2 switched on but not started, too little memory |
| `86` | read only | why the chip started, the number of `esp_reset_reason()`: 1 power on, 3 restart by the firmware, 4 crash, 9 brownout |
| `87` | read only | what switched the device off before: 0 not the firmware, 1 power button, 2 no input clock, 3 battery empty, 4 no music |
| `88` | read only | ms from the start to the first input clock, -1 = none yet |
| `89` | read only | Bluetooth device: 0 not asked, 1 none, 2 connected, 3 the module does not answer. Reported with `69` |
| `8A` | read only | level of the second input, dBFS, like `81`; -140 while the graph has no AUX IN. Only reported by firmware with a second input |
| `8B` | read only | how much the Limiters are lowered because of the battery, 0 to 100 % of what each of them may. Only reported when there is an INA226 |

Keys from `70` on are hexadecimal.

### 7. Graph format

```
header   8 bytes   [version][number of nodes][number of wires][flags][size of the courses u16][CRC-16 of all other bytes]
node     5 bytes   [ID][kind][x][y][number]
wire     5 bytes   [from ID][to ID][input, bits 3-4 = output, bit 5 = does not wait, bit 6 = off, bit 7 = inverted][gain dB x 256 i16]
name     2 to 34   [ID][length 1-32][UTF-8]
course   3 + 2n    [to ID][input, bits 2-3 = side it leaves, bits 4-5 = side it arrives at][n][n x i16]
```

- Version 2 has neither names nor courses. Version 3 has names behind the wires, up to the end. Version 4 has the courses at the end and the names, if any, in front of them; the header says how many bytes the courses take, at most 512. The device writes the lowest version that holds everything, and firmware before courses refuses version 4.
- Names: only for blocks that have one, and each once. The device stores names and sends them back, it does not use them.
- A course is the way of a wire that was laid by hand: the lines on which it turns, x and y in turn, in px of the drawing at 100 %. A wire that leaves at the left or right starts with x, one that leaves at the top or bottom with y. Sides: 0 left, 1 right, 2 top, 3 bottom. At most 12 numbers. Wires without one are routed by the app. The device keeps them like names.
- Bit 1 of the flags is written by the device: it keeps courses. Without it the app does not offer to lay wires.
- Bit 2 of the flags is written by the device: it has the Crossover with an output for each band, kind 19. Firmware without the bit has kind 15, one side of a crossover with the parameters 0 type (0 low-pass, 1 high-pass), 1 slope (0 = 24, 1 = 48 dB per octave), 2 frequency. Newer firmware refuses kind 15 in a graph and converts it in presets.
- Bit 3 of the flags is written by the device: the bands of its EQs can have types 9 to 15 and a slope.
- Output: 0 for every block but a Crossover, there 0 low, 1 mid, 2 high.
- Bit 0 of the flags: the sub is stereo unless a Mono block is on its way. Always set it. Without it the graph counts as one from before the sub output had two channels, and the device adds the Mono block that a sub path without one was played with.

- The CRC-16 is that of `src/utils/crc16.h`.
- Kind of an effect: 1 Gain, 2 EQ, 3 Compander, 4 Exciter, 5 Dynamic Bass, 7 Dynamic EQ, 8 ISF, 9 Left/Right EQ, 10 DRC, 11 Bass Enhancer, 12 DC Blocker, 13 Limiter, 14 Delay, 16 Loudness, 17 Leveler, 18 Stereo Width, 19 Crossover.
- Kind of the others: `80` IN, `81` OUT, `82` OUT SUB, `83` mixer, `84` Mono, `85` AUX IN. The IDs of mixers, Mono blocks and AUX IN are free ones from `83` on.
- x and y are the place in the drawing. The number is the 3 of `eq3` (0 = none); its bits 6 and 7 say how the app has turned the block.
- Input, its bits 5 to 7 and the gain of a wire only matter for mixers. Bit 5 is the opposite of parameter `30`. A mixer has the inputs 0 to 3, each takes one wire and any of them can stay open.

Errors: 1 too many nodes, wires or effects, 2 node not usable, 3 effect not in this firmware, 4 port missing or used twice (AUX IN may be missing), 5 wire leads nowhere or comes from an output that does not exist, 6 two wires on one input, 7 open input, 8 loop, 9 fixed block not in its place, 10 no longer used, 11 more parallel branches than the device can run (the classic ESP32: any mixer), 12 too many steps, 13 data incomplete or damaged, 14 not enough memory.

### 8. Comparing two settings

The app keeps both settings, A and B, and sends the one that is wanted. The device measures how much louder each of them makes the music (ITU-R BS.1770, main and sub together, without MM Gain) and lowers the louder one at the output, by at most 24 dB. Nothing is stored.

1. `[1][2]`: the comparison begins, A is what runs.
2. To change to B: `[2][1]` and its ACK, 30 ms until the device is silent, the commands `01` to `0E` or `5B` with what differs, then `[2][0]`. If nothing differs, only `[2][0]`.
3. `[0][0]` ends it. What runs stays.

| Byte | Values |
|---|---|
| slot | 0 end, 1 A runs from now on, 2 B |
| flags | bit 0: silence until the next command of this kind, at most 5 s. Bit 1: this slot has other settings than before, what was measured for it does not count any more |

- A setting is known after 0.6 s of music, and its value stays while the other one runs. An edit has the running one measured anew. Until both are known nothing is lowered.
- The device ends the comparison if it gets no command `73` for 10 s: ask for the report every second.

### 9. Password

Only for WebSocket and HTTP. USB never needs it. While there is a password, a new WebSocket connection gets report `76` = `[1]...` and nothing else, and every command but `75` is dropped, until it has logged in.

- Key: PBKDF2-HMAC-SHA256 of the password (UTF-8, NFC) with the salt, 20 000 rounds, 32 bytes. The device stores salt and key, never the password. The app stores the key for its next visit.
- Proof: HMAC-SHA256 of the 16 random bytes, with the key. Each connection and each attempt has other random bytes.
- After a wrong proof the device waits 2 s, from the fifth in a row on 30 s. Until then it does not look at another one; the report says how long.
- A new password, or the first one, logs out every app but the one that set it.
- The connection is not encrypted. The key travels when it is set: set it over USB if somebody may be recording the WiFi.

### 10. Firmware over WiFi

The file is a `_update.bin` of a release. The firmware runs in one of two places of the flash and the new one goes to the other.

1. `77` `[1][size]`. The device mutes the output, then reports state 1 and how many blocks it takes ahead.
2. `79` with blocks of 4096 bytes in order, the last one shorter. At most `blocks ahead` more than `written`. Each written block is reported.
3. After the last one the device checks the SHA-256 at the end of the file, the chip and the record of the firmware. State 2: it restarts with the new firmware. State 0 with an error: the old one goes on.

| Error | Means |
|---|---|
| 1 | needs one installation over USB, its flash has no second place yet |
| 2 | too large |
| 3 | not a firmware of this project |
| 4 | for another chip |
| 5 | other data format, see `6C` |
| 6 | no memory |
| 7 | the flash could not be written |
| 8 | arrived damaged |
| 9 | stopped, also after 15 s without a block |

The new firmware is on trial: once it has run for 15 s with WiFi, it stays. If it crashes before, or has no WiFi after two minutes, the device goes back to the old one.

### 11. HTTP

The device serves the app at `http://esp32-dsp.local/` (port 80) and accepts:

| Request | Body |
|---|---|
| `POST /api/wifi/sta` | `{"ssid": "...", "pass": "...", "ip": "optional"}` |
| `POST /api/wifi/ap` | none |

While there is a password, everything under `/api/` answers 403. The page itself is always served.

---

<a name="tiếng-việt"></a>

## Giao Thức Nhị Phân (Tiếng Việt)

USB và WebSocket dùng chung một loại frame. Các bảng mã lệnh, tham số và ID ở phần tiếng Anh dùng chung cho cả hai ngôn ngữ; phần này giải thích cách dùng.

### 1. Frame

```
[AA][55][CMD][MODULE][LEN_L][LEN_H][DATA ...][CRC]
```

- `CMD`: mã lệnh, xem [bảng lệnh](#3-commands).
- `MODULE`: ID của khối nhận lệnh ([bảng ID](#5-block-ids)), `F0` là hệ thống.
- `LEN`: số byte dữ liệu, byte thấp trước. Thiết bị bỏ qua frame có hơn 64 byte dữ liệu, trừ lệnh `79`.
- `CRC`: XOR từ `CMD` đến byte dữ liệu cuối, không tính `AA 55`.
- Mọi số đều little-endian, `f32` là số thực IEEE 754.
- USB chạy 115200 baud. WebSocket ở `ws://<địa chỉ>/ws`, gói nhị phân: gói gửi đến thiết bị chứa đúng một frame, gói từ thiết bị có thể chứa nhiều frame nối tiếp. Thiết bị chỉ gửi gói tiếp theo khi mọi app đã xác nhận gói trước, và đóng kết nối nào không xác nhận gì trong 8 giây.

Ví dụ:

```
AA 55 0A F0 00 00 FA                      xin toàn bộ trạng thái
AA 55 01 02 05 00 00 00 00 A0 C1 67       Compander: threshold (tham số 0) = -20.0 dB
```

### 2. Trả lời

- `FE` là ACK, dữ liệu `[trạng thái]`: 0 = xong, khác 0 = bị từ chối. Một số lệnh gửi thêm dữ liệu phía sau.
- `FF` là lỗi, dữ liệu `[mã]`: `03` dữ liệu không dùng được (WiFi), `04` tham số DRC không có, `10` WiFi không chạy.
- Lệnh thay đổi hiệu ứng nằm trong hàng đợi của task Audio, áp dụng xong mới có ACK.
- Khối không tồn tại, hoặc lệnh không hợp loại khối: ACK 1. Mã lệnh lạ thì không có trả lời.
- Toàn bộ trạng thái kết thúc bằng ACK 0 của module `F0`. ACK của các lệnh trước đó đến trước, nên ACK đầu tiên chưa có nghĩa là đã nhận đủ.

### 3. Những chỗ dễ nhầm

- **Số của tham số** từ `10` trở lên trong bảng là số hex. Của Compander: `10`-`14` là detector, thời gian trung bình, attack/release của gain và make-up gain, `20` trở đi là năm điểm của đường cong. Tham số `40` chọn cách tính filter (0 biquad, 1 SVF) cho mọi khối có filter. Từ `50` trở đi là các [thông số ẩn](./parameter-tuning.md#thông-số-ẩn), mỗi loại khối một danh sách riêng.
- **Mixer**: gain, cực tính, bật/tắt và sync của từng ngõ vào thuộc về dây trong sơ đồ. Lệnh `01` đổi được ngay khi đang phát, còn giá trị hiện tại thì đọc trong sơ đồ (`5D`), không có báo cáo riêng.
- **Band EQ**: gửi đi thì gain là dB x 256, Q là Q x 1024; thiết bị báo về thì là giá trị thật.
- **Ratio**: của Compander luôn là x 100. Của DRC gửi đi x 100, báo về giá trị thật.
- **Tham số chung của DRC**: số 3 và 4 khi gửi và khi báo về khác nhau, xem [bảng tham số](#4-parameters-of-command-01).
- **Left/Right EQ**: bit 7 của số band chọn kênh phải.
- **Núm xoay** của thiết bị không có màn hình có thể đổi thông số bất cứ lúc nào: thiết bị tự gửi khối vừa đổi, cài đặt hệ thống, hoặc toàn bộ trạng thái khi đổi preset.
- **Slot preset** trong lệnh là 0-4, app hiện 1-5.
- **Tín hiệu test** (`70`): level của sine và sweep tính theo đỉnh. Pink noise có cùng công suất với sine cùng level nên đỉnh cao hơn tới 12 dB, vì vậy chỉ được tới -12 dB. Tín hiệu đi thẳng ra ngõ ra (vị trí 1) không qua âm lượng của thiết bị.
- **So sánh A và B** (`73`): app giữ cả hai bộ thiết lập và gửi phần khác nhau, thiết bị chỉ đo độ to rồi hạ bộ nào to hơn. Thứ tự lệnh nằm ở [phần tiếng Anh](#8-comparing-two-settings). Phải hỏi lại mỗi giây, quá 10 giây không có lệnh `73` thì thiết bị tự kết thúc.
- **Mật khẩu giao diện** (`75`): chỉ áp dụng cho WebSocket và HTTP, USB không bao giờ bị hỏi. Chưa đăng nhập thì thiết bị chỉ trả lời lệnh `75`, mọi lệnh khác bị bỏ qua. Cách tính khoá và cách đăng nhập: [phần tiếng Anh](#9-password).
- **Firmware qua WiFi** (`77`, `79`): gói `79` dài tới 4096 byte dữ liệu, chỉ nhận qua WebSocket. Không gửi trước quá số khối mà thiết bị báo. Thứ tự và mã lỗi: [phần tiếng Anh](#10-firmware-over-wifi).
- **Log** (`56`) tự tắt sau 10 giây, muốn tiếp thì gửi lại.
- **Mật khẩu WiFi** truyền không mã hoá.

### 4. Gửi một sơ đồ hiệu ứng

1. Ghép header, các node và các wire theo [định dạng](#7-graph-format), tính CRC-16.
   - Luôn đặt bit 0 của byte flags. Thiếu nó thì thiết bị coi đây là sơ đồ từ thời ngõ ra sub chỉ có một kênh, và tự thêm khối Mono nếu đường sub chưa có.
   - Khối có tên thì version là 3 và bảng tên nằm sau các dây, không có tên thì là 2. Có dây do người dùng tự đi thì version là 4, đường đi của các dây nằm ở cuối, sau bảng tên, và header ghi số byte của phần đó. Thiết bị chỉ lưu tên và đường đi rồi gửi trả lại. Firmware cũ hơn từ chối version 4.
2. Chia thành phần tối đa 60 byte, gửi lần lượt bằng `5B`, chờ ACK của từng phần.
3. Phần cuối có ACK 0 là sơ đồ được nhận. Sau đó thiết bị báo lại sơ đồ, tham số của các khối mới và danh sách khối.
4. Bị từ chối thì ACK là `[1][mã lỗi][ID khối, FF = không có]`, sơ đồ đang chạy giữ nguyên.

Gửi `5B` không kèm dữ liệu là về sơ đồ xuất xưởng.

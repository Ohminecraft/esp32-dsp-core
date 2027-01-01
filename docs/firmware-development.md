# Firmware Development

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Firmware Development (English)

How the firmware is put together: [Architecture](./architecture.md). A new effect: [Adding Effects](./adding-effects.md).

### Build

```bash
pio run -e esp32s3                # build
pio run -e esp32s3 -t upload      # build and flash
pio run -e esp32s3 -t merged      # build one file for address 0x0: firmware_merged.bin
```

| Environment | Board | Partitions |
|---|---|---|
| `esp32s3` | ESP32-S3-DevKitC-1 N16R8, 16 MB flash, 8 MB PSRAM | `modified_16MB.csv` |
| `esp32` | ESP32 DevKit, 4 MB flash, no PSRAM | `modified_4MB.csv` |
| `esp32s3_` and `esp32_` with `full`, `encoder`, `pots`, `serial`, `serial_encoder`, `serial_pots` | the variants of a release: `full` with WiFi, on the ESP32-S3 also with TFT, `encoder` with WiFi and an encoder without TFT, `pots` the same with three tone potentiometers, `serial` without all of that, `serial_encoder` and `serial_pots` like `encoder` and `pots` without WiFi. All have the battery monitor | as above |

- `pio run` without `-e` builds all of them.
- The release variants take `ONLY_SERIAL`, `USE_BUILTIN_SERIAL`, `USING_DISPLAY`, `USING_ENCODER`, `USING_TONE_POTS` and `USING_BATTERY_MON` from `platformio.ini` instead of `config.h`. The other switches and the pins are those of `config.h` and `pin_config.h`.
- `firmware_merged.bin` holds bootloader, partition table, `boot_app0` and firmware (`scripts/merge_firmware.py`). Flashing it empties the partition `nvs`: WiFi and system settings. The presets in `nvs2` stay.
- Both partition tables have two places for firmware, for the update over WiFi ([fw_update.h](../src/control/wifi/fw_update.h)): on 16 MB `app0` with 5.25 MB and `app1` with 3.3 MB, on 4 MB twice 1.9 MB. A firmware that is larger than `app1` cannot be installed over WiFi. `-t upload` always writes `app0` and makes it run.
- The Arduino core appends `-Os` to the compiler flags, so the `-O2` in `build_flags` has no effect. For `src/` of `esp32s3`, `build_src_flags` sets it again.
- Before every build `scripts/build_webui.py` packs the control app into `include/embedded_ui.h`. This header is generated: change the files in `dsp-control-app/`.
- A push to `dev` or `release` builds the twelve release variants and the control app for Windows and publishes them, see [build.yml](../.github/workflows/build.yml). The app offers them as updates: it compares version and build number.
- After that the workflow puts the newest release, and the newest pre-release if it is newer, on GitHub Pages (`scripts/pages.py`, branch `gh-pages`, always one commit): the page of a device loads its updates from there, since a browser may not read the files of a release. Once per repository: **Settings > Pages > Deploy from a branch > `gh-pages`**. In a fork also change `FILES` in `dsp-control-app/js/wifi-update.js`.
- Every firmware carries a record with version, build number and variant at `0x120` of `firmware.bin` ([firmware_info.h](../src/utils/firmware_info.h)). The build number comes from the environment variable `FIRMWARE_BUILD`, which only GitHub sets. A build of your own has 0, and the app offers it only a higher version.
- Raise `DATA_FORMAT` in `firmware_info.h` only if older presets or settings cannot be used any more. The app then insists on erasing the flash and offers a backup before. The same happens when `nvs` or `nvs2` move in the partition table.
- Before the app restarts the chip for an installation, the firmware mutes and holds the pins in [quiet_pins.h](../src/control/quiet_pins.h). `setup()` takes the hold off, once it drives them low itself. The record says so (`FREES_PINS`): for firmware without it the app takes the hold off.
- `-t upload` and `-t erase` ask for the same silence before `esptool` restarts the chip (`scripts/quiet_upload.py`, only for the ESP32-S3). It needs the protocol on the port of the upload (`USE_BUILTIN_SERIAL`), and that has to be the USB port of the chip itself. `Silent, GPIO held: ...` says that it worked; without an answer the upload goes on, and the DAC may play noise. After `-t erase` the pins stay held until this firmware runs again, or until RESET or a loss of power.

### Switches

In [config.h](../include/config.h), or with `-D` in `platformio.ini`. The pins are in [pin_config.h](../include/pin_config.h).

| Define | Effect |
|---|---|
| `USING_SUB_OUT` | sub output, needs `I2S_SUB_DATA_OUT_PIN` |
| `SUB_OUT_CHANNELS` | channels of the sub output: 2 on the ESP32-S3, 1 on the classic ESP32 (`dsp_types.h`) |
| `USING_AUX_IN` | [second input](./getting-started.md#second-input), needs `I2S_AUX_DATA_IN_PIN`. ESP32-S3 only, not with `USE_MASTER_MODE`. Takes 17 KB of internal RAM while the graph has an AUX IN |
| `USE_MASTER_MODE` | the ESP32 makes the I2S clock, at the fixed rate `DSP_SAMPLE_RATE_DEFAULT` |
| `DSP_FRAME_SIZE` | stereo frames per block, 256 |
| `ONLY_SERIAL` | no WiFi |
| `SET_WIFI_ON_AS_DEFAULT` | WiFi is on until the user turns it off |
| `USE_BUILTIN_SERIAL` | the app connects to the USB port of the board. Without it: UART |
| `USING_AT_COMMAND_FOR_BT` | AT commands to the Bluetooth module, with `AT_CMD_BAUD`, `AT_RX_PIN`, `AT_TX_PIN` |
| `AT_CMD_PAUSE`, `AT_CMD_BT_KICK` | defaults of `sys.at1` and `sys.at2`, and buttons of the TFT menu |
| `AT_CMD_VOL_UP`, `AT_CMD_VOL_DOWN` | defaults of `sys.bt_vol_up` and `sys.bt_vol_down`, and buttons of the TFT menu |
| `AT_CMD_BT_DEVICE`, `AT_ANSWER_BT_DEVICE` | defaults of `sys.bt_query` and `sys.bt_connected`: `"AT+GRBN"` and `"+REMOTE_NAME"` |
| `USING_DISPLAY` | [display](./getting-started.md#display-wiring) with encoder or touch panel, ESP32-S3 only. Pins and kind of panel: `TFT_...` and `TOUCH_...` in `pin_config.h` |
| `USING_ENCODER` | [encoder without a display](./usage-guide.md#encoder), on `ENCODER_A_PIN`, `ENCODER_B_PIN`, `ENCODER_BTN_PIN`. Without effect when the TFT is in use |
| `USING_TONE_POTS` | potentiometers for bass, mid and treble on `POT_BASS_PIN`, `POT_MID_PIN`, `POT_TREBLE_PIN`; -1 = not there. Without effect when the TFT is in use |
| `USING_BATTERY_MON` | battery monitor INA226 |
| `MUTE_PIN_LOGIC` | level of `MUTE_PIN` that mutes |
| `USING_OUTPUT_GUARD` | the output guard is on by default |
| `DISABLE_DUAL_CORE_DSP` | leaves out the pipeline for two cores |
| `DISABLE_PERF_LOG` | leaves out the `[PERF]` lines |
| `SYS_DEFAULT_MUTE_SOURCE`, `_MUTE_DB`, `_MUTE_MS`, `_RATE_MUTE_MS`, `_DUAL_CORE` | defaults of the system settings |

`BQ_USE_TDF2`, `DRC_LR2_FIX`, `DYNEQ_WARM_MODE` and `ISF_SKIP_IDLE_BANK_B` select between two versions of an algorithm for comparisons. All are 1.

<a name="log"></a>

### Log

```cpp
#include "utils/debug_log.h"

LOG_INFO("TAG", "value %d", v);       // also LOG_WARN, LOG_ERROR
```

`CORE_DEBUG_LEVEL` in `platformio.ini` must be at least 1, it is 3. Never log in `process()` or anything else the audio task calls.

Every line goes to two places:

- a memory of 4 KB that the app reads with `log on` in the CLI tab. The messages from the start are still there if you connect soon after it
- a serial port at 115200 baud, depending on the chip:

| | `USE_BUILTIN_SERIAL` defined | not defined |
|---|---|---|
| ESP32-S3 | UART0, TX on GPIO 43 | USB port of the chip |
| ESP32 | none, use `log on` | USB port of the DevKit |

### CPU load

One block of 256 frames has to be done in 2.67 ms at 96 kHz (5.33 ms at 48 kHz, 5.80 ms at 44.1 kHz). With two cores this is the limit for each core.

- The Schematic tab shows the load of both cores and of every block.
- `prof on` prints `[PROF]` lines with the average and the maximum of every block and of every input of a mixer, and `[PERF]` lines with these totals:

| In `[PERF]` | Meaning |
|---|---|
| `core0`, `core1`, max | time per block; the maximum is that of the last 2 s |
| `TX miss` | blocks that were late for the DAC. If it rises during playback, there are gaps |
| `RX overflow` | input that was lost |
| `DAC clip samples`, `Peak` | samples above full scale, highest sample |
| `NaN resets` | how often the output guard had to step in |
| `Heap` | internal RAM that is free. WiFi says in the log what it took when it started |
| `Stack never used` | bytes of each task's stack that were never needed. Below 500 the stack is too small |

`Peak` and `NaN resets` need the output guard (`set sys.guard on`).

Decide on speed with measurements on the board. Timing on a PC says little about the ESP32-S3.

### Host tests

The tests run the firmware code on a PC. They need `g++` with C++20, for some of them Node.js.

```bash
bash test/host/run.sh                        # all
ONLY="graph blocks" bash test/host/run.sh    # some
REF=<commit> bash test/host/run.sh           # compare with another version
```

| Test | Checks |
|---|---|
| `graph`, `blocks`, `swap` | compiler of the effect graph, every block type, switching without clicks, mixers and their delays, second input, mono and stereo sub |
| `filter`, `compander`, `bassenh`, `dcblock` | curves and noise of both kinds of filters, the Compander, the Bass Enhancer and the DC Blocker against their formulas |
| `detector` | how far the level that Compander and DRC measure is from the true one, with `measure` at `classic` and at `exact` |
| `isf` | the level the ISF reads, and that it does not go to and fro near a threshold |
| `limiter` | no sample above the ceiling, the true peak measured by a longer interpolation, its delay, release and distortion |
| `xover`, `delay` | every filter of a crossover against its formula, the sum of its two or three bands, delay to the sample, no clicks when they are changed |
| `loudness` | the meter against ITU-R BS.1770 and the cases of EBU Tech 3341, the curve against ISO 226 |
| `leveler`, `width` | songs of different loudness come out alike, a quiet passage is hardly raised, and no peak goes above full scale; width and mono bass against their formulas, 3D at the ears of a spherical head, and the sum of both channels does not change |
| `signal`, `compare` | level, frequency and spectrum of the test signals, where they come out and that they end; A and B come out equally loud, whatever the volume |
| `exciter` | what folds back with and without oversampling, its delay, switching it while it plays |
| `preset`, `slots` | presets, and those of older firmware |
| `graph_cmd`, `control`, `protocol` | commands, also from several tasks at once |
| `cli`, `schematic`, `schem_file`, `system_tab`, `backup` | the logic of the app against the firmware code, `schem_file` for Export and Import |
| `serial`, `ws`, `discover`, `reconnect` | connections of the app: a port or a device that hangs, the search in the network, coming back after a loss |
| `firmware` | installing: releases, versions, what an upgrade would lose, writing to a simulated chip |
| `pipeline` | output equal to that of firmware `REF`, bit by bit |
| `menu_params`, `display` | the TFT menu against the effect graph: its list of effects, every value and curve, and that every edit goes through the audio task |
| `screens` | the pages of the TFT as LVGL draws them, and what a finger does. Writes a picture of each page to `test/host/build/pages`. Needs LVGL: a build with a display downloads it, or `LVGL=<directory>` |
| `tft` | the drivers of the panel and of the touch chips, against simulated ones |
| `audio_io`, `system`, `prof` | I2S setup and fades, mute, CPU profile |
| `panel` | encoder and potentiometers without a display: gestures, actions, what is stored and what the app is told |
| `latch`, `sound`, `bt` | power latch, storing and playing the sounds, and asking a simulated Bluetooth module for its device |
| `battery` | the battery monitor: how long the voltage has to be low, and what the Limiters get from it |
| `wifi`, `ws_out` | the radio is started once, and its driver stores nothing by itself; an app that confirms slowly or not at all does not use up the RAM |
| `web` | password and firmware over WiFi: the code of the device alone, and with the app |
| `pages` | which firmware gets to the GitHub Pages |
| `usb`, `crash` | the USB port over a restart; the record of a crash without a core dump |

They do not cover I2S, timing, WiFi, the display itself and the sound. Those need a board.

### Display

The TFT menu is in `src/control/display/` and draws with [LVGL](https://lvgl.io) 9.6.

| File | Contents |
|---|---|
| `menu.*` | pages, focus, edits. Its result is a `MenuView`, a complete description of what is on the screen |
| `menu_params.*` | name, unit, range and step of every parameter |
| `menu_curve.*` | the curves of the effects |
| `ui.*`, `ui_draw.*` | draw a `MenuView`, only what differs from the one before |
| `spectrum.*` | the music over the frequency, for the home page |
| `tft_frame.*` | the picture as it is on the panel. When a change is drawn, only the pixels that are different are sent |
| `st7789.*`, `touch.*`, `encoder.*` | the hardware |
| `touch_setup.*` | the four crosses of a resistive touch panel, and from its readings to pixels |
| `display.*` | the task that brings it together |

`include/lvgl/lv_conf.h` switches off every part of LVGL that is not used. The fonts in `fonts/` are Be Vietnam Pro and Barlow Condensed (OFL) and icons of Tabler (MIT), made by `scripts/ui_fonts.sh`: another icon or character has to be added there first.

### Control app

```bash
cd dsp-control-app
npm install
npm start
```

- Plain JavaScript without a framework. The same files run in Electron and in the firmware.
- `build_webui.py` puts all scripts into one scope. Names at the top level of a file must not appear in a second file.
- Raise the number after `?v=` in `index.html` when a script or the style sheet changes.
- The browser asks the device at each visit whether the page has changed, so a new UI is there after flashing.
- What only the desktop app can do is in the main process: `serial.js`, `ws-transport.js`, `discover.js` (search in the network) and `firmware/` (installing). The page reaches it through `preload.js`. `firmware-ui.js` is loaded only there and is not part of the page in the firmware.
- `npm run dist` makes the installer for Windows that the releases hold: `dist/dsp_control_app_setup.exe`. `npm run package` makes a folder with the same program.

---

<a name="tiếng-việt"></a>

## Phát Triển Firmware (Tiếng Việt)

Cấu trúc của firmware: [Kiến trúc](./architecture.md#tiếng-việt). Viết hiệu ứng mới: [Thêm hiệu ứng](./adding-effects.md#tiếng-việt).

### Build

```bash
pio run -e esp32s3                # build
pio run -e esp32s3 -t upload      # build và nạp
pio run -e esp32s3 -t merged      # build một file duy nhất cho địa chỉ 0x0: firmware_merged.bin
```

- Hai môi trường để làm việc: `esp32s3` (N16R8, flash 16 MB, PSRAM 8 MB) và `esp32` (flash 4 MB, không PSRAM).
- Mười hai môi trường cho bản release: `esp32s3_` và `esp32_` ghép với `full`, `encoder`, `pots`, `serial`, `serial_encoder`, `serial_pots`. `full` có WiFi, trên ESP32-S3 có thêm TFT; `encoder` có WiFi và núm xoay không cần TFT; `pots` thêm ba chiết áp bass, mid, treble; `serial` không có những thứ đó; `serial_encoder` và `serial_pots` như `encoder` và `pots` nhưng không có WiFi. Bản nào cũng có đo pin. Chúng lấy `ONLY_SERIAL`, `USE_BUILTIN_SERIAL`, `USING_DISPLAY`, `USING_ENCODER`, `USING_TONE_POTS`, `USING_BATTERY_MON` từ `platformio.ini` chứ không từ `config.h`. Chân và các tuỳ chọn khác vẫn theo `pin_config.h` và `config.h`.
- `pio run` không có `-e` sẽ build tất cả.
- `firmware_merged.bin` gồm bootloader, bảng phân vùng, `boot_app0` và firmware (`scripts/merge_firmware.py`). Nạp file này sẽ xoá phân vùng `nvs`: WiFi và cài đặt hệ thống. Preset trong `nvs2` còn nguyên.
- Cả hai bảng phân vùng có hai chỗ cho firmware để cập nhật qua WiFi ([fw_update.h](../src/control/wifi/fw_update.h)): bản 16 MB có `app0` 5.25 MB và `app1` 3.3 MB, bản 4 MB có hai chỗ 1.9 MB. Firmware lớn hơn `app1` thì không cập nhật qua WiFi được. `-t upload` luôn ghi vào `app0` và cho chạy từ đó.
- Arduino core thêm `-Os` vào cuối các cờ biên dịch, nên `-O2` trong `build_flags` không có tác dụng. Riêng `src/` của `esp32s3` được đặt lại bằng `build_src_flags`.
- Trước mỗi lần build, `scripts/build_webui.py` đóng gói app vào `include/embedded_ui.h`. File này được sinh tự động, muốn sửa giao diện thì sửa trong `dsp-control-app/`.
- Push lên `dev` hoặc `release` sẽ build mười hai bản release cùng app điều khiển cho Windows rồi phát hành, xem [build.yml](../.github/workflows/build.yml). App dựa vào phiên bản và số build để báo có bản mới.
- Sau đó workflow đưa bản release mới nhất, và bản pre-release mới nhất nếu nó mới hơn, lên GitHub Pages (`scripts/pages.py`, nhánh `gh-pages`, luôn chỉ một commit). Trang của thiết bị tải bản cập nhật từ đó, vì trình duyệt không đọc được file của release. Mỗi repository phải bật một lần: **Settings > Pages > Deploy from a branch > `gh-pages`**. Nếu fork thì sửa thêm `FILES` trong `dsp-control-app/js/wifi-update.js`.
- Firmware nào cũng mang một bản ghi gồm phiên bản, số build và tên biến thể, nằm ở `0x120` của `firmware.bin` ([firmware_info.h](../src/utils/firmware_info.h)). Số build lấy từ biến môi trường `FIRMWARE_BUILD`, chỉ GitHub đặt biến này. Bản tự build có số 0, app chỉ báo khi có phiên bản cao hơn.
- Chỉ tăng `DATA_FORMAT` trong `firmware_info.h` khi preset hoặc cài đặt cũ không dùng được nữa. Khi đó app bắt buộc xoá flash và cho sao lưu trước. Đổi chỗ `nvs` hoặc `nvs2` trong bảng phân vùng cũng vậy.
- Trước khi app khởi động lại chip để nạp, firmware tắt tiếng và khoá các chân trong [quiet_pins.h](../src/control/quiet_pins.h). `setup()` mở khoá sau khi đã tự kéo các chân đó xuống thấp. Bản ghi có cờ `FREES_PINS` cho biết điều này: firmware nào không có cờ thì app mở khoá thay.
- `-t upload` và `-t erase` cũng yêu cầu tắt tiếng như vậy trước khi `esptool` khởi động lại chip (`scripts/quiet_upload.py`, chỉ cho ESP32-S3). Cổng dùng để nạp phải là cổng USB có sẵn của chip và phải chạy protocol (`USE_BUILTIN_SERIAL`). Dòng `Silent, GPIO held: ...` cho biết đã tắt tiếng được; nếu thiết bị không trả lời thì vẫn nạp tiếp, và DAC có thể phát ra nhiễu. Sau `-t erase`, các chân bị khoá cho tới khi firmware này chạy lại, hoặc khi nhấn RESET hay mất nguồn.

Các tuỳ chọn nằm trong [config.h](../include/config.h), chân nằm trong [pin_config.h](../include/pin_config.h). Tác dụng của từng tuỳ chọn: [bảng Switches](#switches).

### Log

```cpp
#include "utils/debug_log.h"

LOG_INFO("TAG", "value %d", v);       // còn có LOG_WARN, LOG_ERROR
```

`CORE_DEBUG_LEVEL` trong `platformio.ini` phải từ 1 trở lên, hiện là 3. Không ghi log trong `process()` hay bất cứ chỗ nào task Audio gọi đến.

Mỗi dòng log đi đến hai nơi:

- bộ nhớ 4 KB, app đọc bằng `log on` trong tab CLI. Kết nối sớm sau khi khởi động thì vẫn còn thấy các dòng lúc khởi động
- một cổng serial 115200 baud: với ESP32-S3 là UART0 (TX ở GPIO 43). Với ESP32 thì không có, dùng `log on`. Nếu bỏ `USE_BUILTIN_SERIAL` thì log ra cổng USB

### Tải CPU

Một block 256 frame phải xong trong 2.67 ms ở 96 kHz (5.33 ms ở 48 kHz, 5.80 ms ở 44.1 kHz). Khi chạy hai nhân, đây là giới hạn của từng nhân.

- Tab Schematic hiện tải của hai nhân và của từng khối.
- `prof on` in các dòng `[PROF]` với mức trung bình và lớn nhất của từng khối và từng ngõ vào của mixer, và các dòng `[PERF]` với số liệu tổng.
- Trong `[PERF]`: `TX miss` tăng khi đang phát nghĩa là dữ liệu ra DAC bị trễ, sẽ có chỗ ngắt. `DAC clip samples` là số mẫu vượt mức tối đa. `Peak` và `NaN resets` cần bật output guard (`set sys.guard on`). `Heap` là RAM nội còn trống. `Stack never used` là số byte trong stack của từng task chưa bao giờ dùng tới, dưới 500 là stack quá nhỏ.

Muốn biết code nhanh hay chậm thì đo trên board, số đo trên máy tính không nói lên nhiều về ESP32-S3.

### Host test

Các test chạy code firmware trên máy tính, cần `g++` hỗ trợ C++20, một số test cần Node.js.

```bash
bash test/host/run.sh                        # tất cả
ONLY="graph blocks" bash test/host/run.sh    # một số
REF=<commit> bash test/host/run.sh           # so với phiên bản khác
```

Từng test kiểm tra gì: [bảng ở phần tiếng Anh](#host-tests). Host test không kiểm tra được I2S, thời gian chạy, WiFi, màn hình thật và âm thanh thật, những thứ đó phải thử trên board.

### Màn hình

Menu của TFT nằm trong `src/control/display/`, vẽ bằng [LVGL](https://lvgl.io) 9.6. Từng file làm gì: [bảng ở phần tiếng Anh](#display). `include/lvgl/lv_conf.h` tắt mọi phần của LVGL không dùng tới. Font trong `fonts/` là Be Vietnam Pro, Barlow Condensed (OFL) và icon của Tabler (MIT), tạo bằng `scripts/ui_fonts.sh`: muốn dùng thêm icon hoặc ký tự thì thêm vào script đó trước.

### App điều khiển

- JavaScript thuần, không dùng framework. Cùng một bộ file chạy trong Electron và trong firmware.
- `build_webui.py` gộp mọi script vào một phạm vi, nên tên khai báo ở cấp ngoài cùng của một file không được trùng với file khác.
- Khi sửa script hoặc style sheet thì tăng số sau `?v=` trong `index.html`.
- Mỗi lần mở trang, trình duyệt hỏi thiết bị xem trang có thay đổi không, nên nạp giao diện mới xong là thấy ngay.
- Những gì chỉ app trên máy tính làm được nằm ở main process: `serial.js`, `ws-transport.js`, `discover.js` (tìm trong mạng) và `firmware/` (nạp firmware). Trang gọi chúng qua `preload.js`. `firmware-ui.js` chỉ được nạp ở đó, không nằm trong trang của firmware.
- `npm run dist` tạo bộ cài cho Windows như trong release: `dist/dsp_control_app_setup.exe`. `npm run package` tạo cùng chương trình đó dưới dạng thư mục.

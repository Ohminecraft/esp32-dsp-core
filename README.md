<h1 align="center">ESP32 DSP Core</h1>

<p align="center">
  High Performance DSP Engine for ESP32
</p>

<p align="center">
  <img src="https://img.shields.io/badge/-Arduino-00979D?style=for-the-badge&logo=Arduino&logoColor=white">

  <img src="https://img.shields.io/badge/espressif-E7352C.svg?style=for-the-badge&logo=espressif&logoColor=white">

  <img src="https://img.shields.io/badge/PlatformIO-Compatible-orange?style=for-the-badge&logo=platformio&logoColor=white">
</p>

<p align="center">
  <img src="https://img.shields.io/github/license/Ohminecraft/esp32-dsp-core?style=for-the-badge">

  <img src="https://img.shields.io/github/stars/Ohminecraft/esp32-dsp-core?style=for-the-badge">
</p>

<p align="center">
  <a href="https://github.com/Ohminecraft/esp32-dsp-core/actions/workflows/build.yml">
    <img src="https://img.shields.io/github/actions/workflow/status/Ohminecraft/esp32-dsp-core/build.yml?style=for-the-badge&label=Build%20Passing">
  </a>

  <a href="https://github.com/Ohminecraft/esp32-dsp-core/releases">
    <img src="https://img.shields.io/github/v/release/Ohminecraft/esp32-dsp-core?style=for-the-badge&label=Build%20Release">
  </a>
</p>

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

![The Schematic tab of the control app](docs/images/schematic.png)

---

<a name="english"></a>

## English

ESP32 DSP Core is real-time stereo audio DSP firmware for the ESP32-S3, with a control app for the desktop (Electron) and the browser. You draw the signal path yourself: effects are blocks that you add, remove and connect in the app. A smaller build runs on the classic ESP32.

The project is experimental.

### What it does

- **Effect graph**: add as many blocks of each type as memory and CPU allow (at most 40 effects on the ESP32-S3, 22 on the ESP32), in any order. Mixers join parallel branches and keep them in time (ESP32-S3). The output fades out and in when a new graph is applied.
- **Effects**: 10-band parametric EQ (peaking and shelves, Butterworth, Bessel and Chebyshev with 12 to 48 dB per octave, all-pass), separate left/right EQ, Dynamic EQ, ISF (an EQ that follows the level), DRC with 1 to 3 bands, Compander (limiter, compressor and expander on one curve), Exciter, Dynamic Bass, Bass Enhancer, DC Blocker, true-peak Limiter, Crossover (two or three ways, Linkwitz-Riley, Butterworth, Bessel), Delay, Loudness (ISO 226, with a LUFS meter), Leveler (the same loudness for every song), Stereo Width with mono bass and 3D for two speakers in one box (crosstalk cancellation), Gain.
- **Subwoofer output**: a second DAC with its own chain, taken from any place in the main path, mono or stereo.
- **Both cores**: on the ESP32-S3 the chain is split over both cores, which costs one more block of latency. It can be switched off while running.
- **Follows the source**: the ESP32 is an I2S slave by default. It measures the clock of the source and restarts at 44.1, 48 or 96 kHz, muted meanwhile.
- **Control over USB or WiFi**: the same app runs in Electron and in the browser, where the device serves it itself. A System tab holds the settings of the device, a CLI tab reaches every parameter.
- **5 presets** in the device, each with its own graph. A graph with all its settings can also be exported to a file and imported again.
- **Comparing two settings**: A and B change places with one click and sound equally loud, so that the louder one does not win by being louder.
- **Test signals**: sine, pink noise and sweep through the effects or straight to one output, for checking wires and speakers.
- **Sounds for switching on and off, for Bluetooth and for changing the source** (ESP32-S3): your own audio files, stored in the device. Those for a phone that connects, disconnects or is waited for need a module with AT commands.
- **Optional hardware**: INA226 battery monitor (the Limiter can hold the level back while the battery is low), a soft power button, a mute output and AT commands to the Bluetooth module. On the ESP32-S3 also an [ST7789 display](docs/usage-guide.md#display) with rotary encoder or touch panel.

### Specifications

| | |
|---|---|
| Sample rates | 44.1, 48 and 96 kHz, detected from the source |
| Channels | stereo in, stereo out, a second output with two channels for subwoofers |
| Samples | 32-bit I2S slots, 32-bit float processing |
| Block size | 256 frames, 2.67 ms at 96 kHz. This is the time to compute one block, not the delay from input to output, which has not been measured |
| MCU | ESP32-S3 N16R8 (16 MB flash, 8 MB PSRAM). Classic ESP32 with 4 MB flash: one core for audio, no subwoofer output, no display |
| Audio parts | QCC5125 Bluetooth receiver as I2S master, PCM5102A DAC. For an ADC without a clock of its own, such as the PCM1808, build with `USE_MASTER_MODE` |

### Signal path from the factory

```
IN → MM Gain → Pre EQ → Pre Gain ┬→ Compander → Exciter → Dynamic Bass → Dynamic EQ → ISF 1
                                 │    → EQ 1 → EQ 2 → Left/Right EQ → DRC → Post Gain → OUT L/R
                                 └→ Mono → Sub Dynamic Bass → Sub EQ → Sub Dynamic EQ
                                      → ISF 2 → Sub DRC → Sub Gain → OUT SUB
```

MM Gain and Pre EQ at the start and the last gain before each output stay in their places. Everything else can be moved, removed or added.

### Quick start

Check the pins in [pin_config.h](include/pin_config.h) and the switches in [config.h](include/config.h), then:

```bash
git clone https://github.com/Ohminecraft/esp32-dsp-core.git
cd esp32-dsp-core
pio run -e esp32s3 -t upload

cd dsp-control-app
npm install
npm start
```

Without building anything: take the control app for Windows from the [releases](https://github.com/Ohminecraft/esp32-dsp-core/releases), plug in the board and choose **Install firmware**, see [Firmware](docs/usage-guide.md#firmware).

### Documentation

| | |
|---|---|
| [Getting Started](docs/getting-started.md) | wiring, build, flashing, first test |
| [Usage Guide](docs/usage-guide.md) | the app: Schematic, System, CLI, presets, WiFi, firmware updates |
| [Parameters](docs/parameter-tuning.md) | what every effect does, ranges and factory values |
| [Architecture](docs/architecture.md) | tasks, cores, effect graph, storage |
| [Protocol](docs/protocol.md) | binary protocol for your own controller |
| [Firmware Development](docs/firmware-development.md) | build options, logs, tests |
| [Hardware](hardware/README.md) | KiCad projects of a 2.1 amplifier board with BTM395 and ESP32-S3, not built yet |
| [Adding Effects](docs/adding-effects.md) | how to write a new block |

### Licence

MIT, see [LICENSE](LICENSE).

---

<a name="tiếng-việt"></a>

## Tiếng Việt

ESP32 DSP Core là firmware xử lý âm thanh stereo thời gian thực cho ESP32-S3, kèm app điều khiển chạy trên máy tính (Electron) và trên trình duyệt. Đường tín hiệu do bạn tự vẽ: mỗi hiệu ứng là một khối, thêm, xoá và nối dây ngay trong app. ESP32 đời cũ có bản build rút gọn.

Dự án đang ở giai đoạn thử nghiệm.

### Tính năng

- **Sơ đồ hiệu ứng**: thêm bao nhiêu khối mỗi loại cũng được, miễn còn RAM và CPU (tối đa 40 hiệu ứng trên ESP32-S3, 22 trên ESP32), thứ tự tuỳ ý. Mixer trộn các nhánh chạy song song và giữ chúng khớp thời gian (ESP32-S3). Khi áp dụng sơ đồ mới, âm thanh nhỏ dần rồi to lại.
- **Hiệu ứng**: EQ tham số 10 band (peaking, shelf, Butterworth, Bessel, Chebyshev dốc 12 đến 48 dB mỗi octave, all-pass), EQ riêng trái/phải, Dynamic EQ, ISF (EQ đổi theo mức âm lượng), DRC 1 đến 3 dải, Compander (limiter, compressor và expander trên một đường cong), Exciter, Dynamic Bass, Bass Enhancer, DC Blocker, true-peak Limiter, Crossover (hai hoặc ba đường, Linkwitz-Riley, Butterworth, Bessel), Delay, Loudness (theo ISO 226, kèm đồng hồ LUFS), Leveler (giữ các bài to bằng nhau), Stereo Width kèm mono hoá bass và 3D cho hai loa chung một thùng (khử xuyên âm), Gain.
- **Ngõ ra subwoofer**: DAC thứ hai với chuỗi xử lý riêng, lấy tín hiệu từ bất kỳ chỗ nào trên đường chính, mono hoặc stereo.
- **Dùng cả hai nhân**: trên ESP32-S3 chuỗi xử lý được chia cho hai nhân, đổi lại trễ thêm một block. Tắt được khi đang chạy.
- **Chạy theo nguồn phát**: mặc định ESP32 là I2S slave. Nó đo clock của nguồn, tự khởi động lại ở 44.1, 48 hoặc 96 kHz và mute trong lúc đó.
- **Điều khiển qua USB hoặc WiFi**: cùng một app chạy trong Electron và trong trình duyệt (do chính thiết bị phục vụ). Tab System chứa cài đặt của thiết bị, tab CLI chỉnh được mọi tham số.
- **5 preset** lưu trong thiết bị, mỗi preset có sơ đồ riêng. Sơ đồ kèm mọi thông số cũng có thể xuất ra file rồi nạp lại.
- **So sánh hai bộ thông số**: bấm một cái là đổi giữa A và B, hai bên được đưa về to bằng nhau để không chọn nhầm bên chỉ vì nó to hơn.
- **Tín hiệu test**: sine, pink noise và sweep, đi qua các hiệu ứng hoặc ra thẳng một ngõ, để kiểm tra dây và loa.
- **Âm bật, âm tắt, âm Bluetooth và âm đổi nguồn** (ESP32-S3): dùng file âm thanh của bạn, lưu trong thiết bị. Âm khi điện thoại kết nối, ngắt kết nối hoặc trong lúc chờ kết nối cần module có lệnh AT.
- **Phần cứng tuỳ chọn**: đo pin INA226 (Limiter có thể giảm mức tối đa khi pin yếu), nút nguồn mềm, chân mute, gửi lệnh AT cho module Bluetooth. Trên ESP32-S3 có thêm [màn hình ST7789](docs/usage-guide.md#man-hinh) với núm xoay hoặc cảm ứng.

### Thông số

| | |
|---|---|
| Tần số lấy mẫu | 44.1, 48 và 96 kHz, tự nhận theo nguồn |
| Kênh | vào stereo, ra stereo, thêm một ngõ ra hai kênh cho subwoofer |
| Mẫu | slot I2S 32 bit, tính toán float 32 bit |
| Kích thước block | 256 frame, 2.67 ms ở 96 kHz. Đây là thời gian để tính một block, không phải độ trễ từ ngõ vào đến ngõ ra; độ trễ đó chưa được đo |
| MCU | ESP32-S3 N16R8 (flash 16 MB, PSRAM 8 MB). ESP32 đời cũ flash 4 MB: một nhân xử lý âm thanh, không có ngõ ra sub, không có màn hình |
| Linh kiện âm thanh | Module Bluetooth QCC5125 làm I2S master, DAC PCM5102A. Với ADC không tự có clock như PCM1808 thì build với `USE_MASTER_MODE` |

### Đường tín hiệu lúc xuất xưởng

Xem [sơ đồ ở phần tiếng Anh](#signal-path-from-the-factory). MM Gain và Pre EQ ở đầu, khối gain cuối trước mỗi ngõ ra là cố định. Các khối còn lại đều dời, xoá hoặc thêm được.

### Bắt đầu nhanh

Kiểm tra chân trong [pin_config.h](include/pin_config.h) và các tuỳ chọn trong [config.h](include/config.h), rồi chạy các lệnh ở phần [Quick start](#quick-start).

Không muốn tự build gì thì tải app điều khiển cho Windows ở trang [release](https://github.com/Ohminecraft/esp32-dsp-core/releases), cắm board vào và chọn **Install firmware**, xem [Firmware](docs/usage-guide.md#nap-firmware).

### Tài liệu

| | |
|---|---|
| [Bắt đầu](docs/getting-started.md#tiếng-việt) | nối dây, build, nạp firmware, thử lần đầu |
| [Hướng dẫn sử dụng](docs/usage-guide.md#tiếng-việt) | dùng app: Schematic, System, CLI, preset, WiFi, cập nhật firmware |
| [Tham số](docs/parameter-tuning.md#tiếng-việt) | tác dụng, phạm vi và giá trị xuất xưởng của từng hiệu ứng |
| [Kiến trúc](docs/architecture.md#tiếng-việt) | các task, hai nhân, sơ đồ hiệu ứng, lưu trữ |
| [Giao thức](docs/protocol.md#tiếng-việt) | giao thức nhị phân để tự viết bộ điều khiển |
| [Phát triển firmware](docs/firmware-development.md#tiếng-việt) | tuỳ chọn build, log, test |
| [Phần cứng](hardware/README.vi.md) | project KiCad của mạch amp 2.1 với BTM395 và ESP32-S3, chưa làm thử |
| [Thêm hiệu ứng](docs/adding-effects.md#tiếng-việt) | cách viết một khối mới |

### Giấy phép

MIT, xem [LICENSE](LICENSE).

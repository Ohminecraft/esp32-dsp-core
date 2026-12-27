# Getting Started

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Getting Started (English)

### 1. What you need

**Hardware**

- an ESP32-S3-DevKitC-1 N16R8 (16 MB flash, 8 MB PSRAM), or a classic ESP32 DevKit with 4 MB flash
- a source with an I2S output that makes the clock, for example a QCC5125 Bluetooth module: stereo, 32 bits per channel, 44.1, 48 or 96 kHz
- a PCM5102A DAC for the main output, a second one if you want a sub output (ESP32-S3)
- a USB cable that carries data

The classic ESP32 has one main output, less memory and no display. The rest of this page is the same for both.

**Software**

- Git, Python 3 and [PlatformIO](https://platformio.org/) (`pip install platformio`, or the extension for VS Code)
- Node.js 22.12 or newer for the desktop app. Not needed for the browser over WiFi

### 2. Wiring

The pins are set in [pin_config.h](../include/pin_config.h). As delivered:

| Signal | ESP32-S3 | ESP32 |
|---|---|---|
| BCK | 6 | 26 |
| WS (LRCK) | 4 | 25 |
| data from the source | 7 | 35 |
| data to the main DAC | 5 | 22 |
| data to the sub DAC, with the same BCK and WS | 15 | none |
| mute output, low = muted | 8 | none |
| AT commands: from / to the Bluetooth module | 21 / 45 | 16 / 17 |

- The source makes BCK and WS. The ESP32 and the DACs only listen.
- Connect the grounds of all boards.
- PCM5102A: SCK to GND. The mute output can go to XSMT.

**A source without a clock**, such as a PCM1808 ADC: define `USE_MASTER_MODE` in `config.h`. The ESP32 then makes the clock at a fixed 96 kHz (`DSP_SAMPLE_RATE_DEFAULT`). MCLK comes out of GPIO 0 on the classic ESP32. On the ESP32-S3 choose a pin with `I2S_IN_OUT_MCLK_PIN`.

### 3. Build and flash

```bash
git clone https://github.com/Ohminecraft/esp32-dsp-core.git
cd esp32-dsp-core
pio run -e esp32s3 -t upload      # or: -e esp32
```

Look through the switches in [config.h](../include/config.h) first. As delivered, the sub output and the AT commands are on, WiFi is off (`ONLY_SERIAL`) and there is no display. All switches: [Firmware Development](./firmware-development.md).

### 4. Control app

```bash
cd dsp-control-app
npm install
npm start
```

Plug in the same USB port:

- **ESP32-S3**: the USB port of the chip itself, not the one of the USB-to-serial chip.
- **ESP32**: the USB port of the DevKit.

Then click **Connect via Serial (USB)**. How to go on: [Usage Guide](./usage-guide.md).

Without `USE_BUILTIN_SERIAL` the control port is a UART for a USB-to-serial adapter: GPIO 43 (TX) and 44 (RX) on the ESP32-S3, GPIO 17 (TX) and 16 (RX) on the ESP32. On the ESP32 these are also the pins for AT commands, so change one of them or remove `USING_AT_COMMAND_FOR_BT`.

### 5. First test

1. Start the source. The app shows the sample rate at the top.
2. A new device lets the sound through unchanged: all effects are off, the gains are at 0 dB. The sub output is off too. It is turned on with the switch of the Sub Gain block.
3. In the Schematic tab click EQ 1, add a band and switch the block on. You should hear the change at once.
4. Press **SAVE**.

---

## Flash a release

The [releases](https://github.com/Ohminecraft/esp32-dsp-core/releases) contain ready files for both chips, built with the `config.h` of the repository. For other pins or switches you need a build of your own.

| Address (ESP32) | Address (ESP32-S3) | File |
|---|---|---|
| `0x1000` | `0x0000` | `bootloader_<chip>.bin` |
| `0x8000` | `0x8000` | `partitions_<chip>.bin` |
| `0xe000` | `0xe000` | `boot_app0_<chip>.bin` |
| `0x10000` | `0x10000` | `firmware_<chip>.bin` |

`<chip>` is `esp32` or `esp32s3`. Do not mix the files of the two chips: the board does not start then, and you have to flash it again.

### With esptool

```bash
pip install esptool

# ESP32
esptool.py --chip esp32 --port /dev/ttyUSB0 --baud 460800 \
  write_flash --flash_mode dio --flash_freq 40m --flash_size detect \
  0x1000  bootloader_esp32.bin \
  0x8000  partitions_esp32.bin \
  0xe000  boot_app0_esp32.bin \
  0x10000 firmware_esp32.bin

# ESP32-S3
esptool.py --chip esp32s3 --port /dev/ttyUSB0 --baud 460800 \
  write_flash --flash_mode dio --flash_freq 80m --flash_size detect \
  0x0000  bootloader_esp32s3.bin \
  0x8000  partitions_esp32s3.bin \
  0xe000  boot_app0_esp32s3.bin \
  0x10000 firmware_esp32s3.bin
```

The port is `COM3` or similar on Windows (see Device Manager) and `/dev/cu.usbserial-xxxx` or `/dev/cu.usbmodem-xxxx` on macOS.

On Linux, macOS and in Git Bash the file `flash_args_<chip>.txt` of the release saves the typing:

```bash
esptool.py --port /dev/ttyUSB0 $(cat flash_args_esp32s3.txt)
```

If the board does not go into flash mode by itself: hold **BOOT**, press **EN/RST**, release **BOOT**.

To start clean, erase the flash first. This also deletes presets and settings:

```bash
esptool.py --chip esp32s3 --port /dev/ttyUSB0 erase_flash
```

### In the browser

1. Open [esptool-js](https://espressif.github.io/esptool-js/) in Chrome or Edge. Firefox has no WebSerial.
2. Set the baud rate to `460800`, click **Connect** and choose the port.
3. Add the four files with the addresses of the table above.
4. Click **Program**. When it is done, press **EN/RST** on the board.

---

## Troubleshooting

| Problem | Check |
|---|---|
| no serial port | the cable carries data; the driver for the USB chip of the board (CH340, CP210x) |
| `Failed to connect` while flashing | hold **BOOT** while flashing starts |
| `Wrong boot mode` | BOOT button and its wiring; a lower baud rate, `115200` |
| `MD5 mismatch` | download the files again |
| the board starts again and again | files of the wrong chip: erase the flash and flash the right ones |
| the app finds no device | the right USB port of the ESP32-S3; another program holds the port, for example a serial monitor |
| no sample rate in the app | BCK and ground; the source is playing and makes the clock |
| a wrong sample rate | the source sends 16 or 24 bits per channel instead of 32: the rate is measured on BCK, 64 clocks per sample |
| a sample rate but no sound | data pins not swapped; XSMT of the PCM5102A high; gains and mute in the app |
| distortion | lower Pre Gain or Post Gain; clean supply; short wires for BCK and WS |
| load near 100 % | switch off or remove effects, see `graph` in the CLI tab |

The log of the device helps with all of these: `log on` in the CLI tab, or the serial port described in [Firmware Development](./firmware-development.md#log).

---

<a name="tiếng-việt"></a>

## Bắt Đầu (Tiếng Việt)

### 1. Cần chuẩn bị

**Phần cứng**

- ESP32-S3-DevKitC-1 N16R8 (flash 16 MB, PSRAM 8 MB), hoặc ESP32 DevKit thường có flash 4 MB
- nguồn phát có ngõ ra I2S và tự tạo clock, ví dụ module Bluetooth QCC5125: stereo, 32 bit mỗi kênh, 44.1, 48 hoặc 96 kHz
- một DAC PCM5102A cho ngõ ra chính, thêm một con nữa nếu cần ngõ ra sub (ESP32-S3)
- cáp USB có dây dữ liệu

ESP32 thường chỉ có ngõ ra chính, ít bộ nhớ hơn và không có màn hình. Phần còn lại của trang này giống nhau cho cả hai.

**Phần mềm**

- Git, Python 3 và [PlatformIO](https://platformio.org/) (`pip install platformio`, hoặc extension của VS Code)
- Node.js 22.12 trở lên cho app trên máy tính. Dùng trình duyệt qua WiFi thì không cần

### 2. Nối dây

Các chân khai báo trong [pin_config.h](../include/pin_config.h). Mặc định:

| Tín hiệu | ESP32-S3 | ESP32 |
|---|---|---|
| BCK | 6 | 26 |
| WS (LRCK) | 4 | 25 |
| dữ liệu từ nguồn phát | 7 | 35 |
| dữ liệu ra DAC chính | 5 | 22 |
| dữ liệu ra DAC sub, dùng chung BCK và WS | 15 | không có |
| ngõ mute, mức thấp = tắt tiếng | 8 | không có |
| lệnh AT: từ / đến module Bluetooth | 21 / 45 | 16 / 17 |

- Nguồn phát tạo BCK và WS. ESP32 và DAC chỉ nhận.
- Nối chung GND của tất cả các board.
- PCM5102A: nối SCK xuống GND. Ngõ mute có thể nối vào XSMT.

**Nguồn không có clock**, ví dụ ADC PCM1808: khai báo `USE_MASTER_MODE` trong `config.h`. Khi đó ESP32 tạo clock, cố định ở 96 kHz (`DSP_SAMPLE_RATE_DEFAULT`). MCLK ra ở GPIO 0 với ESP32 thường. Với ESP32-S3 phải chọn chân bằng `I2S_IN_OUT_MCLK_PIN`.

### 3. Build và nạp

```bash
git clone https://github.com/Ohminecraft/esp32-dsp-core.git
cd esp32-dsp-core
pio run -e esp32s3 -t upload      # hoặc: -e esp32
```

Xem qua các tuỳ chọn trong [config.h](../include/config.h) trước. Mặc định: có ngõ ra sub và lệnh AT, WiFi tắt (`ONLY_SERIAL`), không có màn hình. Danh sách đầy đủ: [Phát triển firmware](./firmware-development.md#tiếng-việt).

### 4. App điều khiển

```bash
cd dsp-control-app
npm install
npm start
```

Cắm đúng cổng USB:

- **ESP32-S3**: cổng USB của chính con chip, không phải cổng của chip chuyển USB sang serial.
- **ESP32**: cổng USB của DevKit.

Sau đó bấm **Connect via Serial (USB)**. Cách dùng tiếp: [Hướng dẫn sử dụng](./usage-guide.md#tiếng-việt).

Nếu bỏ `USE_BUILTIN_SERIAL` thì cổng điều khiển là UART dành cho mạch chuyển USB sang serial: GPIO 43 (TX) và 44 (RX) trên ESP32-S3, GPIO 17 (TX) và 16 (RX) trên ESP32. Trên ESP32 đây cũng là chân của lệnh AT, nên phải đổi một bên hoặc bỏ `USING_AT_COMMAND_FOR_BT`.

### 5. Thử lần đầu

1. Mở nhạc ở nguồn phát. App hiện tần số lấy mẫu ở phía trên.
2. Thiết bị mới cho tiếng đi qua nguyên vẹn: mọi hiệu ứng đang tắt, các gain ở 0 dB. Ngõ ra sub cũng đang tắt, bật bằng công tắc của khối Sub Gain.
3. Trong tab Schematic, bấm vào EQ 1, thêm một band rồi bật khối đó lên. Phải nghe thấy thay đổi ngay.
4. Bấm **SAVE**.

### 6. Nạp bản release

[Trang release](https://github.com/Ohminecraft/esp32-dsp-core/releases) có sẵn file cho cả hai chip, build theo `config.h` của repository. Muốn đổi chân hoặc tuỳ chọn thì phải tự build.

Địa chỉ của bốn file nằm trong [bảng ở phần tiếng Anh](#flash-a-release), các lệnh ở mục [With esptool](#with-esptool) dùng được nguyên như vậy. Lưu ý:

- Không trộn file của hai chip. Nạp nhầm thì board không khởi động, phải nạp lại cho đúng.
- Cổng trên Windows là `COM3` hoặc tương tự (xem Device Manager), trên macOS là `/dev/cu.usbserial-xxxx` hoặc `/dev/cu.usbmodem-xxxx`.
- Board không tự vào chế độ nạp: giữ **BOOT**, nhấn **EN/RST**, thả **BOOT**.
- `erase_flash` xoá sạch flash, kể cả preset và cài đặt.
- Nạp bằng trình duyệt: mở [esptool-js](https://espressif.github.io/esptool-js/) bằng Chrome hoặc Edge, đặt baud `460800`, **Connect**, thêm bốn file với địa chỉ trong bảng, **Program**, xong thì nhấn **EN/RST**.

### 7. Xử lý sự cố

| Vấn đề | Kiểm tra |
|---|---|
| không thấy cổng serial | cáp có dây dữ liệu không; driver của chip USB trên board (CH340, CP210x) |
| `Failed to connect` khi nạp | giữ **BOOT** lúc bắt đầu nạp |
| `Wrong boot mode` | nút BOOT và dây của nó; giảm baud xuống `115200` |
| `MD5 mismatch` | tải lại file |
| board khởi động lại liên tục | nạp nhầm file của chip khác: xoá flash rồi nạp đúng file |
| app không tìm thấy thiết bị | đúng cổng USB của ESP32-S3 chưa; có chương trình khác đang giữ cổng không, ví dụ serial monitor |
| app không hiện tần số | BCK và GND; nguồn đang phát và có tạo clock không |
| tần số hiện sai | nguồn gửi 16 hoặc 24 bit mỗi kênh thay vì 32: tần số được đo trên BCK, 64 xung cho một mẫu |
| có tần số nhưng không có tiếng | hai chân dữ liệu có bị đảo không; XSMT của PCM5102A phải ở mức cao; gain và mute trong app |
| méo tiếng | giảm Pre Gain hoặc Post Gain; nguồn cấp sạch; dây BCK và WS ngắn |
| tải gần 100 % | tắt hoặc bỏ bớt hiệu ứng, xem lệnh `graph` trong tab CLI |

Log của thiết bị giúp tìm nguyên nhân: `log on` trong tab CLI, hoặc cổng serial nêu trong [Phát triển firmware](./firmware-development.md#log).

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
| data from the ADC of the second input, with the same BCK and WS | 16 | none |
| mute output, low = muted | 8 | none |
| AT commands: from / to the Bluetooth module | 21 / 45 | 16 / 17 |

- The source makes BCK and WS. The ESP32 and the DACs only listen.
- Connect the grounds of all boards.
- PCM5102A: SCK to GND. The mute output can go to XSMT.
- **Noise right after power-on:** put 10 kΩ between DIN of each DAC and GND. The source may give a clock before the ESP32 drives the data line, and the DAC then plays what the open line picks up. If the mute output goes to XSMT, 10 kΩ from XSMT to GND keeps the DAC muted until the ESP32 runs.

<a name="second-input"></a>
**Second input** (optional, ESP32-S3): an ADC such as a PCM1808, for a line input. For now the device only reads it and shows its level, it is not in the sound yet.

| PCM1808 | To |
|---|---|
| SCKI | MCLK of the source |
| BCK, LRCK | BCK, WS of the source |
| DOUT | GPIO 16 (`I2S_AUX_DATA_IN_PIN`) |
| MD0, MD1, FMT | GND: slave, I2S |
| VCC, VDD | 5 V, 3.3 V |

- MCLK of the source has to be 256, 384 or 512 times the sample rate, at every rate: with 256 that is 11.2896 MHz at 44.1 kHz, 12.288 MHz at 48 kHz and 24.576 MHz at 96 kHz. If it stays the same when the rate changes, the PCM1808 does not work at all rates.
- The input takes at most 3 V peak to peak, about 1 V RMS. A source with 2 V RMS needs a voltage divider.
- An ADC that makes its system clock from BCK, such as a PCM1861, needs no MCLK.
- To check it without an ADC, connect GPIO 16 to GPIO 7. Play music and type `sys` twice in the CLI tab: `sys.aux_level` and `sys.input_level` show about the same.

<a name="power-latch"></a>
**Power latch** (optional), so that a button switches the device on and off:

| Signal | ESP32-S3 | ESP32 |
|---|---|---|
| Latch output, high = power on (`POWER_PIN_OUT`) | 39 | 33 |
| Power button, low = pressed (`POWER_PIN_OFF`) | 38 | 27 |

- The latch output drives the transistor that keeps the power switch on, for example a 2N3904 through a base resistor.
- **Put a pull-down of 4.7 kΩ between base and emitter of that transistor.** During every reset GPIO 39 of the ESP32-S3 has an internal pull-up of about 45 kΩ. Without the pull-down it switches the transistor on again while the voltage is falling, and the device restarts instead of staying off.
- With 4.7 kΩ at the base, a base resistor of 1 kΩ to 2.2 kΩ still switches the transistor on fully from 3.3 V.
- A board without a latch goes to sleep after 30 minutes without music. `set sys.auto_off_min 0` stops that, or -1 for both pins in `pin_config.h`.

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

The [releases](https://github.com/Ohminecraft/esp32-dsp-core/releases) contain ready files for both chips. One file is enough. Its name says which:

| File | Board | USB | Battery monitor | WiFi | TFT |
|---|---|---|---|---|---|
| `esp32s3_full` | ESP32-S3 N16R8 | yes | yes | yes | yes |
| `esp32s3_serial` | ESP32-S3 N16R8 | yes | yes | | |
| `esp32_full` | ESP32, 4 MB flash | yes | yes | yes | |
| `esp32_serial` | ESP32, 4 MB flash | yes | yes | | |

| Ending | Address | When |
|---|---|---|
| `_install.bin` | `0x0` | the first time, and on an ESP32 that has v1.5 or older. WiFi and system settings go back to factory values. Presets stay, except on an ESP32 that had v1.5 or older |
| `_update.bin` | `0x10000` | newer firmware on a device that has this one already. Everything stays |

- The app connects over USB with all of them. In the `full` files WiFi is off at first: turn it on with `wifi on` in the CLI tab or in the TFT menu.
- The battery monitor is an INA226: SDA 41 and SCL 42 on the ESP32-S3, SDA 21 and SCL 19 on the ESP32. The app shows the battery, a TFT is not needed.
- **Set the number of cells first**: `set sys.batt_cells 3` in the CLI tab, also `sys.batt_mah` and `sys.batt_shunt`. A new device expects 5 cells. After a minute below 3.6 V per cell it shuts down.
- The files also run without a TFT, encoder or INA226.
- Do not mix up the two chips or the two addresses: the board does not start then, and you have to flash it again.
- The pins and the other switches are those of the repository. For others you need a [build of your own](./firmware-development.md#build).

### With esptool

```bash
pip install esptool

# first time
esptool --chip esp32s3 --port COM3 --baud 460800 write-flash 0x0 esp32s3_full_install.bin

# update
esptool --chip esp32s3 --port COM3 --baud 460800 write-flash 0x10000 esp32s3_full_update.bin
```

For the classic ESP32 write `--chip esp32` and take its file. The port is `COM3` or similar on Windows (see Device Manager), `/dev/ttyUSB0` or `/dev/ttyACM0` on Linux and `/dev/cu.usbserial-xxxx` or `/dev/cu.usbmodem-xxxx` on macOS.

If the board does not go into flash mode by itself: hold **BOOT**, press **EN/RST**, release **BOOT**.

To start clean, erase the flash first. This also deletes the presets:

```bash
esptool --chip esp32s3 --port COM3 erase-flash
```

### In the browser

1. Open [esptool-js](https://espressif.github.io/esptool-js/) in Chrome or Edge. Firefox has no WebSerial.
2. Set the baud rate to `460800`, click **Connect** and choose the port.
3. Add the file with its address from the table above.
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
| dữ liệu từ ADC của ngõ vào thứ hai, dùng chung BCK và WS | 16 | không có |
| ngõ mute, mức thấp = tắt tiếng | 8 | không có |
| lệnh AT: từ / đến module Bluetooth | 21 / 45 | 16 / 17 |

- Nguồn phát tạo BCK và WS. ESP32 và DAC chỉ nhận.
- Nối chung GND của tất cả các board.
- PCM5102A: nối SCK xuống GND. Ngõ mute có thể nối vào XSMT.
- **Rè ngay khi cấp điện:** gắn điện trở 10 kΩ giữa DIN của mỗi DAC và GND. Nguồn phát có thể tạo clock trước khi ESP32 điều khiển chân data, lúc đó DAC phát ra nhiễu mà chân thả nổi thu được. Nếu ngõ mute nối vào XSMT, điện trở 10 kΩ từ XSMT xuống GND giữ DAC im cho tới khi ESP32 chạy.

<a name="ngo-vao-thu-hai"></a>
**Ngõ vào thứ hai** (tuỳ chọn, ESP32-S3): một ADC như PCM1808, dùng cho ngõ line in. Hiện thiết bị mới chỉ đọc và hiện mức tín hiệu, chưa đưa vào âm thanh.

| PCM1808 | Nối tới |
|---|---|
| SCKI | MCLK của nguồn phát |
| BCK, LRCK | BCK, WS của nguồn phát |
| DOUT | GPIO 16 (`I2S_AUX_DATA_IN_PIN`) |
| MD0, MD1, FMT | GND: chế độ slave, định dạng I2S |
| VCC, VDD | 5 V, 3.3 V |

- MCLK của nguồn phát phải bằng 256, 384 hoặc 512 lần tần số lấy mẫu, ở mọi tần số: với 256 là 11.2896 MHz ở 44.1 kHz, 12.288 MHz ở 48 kHz và 24.576 MHz ở 96 kHz. Nếu MCLK đứng yên khi đổi tần số thì PCM1808 không chạy được ở mọi tần số.
- Ngõ vào chịu tối đa 3 V đỉnh-đỉnh, khoảng 1 V RMS. Nguồn 2 V RMS cần cầu chia áp.
- ADC tự tạo clock hệ thống từ BCK, như PCM1861, thì không cần MCLK.
- Để thử khi chưa có ADC, nối GPIO 16 với GPIO 7. Phát nhạc rồi gõ `sys` hai lần trong tab CLI: `sys.aux_level` và `sys.input_level` phải gần bằng nhau.

<a name="mach-chot-nguon"></a>
**Mạch chốt nguồn** (tuỳ chọn), để bật và tắt thiết bị bằng một nút:

| Tín hiệu | ESP32-S3 | ESP32 |
|---|---|---|
| Ngõ ra giữ nguồn, mức cao = có nguồn (`POWER_PIN_OUT`) | 39 | 33 |
| Nút nguồn, mức thấp = đang nhấn (`POWER_PIN_OFF`) | 38 | 27 |

- Ngõ ra giữ nguồn điều khiển transistor giữ khoá nguồn, ví dụ 2N3904 qua một điện trở base.
- **Gắn điện trở kéo xuống 4.7 kΩ giữa base và emitter của transistor đó.** Mỗi lần reset, GPIO 39 của ESP32-S3 có pull-up nội khoảng 45 kΩ. Thiếu điện trở này thì transistor dẫn lại trong lúc điện áp đang tụt, và thiết bị khởi động lại thay vì tắt hẳn.
- Với 4.7 kΩ ở base, điện trở base từ 1 kΩ đến 2.2 kΩ vẫn mở transistor hoàn toàn từ 3.3 V.
- Board không có mạch chốt nguồn sẽ ngủ sau 30 phút không có nhạc. Muốn bỏ thì gõ `set sys.auto_off_min 0`, hoặc đặt cả hai chân là -1 trong `pin_config.h`.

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

<a name="nap-ban-release"></a>

### 6. Nạp bản release

[Trang release](https://github.com/Ohminecraft/esp32-dsp-core/releases) có sẵn file cho cả hai chip. Chỉ cần nạp một file, chọn theo tên:

| File | Board | USB | Đo pin | WiFi | TFT |
|---|---|---|---|---|---|
| `esp32s3_full` | ESP32-S3 N16R8 | có | có | có | có |
| `esp32s3_serial` | ESP32-S3 N16R8 | có | có | | |
| `esp32_full` | ESP32, flash 4 MB | có | có | có | |
| `esp32_serial` | ESP32, flash 4 MB | có | có | | |

| Đuôi | Địa chỉ | Khi nào |
|---|---|---|
| `_install.bin` | `0x0` | lần đầu, và cho ESP32 đang chạy v1.5 trở về trước. WiFi và cài đặt hệ thống về mặc định. Preset còn nguyên, trừ ESP32 đang chạy v1.5 trở về trước |
| `_update.bin` | `0x10000` | cập nhật cho thiết bị đã có firmware này. Mọi thứ còn nguyên |

```bash
pip install esptool

# lần đầu
esptool --chip esp32s3 --port COM3 --baud 460800 write-flash 0x0 esp32s3_full_install.bin

# cập nhật
esptool --chip esp32s3 --port COM3 --baud 460800 write-flash 0x10000 esp32s3_full_update.bin
```

- Với ESP32 thường, đổi thành `--chip esp32` và lấy file của nó.
- Bản nào cũng kết nối app qua USB được. Ở bản `full`, WiFi ban đầu tắt: bật bằng `wifi on` trong tab CLI hoặc trong menu TFT.
- Đo pin dùng INA226: SDA 41, SCL 42 trên ESP32-S3; SDA 21, SCL 19 trên ESP32. App hiện mức pin, không cần TFT.
- **Đặt số cell trước**: gõ `set sys.batt_cells 3` trong tab CLI, thêm `sys.batt_mah` và `sys.batt_shunt`. Thiết bị mới mặc định là 5 cell. Dưới 3.6 V mỗi cell trong một phút thì thiết bị tắt.
- Các bản này vẫn chạy khi không gắn TFT, encoder hay INA226.
- Không nhầm chip và không nhầm địa chỉ. Nhầm thì board không khởi động, phải nạp lại cho đúng.
- Chân và các tuỳ chọn khác theo repository. Muốn đổi thì phải [tự build](./firmware-development.md#tiếng-việt).
- Cổng trên Windows là `COM3` hoặc tương tự (xem Device Manager), trên Linux là `/dev/ttyUSB0` hoặc `/dev/ttyACM0`, trên macOS là `/dev/cu.usbserial-xxxx` hoặc `/dev/cu.usbmodem-xxxx`.
- Board không tự vào chế độ nạp: giữ **BOOT**, nhấn **EN/RST**, thả **BOOT**.
- `esptool --chip esp32s3 --port COM3 erase-flash` xoá sạch flash, kể cả preset.
- Nạp bằng trình duyệt: mở [esptool-js](https://espressif.github.io/esptool-js/) bằng Chrome hoặc Edge, đặt baud `460800`, **Connect**, thêm file với địa chỉ trong bảng, **Program**, xong thì nhấn **EN/RST**.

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

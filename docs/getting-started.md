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
| mute output, low = muted | 8 | 13 |
| AT commands: from / to the Bluetooth module | 21 / 45 | 16 / 17 |

- The source makes BCK and WS. The ESP32 and the DACs only listen.
- Connect the grounds of all boards.
- PCM5102A: SCK to GND. The mute output can go to XSMT.
- <a name="noise-resistors"></a>**Noise right after power-on or while firmware is installed:** put 10 kΩ between DIN of each DAC and GND. The source gives a clock while nobody drives the data line, and the DAC then plays what the open line picks up. If the mute output goes to XSMT, 10 kΩ from XSMT to GND keeps the DAC muted until the ESP32 runs.
- **A pop at power-on and at a new sample rate:** the PCM5102A goes to standby when its clock stops and starts again when the clock is back. The firmware cannot prevent that, it only sends silence meanwhile. Its mute output is on during that time: connect it to the mute input of the amplifier, and leave `sys.mute_source` at `clock` or `level`.

<a name="second-input"></a>
**Second input** (optional, ESP32-S3): an ADC such as a PCM1808, for a line input. In the app it is the block [AUX IN](./usage-guide.md#aux-in).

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
- The ADC runs on the clock of the first source. Without power or clock there, the second input is silent as well, and when the first source changes its sample rate, both stop for some seconds.
- To check it without an ADC, connect GPIO 16 to GPIO 7 and put [AUX IN](./usage-guide.md#aux-in) into the drawing. Play music: in the System tab under **Input** both levels are about the same.

<a name="encoder-and-potentiometers"></a>
**Encoder and potentiometers without a display** (optional): define `USING_ENCODER`, `USING_TONE_POTS` or both in `config.h`. What the encoder does: [Encoder without a display](./usage-guide.md#encoder).

| Signal | ESP32-S3 | ESP32 |
|---|---|---|
| Encoder A (CLK), B (DT) | 1, 2 | 18, 23 |
| Button of the encoder (SW), low = pressed | 13 | 4 |
| Wiper of bass / mid / treble | 9 / 10 / 3 | 32 / 34 / 36 |

- A KY-040 gets 3.3 V, not 5 V. If one click of the knob counts as two or only every second one counts, change between `ENCODER_EC11_BLACKPCB` and `ENCODER_EC11_BLUEPCB` in `config.h`. If it turns the wrong way, swap A and B.
- Potentiometers: 10 kΩ linear (B10K), ends to 3.3 V and GND, and 100 nF from each wiper to GND next to the ESP32. The pin of one that is not there has to be -1 in `pin_config.h`: an open pin reads anything.

<a name="display-wiring"></a>
**Display** (optional, ESP32-S3): an ST7789 with 320 × 240 pixels on SPI. Define `USING_DISPLAY` in `config.h`. How to use it: [Display](./usage-guide.md#display).

| Signal | ESP32-S3 |
|---|---|
| SCL (clock) / SDA (data) | 12 / 11 |
| CS / DC / RES | 10 / 9 / 46 |
| BLK (backlight) | 3 |
| Encoder A, B, button | 1, 2, 13 |
| Capacitive touch panel: SDA / SCL | 41 / 42, the bus of the battery monitor |
| Resistive touch panel (XPT2046): T_CLK / T_DIN | 12 / 11, the same wires as SCL and SDA of the display |
| Resistive touch panel (XPT2046): T_DO / T_CS | 14 / 17 |

- Touch panels are found by themselves. Capacitive ones: CST816, FT6x36 or GT911. RST goes to 3.3 V, INT stays open. SDA and SCL need a pull-up resistor each (4.7 to 10 kΩ to 3.3 V); most modules have them. Without them the device takes the pins for not connected and does not search there.
- Resistive ones: XPT2046. Every wire of the table is needed, T_CS too. T_IRQ and the SDO (MISO) of the display itself stay open. The first touch opens a page with four crosses: hold the finger on each until it turns amber. The device keeps the result; **Settings > Touch panel** does it again. Other pins: `TOUCH_MISO_PIN` and `TOUCH_CS_PIN` in `pin_config.h`.
- Wrong colours: `TFT_BGR` or `TFT_INVERTED` in `pin_config.h`. Mounted the other way round: `TFT_UPSIDE_DOWN`. If a capacitive panel sees the finger on the wrong side: `TOUCH_FLIP_X` or `TOUCH_FLIP_Y`.
- The pins 9, 10 and 3 are those of the potentiometers in a device without a display.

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

On Windows take `dsp_control_app_setup.exe` from the newest [release](https://github.com/Ohminecraft/esp32-dsp-core/releases) (from 2.1 on). It installs the app for you alone, without administrator rights, and starts it. Windows warns at the first start, because the app is not signed: **More info**, then **Run anyway**.

Or start it from the source, on any system, with [Node.js](https://nodejs.org):

```bash
cd dsp-control-app
npm install
npm start
```

Plug in the same USB port:

- **ESP32-S3**: the USB port of the chip itself, not the one of the USB-to-serial chip.
- **ESP32**: the USB port of the DevKit.

Then click **Connect via Serial (USB)**. How to go on: [Usage Guide](./usage-guide.md).

After `git pull`, run `npm install` once more if `package.json` has changed.

Without `USE_BUILTIN_SERIAL` the control port is a UART for a USB-to-serial adapter: GPIO 43 (TX) and 44 (RX) on the ESP32-S3, GPIO 17 (TX) and 16 (RX) on the ESP32. On the ESP32 these are also the pins for AT commands, so change one of them or remove `USING_AT_COMMAND_FOR_BT`.

### 5. First test

1. Start the source. The app shows the sample rate at the top.
2. A new device lets the sound through unchanged: all effects are off, the gains are at 0 dB. The sub output is off too. It is turned on with the switch of the Sub Gain block.
3. In the Schematic tab click EQ 1, add a band and switch the block on. You should hear the change at once.
4. Press **SAVE**.

---

## Flash a release

The easiest way is the [control app](#4-control-app): **Install firmware** on its first screen loads the right file, writes it over USB and keeps presets and settings if that is possible. See [Firmware](./usage-guide.md#firmware). Later updates also work [over WiFi](./usage-guide.md#firmware-over-wifi), from a phone without a computer. The rest of this chapter is for those who flash with other tools.

The [releases](https://github.com/Ohminecraft/esp32-dsp-core/releases) contain ready files for both chips. One file is enough. Its name says which:

| File | Board | USB | Battery monitor | WiFi | TFT | [Encoder](./usage-guide.md#encoder) without TFT | Tone potentiometers |
|---|---|---|---|---|---|---|---|
| `esp32s3_full` | ESP32-S3 N16R8 | yes | yes | yes | yes | | |
| `esp32s3_encoder` | ESP32-S3 N16R8 | yes | yes | yes | | yes | |
| `esp32s3_pots` | ESP32-S3 N16R8 | yes | yes | yes | | yes | yes |
| `esp32s3_serial` | ESP32-S3 N16R8 | yes | yes | | | | |
| `esp32s3_serial_encoder` | ESP32-S3 N16R8 | yes | yes | | | yes | |
| `esp32s3_serial_pots` | ESP32-S3 N16R8 | yes | yes | | | yes | yes |
| `esp32_full` | ESP32, 4 MB flash | yes | yes | yes | | | |
| `esp32_encoder` | ESP32, 4 MB flash | yes | yes | yes | | yes | |
| `esp32_pots` | ESP32, 4 MB flash | yes | yes | yes | | yes | yes |
| `esp32_serial` | ESP32, 4 MB flash | yes | yes | | | | |
| `esp32_serial_encoder` | ESP32, 4 MB flash | yes | yes | | | yes | |
| `esp32_serial_pots` | ESP32, 4 MB flash | yes | yes | | | yes | yes |

| Ending | Address | When |
|---|---|---|
| `_install.bin` | `0x0` | the first time, and on an ESP32 that has v1.5 or older. WiFi and system settings go back to factory values. Presets stay, except on an ESP32 that had v1.5 or older |
| `_update.bin` | `0x10000` | newer firmware on a device that has this one already. Everything stays |

Newer than build 70, the flash of both chips has a second place for firmware, for updates over WiFi. Use `_install.bin` once to get it. WiFi and system settings go back to factory values, presets and sounds stay. The desktop app does it without losing anything. Later, `_update.bin` is for the app and for updates over WiFi: if the device was updated over WiFi, its firmware may run in the second place, and a file that is written to `0x10000` by hand does not run then. With other tools take `_install.bin`.

The partitions of the ESP32-S3 have changed before that, too. On a device with a 2.0 from up to 2026-12-29 use `_install.bin` once, or your [sounds](./usage-guide.md#sounds) are gone and cannot be stored. After that, load them again. The presets stay.

- The app connects over USB with all of them. WiFi is off at first: turn it on with `wifi on` in the CLI tab, in the TFT menu, or by holding the button of the encoder for 5 seconds.
- The files with `pots` need all three potentiometers, see [Wiring](#encoder-and-potentiometers): a pin with nothing on it reads anything. The files with `encoder` or `pots` are for a KY-040.
- The battery monitor is an INA226: SDA 41 and SCL 42 on the ESP32-S3, SDA 21 and SCL 19 on the ESP32. The app shows the battery, a TFT is not needed.
- **Set the number of cells first**, then capacity and shunt: in the System tab under **Battery**. A new device expects 5 cells. After a minute below 3.6 V per cell it shuts down.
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
| ngõ mute, mức thấp = tắt tiếng | 8 | 13 |
| lệnh AT: từ / đến module Bluetooth | 21 / 45 | 16 / 17 |

- Nguồn phát tạo BCK và WS. ESP32 và DAC chỉ nhận.
- Nối chung GND của tất cả các board.
- PCM5102A: nối SCK xuống GND. Ngõ mute có thể nối vào XSMT.
- <a name="dien-tro-chong-re"></a>**Rè ngay khi cấp điện hoặc trong lúc nạp firmware:** gắn điện trở 10 kΩ giữa DIN của mỗi DAC và GND. Nguồn phát vẫn tạo clock trong khi không ai điều khiển chân data, lúc đó DAC phát ra nhiễu mà chân thả nổi thu được. Nếu ngõ mute nối vào XSMT, điện trở 10 kΩ từ XSMT xuống GND giữ DAC im cho tới khi ESP32 chạy.
- **Bụp khi cấp điện và khi đổi tần số lấy mẫu:** PCM5102A vào standby khi mất clock và tự khởi động lại khi có clock. Firmware không ngăn được việc này, lúc đó nó chỉ gửi im lặng. Ngõ mute của firmware được bật trong suốt thời gian đó: nối nó vào chân mute của ampli, và để `sys.mute_source` là `clock` hoặc `level`.

<a name="ngo-vao-thu-hai"></a>
**Ngõ vào thứ hai** (tuỳ chọn, ESP32-S3): một ADC như PCM1808, dùng cho ngõ line in. Trong app nó là khối [AUX IN](./usage-guide.md#khoi-aux-in).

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
- ADC chạy theo clock của nguồn thứ nhất. Nguồn đó mất điện hoặc mất clock thì ngõ vào thứ hai cũng im, và khi nguồn đó đổi tần số lấy mẫu thì cả hai ngừng vài giây.
- Để thử khi chưa có ADC, nối GPIO 16 với GPIO 7 và đưa [AUX IN](./usage-guide.md#khoi-aux-in) vào hình. Phát nhạc rồi xem nhóm **Input** trong tab System: hai mức phải gần bằng nhau.

<a name="num-xoay-va-chiet-ap"></a>
**Núm xoay và chiết áp, không cần màn hình** (tuỳ chọn): bật `USING_ENCODER`, `USING_TONE_POTS` hoặc cả hai trong `config.h`. Núm xoay làm được gì: [Núm xoay không cần màn hình](./usage-guide.md#num-xoay).

| Tín hiệu | ESP32-S3 | ESP32 |
|---|---|---|
| Encoder A (CLK), B (DT) | 1, 2 | 18, 23 |
| Nút của encoder (SW), mức thấp = đang nhấn | 13 | 4 |
| Chân giữa của chiết áp bass / mid / treble | 9 / 10 / 3 | 32 / 34 / 36 |

- KY-040 cấp nguồn 3.3 V, không phải 5 V. Nếu vặn một nấc mà nhảy hai, hoặc hai nấc mới nhảy một, đổi giữa `ENCODER_EC11_BLACKPCB` và `ENCODER_EC11_BLUEPCB` trong `config.h`. Nếu ngược chiều thì đổi chỗ A và B.
- Chiết áp: loại 10 kΩ tuyến tính (B10K), hai đầu nối 3.3 V và GND, thêm tụ 100 nF từ chân giữa xuống GND, đặt gần ESP32. Chiết áp nào không gắn thì đặt chân của nó là -1 trong `pin_config.h`, vì chân thả nổi đọc ra giá trị bất kỳ.

<a name="noi-man-hinh"></a>
**Màn hình** (tuỳ chọn, ESP32-S3): ST7789, 320 × 240 pixel, giao tiếp SPI. Bật `USING_DISPLAY` trong `config.h`. Cách dùng: [Màn hình](./usage-guide.md#man-hinh).

| Tín hiệu | ESP32-S3 |
|---|---|
| SCL (clock) / SDA (data) | 12 / 11 |
| CS / DC / RES | 10 / 9 / 46 |
| BLK (đèn nền) | 3 |
| Encoder A, B, nút nhấn | 1, 2, 13 |
| Cảm ứng điện dung: SDA / SCL | 41 / 42, chung bus với mạch đo pin |
| Cảm ứng điện trở (XPT2046): T_CLK / T_DIN | 12 / 11, chung dây với SCL và SDA của màn hình |
| Cảm ứng điện trở (XPT2046): T_DO / T_CS | 14 / 17 |

- Cảm ứng được tự nhận. Loại điện dung: CST816, FT6x36 hoặc GT911. RST của nó nối 3.3 V, INT để trống. SDA và SCL cần mỗi dây một điện trở kéo lên (4.7 đến 10 kΩ lên 3.3 V), phần lớn module đã có sẵn. Thiếu điện trở này thì thiết bị coi như hai chân không nối gì và không tìm cảm ứng ở đó.
- Loại điện trở: XPT2046. Phải nối đủ các dây trong bảng, kể cả T_CS. T_IRQ và chân SDO (MISO) của chính màn hình thì để trống. Lần chạm đầu tiên mở trang có bốn dấu cộng: giữ ngón tay trên từng dấu tới khi nó chuyển màu cam. Thiết bị nhớ kết quả; muốn làm lại thì vào **Settings > Touch panel**. Dùng chân khác: `TOUCH_MISO_PIN` và `TOUCH_CS_PIN` trong `pin_config.h`.
- Sai màu: đổi `TFT_BGR` hoặc `TFT_INVERTED` trong `pin_config.h`. Lắp ngược màn hình: `TFT_UPSIDE_DOWN`. Cảm ứng điện dung mà chạm một chỗ lại nhận chỗ đối diện: `TOUCH_FLIP_X` hoặc `TOUCH_FLIP_Y`.
- Chân 9, 10 và 3 là chân chiết áp ở thiết bị không có màn hình.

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

Trên Windows, tải `dsp_control_app_setup.exe` ở [release](https://github.com/Ohminecraft/esp32-dsp-core/releases) mới nhất (từ bản 2.1). File này cài app cho riêng tài khoản của bạn, không cần quyền admin, rồi mở app lên. Lần đầu mở, Windows sẽ cảnh báo vì app không có chữ ký số: bấm **More info**, rồi **Run anyway**.

Hoặc chạy từ source, trên hệ điều hành nào cũng được, cần có [Node.js](https://nodejs.org):

```bash
cd dsp-control-app
npm install
npm start
```

Cắm đúng cổng USB:

- **ESP32-S3**: cổng USB của chính con chip, không phải cổng của chip chuyển USB sang serial.
- **ESP32**: cổng USB của DevKit.

Sau đó bấm **Connect via Serial (USB)**. Cách dùng tiếp: [Hướng dẫn sử dụng](./usage-guide.md#tiếng-việt).

Sau khi `git pull`, nếu `package.json` có thay đổi thì chạy lại `npm install` một lần.

Nếu bỏ `USE_BUILTIN_SERIAL` thì cổng điều khiển là UART dành cho mạch chuyển USB sang serial: GPIO 43 (TX) và 44 (RX) trên ESP32-S3, GPIO 17 (TX) và 16 (RX) trên ESP32. Trên ESP32 đây cũng là chân của lệnh AT, nên phải đổi một bên hoặc bỏ `USING_AT_COMMAND_FOR_BT`.

### 5. Thử lần đầu

1. Mở nhạc ở nguồn phát. App hiện tần số lấy mẫu ở phía trên.
2. Thiết bị mới cho tiếng đi qua nguyên vẹn: mọi hiệu ứng đang tắt, các gain ở 0 dB. Ngõ ra sub cũng đang tắt, bật bằng công tắc của khối Sub Gain.
3. Trong tab Schematic, bấm vào EQ 1, thêm một band rồi bật khối đó lên. Phải nghe thấy thay đổi ngay.
4. Bấm **SAVE**.

<a name="nap-ban-release"></a>

### 6. Nạp bản release

Cách dễ nhất là dùng [app điều khiển](#4-app-điều-khiển): nút **Install firmware** ở màn hình đầu tiên tự tải đúng file, nạp qua USB, và giữ lại preset cùng cài đặt nếu được. Xem [Firmware](./usage-guide.md#nap-firmware). Những lần cập nhật sau còn có thể làm [qua WiFi](./usage-guide.md#firmware-qua-wifi) bằng điện thoại, không cần máy tính. Phần còn lại của mục này dành cho ai muốn nạp bằng công cụ khác.

[Trang release](https://github.com/Ohminecraft/esp32-dsp-core/releases) có sẵn file cho cả hai chip. Chỉ cần nạp một file, chọn theo tên:

| File | Board | USB | Đo pin | WiFi | TFT | [Núm xoay](./usage-guide.md#num-xoay) không cần TFT | Chiết áp bass, mid, treble |
|---|---|---|---|---|---|---|---|
| `esp32s3_full` | ESP32-S3 N16R8 | có | có | có | có | | |
| `esp32s3_encoder` | ESP32-S3 N16R8 | có | có | có | | có | |
| `esp32s3_pots` | ESP32-S3 N16R8 | có | có | có | | có | có |
| `esp32s3_serial` | ESP32-S3 N16R8 | có | có | | | | |
| `esp32s3_serial_encoder` | ESP32-S3 N16R8 | có | có | | | có | |
| `esp32s3_serial_pots` | ESP32-S3 N16R8 | có | có | | | có | có |
| `esp32_full` | ESP32, flash 4 MB | có | có | có | | | |
| `esp32_encoder` | ESP32, flash 4 MB | có | có | có | | có | |
| `esp32_pots` | ESP32, flash 4 MB | có | có | có | | có | có |
| `esp32_serial` | ESP32, flash 4 MB | có | có | | | | |
| `esp32_serial_encoder` | ESP32, flash 4 MB | có | có | | | có | |
| `esp32_serial_pots` | ESP32, flash 4 MB | có | có | | | có | có |

| Đuôi | Địa chỉ | Khi nào |
|---|---|---|
| `_install.bin` | `0x0` | lần đầu, và cho ESP32 đang chạy v1.5 trở về trước. WiFi và cài đặt hệ thống về mặc định. Preset còn nguyên, trừ ESP32 đang chạy v1.5 trở về trước |
| `_update.bin` | `0x10000` | cập nhật cho thiết bị đã có firmware này. Mọi thứ còn nguyên |

Từ các bản mới hơn build 70, flash của cả hai chip có thêm chỗ thứ hai cho firmware để cập nhật qua WiFi. Muốn có chỗ này thì nạp `_install.bin` một lần: WiFi và cài đặt hệ thống về mặc định, preset và các âm báo còn nguyên. Nạp bằng app trên máy tính thì không mất gì. Về sau `_update.bin` dành cho app và cho cập nhật qua WiFi: thiết bị đã cập nhật qua WiFi có thể đang chạy firmware ở chỗ thứ hai, khi đó file tự nạp vào `0x10000` sẽ không được chạy. Dùng công cụ khác thì nạp `_install.bin`.

Trước đó partition của ESP32-S3 cũng đã thay đổi một lần. Máy đang chạy bản 2.0 làm đến hết ngày 2026-12-29 thì nạp `_install.bin` một lần, nếu không sẽ mất [các âm báo](./usage-guide.md#am-bat-tat) và không lưu lại được. Sau đó nạp lại các âm này. Preset còn nguyên.

Các bản có `pots` cần nối đủ cả ba chiết áp, xem [Nối dây](#num-xoay-va-chiet-ap): chân bỏ trống sẽ đọc giá trị lung tung. Các bản có `encoder` hoặc `pots` dùng cho núm xoay KY-040.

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
- **Đặt số cell trước**, rồi đến dung lượng và điện trở shunt: trong tab System, nhóm **Battery**. Thiết bị mới mặc định là 5 cell. Dưới 3.6 V mỗi cell trong một phút thì thiết bị tắt.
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

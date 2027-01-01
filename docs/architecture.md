# System Architecture

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## System Architecture (English)

### 1. Tasks and cores

```
            Core 0                                         Core 1
┌──────────────────────────────────┐        ┌──────────────────────────────────┐
│ DspWorker    first part of the   │◄──────►│ Audio    I2S read                │
│              graph, block n      │ blocks │          rest of the graph,      │
│                                  │        │          block n-1               │
│ Control      USB / WiFi commands,│        │          fades, I2S write        │
│              reports, mute       ├───────►│          applies the commands    │
│ Display      TFT, encoder, touch │ queue  │                                  │
│ Sync         clock detection     │        │                                  │
└──────────────────────────────────┘        └──────────────────────────────────┘
```

| Task | Core | Priority | Work |
|---|---|---|---|
| Audio | 1 | highest (`configMAX_PRIORITIES - 1`) | read a block, process, write it |
| DspWorker | 0 | highest, above the WiFi driver (23) | first stage of the split chain (ESP32-S3 only) |
| Control | 0 | 12 | commands, telemetry, mute, power button, encoder and potentiometers without a display |
| Display | 0 | 8 | TFT, encoder, touch panel and battery monitor, only in builds with `USING_DISPLAY` for the ESP32-S3 |
| Sync | 0 | 5 | watches the I2S clock, starts the restart at another rate |

On the ESP32-S3 the graph is cut in two stages. Core 0 runs the first one on the new block while core 1 runs the second one on the block before it. Each core then has a whole block period for its part, and the output is one block later. The place of the cut follows the measured load of the blocks. `set sys.dualcore off` in the CLI goes back to one core. The classic ESP32 always processes on core 1 alone.

### 2. Audio path

- Input and main output share one I2S port in full duplex, with 32-bit slots. The subwoofer DAC has the second port, on the same bit and word clock, with two channels (one on the classic ESP32, which has no memory to spare).
- By default the ESP32 is I2S slave and the source, for example a QCC5125, is the master. With `USE_MASTER_MODE` the ESP32 makes the clock, and the rate is fixed at `DSP_SAMPLE_RATE_DEFAULT`.
- A block is `DSP_FRAME_SIZE` frames (256). Samples are converted to 32-bit float after reading and limited to full scale when they are written.
- The driver holds 8 DMA buffers of one block each.
- The path from input to output adds the DMA buffers, the converters and one block for the second core. It has not been measured. The length of a block (2.67 ms at 96 kHz) is only the time there is to compute it.

`process()` of an effect never allocates memory, writes to flash, logs or waits.

### 3. Effect graph

What the app draws is a list of blocks and wires. The device checks it and compiles it into a list of steps for the audio task (`dsp_graph.*`).

- IN → MM Gain → Pre EQ is fixed at the start. Only a Mixer may stand between IN and MM Gain, so that a second input goes through the volume as well. Post Gain feeds OUT, Sub Gain feeds OUT SUB. Only a Limiter may stand between them.
- Where the subwoofer path leaves the main path it is delayed, to match the lookahead of the main path. It is stereo, or (L+R)/2 if there is a Mono block on it, as in the factory graph. On the classic ESP32 it is always mono.
- A block has a type (what it does) and an ID (its address in commands and presets). Built-in blocks have fixed IDs, added ones get an ID from 0x20 on. A name that the user gives it is stored with the graph and only shown by the app.
- Loops, open inputs and two wires on one input are refused, and the answer names the block.
- A Mixer adds up to four signals, each with its own gain and polarity (`mix_input.*`). Branches with less lookahead than the others are delayed in front of it, so that all of them arrive at the same time, except an input whose sync is off. The delays follow every change of a lookahead. A Crossover has an output for each band; each one that has a wire is a step of its own, and bands that are needed at the same time take a buffer each. The ESP32-S3 can hold a few branches at once (4 buffers, 3 without a sub output) and delay 8 inputs; the classic ESP32 has no PSRAM for this and refuses mixers.
- AUX IN is a second source, for the ADC at `I2S_NUM_1`. Its port is open only while the graph has this block, as its DMA buffers take 17 KB of internal RAM. All ports restart together then (`followSecondInput()` in `main.cpp`), so that the subwoofer stays in step with the mains.
- Which of the two inputs is heard (`sys.source`) is decided in front of the graph: `SystemControl::pickSource()` fades the block of the other one to silence. The graph and the presets do not change. The sounds of the device are added to the main output behind all effects (`addSounds()` in `main.cpp`), so neither source, volume nor graph changes them. In the same place in front of the graph, `gateBluetooth()` keeps the music of a device that has just connected silent until the sound for connecting is over; `BtLink::holdsMusic()` decides when.

Two more things sit around the graph and are in no preset. Both cost nothing while they are not in use.

- **Test signals** (`test_signal.*`) take the place of the music, either in front of the effects or behind them at one output. The sounds of the device still come on top.
- **Comparing two settings** (`compare.*`): the app sends A or B, the device measures the loudness in front of and behind the effects (K-weighting of ITU-R BS.1770, `k_meter.h`) and lowers the louder one of the two at the output. It ends by itself 10 seconds after the app was last heard.

When a new graph is applied, the control task compiles it and creates the new blocks. The output fades out, the audio task changes over between two blocks, and the output fades in. Blocks that were removed are deleted later on core 0. A graph that leads to the same steps does not interrupt the sound.

The graph from the factory:

| Path | Blocks in order |
|---|---|
| Main | MM Gain, Pre EQ, Pre Gain, Compander, Exciter, Dynamic Bass, Dynamic EQ, ISF 1, EQ 1, EQ 2, Left/Right EQ, DRC, Post Gain |
| Sub, after Pre Gain | Mono, Dynamic Bass, EQ, Dynamic EQ, ISF 2, DRC, Sub Gain |

In a build without `USING_SUB_OUT` there is no sub path, and ISF 2 sits after ISF 1.

### 4. Commands

USB and WebSocket carry the same frames, see [Protocol](./protocol.md). Commands arrive on core 0. Whatever changes an effect goes through a queue to the audio task, which applies at most 8 commands or 1.5 ms of work per block and reports the result back. So only the audio task changes effects that are running. The TFT menu uses the same queue.

`GET_ALL_STATE` answers with everything the app needs: parameters, graph, list of blocks and system settings. Over WebSocket everything the device sends goes through one queue of 64 KB in the PSRAM (16 KB on the classic ESP32) and leaves it in messages of up to 4 KB, the next one only after the last was confirmed. An app that confirms nothing for 8 seconds is disconnected. So a slow connection cannot use up the internal RAM.

### 5. Clock and sample rate

`AudioSync` counts the bit clock with the pulse counter (PCNT). It accepts a new rate after three equal windows of 500 ms. Then:

1. The audio task fades out, drains the DMA buffers and stops at a safe place. A preset that is being saved is finished first.
2. The mute output is set.
3. I2S and all effects start again at the new rate, and go on with the graph, the settings and the volume they had, saved or not. Only if there is no memory to keep them, or they are more than a preset can hold, the preset is loaded again.
4. The audio task continues and fades in. The mute output is released after `rate_mute_ms`. With `mute_source off` it is only used while the device starts and shuts down.

Two missing blocks in a row (30 ms without a clock) mute at once, because the source stops its clock before it changes the rate.

### 6. Storage

| What | Where |
|---|---|
| 5 presets: graph and all parameters | partition `nvs2`, one namespace per slot, with version and CRC-16 |
| sounds for switching on and off, for Bluetooth and for the source | partition `sounds`, 7 places of 1 MB, 16-bit PCM at 48 kHz |
| System settings of the CLI | `nvs`, only the values that were changed |
| Selected preset, WiFi, display settings, key of the password | `nvs` |
| Firmware | partitions `app0` and `app1`. An update over WiFi goes to the one that does not run |

Presets of older firmware are read and converted. In those from before the sub output had two channels, a sub path without a Mono block gets one, so that it sounds as before. Older firmware cannot read presets saved by this one. An empty or damaged slot gives the factory settings.

### 7. Memory

Built-in effects are static. Added blocks are created on the internal heap when a graph is applied, their delay lines in PSRAM if there is any. A block that would leave less than 24 KB of internal heap is refused, or less than 12 KB while WiFi runs.

WiFi, lwIP and the web server need 50 to 60 KB of internal RAM. They start last, on the control task, when the preset is loaded and all tasks run, and only if enough is free (`wifi_switch.h`). When the radio starts, its driver calibrates it in its own task on core 0, longer than the I2S buffers last. DspWorker therefore stands above it, the radio is started only once, and the driver does not store its settings in the flash. `malloc()` from 1 KB on takes PSRAM, so internal RAM goes to what asks for it: blocks, DMA buffers and stacks. The preset tables of the ISF blocks and the sample buffers that only mixers and AUX IN use are in PSRAM as well.

---

<a name="tiếng-việt"></a>

## Kiến Trúc Hệ Thống (Tiếng Việt)

### 1. Các task và hai nhân

Xem sơ đồ và bảng task ở [phần tiếng Anh](#1-tasks-and-cores).

- **Core 1** chạy task Audio với độ ưu tiên cao nhất: đọc một block, xử lý, ghi ra.
- **Core 0** chạy DspWorker (nửa đầu của chuỗi xử lý, chỉ trên ESP32-S3), Control (lệnh, báo cáo, mute, núm xoay và chiết áp khi không có màn hình), Display và Sync (theo dõi clock).

Trên ESP32-S3 sơ đồ được cắt thành hai phần. Core 0 tính phần đầu cho block mới, cùng lúc core 1 tính phần sau cho block trước đó. Mỗi nhân có trọn một chu kỳ block cho phần của mình, đổi lại ngõ ra trễ thêm một block. Chỗ cắt tự dời theo tải đo được. `set sys.dualcore off` trong CLI đưa về một nhân. ESP32 đời cũ luôn chỉ xử lý trên core 1.

### 2. Đường âm thanh

- Ngõ vào và ngõ ra chính dùng chung một cổng I2S full duplex, slot 32 bit. DAC sub dùng cổng thứ hai, chung bit clock và word clock, có hai kênh (ESP32 đời cũ chỉ một kênh vì thiếu bộ nhớ).
- Mặc định ESP32 là I2S slave, nguồn phát (ví dụ QCC5125) là master. Với `USE_MASTER_MODE` thì ESP32 tạo clock và tần số cố định ở `DSP_SAMPLE_RATE_DEFAULT`.
- Một block là `DSP_FRAME_SIZE` frame (256). Mẫu được đổi sang float 32 bit khi đọc và chặn ở mức tối đa khi ghi.
- Driver giữ 8 buffer DMA, mỗi buffer một block.
- Độ trễ từ ngõ vào đến ngõ ra gồm buffer DMA, bộ chuyển đổi và thêm một block cho nhân thứ hai; chưa được đo. Độ dài một block (2.67 ms ở 96 kHz) chỉ là thời gian được phép tính block đó.

`process()` của hiệu ứng không cấp phát bộ nhớ, không ghi flash, không ghi log và không chờ gì cả.

### 3. Sơ đồ hiệu ứng

Thứ app vẽ ra là một danh sách khối và dây. Thiết bị kiểm tra rồi biên dịch thành danh sách bước cho task Audio (`dsp_graph.*`).

- IN → MM Gain → Pre EQ cố định ở đầu. Giữa IN và MM Gain chỉ được đặt một Mixer, để ngõ vào thứ hai cũng đi qua âm lượng. Post Gain nối vào OUT, Sub Gain nối vào OUT SUB. Chỉ Limiter được đứng xen giữa.
- Tại chỗ rời đường chính, đường sub được làm trễ cho khớp lookahead của đường chính. Đường này là stereo, hoặc là (L+R)/2 nếu trên đó có khối Mono, như sơ đồ xuất xưởng. Trên ESP32 đời cũ nó luôn là mono.
- Mỗi khối có loại (làm gì) và ID (địa chỉ trong lệnh và preset). Khối có sẵn có ID cố định, khối thêm vào nhận ID từ 0x20. Tên do người dùng đặt được lưu cùng sơ đồ và chỉ để app hiển thị.
- Vòng lặp, ngõ vào hở và hai dây vào một ngõ đều bị từ chối, câu trả lời chỉ rõ khối nào.
- Mixer cộng tối đa bốn tín hiệu, mỗi ngõ có gain và cực tính riêng (`mix_input.*`). Nhánh nào có lookahead ngắn hơn thì được làm trễ trước khi vào Mixer, để mọi nhánh đến cùng lúc, trừ ngõ đã tắt sync; đổi lookahead thì độ trễ tự đổi theo. Crossover có một ngõ ra cho mỗi dải; ngõ ra nào có dây thì là một bước xử lý riêng, và các dải cần đến cùng lúc thì mỗi dải chiếm một buffer. ESP32-S3 giữ được vài nhánh cùng lúc (4 buffer, bản không có sub là 3) và làm trễ được 8 ngõ vào. ESP32 đời cũ không có PSRAM cho việc này nên từ chối Mixer.
- AUX IN là nguồn thứ hai, lấy từ ADC trên `I2S_NUM_1`. Cổng này chỉ mở khi sơ đồ có khối đó, vì buffer DMA tốn 17 KB RAM nội. Lúc mở và đóng, tất cả các cổng khởi động lại cùng nhau (`followSecondInput()` trong `main.cpp`) để sub không lệch với đường chính.
- Nghe ngõ vào nào (`sys.source`) được quyết định trước sơ đồ: `SystemControl::pickSource()` cho block của ngõ kia nhỏ dần về im lặng. Sơ đồ và preset không thay đổi. Âm báo của thiết bị được cộng vào ngõ ra main, sau mọi hiệu ứng (`addSounds()` trong `main.cpp`), nên nguồn, âm lượng và sơ đồ đều không làm thay đổi chúng. Cũng ở trước sơ đồ, `gateBluetooth()` giữ im nhạc của thiết bị vừa kết nối cho tới khi âm kết nối phát xong; `BtLink::holdsMusic()` quyết định lúc nào.

Còn hai thứ nữa nằm quanh sơ đồ và không thuộc preset nào. Khi không dùng thì cả hai không tốn CPU.

- **Tín hiệu test** (`test_signal.*`) thay chỗ cho nhạc, hoặc ở trước các hiệu ứng, hoặc ở sau chúng tại một ngõ ra. Âm báo của thiết bị vẫn được cộng thêm vào.
- **So sánh hai bộ thông số** (`compare.*`): app gửi A hoặc B, thiết bị đo độ to ở trước và sau các hiệu ứng (K-weighting theo ITU-R BS.1770, `k_meter.h`) rồi hạ bên to hơn xuống ở ngõ ra. Nó tự dừng 10 giây sau lần cuối nghe thấy app.

Khi áp dụng sơ đồ mới, task Control biên dịch và tạo các khối mới. Âm thanh nhỏ dần, task Audio chuyển sang sơ đồ mới giữa hai block, rồi âm thanh to lại. Khối bị bỏ được xoá sau đó trên core 0. Sơ đồ cho ra cùng các bước thì không làm gián đoạn âm thanh.

Thứ tự các khối lúc xuất xưởng nằm trong [bảng ở phần tiếng Anh](#3-effect-graph).

### 4. Lệnh điều khiển

USB và WebSocket mang cùng một loại frame, xem [Giao thức](./protocol.md#tiếng-việt). Lệnh đến core 0. Mọi thay đổi lên hiệu ứng đi qua một hàng đợi đến task Audio, mỗi block xử lý nhiều nhất 8 lệnh hoặc 1.5 ms, rồi báo kết quả lại. Nhờ vậy chỉ task Audio thay đổi hiệu ứng đang chạy. Menu TFT cũng dùng hàng đợi này.

`GET_ALL_STATE` trả về mọi thứ app cần: tham số, sơ đồ, danh sách khối và cài đặt hệ thống. Qua WebSocket, mọi thứ thiết bị gửi đi qua một hàng đợi 64 KB trong PSRAM (16 KB trên ESP32 thường) và ra khỏi đó theo từng gói tối đa 4 KB, gói sau chỉ gửi khi gói trước đã được xác nhận. App nào không xác nhận gì trong 8 giây sẽ bị ngắt kết nối. Nhờ vậy một kết nối chậm không thể dùng hết RAM nội.

### 5. Clock và tần số lấy mẫu

`AudioSync` đếm bit clock bằng bộ đếm xung (PCNT) và nhận tần số mới sau ba cửa sổ 500 ms giống nhau. Sau đó:

1. Task Audio nhỏ dần âm thanh, xả hết buffer DMA và dừng ở chỗ an toàn. Nếu đang lưu preset thì chờ lưu xong.
2. Bật chân mute.
3. I2S và mọi hiệu ứng khởi động lại ở tần số mới, rồi chạy tiếp với graph, thông số và âm lượng đang có, dù đã lưu hay chưa. Chỉ khi không đủ bộ nhớ để giữ, hoặc nhiều hơn mức một preset chứa được, thì preset mới được nạp lại.
4. Task Audio chạy tiếp và to dần. Chân mute mở sau `rate_mute_ms`. Với `mute_source off` chân mute chỉ được dùng lúc khởi động và lúc tắt máy.

Thiếu hai block liên tiếp (30 ms không có clock) thì mute ngay, vì nguồn phát dừng clock trước khi đổi tần số.

### 6. Lưu trữ

| Nội dung | Nơi lưu |
|---|---|
| 5 preset: sơ đồ và mọi tham số | partition `nvs2`, mỗi slot một namespace, có phiên bản và CRC-16 |
| âm bật, âm tắt, âm Bluetooth và âm đổi nguồn | partition `sounds`, 7 chỗ, mỗi chỗ 1 MB, PCM 16 bit 48 kHz |
| Cài đặt hệ thống của CLI | `nvs`, chỉ những giá trị đã đổi |
| Preset đang chọn, WiFi, cài đặt màn hình, khoá tạo từ mật khẩu | `nvs` |
| Firmware | partition `app0` và `app1`. Cập nhật qua WiFi ghi vào chỗ không chạy |

Preset của firmware cũ vẫn đọc được và được chuyển đổi. Với preset từ thời ngõ ra sub chỉ có một kênh, đường sub chưa có khối Mono sẽ được thêm một khối để nghe như trước. Firmware cũ không đọc được preset do bản này lưu. Slot trống hoặc hỏng thì dùng giá trị xuất xưởng.

### 7. Bộ nhớ

Hiệu ứng có sẵn là biến tĩnh. Khối thêm vào được tạo trên heap nội khi áp dụng sơ đồ, đường trễ của chúng nằm trong PSRAM nếu có. Khối nào khiến heap nội còn dưới 24 KB sẽ bị từ chối, khi WiFi đang chạy thì mức này là 12 KB.

WiFi, lwIP và web server cần 50 đến 60 KB RAM nội. Chúng khởi động sau cùng, trên task Control, khi preset đã nạp và mọi task đã chạy, và chỉ khi còn đủ chỗ (`wifi_switch.h`). Lúc bật sóng, driver hiệu chuẩn trong task của nó trên core 0, lâu hơn phần dự phòng của buffer I2S. Vì vậy DspWorker có độ ưu tiên cao hơn task đó, sóng chỉ được bật một lần, và driver không ghi thiết lập của nó vào flash. `malloc()` từ 1 KB trở lên lấy PSRAM, để RAM nội dành cho khối hiệu ứng, buffer DMA và stack. Bảng preset của các khối ISF và những buffer mẫu mà chỉ Mixer và AUX IN dùng cũng nằm trong PSRAM.

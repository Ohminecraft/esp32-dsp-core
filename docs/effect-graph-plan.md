# Plan: vẽ sơ đồ effect kiểu ADAU (SigmaStudio)

Trạng thái: **đã duyệt** với các đề xuất ở mục 9 (2026-12-26). Branch `feature/effect-graph`, tách từ `Dev` (`a91c573`).

- Giai đoạn 1: code xong, host test đạt, build đạt cả hai chip. Đã chạy 110 giây trên board (26/12/2026, sub tắt): lõi mới không tốn thêm CPU, mọi bộ đếm lỗi đứng yên. Sau đó người dùng chạy 90 giây với sub bật và đổi thứ tự khi đang phát, báo không có vấn đề (không có log).
- ESP32 thường gần hết RAM tĩnh, nên chương trình trên chip đó giới hạn 32 bước (S3: 48). Phần thêm của giai đoạn 2 nằm trên heap.
- Giai đoạn 2: code xong, host test đạt, build đạt cả hai chip. Người dùng đã chạy trên board (26/12/2026), báo log không có vấn đề (tôi không xem log). Mixer còn bị từ chối tới giai đoạn 4, vì trộn hai nhánh khác lookahead khi chưa bù trễ sẽ bị comb.
- Giai đoạn 3 đến 5: chưa làm.

## 1. Mục tiêu

Thay danh sách kéo lên/xuống hiện tại bằng một tab vẽ sơ đồ: kéo block ra canvas, nối dây giữa các chân, bấm Apply là DSP chạy đúng như hình vẽ. Tôi hiểu yêu cầu theo mục roadmap "ADAU-style drawing of the effect graph instead of fixed reorderable modules", tức là vẽ **đường đi tín hiệu**, không phải đổi cách vẽ đường cong EQ.

Vẽ được những thứ chuỗi hiện tại không làm được:

- Bỏ hẳn một block khỏi đường tín hiệu, đổi chỗ tự do.
- Lấy nguồn sub ở bất kỳ điểm nào (làm luôn mục roadmap "Sub source").
- Chạy song song rồi trộn lại, ví dụ Compander song song với tín hiệu gốc.
- Dùng module của sub cho main khi không cần sub (thêm 1 DRC, 1 Dynamic Bass, 1 Virtual Bass, 1 Dynamic EQ, 1 ISF, 1 EQ).

Không được làm hỏng: preset cũ, chất lượng âm thanh hiện tại, dual core, và quy tắc chỉ audio task được sửa DSP đang chạy.

## 2. Các hướng làm

| Hướng | Được gì | Mất gì |
|---|---|---|
| A. Chỉ đổi giao diện, bên dưới vẫn là chuỗi thẳng | Nhanh, gần như không đụng firmware | Không rẽ nhánh, không trộn. Chỉ là chain editor vẽ đẹp hơn |
| **B. Sơ đồ thật, dùng các module đang có (đề xuất)** | Nối dây tự do, có rẽ nhánh và trộn. Module ID giữ nguyên nên toàn bộ panel chỉnh, CLI, meter và preset tiếp tục dùng được | Mỗi module chỉ dùng một lần: tối đa số EQ, DRC... đang có trong firmware |
| C. Như SigmaStudio đầy đủ, thêm bao nhiêu block cũng được | Tự do nhất | Phải đổi cách đánh địa chỉ tham số, viết lại preset, store, CLI. CPU cũng không đủ cho nhiều block nặng |

Chọn B. Định dạng sơ đồ dùng số node riêng, tách khỏi module ID, nên sau này lên C không phải bỏ đi làm lại.

## 3. Giao diện

Tab mới **Schematic**, chỉ hiện khi firmware báo có tính năng này.

```
[Apply] [Undo] [Redo] [Auto layout] [Factory] [Fit]                    ● chưa Apply
┌───────────────┬──────────────────────────────────────────────────────────────┐
│ Chưa dùng     │                                                              │
│  Exciter      │ [IN]─[MM Gain]─[Pre EQ]─┬─[Pre Gain]─┬─[Compander]─┐          │
│  EQ 2         │   🔒     🔒       🔒     │            └────────────[Mixer]─… │
│  ISF 1        │                         │                                    │
│               │                         └─[Mono]─[Sub EQ]─[Sub DRC]─[Sub Gain]─[OUT SUB]
│ Tiện ích      │                                                 🔒       🔒   │
│  Mixer        │                                                              │
│  Mono         │                                                              │
└───────────────┴──────────────────────────────────────────────────────────────┘
```

- Kéo từ chân ra sang chân vào để nối. Trên điện thoại: chạm chân ra rồi chạm chân vào. Chọn dây hoặc block rồi Delete để xoá.
- Một chân ra nối được nhiều dây. Chân vào chỉ nhận một dây; muốn cộng tín hiệu thì dùng Mixer.
- Nháy đúp vào block mở panel chỉnh hiện có của module đó ở bên cạnh. App đã có sẵn kiểu chuyển accordion sang chỗ khác (ISF 2 sang tab Sub Out), nên không phải viết lại panel nào.
- Công tắc bật/tắt nằm ngay trên block. Block tắt thì tín hiệu đi thẳng qua.
- Sửa dây chỉ có hiệu lực khi bấm **Apply**, vì lúc đang nối dở thì mạch chưa hợp lệ. Chỉnh tham số vẫn có tác dụng ngay như cũ.
- Vẽ bằng SVG và pointer events, không thêm thư viện, để chạy được cả trong UI nhúng.
- Cảnh báo (không chặn): DRC không phải block cuối trước đầu ra; đường sub không đi qua Sub EQ, tức là loa sub có thể nhận full-range.
- Các tab Main, Left Right, Sub Out giữ nguyên. Chain editor cũ chỉ còn hiện với firmware không có sơ đồ.

## 4. Firmware

### 4.1 Mô hình

- **Node**: IN, OUT L/R, OUT SUB, các module hiện có, và hai block mới **Mixer** (2 đến 4 chân vào, mỗi chân có gain và đảo pha) và **Mono** ((L+R)/2).
- **Dây**: luôn là stereo float32.
- Giới hạn: 32 node, 40 dây, 4 buffer stereo sống cùng lúc. Có sub thì 21 module + 3 cổng = 24 node, còn 8 chỗ cho Mixer/Mono.
- **Khoá**: `IN → MM Param Gain → Pre EQ` ở đầu, `Post Gain` ngay trước OUT L/R, `Sub Gain` ngay trước OUT SUB. Lý do: volume và tone trên TFT phải tác động lên cả hai đầu ra, và Sub Gain đang là công tắc của sub. `Pre Gain` được mở khoá.
- **Đường sub phải đi qua Mono**: mọi đường từ main tới OUT SUB phải qua chung một block Mono, delay căn sub đặt ở đó. Block stereo đứng trước Mono vẫn được.
- Vị trí mặc định theo hình người dùng vẽ: IN, MM Gain, Pre EQ nằm một hàng, phần còn lại của main đi xuống từ Pre EQ tới OUT, sub ở cột bên cạnh.
- Sơ đồ mặc định giống hệt chuỗi v20: sub rẽ ra sau Pre EQ qua Mono, nên EQ/DRC của main vẫn không ảnh hưởng tới sub.

### 4.2 Từ hình vẽ sang code chạy

1. App gửi sơ đồ. Core 0 nhận, kiểm tra rồi dịch thành **danh sách bước** đã sắp theo thứ tự: chạy module trên buffer x, copy, trộn, mono, delay.
2. Kiểm tra sai thì từ chối kèm mã lỗi và node gây lỗi; sơ đồ đang chạy không đổi. Các lỗi bắt: vòng lặp, chân vào hở, trùng module, sai khoá, quá 4 buffer, CRC sai.
3. Danh sách mới nằm ở ô nhớ thứ hai. Audio task chỉ việc đổi con trỏ giữa hai frame: fade ra 512 frame (5 ms ở 96 kHz), đổi, reset các module mới thêm vào, chờ âm cũ ra khỏi các đường delay, fade lại 2048 frame. Sơ đồ dịch ra giống hệt cái đang chạy (chỉ dời vị trí) thì không ngắt tiếng.

Audio task không phải dịch, không cấp phát bộ nhớ. Lệnh `chain` cũ cũng đi qua đường này, nên xử lý luôn mục đang mở "Reordering a chain during playback has no fade".

### 4.3 Bù trễ

Lookahead làm nhánh này chậm hơn nhánh kia, trộn lại sẽ bị comb filter. Firmware tính latency từng nhánh bằng `latencySamples()` như `subAlignDelay()` đang làm, rồi chèn delay vào nhánh ngắn hơn trước Mixer và trước đường sub. Mỗi đường delay stereo tối đa 4800 frame, tốn 38 KB PSRAM, cho phép tối đa 4 đường.

### 4.4 Dual core

Hiện tại chia ở hai điểm cắt trên hai chuỗi thẳng. Với sơ đồ, mỗi bước được gán cho core 0 hoặc core 1 theo một luật: bước nào đã ở core 1 thì mọi bước phía sau nó cũng ở core 1. Vẫn cân lại mỗi 64 frame theo `loadCyc`, vẫn giữ trần tải của core 0 và vẫn chạy tuần tự một frame khi có module đổi core. Các buffer đi theo `DspFrame` như bây giờ.

### 4.5 ESP32 thường

Dùng chung code chạy, nhưng giới hạn 2 buffer: đổi thứ tự, bỏ block và chọn nguồn sub được, nhánh song song thì bị từ chối. Lý do là DRAM của chip này ít và không có PSRAM cho delay.

## 5. Protocol, preset, CLI

**Protocol** (thêm mới, không đổi lệnh cũ): `0x5B` gửi sơ đồ, `0x5C` hỏi, `0x5D` báo về (cả trong `GET_ALL_STATE`). Mỗi frame là `[số thứ tự][tổng số][tối đa 60 byte]`.

- Header 8 byte, node 4 byte `[id][loại][x][y]`, dây 5 byte `[nguồn][đích][chân + đảo pha][gain i16, dB*256]`.
- Sơ đồ mặc định 228 byte (4 frame), lớn nhất 336 byte (6 frame).
- Vị trí x, y lưu trên thiết bị nên mở bằng Electron hay trình duyệt đều thấy cùng một hình.

**Preset**: thêm key `graph` cho mỗi slot. `PresetData` và `SubPresetData` không đổi, nên **không slot nào bị reset**.

- Slot cũ chưa có `graph`: dựng sơ đồ từ `order`/`suborder`, nghe như cũ. Có cả hai mà khác nhau thì `order` thắng, vì slot đó được firmware cũ lưu sau cùng.
- `graph` hỏng hoặc sai: dùng sơ đồ mặc định.
- Vẫn ghi `order`/`suborder` khi sơ đồ còn là hai chuỗi thẳng, để hạ về v20 không mất thứ tự. Nếu có nhánh song song thì v20 sẽ chạy thứ tự mặc định.
- Dung lượng: một slot hiện khoảng 3,2 KB, thêm tối đa 0,3 KB; `nvs2` có 44 KB cho 5 slot.

**CLI**: `graph` (in sơ đồ), `graph connect <a> <b[.chân]>`, `graph cut <a> <b>`, `graph add|remove <block>`, `graph apply|revert|factory`, `set mix1.in2 gain=-6 invert=on`. `chain move/set` vẫn dùng được khi sơ đồ là chuỗi thẳng, còn lại báo lỗi rõ ràng.

**TFT**: chỉ hiện thứ tự các module đang nằm trong sơ đồ như bây giờ, không vẽ dây.

## 6. Chi phí (ước tính, chưa đo)

| | Hiện tại (đo từ bản build) | Thêm |
|---|---|---|
| RAM trong, S3 | 44,5 % của 320 KB (giai đoạn 1: 44,3 %) | khoảng 12 KB ở giai đoạn 4, khi tăng từ 2 lên 4 buffer. Giai đoạn 1 đến 3 chỉ cần 2 buffer |
| PSRAM | 19 KB cho delay của sub | 38 KB cho mỗi nhánh cần bù trễ |
| CPU, sơ đồ mặc định | khoảng 1410 cycles/sample cộng cả 2 core (log ca nhẹ, sub tắt) | dưới 1 % |
| CPU, mỗi Mixer hoặc copy | | khoảng 5 đến 15 cycles/sample trên ngân sách 2500 |
| Latency | | 0; nhánh song song theo nhánh chậm nhất |

Sơ đồ không làm module nhẹ đi. Bật nhiều block nặng vẫn quá tải như trước.

## 7. Rủi ro

- **Trộn tín hiệu gốc với tín hiệu đã qua IIR** vẫn có thể bị lõm tần số do lệch pha. Bù trễ không sửa được việc này.
- **Cộng hai nhánh giống nhau tăng 6 dB**, mà sau Post Gain chưa có limiter. Mixer mới tạo sẽ để mỗi chân -6 dB.
- **Đụng vào phần lõi vừa ổn định** (`runModules`, `planStages`, `rebalance`). Vì vậy giai đoạn 1 chỉ thay lõi và bắt buộc đầu ra giống từng bit.
- **Lỗi click ca nặng chưa có log**. Nếu làm sơ đồ trước khi có log đó thì khó biết lỗi cũ hay mới.

## 8. Các giai đoạn

Mỗi giai đoạn build cả `esp32s3` lẫn `esp32`, rồi dừng lại báo bạn. Chỉ sang bước sau khi bước trước ổn trên board.

| | Làm gì | Xong khi |
|---|---|---|
| 1. Lõi | `dsp_graph.*` (mô hình, kiểm tra, dịch) và phần chạy trong `dsp_pipeline.*`, `dsp_split.*`. Chưa có giao diện | Host test: đầu ra **giống từng bit** với v20 ở 44,1/48/96 kHz, sub bật/tắt, 1 và 2 core, thứ tự bất kỳ. Board: `[PERF]` tương đương log trước |
| 2. Lưu và truyền | Lệnh `0x5B-0x5D`, key `graph`, đổi sơ đồ có fade, `chain` cũ chạy trên lõi mới, lệnh `graph` trong CLI | Host test: sơ đồ sai bị từ chối, preset cũ/mới lưu và nạp đúng. Board: đổi sơ đồ khi đang phát không click |
| 3. Tab Schematic | Vẽ, nối, Apply, Undo, mở panel, bỏ block, đổi nguồn sub | Chạy đúng qua Electron Serial, WebSocket và UI nhúng; dùng được trên điện thoại |
| 4. Song song | Mixer, bù trễ, chia core cho nhánh song song | Host test: hai nhánh cùng nội dung nhưng khác lookahead trộn lại không bị comb. Board: đo CPU của Mixer và delay |
| 5. Hoàn thiện | Cảnh báo, TFT, `[PROF]` theo sơ đồ, cập nhật `CLAUDE.md` và docs | Firmware v21, app v17 |

File đụng tới: thêm `src/effects/dsp_graph.{h,cpp}`, `src/control/graph_cmd.h`, `dsp-control-app/js/graph-edit.js`, `test/host/`; sửa `dsp_pipeline.*`, `dsp_split.*`, `param_controller.*`, `preset_manager.cpp`, `log_stream.cpp`, `display.cpp`, `protocol.js`, `app.js`, `cli-core.js`, `chain-edit.js`, `index.html`, `style.css`. Không đụng `config.h`, `pin_config.h`, I2S hay clock.

**Để sau**: nhiều bản của cùng một effect (hướng C), block Crossover/Delay riêng, tách L và R thành hai dây, hiện % CPU trên từng block, xuất/nhập sơ đồ ra file.

## 9. Đã quyết (theo đề xuất)

1. **Hướng B** (mỗi module dùng một lần) có đủ cho bạn không, hay cần thêm nhiều bản của cùng một effect ngay từ đầu? Đề xuất: B.
2. **Khoá** MM Param Gain, Pre EQ, Post Gain, Sub Gain như mục 4.1. Đề xuất: đồng ý. Nếu mở khoá Pre EQ thì tone trên TFT có thể không còn tác động lên sub.
3. **Apply bằng nút** thay vì đổi ngay khi nối dây. Đề xuất: nút.
4. **Commit v20 trước khi code**. Branch này đang mang 31 file chưa commit; không commit trước thì phần sơ đồ sẽ lẫn vào v20 và khó quay lại. Đề xuất: commit v20 trên `Dev` rồi mới làm giai đoạn 1.

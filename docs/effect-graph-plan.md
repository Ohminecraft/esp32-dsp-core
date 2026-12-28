# Plan: vẽ sơ đồ effect kiểu ADAU (SigmaStudio)

Trạng thái: **đã duyệt**. Bản đầu duyệt ngày 26/12/2026; cùng ngày người dùng đổi hướng giai đoạn 3 (block tự cấp ID, một tab Schematic thay ba tab, xuất/nạp sơ đồ) và đã duyệt. Branch `feature/effect-graph`, tách từ `Dev` (`a91c573`).

| Giai đoạn | Tình trạng |
|---|---|
| 1. Lõi | Xong, đã chạy trên board: không tốn thêm CPU, mọi bộ đếm lỗi đứng yên |
| 2. Lưu và truyền | Xong, đã chạy trên board. Người dùng báo log không có vấn đề (tôi không xem log) |
| 3a. Block tự do trong firmware và CLI | Xong. Host test và build cả hai chip đạt. Người dùng báo đã chạy được trên board ngày 27/12 (tôi không xem log) |
| 3b. Tab Schematic | Xong. Test trên máy tính đạt với Electron (cổng COM giả và WebSocket), UI nhúng và cỡ màn hình điện thoại; build cả hai chip đạt. Người dùng báo đã chạy được trên board ngày 27/12 (tôi không xem log) |
| 3c. Xuất/nạp file | Xong, firmware không đổi. Host test, Electron, UI nhúng và cỡ màn hình điện thoại đều đạt; build cả hai chip đạt. Người dùng báo đã chạy được trên board ngày 27/12 (tôi không xem log) |
| 3d. Việc làm thêm trước giai đoạn 4 | Code và test trên máy tính xong, xem [mục 10](#viec-lam-them). Người dùng báo app đã ổn, và CPU trên board ngày 27/12 (tôi không xem log): Compander gần như cũ, SVF tốn hơn biquad khoảng 2-4 %, Bass Enhancer ngang hoặc thấp hơn Dynamic Bass một chút. Sau đó sửa Bass Enhancer không nâng khi mở rất nhỏ, và thêm thông số ẩn trong CLI (`<khối>.adv`); hai việc này chưa chạy trên board. Nguồn thứ hai đang chờ chốt |
| 4. Nhánh song song | Code và test trên máy tính xong ngày 27/12, xem [mục 4.5](#bu-tre). Chưa chạy trên board |
| 5. Hoàn thiện | Code và test trên máy tính xong ngày 28/12: cảnh báo (mục 3), TFT theo sơ đồ (mục 5), docs. Chưa chạy trên board |

## 1. Mục tiêu

Một tab vẽ sơ đồ thay cho danh sách kéo thứ tự và ba tab Main, Left Right, Sub Out: kéo block ra canvas, nối dây, bấm Apply là DSP chạy đúng như hình vẽ.

- Thêm bao nhiêu block cùng loại cũng được (EQ 3, DRC 2...), tới giới hạn CPU và RAM. Block mới tự nhận ID.
- Bỏ hẳn một block khỏi đường tín hiệu, đổi chỗ tự do.
- Lấy nguồn sub sau bất kỳ effect nào của main, hoặc cho main lấy tín hiệu từ một effect của sub.
- Xuất sơ đồ kèm mọi tham số ra file và nạp lại.
- Chạy song song rồi trộn lại (giai đoạn 4).

Không được làm hỏng: preset cũ, chất lượng âm thanh hiện tại, dual core, và quy tắc chỉ audio task được sửa DSP đang chạy.

## 2. Hướng làm

| Hướng | Kết quả |
|---|---|
| A. Chỉ đổi giao diện, bên dưới vẫn là chuỗi thẳng | Bỏ: không rẽ nhánh, không thêm block được |
| B. Sơ đồ thật, mỗi module có sẵn dùng một lần | Đã chọn cho giai đoạn 1 và 2 |
| **C. Sơ đồ thật, block thêm tự do, ID tự cấp** | **Đang làm từ giai đoạn 3a** |

Cách đi từ B sang C: các module có sẵn giữ nguyên ID cũ (`0x01` đến `0x15`), nên preset cũ, lệnh cũ và menu TFT vẫn dùng được. Block thêm vào là đối tượng mới trên heap, nhận ID từ `0x20` trở đi và dùng chung bộ lệnh với module cùng loại.

## 3. Giao diện (3b)

Tab **Schematic** thay Main, Left Right và Sub Out. Bỏ hẳn phần kéo thứ tự chuỗi. Tab BT Passthrough cũng bỏ: lệnh AT gõ trong CLI bằng `atcmd <lệnh AT>`, dòng trả về hiện là `AT: ...`.

```
[Apply] ● chưa Apply  [Undo] [Redo] [Xoá]  [Sắp lại] [Factory] [Xuất] [Nạp]  [- 100 % +]   Core 0 34 %  Core 1 41 %
┌──────────────┬───────────────────────────────────────────────────────────────────────┐
│ Thêm block   │ [IN]─[MM Gain]─[Pre EQ]─[Pre Gain]─┬──────────┐                       │
│  EQ          │   🔒     🔒       🔒               [Compander]  [Mono]                │
│  DRC         │                                    [Exciter]    [Sub Dynamic Bass]    │
│  Compander   │                                       ...       [Sub EQ]              │
│  ISF         │                                    [DRC]           ...                │
│  ...         │                                    [Post Gain]🔒 [Sub Gain]🔒         │
│              │                                    [OUT L/R]     [OUT SUB]            │
└──────────────┴───────────────────────────────────────────────────────────────────────┘
```

- Chân vào (xanh dương) ở trên và bên trái, chân ra (cam) ở dưới và bên phải; không có dây thì chân thừa chỉ hiện khi cần. Rê chuột vào chân thì hiện IN hoặc OUT. Kéo từ chân ra vào block kia để nối. Trên điện thoại: chạm chân ra rồi chạm block kia.
- Giữ một chân nửa giây thì nó đổi chỗ với chân đối diện: vào thành ra, ra thành vào. Đường tín hiệu không đổi, dây tự chọn chân gần. Chiều của block lưu theo sơ đồ và preset.
- Giữ chuột phải để di chuyển bản vẽ, lăn chuột để phóng to thu nhỏ. Kéo chuột trái từ chỗ trống để quét chọn nhiều block, rồi kéo một block trong nhóm là cả nhóm đi theo.
- Kéo thanh giữa bản vẽ và panel để đổi độ rộng panel, thanh dưới đồ thị để đổi chiều cao; nháy đúp là về cỡ gốc. Kích thước nhớ trong trình duyệt.
- Đồ thị EQ có ô chọn thang gain từ ±3 đến ±48 dB, mặc định ±24 như trước, dùng chung cho mọi EQ và nhớ trong trình duyệt. Band vẫn chỉnh được tối đa ±24 dB; band nằm ngoài thang được vẽ thành mũi tên ở mép.
- Thêm block: kéo từ danh sách vào hình, hoặc chạm tên rồi chạm chỗ đặt. Thả trúng một dây thì block chen vào dây đó. Kéo một block có sẵn lên dây khác cũng vậy: đó là cách đổi thứ tự, thay cho danh sách chuỗi cũ.
- Chọn dây hoặc block rồi Delete để xoá.
- Một chân ra nối được nhiều dây. Chân vào chỉ nhận một dây; muốn cộng tín hiệu thì dùng Mixer, nó nhận tối đa bốn dây.
- Dây đi vòng qua các block nằm giữa hai đầu, vì dây chạy khuất sau block thì không thấy và không bấm được. Dây của ngõ Mixer đang tắt vẽ nét chấm.
- Chọn block thì mở panel chỉnh của block đó (đồ thị EQ, DRC, ISF, đồng hồ mức như bây giờ). Công tắc bật/tắt nằm ngay trên block.
- Sửa dây và thêm/bớt block chỉ có hiệu lực khi bấm **Apply**. Chỉnh tham số có tác dụng ngay như cũ.
- **Factory** cũng chỉ sửa hình vẽ, Undo được, bấm Apply mới có hiệu lực.
- **Export** ghi hình vẽ kèm tham số của mọi block ra file. **Import** mở file thành bản nháp: block có nhãn `from file` và chưa chỉnh được, Undo trả lại hình cũ, bấm Apply mới có hiệu lực.
- % CPU hiện trên từng block và cho cả hai lõi. Số của lõi đổi màu khi quá 75 % và 90 %.
- Thiết bị từ chối thì báo lý do và tô đỏ đúng block gây lỗi. Mất kết nối rồi có lại thì bản nháp vẫn còn, nếu sơ đồ trên thiết bị không đổi.
- Cảnh báo (không chặn): DRC không phải block cuối trước đầu ra; đường sub không đi qua EQ có low-pass hoặc Crossover nào, tức là loa sub có thể nhận full-range; main lấy tín hiệu sau Mono nên thành mono; Mixer cộng tín hiệu đã qua filter với tín hiệu chưa qua; gain cuối trên 0 dB đứng sau Limiter; một lõi có tải trên 90 % (hết cảnh báo khi xuống 85 %).
- Dây vẽ bằng SVG, block là phần tử HTML nằm trên, kéo thả bằng pointer events. Không thêm thư viện, để chạy được cả trong UI nhúng.

## 4. Firmware

### 4.1 Block

- **Loại** là số cố định trong firmware, ghi vào preset nên không bao giờ đánh lại: Volume, EQ, Compander, Exciter, Dynamic Bass, Dynamic EQ, ISF, Left/Right EQ, DRC, Bass Enhancer, DC Blocker, Limiter, Delay, Crossover, Loudness. Số 6 là Virtual Bass, đã bỏ. Ngoài ra có cổng IN, OUT, OUT SUB, block Mono và Mixer.
- **ID** là địa chỉ của một block trong lệnh, CLI và preset. `0x01-0x14` là block có sẵn (`0x0F` và `0x15` là Virtual Bass, đã bỏ, không dùng lại), `0x16-0x1F` để dành, `0x20-0x7F` là block thêm vào, từ `0x80` là cổng, Mono và Mixer.
- Thêm một EQ khi EQ 2 đang không dùng thì lấy lại EQ 2 trước, hết mới tạo block mới. Tên block mới là loại cộng số (`eq3`, `drc2`); số đó lưu trong sơ đồ nên xoá block khác không làm đổi tên.
- Block mới có tham số mặc định và ở trạng thái tắt, trừ block Volume.

### 4.2 Sơ đồ mặc định và phần khoá

- Mặc định: `IN → MM Param Gain → Pre EQ → Pre Gain`, rồi chia hai: main (Compander đến Post Gain) và sub (Mono đến Sub Gain).
- **Khoá**: `IN → MM Param Gain → Pre EQ` ở đầu, `Post Gain` ngay trước OUT, `Sub Gain` ngay trước OUT SUB. Từ ngày 28/12/2026 Limiter, và chỉ Limiter, được đứng xen giữa gain cuối và ngõ ra. Lý do: volume và tone trên TFT phải tác động lên cả hai đầu ra, và Sub Gain là công tắc của sub.
- Delay căn sub đặt ở chỗ đường sub rời đường main. Sub rời main ở nhiều chỗ (qua Mixer) thì delay đặt ở chỗ mọi nhánh của sub đều đi qua.
- Trên đường sub có block Mono thì sub là mono (sơ đồ mặc định), không có thì sub là stereo (từ 3d). ESP32 thường luôn mono.
- Main lấy tín hiệu từ một effect của sub được, nhưng phần đó là mono.

### 4.3 Từ hình vẽ sang code chạy

1. Core 0 nhận sơ đồ, kiểm tra, tạo các block còn thiếu, rồi dịch thành **danh sách bước** đã sắp thứ tự.
2. Sai thì từ chối kèm mã lỗi và block gây lỗi; sơ đồ đang chạy không đổi.
3. Audio task nhận danh sách mới, fade ra, đổi, chờ âm cũ ra khỏi các đường delay, fade lại. Dịch ra giống hệt cái đang chạy thì không ngắt tiếng.
4. Block bị bỏ được giải phóng ở Core 0, sau khi không còn frame nào dùng tới. Audio task không cấp phát và không giải phóng bộ nhớ.

### 4.4 Dual core

Mỗi bước được gán cho core 0 hoặc core 1; cân lại mỗi 64 frame theo tải đo được. Block thêm vào được chia tải như block có sẵn.

<a name="bu-tre"></a>

### 4.5 Mixer và bù trễ (giai đoạn 4)

- Mỗi ngõ vào của Mixer có gain (-60 đến +24 dB), đảo pha và bật/tắt, là thuộc tính của dây trong sơ đồ. Chỉnh khi đang phát bằng lệnh `01`, gain trượt trong một block nên không click; sơ đồ dịch ra như cũ nên không ngắt tiếng.
- Latency từng nhánh được tính lại ở mỗi block, nhánh ngắn hơn được làm trễ ngay trước Mixer. Đổi lookahead khi đang phát thì delay đổi theo.
- Đường delay chỉ dài bằng số block có lookahead mà nhánh kia có thể có: khoảng 7,7 KB PSRAM cho mỗi block, cộng 2 KB. Tối đa 8 đường. Bản kế hoạch đầu tính 4 đường cố định, mỗi đường 38 KB.
- Tối đa 4 buffer trên S3 (bản không có sub là 3), trước là 2; tốn thêm khoảng 13 KB RAM trong. Quá thì từ chối với mã 11.
- Tải của từng ngõ vào được đo, tính khi chia việc cho hai core, và có dòng riêng trong `prof on` (`Mixer 1 input 2`).
- ESP32 thường không có PSRAM nên vẫn từ chối Mixer.

### 4.6 ESP32 thường

Dùng chung code, giới hạn nhỏ hơn (22 module trong sơ đồ, 2 buffer). Không có PSRAM nên thêm được rất ít block; hết RAM thì từ chối.

## 5. Protocol, preset, CLI, file

**Protocol** (không đổi lệnh cũ):

- Byte MODULE của mọi lệnh tham số là ID của block, nên lệnh cũ dùng được ngay cho block mới.
- `0x5B-0x5D` gửi, hỏi, báo sơ đồ. Từ 3a dùng định dạng số 2: node 5 byte `[id][loại][x][y][số trong tên]`, dây 5 byte như cũ. Số trong tên tối đa 63; hai bit còn lại của byte đó cho app biết block quay chiều nào. Firmware vẫn đọc định dạng số 1.
- `0x5E` hỏi, `0x5F` báo danh sách block: ID, loại, đang bật hay không, tải CPU.
- `0x60` hỏi, `0x61` báo tải của từng lõi (từ 3b).
- Toạ độ lưu trên thiết bị, 1 đơn vị là một ô lưới 20 px.

**Preset**: một slot là một khối duy nhất gồm sơ đồ và tham số của từng block, có CRC, ghi vào key mới.

- Slot cũ được đổi sang dạng mới khi nạp, nghe như cũ: sub vẫn rẽ ra sau Pre EQ. Chỉ sơ đồ mặc định mới rẽ sau Pre Gain. Dữ liệu cũ nằm yên trong NVS tới khi lưu lại slot đó.
- Slot do bản mới lưu thì v20 không đọc được.
- Mỗi loại chỉ thêm field ở cuối, nên thêm tham số sau này không làm mất preset.

**CLI**: block thêm vào có nhóm lệnh riêng (`get eq3`, `set eq3.b1.gain 3`, `enable drc2`). `graph add eq before drc`, `graph move eq3 before comp` (giữ nguyên cài đặt), `graph remove eq3`, `graph apply`. Gõ `graph` thì xem được cả % CPU từng block. Lệnh `chain` đã bỏ cùng giao diện kéo thứ tự ở 3b; firmware vẫn nhận `0x53-0x55` cho app cũ.

**File (3c)**: JSON gồm sơ đồ và tham số từng block, cùng nội dung với một slot preset. Block và tham số mang tên và đơn vị của CLI, không có ID, nên đọc và sửa tay được. Firmware không có lệnh mới:

- Khi Apply, app đọc trạng thái của thiết bị, gửi sơ đồ nếu khác, gửi những tham số khác, rồi đọc lại và so tiếp cho tới khi trùng. Frame bị mất thì vòng sau gửi lại.
- Hai ngõ ra mute trong lúc gửi, vì nửa bộ tham số có thể rất to, hoặc sub chưa có low-pass.
- Giá trị ngoài phạm vi bị giới hạn lại, app liệt kê những gì đã đổi. File hỏng, file của bản app mới hơn, file có sub cho thiết bị không có sub (và ngược lại) thì bị từ chối.
- Tham số không có trong file thì giữ như trên thiết bị; band không có trong file là band chưa dùng.

**TFT**: chỉ sửa các block có sẵn, không sửa block thêm vào. Danh sách effect chỉ có những block đang nằm trong sơ đồ, theo thứ tự chạy: đường main trước, phần chỉ sub dùng ở cuối. Đang mở trang của một block mà block đó bị bỏ khỏi sơ đồ thì trang đóng lại. Mọi chỉnh sửa đi qua hàng đợi của audio task như lệnh từ app.

## 6. Chi phí

Mỗi block thêm vào, trên S3 (kích thước lấy từ bản build; CPU đo trên board ở các bản v16 đến v20, 96 kHz, ngân sách 2500 cycles/sample mỗi lõi):

| Loại | RAM trong | PSRAM | CPU, cycles/sample |
|---|---|---|---|
| Volume | 60 byte | | chưa đo riêng |
| EQ | 596 byte | | tuỳ số band |
| Compander | 468 byte | 7,7 KB | chưa đo riêng |
| Exciter | 1,2 KB | | chưa đo riêng |
| Bass Enhancer | 384 byte | | chưa đo |
| Dynamic Bass | 1,6 KB | 7,7 KB | 305 |
| Dynamic EQ | 1,3 KB | 7,7 KB | tuỳ số band |
| ISF | 6,4 KB | 7,7 KB | 260, lúc chuyển preset tới 560 |
| Left/Right EQ | 1,2 KB | | tuỳ số band |
| DRC | 0,7 KB | 31 KB | tuỳ số dải |

Board của người dùng còn khoảng 100 KB RAM trong và 8 MB PSRAM, nên giới hạn thật là CPU.

## 7. Rủi ro

- **Giải phóng block khi đang phát**: nhả sớm một frame là audio task đọc vùng nhớ đã mất. Host test phải chạy luồng audio thật và kiểm tra lỗi bộ nhớ.
- **Đổi định dạng preset**: đọc sai slot cũ là mất cài đặt của người dùng. Host test phải lấy slot do code v20 thật ghi ra, nạp bằng code mới rồi so cả tham số lẫn âm thanh.
- **Quá tải CPU**: app cảnh báo, nhưng firmware không chặn. Bật nhiều block nặng vẫn vỡ tiếng như trước.
- **Trộn tín hiệu gốc với tín hiệu đã qua IIR** có thể bị lõm tần số do lệch pha. Bù trễ không sửa được việc này, app chỉ cảnh báo.
- **Cộng hai nhánh giống nhau tăng 6 dB**, nên đặt Limiter sau Post Gain. Mỗi ngõ của Mixer để sẵn -6 dB.

## 8. Các giai đoạn

Mỗi bước build cả `esp32s3` lẫn `esp32`, rồi dừng lại chờ chạy thử trên board.

| | Làm gì | Xong khi |
|---|---|---|
| 3a. Firmware và CLI | Loại và ID block, thêm/bỏ block khi đang phát, preset dạng mới, lệnh theo ID, CLI cho block mới | Host test: chuỗi cũ vẫn giống từng bit với v20; slot của v20 nạp đúng; thêm/bỏ block không lỗi bộ nhớ; lưu và nạp đủ mọi block. Board: `graph add eq` rồi `graph apply` khi đang phát không click |
| 3b. Tab Schematic | Vẽ, nối, Apply, Undo, panel cho mọi block, % CPU. Bỏ ba tab cũ, bỏ kéo thứ tự và lệnh `chain` | Chạy đúng qua Electron Serial, WebSocket và UI nhúng; dùng được trên điện thoại |
| 3c. Xuất/nạp file | Một file chứa sơ đồ và mọi tham số | Xuất, xoá, nạp lại cho ra cùng trạng thái |
| 4. Song song | Mixer, bù trễ, chia core cho nhánh song song | Host test: hai nhánh cùng nội dung nhưng khác lookahead trộn lại không bị comb. Board: đo CPU của Mixer và delay |
| 5. Hoàn thiện | Cảnh báo, TFT, docs | Người dùng chốt |

Không đụng `config.h`, `pin_config.h`, I2S hay clock. Ngoại lệ: ngõ ra sub hai kênh ở 3d.

**Để sau**: tách L và R thành hai dây.

## 9. Đã quyết

1. Block thêm tự do, ID tự cấp; block có sẵn giữ ID cũ.
2. Khoá MM Param Gain, Pre EQ, Post Gain, Sub Gain như mục 4.2. Pre Gain không khoá.
3. Đổi sơ đồ bằng nút Apply, không đổi ngay khi nối dây.
4. Sơ đồ mặc định chia main và sub sau Pre Gain. Preset cũ giữ điểm chia cũ.
5. Bỏ kéo thứ tự chuỗi; ba tab Main, Left Right, Sub Out gộp vào Schematic.
6. TFT chỉ sửa block có sẵn.
7. Slot do bản mới lưu không cần đọc được bằng v20.

<a name="viec-lam-them"></a>

## 10. Việc làm thêm trước giai đoạn 4 (3d)

Người dùng yêu cầu ngày 27/12/2026.

| Việc | Đã làm |
|---|---|
| Đặt tên cho block | Tên là một phần của sơ đồ: có Undo, lưu trong preset và file, sửa ở ô Name, bằng F2 hoặc `graph name`. Lệnh và CLI vẫn dùng tên ngắn. Tối đa 32 byte |
| Compander theo đường cong | Tối đa 5 điểm (level, gain, knee), hai ratio ở hai đầu, detector Peak hoặc RMS (trung bình biên độ của cả hai kênh), attack và release riêng cho gain, make-up gain. Gain đi thẳng giữa hai lần tính. Preset cũ nghe giống từng bit |
| Bass Enhancer | Loại block mới, code tự viết: tách bass ở crossover, nâng theo mức (tiếng nhỏ nâng nhiều), chuyển dần từ nốt gốc sang hài bậc 2, cắt phần loa không phát được. Người dùng đưa source tham khảo ngày 27/12/2026, cách làm việc được chỉnh lại theo đó, không chép code của nó |
| Bỏ Virtual Bass | Người dùng quyết định ngày 27/12/2026 vì tiếng lạ và tốn CPU. Preset, sơ đồ và file cũ có block này vẫn đọc được: block bị lấy ra, chỗ trống được nối lại. Số loại, ID và bit bật/tắt của nó không dùng lại |
| Chọn Biquad hoặc SVF | Cho mọi block có filter, đổi khi đang phát không nghe thấy. Mặc định Biquad, giống trước |
| Ngõ ra sub 2 kênh | Bỏ block Mono thì sub là stereo. Sơ đồ và file cũ không có Mono thì khi đọc sẽ được thêm một block, để nghe như cũ. Tốn thêm 8 KB RAM trong cho DMA, 1 KB buffer và 19 KB PSRAM |

Phải đo trên board: CPU của SVF, Compander mới và Bass Enhancer (`prof on`), và ngõ ra sub khi có mạch.

**Nguồn thứ hai (IN 2, ví dụ AUX qua PCM1808): chưa làm, người dùng đang nghiêng về B.**

- PCM1808 cần clock hệ thống 256, 384 hoặc 512 fs kể cả khi là slave, nên ESP32 phải là master của đường này. Thạch anh của ESP32 và của QCC5125 lệch nhau, nên clock của ESP32 phải bám theo QCC5125, nếu không thì phải resample.
- Cần Mixer, đã có từ giai đoạn 4.

| Hướng | Nghĩa là | Đổi lại |
|---|---|---|
| A | ESP32 làm master của tất cả | QCC5125 phải chạy được ở chế độ slave |
| **B** | DAC và PCM1808 dùng clock của ESP32, clock này bám theo QCC5125 | Dời dây BCK/LRCK của DAC sang ESP32. AUX phát được cả khi không có Bluetooth |
| C | Dây như hiện nay, chỉ PCM1808 dùng clock của ESP32 | QCC5125 ngừng clock thì AUX cũng im |
| D | Resample thật sự | Tốn CPU nhất |

B và C cần 4 chân, đề xuất GPIO 14, 16, 17, 18. Cách chọn giữa B và C: ngắt Bluetooth rồi xem log có dòng `Pipeline stopped: clock absent` không. Có thì phải là B, không có thì C là đủ.

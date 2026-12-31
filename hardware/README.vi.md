# Phần cứng: mạch amp ESP32-S3 + BTM395

[English](README.md)

Mạch loa 2.1 có Bluetooth trên một PCB, 100 x 90 mm, 4 lớp, linh kiện chỉ ở mặt trên. KiCad 10.

> **Mạch này chưa từng được làm ra hay đo đạc.** Sơ đồ và PCB mới chỉ qua được phần kiểm tra của KiCad và được đối chiếu với datasheet. Hãy đặt vài mạch trước và cấp nguồn từng bước như hướng dẫn bên dưới.

| Phiên bản | DAC cho trái và phải | Thư mục |
|---|---|---|
| `pcm5102a` | PCM5102A | `esp32s3-btm395-mini-pcm5102a` |
| `es9018k2m` | ES9018K2M, đưa tín hiệu cân bằng thẳng vào amp, clock riêng 49.152 MHz | `esp32s3-btm395-mini-es9018k2m` |

Kênh sub dùng PCM5102A ở cả hai bản. ES9018K2M chạy bằng giá trị mặc định sau reset; firmware chưa có driver cho nó.

## Trên mạch có gì

| Khối | Linh kiện |
|---|---|
| Pin | Li-ion 2S hoặc 3S, cầu chì 15 A, chống cắm ngược cực, INA226 với shunt 5 mOhm |
| Sạc | IP2326 có cổng USB-C riêng, khoảng 1.2 A |
| Nguồn | HT7178 tăng áp lên 19.3 V cho amp, buck 5 V, sau nó là các ổn áp AP2112K-3.3: một con chỉ cho ESP32 (`3V3_ESP`), một con cho màn hình, encoder, ADC và mạch đo pin (`3V3`), DAC và module có ổn áp riêng |
| Mạch chốt nguồn | nút ở J101, GPIO 38 và 39 như trong firmware |
| Điều khiển | ESP32-S3-WROOM-1-N16R8 có USB-C |
| Bluetooth | SJR-BTM395 (QCC3095) có USB-C, ăng-ten qua đầu IPEX |
| Ngõ vào | PCM1808 cho AUX, lấy clock từ module (MCLK) |
| Amp | 2 x TPA3118D2: một con BTL cho trái và phải, một con PBTL cho sub |

Chân ESP32 giống hệt `include/pin_config.h`.

## Đầu cắm

| | Tín hiệu, bắt đầu từ chân 1 |
|---|---|
| J1 | pin +, điểm giữa (chỉ dùng cho 2S), pin - |
| J2, J3, J7 | USB-C: sạc, ESP32, module Bluetooth |
| J4 encoder | 3V3, GND, A, B, SW |
| J5 màn hình hoặc biến trở | 3V3, GND, IO10 (CS), IO9 (DC), IO46 (RESET), IO11 (SDI), IO12 (SCK), IO3 (LED), SDA, SCL |
| J6 cảm ứng | T_CLK (IO12), T_CS (IO17), T_DIN (IO11), T_DO (IO14): cho màn hình có XPT2046, đúng thứ tự chân của nó. T_IRQ để hở |
| J8 | IPEX, ăng-ten Bluetooth |
| J9 | nút play |
| J11 AUX | L, GND, R; đầy thang ở khoảng 1.6 Vrms |
| J12, J13, J14 | loa trái, phải, sub: -, + |
| J101 | nút nguồn |
| J102 | nhiệt điện trở 100k của pin |

Không bao giờ nối dây loa vào GND: mọi ngõ ra đều là kiểu cầu.

## Jumper

| | |
|---|---|
| JP101 | hở = 2S (8.4 V), hàn nối = 3S (12.6 V). **Chọn xong rồi mới cắm pin** |
| JP501 | nút play nối PIO2 xuống GND hay lên 3V3. Mặc định để hở, vì chưa biết module cần mức nào |

Điểm đo: TP501 PIO36, TP502 PIO37, TP503 SYS_CTRL, TP504 reset của module.

## Cài đặt firmware

Trong CLI: `set sys.batt_shunt 5`, `set sys.batt_cells 2` (hoặc 3). Khi build: `USING_AUX_IN`, `USING_SUB_OUT`, `USING_AT_COMMAND_FOR_BT`, `USING_BATTERY_MON`, `MUTE_PIN` 8 (mức thấp = mute).

Mặc định của firmware là 5 cell: phải đặt đúng số cell trong phút đầu chạy pin, nếu không bộ theo dõi pin sẽ tắt máy.

## Mute và nhiễu

- Amp được mute bằng chính nguồn của nó: R704 kéo chân MUTE của hai con amp lên PVCC, và GPIO 8 (`MUTE` mức cao) phải giữ chân này ở mức thấp thì nhạc mới phát. Nhờ vậy amp im lặng trong lúc ESP32 khởi động, và vẫn im khi 3.3 V đã mất mà PVCC còn đang xả.
- R709 và C730 làm chậm sườn điện áp ở chân này xuống khoảng 2 V/ms; TPA3118D2 cho phép 10 V/ms.
- PCM1808 lấy 5 V qua mạch lọc 22 ohm và 22 uF: R615 và C621 (`pcm5102a`), R613 và C624 (`es9018k2m`).

Tất cả mới là tính toán, chưa đo.

## Tụ lớn

| | Đang lắp | Chỗ hàn vừa với |
|---|---|---|
| C310, ngõ vào boost | 2200 uF 25 V | thân 12.5 mm, chân 5 mm |
| C318, ngõ ra boost | 470 uF 35 V | thân 10 mm, chân 5 mm |
| C712, nguồn của amp trái và phải | 220 uF 35 V | thân 10 đến 16 mm, chân 5 hoặc 7.5 mm, tối đa 2200 uF |
| C716, C814, nguồn của hai amp | 220 uF 35 V | thân 8 mm, chân 3.5 mm |

- C712 có ba lỗ: cực + là pad vuông, hai lỗ còn lại đều là GND.
- **Lúc đầu chỉ lắp 220 uF ở C712.** Datasheet của HT7178 khuyên tối đa 1000 uF ở ngõ ra, mà mạch đã có sẵn 1130 uF. Chỉ lắp 2200 uF khi phép thử tải bậc (bước 3 bên dưới) cho kết quả tốt, và khi đó đổi luôn C302 từ 47 nF thành 470 nF: boost sẽ khởi động chậm hơn khoảng mười lần. Nếu không đổi, lúc nạp tụ nó rút khoảng 10 A từ pin (ước tính).
- C310 thì lắp lớn ngay được, vì nó nằm trước mạch boost.
- Nên dùng loại trở kháng thấp, 105 °C, ví dụ Nichicon HE.

## Tản nhiệt

- TPA3118D2 xả nhiệt xuống PCB. Mặt dưới có hai khung 20 x 20 mm không có chân linh kiện, là chỗ gắn tản nhiệt. **Phải dùng miếng dán tản nhiệt cách điện**; trụ đỡ PCB phải cao hơn tản nhiệt.
- TPA3116D2 hàn vừa chân, nhưng tản nhiệt nằm trên lưng chip, giữa hai tụ cao.
- Mạch boost và amp sẽ nóng khi mở lớn lâu. Nóng tới đâu thì phải đo.

## Cấp nguồn lần đầu

1. Chưa cắm pin và loa: cấp 5 V vào J3. Đo V3IN, 3V3 (TP102), 3V3A và 3V3_ESP (đo tại C401, đường này không có điểm đo riêng) rồi nạp firmware.
2. Nguồn phòng lab giới hạn 0.5 A vào J1, 7.4 V. Giữ nút nguồn; đo 5 V (TP101), rồi PVCC (TP104): 19.3 V, không bao giờ được quá 20 V.
3. Thử tải bậc ở PVCC, 0.5 A lên 2 A, xem bằng oscilloscope: mạch bù của boost mới chỉ là tính toán.
4. Dùng trở tải 8 ohm thay loa, mở nhỏ, xem có nhiễu hay điện áp DC không. Bật tắt vài lần, xem ngõ ra có bị bụp không.
5. Sau đó mới cắm loa, rồi tới pin có mạch bảo vệ riêng.

## Những điều chưa chắc

- PIO36 hay PIO37 là chân nhận: đang lắp theo PIO36 = RX. Nếu lệnh AT không có trả lời, chuyển hai trở 1k sang hai chỗ trống bên cạnh (R510, R511).
- Mức tích cực của nút play (JP501), và SYS_CTRL có cần xung khởi động đang được cấp hay không.
- MCLK của module có đúng 256, 384 hay 512 fs ở mọi sample rate không. Nếu không, PCM1808 không có tín hiệu.
- Chip sạc chỉ có một điểm giữa nên chỉ cân bằng pin 2S. Pin 3S phải tự cân bằng. Không chạy được 4S.
- Boost giới hạn 12 A ở ngõ vào: ước tính 55 W khi pin 2S gần cạn, 98 W với 3S, tính chung cả ba kênh.
- Chân MODE của mạch boost đang để hở, nên khi tải nhẹ nó bỏ bớt xung. Cách này đỡ hao pin, nhưng gợn áp có thể rơi xuống dải tần nghe được. Nối MODE xuống GND thì tần số giữ cố định. Phần này chưa quyết định.
- Ăng-ten của ESP32 nhô ra khỏi mép PCB khoảng 6 mm. Giữ kim loại và dây cáp tránh xa nó.

## File cho nhà sản xuất

`gerber/<phiên bản>/` file Gerber và khoan, `<phiên bản>-bom.csv` linh kiện, `<phiên bản>-position.csv` vị trí theo KiCad, `<phiên bản>-cpl.csv` vị trí cho bên lắp ráp (chỉ gồm linh kiện có gắn, cùng gốc tọa độ với file Gerber), `<phiên bản>.pdf` sơ đồ, `<phiên bản>-assembly.pdf` vị trí từng linh kiện. Đặt mạch: 4 lớp, 1.6 mm, đồng ngoài 1 oz (2 oz tốt hơn cho phần công suất), lỗ nhỏ nhất 0.3 mm, dây nhỏ nhất 0.15 mm. Ở những chỗ quá chật, 50 đến 60 linh kiện nhỏ không có tên in trên mạch: tra chúng trong bản vẽ lắp ráp. Góc xoay trong file CPL là góc của KiCad. Có bên lắp ráp tính góc khác với một số loại vỏ: kiểm tra chân 1 của từng IC, diode, transistor và LED trong bản xem trước của họ. Tụ không ghi gì thêm: X7R, từ 25 V. BTM395 phải được sấy trước khi hàn, xem datasheet của nó.

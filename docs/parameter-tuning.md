# Parameters

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Parameters (English)

Every parameter with its name in the settings panel, its name in the CLI, its range and its factory value. How to change them: [Usage Guide](./usage-guide.md).

- The names in brackets are those of the built-in blocks. Added blocks are called `eq3`, `comp2`, `isf3`, `gain1` and so on, blocks of the sub path `sub.eq`, `sub.drc` and so on.
- Every effect also has its switch: `enable comp`, `disable comp`.
- From the factory all effects are off, and so is the sub output. Only the gains, Pre EQ and the low pass of the sub EQ are on.
- The sliders of the panel stop earlier in a few places: gain boost of Dynamic Bass at 20 dB, Q of the DRC at 4, release times start at 10 ms.
- **Lookahead** delays the sound by the time that is set, so that an effect can react before a peak arrives. The sub path is delayed by the same time.

### Gain

Pre Gain (`pre_gain`), Post Gain (`post_gain`), Sub Gain (`sub`), added gain blocks (`gain1`).

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Gain | `gain` | -96 to 24 dB | 0 |
| Mute | `mute` | on / off | off |
| Mono (not Sub Gain) | `mono` | on / off | off |
| Phase invert (Sub Gain and added blocks) | `invert` | on / off | off |

- Pre Gain comes before the effects. Lower it when an EQ raises the level much.
- Post Gain is the last block. There is no limiter after it: what is louder than full scale is cut off.
- Mono sends (L+R)/2 to both sides.
- The switch of Sub Gain turns the sub output on and off. Phase invert helps when sub and speakers cancel each other around the crossover: use the setting with more bass.
- MM Gain is the volume of the display and has no settings here.

### EQ

`eq1`, `eq2`. Left/Right EQ: `lreq.left`, `lreq.right`. 10 bands each, `eq1.b1` to `eq1.b10`.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Pregain | `pregain` | ±24 dB | 0 |
| type | `type` | `pk` peaking, `ls` low shelf, `hs` high shelf, `lp` low pass, `hp` high pass, `bp` band pass, `notch`, `lp1`, `hp1` first order | `pk` |
| Hz | `freq` | 20 to 20000 Hz | 1000 |
| dB | `gain` | ±24 dB | 0 |
| Q | `q` | 0.1 to 20 | 0.707 |

- A high Q is narrow, a low Q is wide.
- Lower the Pregain by about as much as the highest point of the curve, so that the EQ does not push the signal over full scale.
- The panel offers `lp1` and `hp1` only for a band that already has them. Set them in the CLI.
- Two low passes with Q 0.541 and 1.307 give a 4th-order Butterworth. That is the factory setting of the sub EQ (`sub.eq`), at 80 Hz.
- Pre EQ (`pre_eq`) is the tone control: low shelf 80 Hz, peaking 1 kHz, high shelf 8 kHz, all 0 dB. The display or the CLI sets its gains.

### Dynamic EQ

`dyneq`. Two EQs with 10 bands: **EQ Low** for quiet music (`dyneq.low`), **EQ High** for loud music (`dyneq.high`). Between them the sound stays unchanged.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Low threshold | `low_thr` | -60 to 0 dB | -40 |
| Normal threshold | `normal_thr` | -60 to 0 dB | -20 |
| High threshold | `high_thr` | -60 to 0 dB | -6 |
| Attack | `attack` | 1 to 2000 ms | 10 |
| Release | `release` | 1 to 2000 ms | 100 |
| Lookahead | `lookahead` | 0 to 10 ms | 0 |

Below the low threshold EQ Low works fully, at the normal threshold neither does, above the high threshold EQ High works fully. In between they are blended.

### ISF

`isf1`, `isf2`. Up to 10 EQ curves, one for each range of loudness. The block measures the level and moves slowly from curve to curve.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| number of presets, + and − | `presets` | 1 to 10 | ISF 1: 5, others: 1 |
| RMS window | `rms` | 10 to 30000 ms | 300 |
| Slew time | `slew` | 10 to 30000 ms per step | 500 |
| Lookahead | `lookahead` | 0 to 10 ms | 0 |
| Override | `override` | auto, -96 to 0 dB | auto |
| Threshold of a preset | `p1.threshold` | -96 to 0 dB | |
| Pregain of a preset | `p1.pregain` | ±24 dB | 0 |

- The preset with the highest threshold that the level reaches is used. Its bands are `isf1.p1.b1` and so on, as in an EQ.
- **Override** sets a level by hand, to listen to one preset. It is not stored.
- Factory values of ISF 1: the quieter the music, the more bass and presence.

| Preset | Threshold | Low shelf 80 Hz | Peak 200 Hz | Peak 3 kHz |
|---|---|---|---|---|
| P1 | -96 dB | +6 dB | -1 dB | +2 dB |
| P2 | -50 dB | +4.5 dB | -1 dB | +1.5 dB |
| P3 | -35 dB | +3 dB | -1 dB | +1 dB |
| P4 | -25 dB | +1.5 dB | -1 dB | 0 dB |
| P5 | -15 dB | 0 dB | -1 dB | -1 dB |

### Compander

`comp`. Changes the dynamics above and below one threshold.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Threshold | `threshold` | -60 to 0 dB | -20 |
| Ratio below | `ratio_below` | 0.1 to 10 : 1 | 1 |
| Ratio above | `ratio_above` | 1 to 10 : 1 | 4 |
| Attack | `attack` | 1 to 2000 ms | 10 |
| Release | `release` | 1 to 2000 ms | 200 |
| Lookahead | `lookahead` | 0 to 10 ms | 0 |
| only in the CLI | `pregain` | 0.01 to 7.99, linear factor | 1 |

- Ratio above makes loud parts quieter. 1 = unchanged.
- Ratio below: more than 1 makes quiet parts louder, up to 36 dB and noise included, less than 1 makes them quieter. 1 = unchanged.

### DRC

`drc`. Compressor with one, two or three bands. Put it at the end of the path, where it can protect the speakers from what the effects before it add. A high ratio with a short attack comes closest to a limiter.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Mode | `mode` | `full`, `2band`, `3band` | `full` |
| Crossover | `xover` | `bw1` Butterworth order 1, `lr2` / `lr4` Linkwitz-Riley order 2 / 4, `q` Q-controlled order 2 | `bw1` |
| Frequency, Low to mid | `fc1` | 20 to 20000 Hz | 120 |
| Mid to high | `fc2` | 20 to 20000 Hz | 6000 |
| Q (only `q`) | `q_lp`, `q_hp` | 0.1 to 10 | 0.707 |

Each band, `drc.full`, `drc.low`, `drc.mid`, `drc.high`:

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Pregain | `pregain` | -72 to 18 dB | 0 |
| Threshold | `threshold` | -90 to 0 dB | -15 |
| Ratio | `ratio` | 1 to 100 : 1 | 4 |
| Attack | `attack` | 1 to 2000 ms | 5 |
| Release | `release` | 1 to 2000 ms | 160 |
| Lookahead | `lookahead` | 0 to 10 ms | 0 |

- With several bands the longest lookahead applies to all of them.
- `q` leaves a dip at the crossover frequency. `lr4` separates the bands best.

### Exciter

`exciter`. Adds harmonics above the cutoff.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Cutoff | `cutoff` | 300 to 10000 Hz | 3000 |
| Dry | `dry` | 0 to 100 % | 100 |
| Wet | `wet` | 0 to 100 % | 30 |

Wet is the amount of added treble. Dry below 100 % takes away the range between 250 Hz and the cutoff. Below 250 Hz nothing changes.

### Dynamic Bass

`dynbass`. Raises the bass, more when the bass is quiet, and takes the boost away when it is loud.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Cutoff | `cutoff` | 30 to 300 Hz | 60 |
| Gain boost | `boost` | 0 to 24 dB | 6 |
| Boost enhanced | `enhanced` | on / off | off |
| Boost threshold | `boost_thr` | -60 to 0 dB | -24 |
| Neutral threshold | `neutral_thr` | -60 to 0 dB | -16 |
| Clip threshold | `clip_thr` | -60 to 0 dB | -8 |
| Clip attack | `clip_attack` | 1 to 2000 ms | 5 |
| Clip release | `clip_release` | 1 to 2000 ms | 200 |
| Lookahead | `lookahead` | 0 to 10 ms | 0 |

- The thresholds are levels of the bass. Below the boost threshold there is extra bass, at the neutral threshold the gain boost alone, above the clip threshold the lowest bass is held back.
- Boost enhanced adds a wide peak at the cutoff.
- Clip attack is how fast the boost goes, clip release how fast it comes back.

### Virtual Bass

`vbass`. Adds harmonics of the lowest notes. The ear hears the low note even if the speaker cannot play it.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Crossover | `xover` | 40 to 250 Hz | 90 |
| Intensity | `intensity` | 0 to 100 % | 60 |
| Harmonic gain | `gain` | ±12 dB | 0 |
| Even mix | `even_mix` | 0 to 100 % | 50 |
| Fundamental cut | `fund_cut` | 0 = off, 20 to 200 Hz | 0 |

- Crossover: about the lowest frequency the speaker plays well.
- Even mix: 0 % gives odd harmonics only, 100 % even ones only.
- Fundamental cut is a high pass for the original bass. It spares small speakers what they cannot play.
- On the way to the sub, put it after the low pass. An EQ that comes later removes the harmonics again.

---

<a name="tiếng-việt"></a>

## Tham Số (Tiếng Việt)

Các bảng ở phần tiếng Anh cho biết tên trên bảng chỉnh, tên trong CLI, phạm vi và giá trị xuất xưởng của từng tham số. Phần này giải thích chúng làm gì. Cách chỉnh: [Hướng dẫn sử dụng](./usage-guide.md#tiếng-việt).

- Khối thêm vào có tên `eq3`, `comp2`, `isf3`, `gain1`..., khối của đường sub là `sub.eq`, `sub.drc`...
- Khi xuất xưởng, mọi hiệu ứng và cả ngõ ra sub đều tắt. Chỉ có các gain, Pre EQ và low pass của EQ sub là bật.
- **Lookahead** làm trễ tiếng đúng bằng thời gian đã đặt, để hiệu ứng kịp phản ứng trước khi đỉnh tín hiệu đến. Đường sub được làm trễ theo.

### [Gain](#gain)

- Pre Gain nằm trước các hiệu ứng, giảm nó khi EQ nâng nhiều.
- Post Gain là khối cuối. Sau nó không có limiter, phần vượt mức tối đa sẽ bị cắt.
- Mono đưa (L+R)/2 ra cả hai kênh.
- Công tắc của Sub Gain bật và tắt ngõ ra sub. Phase invert dùng khi sub và loa chính triệt nhau quanh điểm cắt: chọn vị trí nào nghe nhiều bass hơn.
- MM Gain là âm lượng trên màn hình, không có gì để chỉnh ở đây.

### [EQ](#eq)

- 10 band, Left/Right EQ có 10 band cho mỗi kênh. Q cao thì hẹp, Q thấp thì rộng.
- Nên giảm Pregain một lượng xấp xỉ điểm cao nhất của đường cong để EQ không gây quá mức.
- Bảng chỉnh chỉ hiện `lp1` và `hp1` khi band đã có loại đó, muốn dùng thì đặt bằng CLI.
- Hai low pass với Q 0.541 và 1.307 tạo thành Butterworth bậc 4. Đó là giá trị xuất xưởng của EQ sub (`sub.eq`), ở 80 Hz.
- Pre EQ là bass, mid, treble của màn hình: low shelf 80 Hz, peaking 1 kHz, high shelf 8 kHz. Gain đặt trên màn hình hoặc bằng CLI.

### [Dynamic EQ](#dynamic-eq)

Hai EQ: **EQ Low** cho nhạc nhỏ, **EQ High** cho nhạc lớn. Dưới Low threshold thì EQ Low tác dụng hoàn toàn, tại Normal threshold thì không EQ nào tác dụng, trên High threshold thì EQ High tác dụng hoàn toàn. Ở giữa thì trộn dần.

### [ISF](#isf)

- Tối đa 10 đường EQ, mỗi đường cho một khoảng độ lớn. Khối đo mức tín hiệu (RMS window) rồi chuyển từ từ sang đường phù hợp (Slew time là thời gian cho mỗi bước).
- Preset được chọn là preset có threshold cao nhất mà tín hiệu đạt tới.
- **Override** đặt mức bằng tay để nghe thử một preset, không được lưu.
- Giá trị xuất xưởng của ISF 1: nhạc càng nhỏ thì bass và presence càng nhiều.

### [Compander](#compander)

- Ratio above làm phần lớn tiếng nhỏ lại. 1 = giữ nguyên.
- Ratio below lớn hơn 1 làm phần nhỏ tiếng to lên (tối đa 36 dB, kể cả tiếng ồn), nhỏ hơn 1 làm phần đó nhỏ đi. 1 = giữ nguyên.

### [DRC](#drc)

- Compressor một, hai hoặc ba band. Nên đặt ở cuối đường tín hiệu để bảo vệ loa trước những gì các hiệu ứng phía trước nâng lên. Ratio cao và attack ngắn là gần với limiter nhất.
- Khi có nhiều band, lookahead dài nhất dùng cho tất cả các band.
- Bộ chia tần `q` để lại một chỗ lõm ở tần số cắt. `lr4` tách các band tốt nhất.

### [Exciter](#exciter)

Thêm hài âm phía trên Cutoff. Wet là lượng treble thêm vào. Dry dưới 100 % giảm vùng từ 250 Hz đến Cutoff. Dưới 250 Hz không thay đổi.

### [Dynamic Bass](#dynamic-bass)

- Nâng bass, nâng nhiều hơn khi bass nhỏ và rút lại khi bass lớn. Các threshold tính theo mức của phần bass.
- Dưới Boost threshold có thêm bass, tại Neutral threshold chỉ còn Gain boost, trên Clip threshold phần bass thấp nhất bị ghìm lại.
- Boost enhanced thêm một đỉnh rộng tại Cutoff.
- Clip attack: rút lại nhanh hay chậm. Clip release: nâng trở lại nhanh hay chậm.

### [Virtual Bass](#virtual-bass)

- Thêm hài âm của các nốt thấp nhất, tai nghe ra nốt thấp dù loa không phát được nốt đó.
- Crossover: khoảng tần số thấp nhất mà loa còn phát tốt.
- Even mix: 0 % chỉ có hài lẻ, 100 % chỉ có hài chẵn.
- Fundamental cut là high pass cho phần bass gốc, giúp loa nhỏ khỏi phải phát những gì nó không phát được.
- Trên đường sub, đặt khối này sau low pass. EQ nằm phía sau nó sẽ lọc mất hài âm.

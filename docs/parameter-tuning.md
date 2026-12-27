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
- **Filter** (`eq1.filter`, `drc.filter` and so on: every block with filters) chooses how they are calculated, `biquad` or `svf`. Both give the same curve. `svf` has far less rounding noise at low frequencies and needs more CPU: try it for low bands with a high Q, and look at the load of the block. Factory: `biquad`.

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
- Mono sends (L+R)/2 to both sides. The Mono block of the drawing does the same and has nothing to set.
- The switch of Sub Gain turns the sub output on and off. Phase invert helps when sub and speakers cancel each other around the crossover: use the setting with more bass.
- MM Gain is the volume of the display and has no settings here.

### Mixer

Adds up to four signals (`mix1`, ...). Every connected input has:

| Parameter | CLI, input 2 | Range | New input |
|---|---|---|---|
| On | `mix1.in2.enabled` | on / off | on |
| Gain | `mix1.in2.gain` | -60 to 24 dB | -6 |
| Phase invert | `mix1.in2.invert` | on / off | off |

- Two equal signals add up to 6 dB more. With -6 dB each, the sum is as loud as one of them.
- Branches with different lookahead are kept in time by the device.
- Filters shift the phase. If one input went through an EQ, a DRC with several bands, or a bass effect and the other did not, parts of the range can cancel out, most around the frequency of the filter. The app warns about it. A Compander, an Exciter or a DRC with one band does not shift it.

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

`comp`. Compressor, limiter and expander in one: a curve says how loud each input level comes out. It has up to five points. Between two points it is a straight line, below the lowest and above the highest one the two ratios go on.

Each point, `comp.k1` to `comp.k5`:

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Level | `level` | -90 to 0 dB | -20 (point 1) |
| Gain | `gain` | -60 to 24 dB | 0 |
| Knee | `width` | 0 to 24 dB | 0 |
| Add point, × | `enabled` | on / off, point 1 is always on | off |

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Ratio below | `ratio_below` | 0.1 to 10 : 1 | 1 |
| Ratio above | `ratio_above` | 1 to 100 : 1 | 4 |
| Detector | `detector` | `peak`, `rms` | `peak` |
| Attack (peak) | `attack` | 0.01 to 5000 ms | 10 |
| Release (peak) | `release` | 0.01 to 5000 ms | 200 |
| Average time (RMS) | `average` | 0.01 to 5000 ms | 100 |
| Gain attack | `gain_attack` | 0 to 5000 ms | 0 |
| Gain release | `gain_release` | 0 to 5000 ms | 0 |
| Make-up gain | `makeup` | ±24 dB | 0 |
| Lookahead | `lookahead` | 0 to 10 ms | 0 |
| only in the CLI | `pregain` | 0.01 to 7.99, linear factor | 1 |

- Gain is what a signal at this level gets, so a point with 0 dB lies on the line where nothing changes. Knee rounds the corner over that many dB. `threshold` is another name for the level of point 1.
- Ratio above makes loud parts quieter. 1 = unchanged, from about 20 on it is a limiter.
- Ratio below: less than 1 makes quiet parts quieter (expander, noise gate), more than 1 makes them louder, noise included. 1 = unchanged.
- The peak detector follows every wave, which suits limiting. RMS goes by the average magnitude of both channels and sounds calmer. It reads a sine 3.9 dB below its peak, and music with short peaks further below them, so its points have to lie lower.
- Gain attack and gain release slow the gain itself down, after the detector. 0 = off.
- The gain with the make-up gain stays between -96 and +36 dB.
- Examples: a limiter at -6 dB is one point at -6 dB, ratio above 100, attack 0.1 ms, lookahead 1 ms. To hold back noise as well, add a point at -60 dB with 0 dB gain and set ratio below to 0.5.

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

### Bass Enhancer

`bassenh1`, only as an added block. More and denser bass from small speakers: it raises the bass around the two corners, the quieter it is the more, puts the 2nd harmonic in the place of the lowest notes and holds back what the speaker cannot play.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Effect strength | `strength` | 0 to 100 % | 50 |
| Low-pass corner | `lowpass` | 40 to 400 Hz | 100 |
| High-pass corner | `highpass` | 20 to 200 Hz | 100 |
| Harmonic content | `harmonics` | 0 to 100 % | 100 |
| Crossover | `xover` | 40 to 500 Hz | 200 |
| Mixing balance | `balance` | 0 to 100 % | 50 |

- Crossover: about the lowest frequency the speaker plays well. It splits the sound into bass and the rest, 18 dB per octave.
- High-pass corner: the lowest frequency the speaker can still move. Below it the bass falls steeply, whatever the other settings are.
- Low-pass corner: where the raised part ends at the top. The original bass is let through from there on.
- Effect strength: up to which level the bass gets the full boost, about 16 dB with the factory corners. At 50 % that is bass up to -47 dBFS, and every 10 % more add 13 dB. Above that level it gets 1 dB less for every 2 dB. From about 87 % on the boost is always complete.
- Harmonic content: 0 % raises the note itself, 100 % only its 2nd harmonic, one octave higher. The ear completes the low note, and the speaker is spared. In between, both.
- Mixing balance: 50 % leaves both parts as they are. Towards 100 % the bass gets up to twice as loud and the rest disappears, towards 0 % it is the other way round.
- With strength 0 % there is less bass than without the block, since the corners still apply. To compare, switch the block off.
- Bass that is on average below -70 dBFS is not raised. What is raised never goes above full scale.
- The meters show the peak level of the bass and how much is being added between the corners.
- Dynamic Bass, in contrast, raises everything below a corner and adds no harmonics.

---

<a name="tiếng-việt"></a>

## Tham Số (Tiếng Việt)

Các bảng ở phần tiếng Anh cho biết tên trên bảng chỉnh, tên trong CLI, phạm vi và giá trị xuất xưởng của từng tham số. Phần này giải thích chúng làm gì. Cách chỉnh: [Hướng dẫn sử dụng](./usage-guide.md#tiếng-việt).

- Khối thêm vào có tên `eq3`, `comp2`, `isf3`, `gain1`..., khối của đường sub là `sub.eq`, `sub.drc`...
- Khi xuất xưởng, mọi hiệu ứng và cả ngõ ra sub đều tắt. Chỉ có các gain, Pre EQ và low pass của EQ sub là bật.
- **Lookahead** làm trễ tiếng đúng bằng thời gian đã đặt, để hiệu ứng kịp phản ứng trước khi đỉnh tín hiệu đến. Đường sub được làm trễ theo.
- **Filter** (`eq1.filter`, `drc.filter`..., khối nào có filter cũng có) chọn cách tính filter: `biquad` hoặc `svf`. Hai cách cho cùng một đường cong. `svf` có nhiễu làm tròn ở tần số thấp ít hơn nhiều nhưng tốn CPU hơn: nên thử với band thấp có Q cao, và xem tải của khối. Xuất xưởng: `biquad`.

### [Gain](#gain)

- Pre Gain nằm trước các hiệu ứng, giảm nó khi EQ nâng nhiều.
- Post Gain là khối cuối. Sau nó không có limiter, phần vượt mức tối đa sẽ bị cắt.
- Mono đưa (L+R)/2 ra cả hai kênh. Khối Mono trong hình vẽ cũng làm đúng việc đó và không có gì để chỉnh.
- Công tắc của Sub Gain bật và tắt ngõ ra sub. Phase invert dùng khi sub và loa chính triệt nhau quanh điểm cắt: chọn vị trí nào nghe nhiều bass hơn.
- MM Gain là âm lượng trên màn hình, không có gì để chỉnh ở đây.

### [Mixer](#mixer)

- Cộng tối đa bốn tín hiệu, mỗi ngõ vào có bật/tắt, gain và đảo pha riêng.
- Cộng hai tín hiệu giống nhau thì to thêm 6 dB. Ngõ mới để sẵn -6 dB nên tổng vẫn to bằng một tín hiệu.
- Các nhánh khác lookahead được thiết bị tự giữ cho khớp thời gian.
- Filter làm lệch pha. Một ngõ đã qua EQ, DRC nhiều dải hoặc hiệu ứng bass mà ngõ kia chưa qua thì có thể triệt tiêu một phần dải tần, rõ nhất quanh tần số của filter; app sẽ cảnh báo. Compander, Exciter và DRC một dải không làm lệch pha.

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

Compressor, limiter và expander trong một khối: một đường cong cho biết mỗi mức ngõ vào ra to bao nhiêu. Đường cong có tối đa năm điểm, giữa hai điểm là đoạn thẳng, dưới điểm thấp nhất và trên điểm cao nhất thì đi theo hai ratio.

- Gain của một điểm là lượng tín hiệu ở mức đó được tăng hay giảm, nên điểm có gain 0 dB nằm trên đường "không đổi". Knee bo tròn góc trong khoảng bấy nhiêu dB. `threshold` là tên khác của level điểm 1.
- Ratio above làm phần lớn tiếng nhỏ lại. 1 = giữ nguyên, từ khoảng 20 trở lên là limiter.
- Ratio below nhỏ hơn 1 làm phần nhỏ tiếng nhỏ hơn nữa (expander, noise gate), lớn hơn 1 làm phần đó to lên, kể cả tiếng ồn. 1 = giữ nguyên.
- Detector Peak bám theo từng dao động, hợp để limit. RMS theo biên độ trung bình của cả hai kênh (Average time), nghe êm hơn. Với sóng sin nó đọc thấp hơn đỉnh 3,9 dB, với nhạc có đỉnh ngắn thì thấp hơn nữa, nên các điểm phải đặt thấp hơn.
- Gain attack và Gain release làm chậm chính lượng gain, sau detector. 0 = tắt.
- Gain cộng Make-up gain nằm trong khoảng -96 đến +36 dB.
- Ví dụ limiter ở -6 dB: một điểm ở -6 dB, Ratio above 100, Attack 0.1 ms, Lookahead 1 ms. Muốn ghìm cả tiếng ồn: thêm một điểm ở -60 dB với gain 0 dB, đặt Ratio below 0.5.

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

### [Bass Enhancer](#bass-enhancer)

Chỉ có dạng khối thêm vào (`bassenh1`). Cho loa nhỏ nhiều bass và bass dày hơn: nâng bass quanh hai tần số góc, tiếng càng nhỏ nâng càng nhiều, dùng hài bậc 2 thay cho các nốt thấp nhất, và ghìm phần loa không phát được.

- Crossover: khoảng tần số thấp nhất mà loa còn phát tốt, chia tiếng thành phần bass và phần còn lại, dốc 18 dB/octave.
- High-pass corner: tần số thấp nhất mà loa còn đáp ứng được. Dưới mức này bass giảm rất nhanh, dù các thông số khác là gì.
- Low-pass corner: đầu trên của phần được nâng. Bass gốc được cho qua từ tần số này trở lên.
- Effect strength: bass to đến mức nào thì vẫn được nâng đủ, khoảng 16 dB với hai góc xuất xưởng. Ở 50 % là bass đến -47 dBFS, cứ thêm 10 % thì mức này cao thêm 13 dB. To hơn mức đó thì cứ 2 dB lại nâng ít đi 1 dB. Từ khoảng 87 % trở lên lúc nào cũng nâng đủ.
- Harmonic content: 0 % nâng chính nốt bass, 100 % chỉ còn hài bậc 2, cao hơn một octave. Tai tự nhận ra nốt thấp, còn loa đỡ phải phát nó. Ở giữa là có cả hai.
- Mixing balance: 50 % giữ nguyên cả hai phần. Về phía 100 % thì bass to dần đến gấp đôi và phần còn lại mất dần, về phía 0 % thì ngược lại.
- Ở strength 0 % thì bass ít hơn lúc không có khối, vì hai tần số góc vẫn có tác dụng. Muốn so sánh thì tắt khối.
- Bass có mức trung bình dưới -70 dBFS thì không được nâng. Phần được nâng không bao giờ vượt full scale.
- Đồng hồ cho biết đỉnh của phần bass và lúc này đang được thêm bao nhiêu ở giữa hai góc.
- Dynamic Bass thì khác: nâng mọi thứ dưới một tần số và không thêm hài âm.

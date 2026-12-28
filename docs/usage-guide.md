# Usage Guide

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Usage Guide (English)

The control app runs as a desktop app (USB or WiFi) or in a browser that opens the address of the device (WiFi). Both show the same pages. How to install it: [Getting Started](./getting-started.md).

### 1. Connect

**Connect via Serial (USB)** tries all ports until a device answers. **Manual Selection** lets you pick the port yourself.

**Connect via WiFi (mDNS)** looks for `esp32-dsp.local`. If that name is not found, enter the IP address or let the app search the network with **Auto Scan Subnets**.

The bar at the top shows the load of the DSP, the memory in use, the sample rate and the connection. At the bottom are the presets and a status line that says what was applied, saved or refused.

### 2. Schematic tab

![The Schematic tab](./images/schematic.png)

The drawing is what the device runs: every block is one effect, the wires are the way of the signal. The picture comes from the firmware code running on a PC, so its load figures are not those of a board.

**Change a setting.** Click a block. Its panel opens at the side, and every change is heard at once. The switch on a block turns the effect on and off. Pre EQ, Pre Gain and Post Gain are always on. The switch of Sub Gain turns the whole sub output on and off.

**Change the drawing.** Blocks and wires are a draft until you press **Apply**. The sound then fades out, switches and fades in again. If the device does not accept a drawing, it goes on with the old one, and the app marks the block that is the reason.

| To | Do |
|---|---|
| add a block | drag it from **Add block** into the drawing. Dropped on a wire, it goes into the signal path. On a phone: tap it, then tap the wire or an empty place |
| connect | drag from an output (orange) to an input (blue), or click one and then the other block |
| swap input and output of a block, choose the side of the output of a mixer | hold one of its pins for half a second |
| remove a block or a wire | click it, then **Delete** or the Delete key |
| give a block a name of your own | double-click it, or press F2, and type into **Name** at the top of its panel. Up to 32 letters, fewer with accents |
| move several blocks | draw a box around them with the left button, then drag one of them |
| move the view, zoom | hold the right button and drag, turn the mouse wheel |
| see everything again | click the percentage between − and + |
| go back | **Undo**, **Redo** or Ctrl+Z, Ctrl+Y |
| tidy up | **Arrange** |
| start again | **Factory** draws the factory path. Blocks that stay in the drawing keep their settings |
| save the drawing as a file, open one | **Export**, **Import**, see [Files](#files) |

New blocks start switched off, so that you can set them up first. Only the gain block starts switched on.

**The way to the sub** can leave the main path after any block. Put an EQ with a low pass or a Crossover into it, otherwise the sub gets the full range. The app warns if there is none.

The sub output has two channels. The factory drawing has a **Mono** block on the way there, so both carry (L+R)/2. Remove it, and the sub output is stereo: left on one channel of the second DAC, right on the other. The classic ESP32 has only one channel there and mixes to mono by itself.

**Mixer** adds signals, so that a part of the music can take another way, for example a strongly compressed branch next to the original. Put the Mixer into a wire, then draw further wires to it, up to four. Its panel has a switch, gain and phase for each input. A new input starts at -6 dB. What you set there is heard at once if the input is on the device already, otherwise after **Apply**. The classic ESP32 cannot run mixers.

**Names** belong to the drawing: they are part of the draft, of presets and of files. In the CLI a block keeps its short name, `eq3`.

The numbers beside the zoom buttons are the load of the two cores. The load of a single block is shown on the block.

**Warnings** appear above the drawing. They stop nothing, **Apply** works all the same.

| Warning about | What it means |
|---|---|
| a DRC or Limiter that is not the last effect | effects after it can raise the level again |
| Post Gain or Sub Gain behind a Limiter | a gain above 0 dB raises what was limited. Put the Limiter behind it |
| no low-pass on the way to the sub | the sub gets the full range |
| a main output that is mono | its signal comes from a Mono block |
| a Mixer | it adds a signal with filters to one without, and parts of the range can cancel out |
| a core with almost no time left | its load is above 90 %, the sound can drop out |

### 3. EQ graph

![Panel of an EQ](./images/eq-panel.png)

| To | Do |
|---|---|
| add a band | double-click an empty place in the graph, or **Add band** |
| set frequency and gain | drag the point |
| set Q | turn the mouse wheel over the selected point |
| set the gain to 0 dB | double-click the point |
| type exact values, change the type | use the row of the band |
| see more or less gain | choose the range above the dB scale, ±3 to ±48 dB |
| make panel or graph larger | drag the bar at the edge |

The range only changes the view. A band can have up to ±24 dB in every range, and one outside the visible range is drawn as an arrow at the edge. The range and the sizes are remembered by the browser or app, not by the device.

An EQ has 10 bands. The ISF block has one EQ for each of its presets and moves between them with the level of the music.

**Filter** above the bands chooses how the filters of a block are calculated, see [Parameters](./parameter-tuning.md).

#### Compander graph

The graph shows the level that comes in from left to right and the level that goes out from bottom to top. On the dashed diagonal nothing changes. The dot on the curve is the music at this moment.

| To | Do |
|---|---|
| add a point | double-click an empty place in the graph, or **Add point**. There can be five |
| set level and gain | drag the point |
| set the knee | turn the mouse wheel over the selected point |
| put a point back on the diagonal | double-click it |
| set the two ratios | drag the squares at the ends of the curve |
| remove a point | × in its row |

### 4. Presets

There are 5 presets, stored in the device. A preset holds the drawing and the settings of all blocks.

- Click **1** to **5** to load a preset. Changes that are not saved are lost.
- **SAVE** stores into the current preset. A right click on a number stores into that one.
- After a restart the device loads the preset that was used last.
- A new sample rate loads the preset again, so save before you switch the source to another rate.
- A drawing that was not applied is not saved.

MM Gain, mute, the settings of `sys` and the WiFi settings are not part of a preset.

#### Files

**Export** in the Schematic tab saves the drawing and the settings of all blocks as a file on your computer, the same content as a preset. **Import** opens such a file.

- An opened file is a draft. Its blocks are marked `from file` and cannot be set until you press **Apply**. **Undo** brings the old drawing back.
- Both outputs are silent while a file is applied. Then **SAVE** stores it in a preset.
- Undo after Apply brings back the old drawing, but not the old settings. If you want to keep those, export them first.
- A file from a device with a sub output does not fit one without, and the other way round.
- The file is text (JSON) and can be edited. Values outside their range are limited, and the app lists what it changed or left out.

### 5. CLI tab

Everything can also be done with commands. `help` lists them, `help eq1` shows the parameters of a block and their ranges.

| Command | Does |
|---|---|
| `get comp`, `get eq1.b3` | show values |
| `set comp.threshold -20` | set one value |
| `set eq1.b1 type=hp freq=40 q=0.7 on` | set several values |
| `enable drc`, `disable drc` | switch an effect |
| `save 1`, `load 1` | presets |
| `graph` | show the drawing and the load of its blocks |
| `graph add eq before drc`, then `graph apply` | add a block |
| `graph connect eq1 mono` | take the signal of the sub after EQ 1 |
| `graph remove mono` | make the sub output stereo |
| `graph add mix before drc`, `graph connect comp mix1` | a mixer in front of the DRC, and a second signal into it |
| `graph add comp before mix1.in2` | a block into the wire of its second input |
| `set mix1.in2 gain=-3 invert=on` | set an input of the mixer that is in use |
| `graph name eq3 Front speakers` | give a block a name; without a text the name is taken away |
| `set comp.k2 level=-50 gain=6 width=6` | second point of the curve of the Compander. `set comp.k2 off` removes it |
| `set eq1.filter svf` | how the filters of a block are calculated: `biquad` or `svf` |
| `get bassenh1.adv`, `set bassenh1.adv.gate -100` | [hidden parameters](./parameter-tuning.md#hidden-parameters) of an effect, which no panel shows. `set bassenh1.adv factory` puts them back |
| `sys` | show the system settings |
| `sound`, `sound startup load` | the [sounds](#sounds) for switching on and off and for Bluetooth |
| `atcmd AT+VER` | send a command to the Bluetooth module. Its answers are shown as `AT: ...` |
| `log on`, `prof on` | show the log and the CPU profile of the device |

System settings are applied and stored at once:

| Setting | Meaning |
|---|---|
| `sys.mute_source` | when the mute output is used: `clock` (no input clock), `level` (no clock, or the input is quieter than `sys.mute_db`), `off` |
| `sys.mute_db`, `sys.mute_ms` | level and time for `level` |
| `sys.rate_mute_ms` | how long to stay muted after a new sample rate |
| `sys.dualcore` | use both cores (ESP32-S3) |
| `sys.guard` | output guard: mutes a block with invalid samples and measures the peak |
| `sys.wifi` | WiFi, also `wifi on` and `wifi off` |
| `sys.power_on_ms` | how long to hold the power button to switch on, 0 to 10000. 0 = at once |
| `sys.power_off_ms` | how long to hold it to switch off, 1000 to 20000 |
| `sys.auto_off_min` | switch off after so many minutes without a clock or with an input quieter than `sys.mute_db`, up to 1440. 0 = never |
| `sys.startup_db`, `sys.shutdown_db`, `sys.connect_db`, `sys.disconnect_db` | level of the [sounds](#sounds), -60 to 0 dB |
| `sys.bt_query`, `sys.bt_connected` | how the Bluetooth module is asked for the connected device, see [Sounds for Bluetooth](#bluetooth-sounds) |
| `sys.batt_cells`, `sys.batt_mah`, `sys.batt_shunt` | battery: cells in series, capacity, shunt of the INA226. Only there when the device has one |

`sys defaults` sets them back, except WiFi and battery. `reboot` restarts the device.

### 6. WiFi

WiFi needs a firmware without `ONLY_SERIAL`. It is off until you turn it on with `wifi on`.

1. The device opens the network `ESP32-DSP`, password `dsp12345`. Join it and open `http://192.168.4.1` or `http://esp32-dsp.local`.
2. To use your own network, open the WiFi settings in the app, choose the network and enter its password. The device connects, saves the current preset and restarts after 5 seconds. Then it is at `http://esp32-dsp.local` in your network.
3. If it does not reach that network within 10 seconds after the start, it opens `ESP32-DSP` again.

Name and password of its own network can be changed on the same page. Anyone in the network can control the device, there is no login.

### 7. Buttons, light and display

These depend on the board, see [pin_config.h](../include/pin_config.h).

**Power button**: hold it for a second to switch on. To switch off, hold it for 5 seconds and let go. After 30 minutes without music or without an input clock the device switches itself off, also while the app is connected. The three times are `sys.power_on_ms`, `sys.power_off_ms` and `sys.auto_off_min`. All this needs the [power latch](./getting-started.md#power-latch) of the board. Without one, or while USB supplies the board, the chip sleeps and its USB port disappears: the power button or a reset wakes it.

`sys` also shows why the device started (`sys.last_reset`), what switched it off before that (`sys.last_off`) and how long after the start the first input clock came (`sys.first_clock`).

<a name="sounds"></a>
**Sounds for switching on and off** (ESP32-S3 with 16 MB flash). In the CLI tab:

| Command | Does |
|---|---|
| `sound` | shows what is stored |
| `sound startup load` | asks for an audio file (WAV, MP3 and what else the browser can read) and stores the first 5 seconds. The music goes on while it is sent and stops for a few seconds while it is stored |
| `sound shutdown load` | the same for switching off |
| `sound startup play`, `sound startup remove` | play it now, remove it |
| `set sys.startup_db -20`, `set sys.shutdown_db -20` | level, -10 dB at first |

- They go through the effects like music, so the volume, a crossover and a Limiter hold for them too.
- They need the clock of the source. If none comes within 10 seconds after switching on, or if there is none when the device switches off, there is no sound.
- The first one is only played after switching on, not after `reboot`. A new sample rate, for example when a phone connects, ends it.
- When switching off, the music fades out first. If the battery is empty the device switches off without a sound.

<a name="bluetooth-sounds"></a>
**Sounds for Bluetooth** (ESP32-S3 with 16 MB flash, and a module that takes AT commands): one for a device that connects, one for a device that disconnects.

| Command | Does |
|---|---|
| `sound connect load`, `sound disconnect load` | store the first 3 seconds of a file. `play` and `remove` as above |
| `set sys.connect_db -20`, `set sys.disconnect_db -20` | level, -10 dB at first |
| `set sys.bt_query AT+GRBN` | the command that asks for the connected device |
| `set sys.bt_connected +REMOTE_NAME` | the text that its answer has when a device is connected |
| `sys` | `sys.bt_device` shows what the module answered last |

The module does not say by itself that a device came or went, so the ESP32 asks it. Each firmware of a module has commands of its own: try yours with `atcmd <command>`, once with a device and once without, and take a text that only comes with a device. Both texts can have up to 48 characters.

- It asks once per second while no device is connected. While one is, it asks only when the input has been quieter than `sys.mute_db` for a second, so never during music. Nothing is asked while neither of the two sounds is stored.
- A device that goes away is noticed after two answers without it. No answer at all changes nothing.
- A second device that connects while the first one is still there has no sound.
- If connecting changes the sample rate, the sound that was cut off is played again from its start.
- A device that is connected already after `reboot` has no sound, after switching on it has one.
- For 3 seconds after an `atcmd` the device does not ask, so that you see the whole answer.

**Status light** (ESP32-S3):

| Light | Meaning |
|---|---|
| breathing red | no input clock |
| breathing purple | no input clock, WiFi is off |
| blue / green / cyan-blue | 44.1 / 48 / 96 kHz |
| turning red | load above 85 % |
| flashing red | almost no memory left |

**Display and encoder** (ESP32-S3, `USING_DISPLAY`): volume, bass, mid and treble, buttons for the Bluetooth module, brightness and WiFi, presets and a menu of effects. That menu shows the built-in blocks of the drawing in the order they run, with their switches and settings. Blocks you added are not in it, and the drawing itself can only be changed in the app.

### 8. If something is wrong

| Problem | Try |
|---|---|
| no device found | another USB cable or port, **Manual Selection**. On the ESP32-S3 it is the USB port of the chip itself |
| no sound | is the rate shown at the top? If not, there is no input clock. Otherwise look at Pre Gain, Post Gain and the source |
| no sub | switch of Sub Gain, drawing applied, way to **OUT SUB** complete |
| distorted when loud | lower Pre Gain or Post Gain, or add a Limiter between Post Gain and OUT |
| clicks or gaps | load of the cores near 100 %? Switch off or remove effects. The largest ones are shown by `graph` |
| settings gone after a restart | press **SAVE** |
| no sound after a file was interrupted | connect again, the app switches the outputs back on. If it was closed meanwhile, switch off **Mute** in Post Gain and Sub Gain |

---

<a name="tiếng-việt"></a>

## Hướng Dẫn Sử Dụng (Tiếng Việt)

App điều khiển chạy dưới dạng ứng dụng trên máy tính (USB hoặc WiFi), hoặc trong trình duyệt mở địa chỉ của thiết bị (WiFi). Hai cách có giao diện giống nhau. Cách cài: [Bắt đầu](./getting-started.md#tiếng-việt).

### 1. Kết nối

**Connect via Serial (USB)** thử lần lượt các cổng cho đến khi có thiết bị trả lời. **Manual Selection** để tự chọn cổng.

**Connect via WiFi (mDNS)** tìm `esp32-dsp.local`. Không thấy thì nhập địa chỉ IP, hoặc để app dò trong mạng bằng **Auto Scan Subnets**.

Thanh trên cùng cho biết tải của DSP, bộ nhớ đang dùng, tần số lấy mẫu và kết nối. Phía dưới là các preset và dòng trạng thái: việc gì đã áp dụng, đã lưu hay bị từ chối.

### 2. Tab Schematic

![Tab Schematic](./images/schematic.png)

Hình vẽ là đúng những gì thiết bị đang chạy: mỗi khối là một hiệu ứng, dây là đường đi của tín hiệu. Ảnh chụp khi code firmware chạy trên máy tính, nên số tải trong ảnh không phải của board.

**Chỉnh thông số.** Bấm vào một khối, bảng chỉnh mở ra bên cạnh, thay đổi có tác dụng ngay. Công tắc trên khối để bật và tắt hiệu ứng. Pre EQ, Pre Gain và Post Gain luôn bật. Công tắc của Sub Gain bật và tắt cả ngõ ra sub.

**Sửa hình vẽ.** Khối và dây chỉ là bản nháp cho đến khi bấm **Apply**. Lúc đó tiếng nhỏ dần, chuyển sang sơ đồ mới rồi lớn dần trở lại. Nếu thiết bị không nhận sơ đồ, nó chạy tiếp sơ đồ cũ và app đánh dấu khối gây ra lỗi.

| Muốn | Làm |
|---|---|
| thêm khối | kéo từ cột **Add block** vào hình. Thả lên một dây thì khối chen vào đường tín hiệu đó. Trên điện thoại: chạm vào khối, rồi chạm vào dây hoặc chỗ trống |
| nối dây | kéo từ ngõ ra (cam) đến ngõ vào (xanh dương), hoặc bấm một đầu rồi bấm khối kia |
| đổi chỗ ngõ vào và ngõ ra của khối, chọn cạnh cho ngõ ra của Mixer | giữ một đầu nối nửa giây |
| xoá khối hoặc dây | bấm chọn, rồi **Delete** hoặc phím Delete |
| đặt tên riêng cho khối | bấm đúp vào khối, hoặc nhấn F2, rồi gõ vào ô **Name** trên đầu bảng chỉnh. Tối đa 32 chữ, có dấu thì ít hơn |
| di chuyển nhiều khối | giữ chuột trái và kéo khung quanh chúng, rồi kéo một khối trong đó |
| di chuyển khung nhìn, phóng to thu nhỏ | giữ chuột phải và kéo, lăn chuột |
| xem lại toàn bộ | bấm vào số phần trăm giữa − và + |
| quay lại bước trước | **Undo**, **Redo** hoặc Ctrl+Z, Ctrl+Y |
| sắp xếp gọn | **Arrange** |
| làm lại từ đầu | **Factory** vẽ sơ đồ xuất xưởng. Khối nào còn trong hình thì giữ nguyên thông số |
| lưu hình vẽ thành file, mở file | **Export**, **Import**, xem [File](#file) |

Khối mới thêm ở trạng thái tắt để chỉnh xong rồi mới bật. Riêng khối Gain bật sẵn.

**Đường ra sub** có thể lấy tín hiệu sau bất kỳ khối nào của đường chính. Nên có một EQ low pass hoặc một Crossover trên đường này, nếu không sub nhận cả dải tần. App sẽ cảnh báo khi thiếu.

Ngõ ra sub có hai kênh. Sơ đồ xuất xưởng có khối **Mono** trên đường này nên cả hai kênh đều là (L+R)/2. Xoá khối đó thì ngõ ra sub thành stereo: trái ra một kênh của DAC thứ hai, phải ra kênh kia. ESP32 đời cũ chỉ có một kênh ở đây và tự trộn thành mono.

**Mixer** cộng các tín hiệu lại, để một phần nhạc đi theo đường khác, ví dụ một nhánh nén mạnh chạy song song với tín hiệu gốc. Đặt Mixer vào một dây rồi kéo thêm dây đến nó, tối đa bốn dây. Bảng chỉnh có công tắc, gain và đảo pha cho từng ngõ vào, ngõ mới để sẵn -6 dB. Ngõ nào đã có trên thiết bị thì chỉnh là nghe thấy ngay, ngõ mới vẽ thì phải bấm **Apply**. ESP32 đời cũ không chạy được Mixer.

**Tên khối** thuộc về hình vẽ: nằm trong bản nháp, preset và file. Trong CLI khối vẫn dùng tên ngắn, `eq3`.

Hai con số cạnh nút zoom là tải của hai nhân. Tải của từng khối hiện trên khối đó.

**Cảnh báo** hiện phía trên hình vẽ. Cảnh báo không chặn gì, vẫn bấm **Apply** được.

| Cảnh báo về | Nghĩa là |
|---|---|
| DRC hoặc Limiter không đứng cuối | hiệu ứng phía sau có thể đẩy mức lên lại |
| Post Gain hoặc Sub Gain đứng sau Limiter | gain trên 0 dB nâng lại phần vừa được chặn. Nên đặt Limiter sau nó |
| đường ra sub không có low-pass | sub nhận cả dải tần |
| ngõ ra chính là mono | tín hiệu của nó lấy từ một khối Mono |
| Mixer | cộng tín hiệu đã qua filter với tín hiệu chưa qua, một phần dải tần có thể triệt nhau |
| một nhân gần hết thời gian xử lý | tải trên 90 %, tiếng có thể bị ngắt |

### 3. Đồ thị EQ

![Bảng chỉnh của một EQ](./images/eq-panel.png)

| Muốn | Làm |
|---|---|
| thêm band | bấm đúp vào chỗ trống trên đồ thị, hoặc **Add band** |
| chỉnh tần số và gain | kéo điểm của band |
| chỉnh Q | lăn chuột trên điểm đang chọn |
| đưa gain về 0 dB | bấm đúp vào điểm |
| nhập số chính xác, đổi loại filter | dùng hàng của band đó |
| xem dải gain rộng hơn hoặc hẹp hơn | chọn mức phía trên thang dB, từ ±3 đến ±48 dB |
| làm bảng hoặc đồ thị lớn hơn | kéo thanh ở mép |

Mức này chỉ đổi cách hiển thị. Ở mức nào band cũng chỉnh được tối đa ±24 dB, band nằm ngoài phạm vi đang xem được vẽ thành mũi tên ở mép. Mức gain và các kích thước do trình duyệt hoặc app nhớ, không lưu trong thiết bị.

Một EQ có 10 band. Khối ISF có một EQ cho mỗi preset của nó và chuyển giữa các preset theo độ lớn của nhạc.

Ô **Filter** phía trên các band chọn cách tính filter của khối, xem [Tham số](./parameter-tuning.md#tiếng-việt).

#### Đồ thị Compander

Chiều ngang là mức đi vào, chiều dọc là mức đi ra. Nằm trên đường chéo đứt nét là không đổi. Chấm trên đường cong là nhạc ngay lúc đó.

| Muốn | Làm |
|---|---|
| thêm điểm | bấm đúp vào chỗ trống trên đồ thị, hoặc **Add point**. Tối đa năm điểm |
| chỉnh level và gain | kéo điểm đó |
| chỉnh knee | lăn chuột trên điểm đang chọn |
| đưa điểm về đường chéo | bấm đúp vào điểm |
| chỉnh hai ratio | kéo ô vuông ở hai đầu đường cong |
| xoá điểm | × trong hàng của điểm đó |

### 4. Preset

Có 5 preset, lưu trong thiết bị. Mỗi preset gồm sơ đồ và thông số của mọi khối.

- Bấm **1** đến **5** để nạp. Những thay đổi chưa lưu sẽ mất.
- **SAVE** lưu vào preset đang dùng. Bấm chuột phải vào một số để lưu vào số đó.
- Khởi động lại thì thiết bị nạp preset dùng lần cuối.
- Khi tần số lấy mẫu đổi, preset được nạp lại, vì vậy hãy lưu trước khi chuyển nguồn sang tần số khác.
- Hình vẽ chưa bấm Apply thì không được lưu.

MM Gain, mute, các cài đặt `sys` và cài đặt WiFi không nằm trong preset.

#### File

**Export** trong tab Schematic lưu sơ đồ và thông số của mọi khối thành một file trên máy, nội dung giống một preset. **Import** mở file đó.

- File vừa mở chỉ là bản nháp. Các khối có nhãn `from file` và chưa chỉnh được cho đến khi bấm **Apply**. **Undo** trả lại hình cũ.
- Hai ngõ ra im lặng trong lúc áp dụng file. Xong thì bấm **SAVE** để lưu vào preset.
- Undo sau khi đã Apply chỉ trả lại hình cũ, không trả lại thông số cũ. Muốn giữ thông số cũ thì Export trước.
- File của thiết bị có ngõ ra sub không dùng được cho thiết bị không có, và ngược lại.
- File là văn bản (JSON) nên sửa tay được. Giá trị ngoài phạm vi sẽ bị giới hạn lại, và app liệt kê những gì đã đổi hoặc bỏ qua.

### 5. Tab CLI

Mọi thứ cũng làm được bằng lệnh. `help` liệt kê các lệnh, `help eq1` cho biết tham số của khối và phạm vi. Các lệnh thường dùng nằm trong [bảng ở phần tiếng Anh](#5-cli-tab).

- `graph add`, `graph connect`... chỉ là bản nháp, phải có `graph apply`.
- `graph add mix before drc` rồi `graph connect comp mix1` để trộn thêm tín hiệu sau Compander, `set mix1.in2 gain=-3` chỉnh ngõ vào thứ hai, `graph add comp before mix1.in2` đặt thêm khối vào nhánh đó.
- `graph remove mono` cho ngõ ra sub thành stereo, `graph name eq3 Loa trước` đặt tên cho khối.
- `set comp.k2 level=-50 gain=6 width=6` đặt điểm thứ hai trên đường cong của Compander, `set comp.k2 off` bỏ điểm đó.
- `get bassenh1.adv` xem, `set bassenh1.adv.gate -100` chỉnh [thông số ẩn](./parameter-tuning.md#thông-số-ẩn) của hiệu ứng, chỉ có trong CLI. `set bassenh1.adv factory` trả về giá trị xuất xưởng.
- `sound` xem, `sound startup load` nạp [âm bật và âm tắt](#am-bat-tat), `sound connect load` nạp [âm Bluetooth](#am-bluetooth).
- `atcmd <lệnh AT>` gửi lệnh đến module Bluetooth, phần trả về hiện là `AT: ...`.
- `log on` hiện log của thiết bị, `prof on` hiện thêm số đo CPU.

Các cài đặt hệ thống có tác dụng và được lưu ngay:

| Cài đặt | Ý nghĩa |
|---|---|
| `sys.mute_source` | khi nào dùng ngõ mute: `clock` (mất clock ngõ vào), `level` (mất clock, hoặc tín hiệu nhỏ hơn `sys.mute_db`), `off` |
| `sys.mute_db`, `sys.mute_ms` | mức và thời gian cho `level` |
| `sys.rate_mute_ms` | giữ mute bao lâu sau khi đổi tần số lấy mẫu |
| `sys.dualcore` | dùng cả hai nhân (ESP32-S3) |
| `sys.guard` | bảo vệ ngõ ra: tắt tiếng block có mẫu không hợp lệ và đo đỉnh |
| `sys.wifi` | WiFi, cũng có thể dùng `wifi on` và `wifi off` |
| `sys.power_on_ms` | giữ nút nguồn bao lâu để bật, 0 đến 10000. 0 = bật ngay |
| `sys.power_off_ms` | giữ nút nguồn bao lâu để tắt, 1000 đến 20000 |
| `sys.auto_off_min` | tự tắt sau bao nhiêu phút mất clock hoặc tín hiệu nhỏ hơn `sys.mute_db`, tối đa 1440. 0 = không tự tắt |
| `sys.startup_db`, `sys.shutdown_db`, `sys.connect_db`, `sys.disconnect_db` | âm lượng của [âm bật, âm tắt](#am-bat-tat) và [âm Bluetooth](#am-bluetooth), -60 đến 0 dB |
| `sys.bt_query`, `sys.bt_connected` | cách hỏi module Bluetooth xem có thiết bị nào đang kết nối, xem [Âm Bluetooth](#am-bluetooth) |
| `sys.batt_cells`, `sys.batt_mah`, `sys.batt_shunt` | pin: số cell nối tiếp, dung lượng, điện trở shunt của INA226. Chỉ có khi thiết bị gắn INA226 |

`sys defaults` đưa về mặc định, trừ WiFi và pin. `reboot` khởi động lại thiết bị.

### 6. WiFi

Cần firmware không có `ONLY_SERIAL`. WiFi tắt cho đến khi bật bằng `wifi on`.

1. Thiết bị phát mạng `ESP32-DSP`, mật khẩu `dsp12345`. Vào mạng đó rồi mở `http://192.168.4.1` hoặc `http://esp32-dsp.local`.
2. Muốn dùng mạng nhà: mở cài đặt WiFi trong app, chọn mạng và nhập mật khẩu. Thiết bị kết nối, lưu preset hiện tại và khởi động lại sau 5 giây. Sau đó mở `http://esp32-dsp.local` trong mạng nhà.
3. Nếu trong 10 giây sau khi khởi động không vào được mạng đó, thiết bị phát lại mạng `ESP32-DSP`.

Tên và mật khẩu của mạng do thiết bị phát đổi được ở cùng trang này. Ai ở trong mạng cũng điều khiển được thiết bị, không có đăng nhập.

### 7. Nút, đèn và màn hình

Tuỳ board, xem [pin_config.h](../include/pin_config.h).

**Nút nguồn**: giữ một giây để bật, giữ 5 giây rồi thả ra để tắt. Sau 30 phút không có nhạc hoặc không có clock ngõ vào thì thiết bị tự tắt, kể cả khi app đang kết nối. Ba khoảng thời gian này là `sys.power_on_ms`, `sys.power_off_ms` và `sys.auto_off_min`. Tất cả cần [mạch chốt nguồn](./getting-started.md#mach-chot-nguon) trên board. Nếu không có mạch này, hoặc đang cấp nguồn bằng USB, thì chip ngủ và cổng USB của nó biến mất: nhấn nút nguồn hoặc reset để đánh thức.

Lệnh `sys` cũng cho biết vì sao thiết bị khởi động (`sys.last_reset`), trước đó cái gì đã tắt nó (`sys.last_off`) và clock ngõ vào đầu tiên đến sau khi khởi động bao lâu (`sys.first_clock`).

<a name="am-bat-tat"></a>
**Âm bật và âm tắt** (ESP32-S3 có flash 16 MB). Trong tab CLI:

| Lệnh | Tác dụng |
|---|---|
| `sound` | xem đang lưu âm nào |
| `sound startup load` | chọn file âm thanh (WAV, MP3 và các loại trình duyệt đọc được), lưu 5 giây đầu. Nhạc vẫn phát trong lúc gửi, và dừng vài giây trong lúc lưu |
| `sound shutdown load` | tương tự, cho lúc tắt |
| `sound startup play`, `sound startup remove` | phát thử, xoá |
| `set sys.startup_db -20`, `set sys.shutdown_db -20` | âm lượng, ban đầu là -10 dB |

- Âm đi qua các hiệu ứng như nhạc, nên âm lượng, crossover và Limiter cũng có tác dụng với nó.
- Cần có clock của nguồn phát. Nếu trong 10 giây sau khi bật không có clock, hoặc lúc tắt không có clock, thì không có âm.
- Âm bật chỉ phát khi bật máy, không phát sau `reboot`. Đổi tần số lấy mẫu, ví dụ lúc điện thoại kết nối, sẽ ngắt âm này.
- Khi tắt, nhạc nhỏ dần rồi mới tới âm tắt. Hết pin thì tắt ngay, không có âm.

<a name="am-bluetooth"></a>
**Âm Bluetooth** (ESP32-S3 có flash 16 MB, và module nhận lệnh AT): một âm khi có thiết bị kết nối, một âm khi thiết bị ngắt kết nối.

| Lệnh | Tác dụng |
|---|---|
| `sound connect load`, `sound disconnect load` | lưu 3 giây đầu của file. `play` và `remove` như trên |
| `set sys.connect_db -20`, `set sys.disconnect_db -20` | âm lượng, ban đầu là -10 dB |
| `set sys.bt_query AT+GRBN` | lệnh dùng để hỏi thiết bị đang kết nối |
| `set sys.bt_connected +REMOTE_NAME` | đoạn chữ có trong câu trả lời khi có thiết bị kết nối |
| `sys` | `sys.bt_device` cho biết module trả lời gì lần gần nhất |

Module không tự báo khi có thiết bị kết nối hay ngắt, nên ESP32 phải hỏi. Mỗi firmware của module có lệnh riêng: thử lệnh của bạn bằng `atcmd <lệnh>`, một lần khi có thiết bị và một lần khi không có, rồi lấy đoạn chữ chỉ xuất hiện khi có thiết bị. Mỗi đoạn dài tối đa 48 ký tự.

- Khi chưa có thiết bị nào, mỗi giây hỏi một lần. Khi đã có, chỉ hỏi lúc tín hiệu nhỏ hơn `sys.mute_db` được một giây, nên không bao giờ hỏi trong lúc phát nhạc. Nếu chưa nạp âm nào trong hai âm này thì không hỏi.
- Thiết bị được coi là đã ngắt sau hai lần trả lời liên tiếp không có thiết bị. Không trả lời thì không thay đổi gì.
- Thiết bị thứ hai kết nối trong lúc thiết bị thứ nhất vẫn còn thì không có âm.
- Nếu lúc kết nối bị đổi tần số lấy mẫu, âm bị ngắt giữa chừng sẽ được phát lại từ đầu.
- Thiết bị đã kết nối sẵn thì không có âm sau `reboot`, nhưng có âm sau khi bật máy.
- Trong 3 giây sau một lệnh `atcmd` thì không hỏi, để bạn thấy trọn câu trả lời.

**Đèn trạng thái** (ESP32-S3):

| Đèn | Ý nghĩa |
|---|---|
| đỏ, sáng dần tắt dần | không có clock ngõ vào |
| tím, sáng dần tắt dần | không có clock ngõ vào, WiFi đang tắt |
| xanh dương / xanh lá / xanh lơ | 44.1 / 48 / 96 kHz |
| ngả sang đỏ | tải trên 85 % |
| nháy đỏ | gần hết bộ nhớ |

**Màn hình và núm xoay** (ESP32-S3, `USING_DISPLAY`): âm lượng, bass, mid, treble, các nút cho module Bluetooth, độ sáng và WiFi, preset và danh sách hiệu ứng. Danh sách này gồm các khối có sẵn đang nằm trong hình vẽ, theo thứ tự chạy, kèm công tắc và thông số. Khối bạn thêm vào không có ở đây, và hình vẽ chỉ sửa được trong app.

### 8. Khi có vấn đề

| Vấn đề | Thử |
|---|---|
| không tìm thấy thiết bị | đổi cáp hoặc cổng USB, dùng **Manual Selection**. Với ESP32-S3 phải cắm vào cổng USB của chính con chip |
| không có tiếng | phía trên có hiện tần số không? Không có là mất clock ngõ vào. Nếu có thì xem Pre Gain, Post Gain và nguồn phát |
| sub không có tiếng | công tắc của Sub Gain, đã bấm Apply chưa, đường đến **OUT SUB** có liền không |
| méo khi mở lớn | giảm Pre Gain hoặc Post Gain, hoặc thêm Limiter vào giữa Post Gain và OUT |
| tiếng lách tách hoặc bị ngắt | tải của nhân có gần 100 % không? Tắt hoặc bỏ bớt hiệu ứng, lệnh `graph` cho biết khối nào nặng nhất |
| mất thông số sau khi khởi động lại | bấm **SAVE** |
| mất tiếng sau khi việc áp dụng file bị ngắt giữa chừng | kết nối lại, app sẽ bật ngõ ra trở lại. Nếu lúc đó app đã bị đóng thì tắt **Mute** trong Post Gain và Sub Gain |

# Usage Guide

> **Languages**: [English](#english) | [Tiếng Việt](#tiếng-việt)

---

<a name="english"></a>

## Usage Guide (English)

The control app runs as a desktop app (USB or WiFi) or in a browser that opens the address of the device (WiFi). Both show the same pages. How to install it: [Getting Started](./getting-started.md).

### 1. Connect

**Connect via Serial (USB)** tries all ports until a device answers. **Manual Selection** lets you pick the port yourself.

**Connect via WiFi** lists the devices in your network and connects at once if there is only one. **Search all addresses** looks again, more slowly. You can also type the address yourself.

If a WiFi connection is lost, the app looks for the device for a minute and goes on where you were, with what was not applied yet. In a browser it waits until the device is back.

**Install firmware** puts the firmware on a chip, also on one that has none: [Firmware](#firmware).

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
| lay a wire yourself | click it, then drag one of its pieces. On a phone: tap it first, then drag |
| lay a new wire corner by corner | click the output, click the corners on empty places, then the block it leads to. **Cancel** or Esc stops |
| let the app route a wire again | double-click it, or select it and press **Auto wire** |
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
| hear two settings in turn | **Compare**, see [A and B](#a-and-b) |

New blocks start switched off, so that you can set them up first. Only Gain, Crossover and Mixer are on from the start.

**Wires laid by hand** keep their way when you move a block, only their ends follow. Move the blocks at both ends together, and the way moves along. If the way no longer fits, for example because a block was turned, the app routes that wire itself. Laid by hand, a wire may also run behind other blocks. The way belongs to the drawing: **Apply** sends it to the device, presets and files hold it. A preset with such a wire cannot be read by firmware that is older than this feature. **Arrange** and **Factory** route all wires anew.

Blocks glide to their new place after Undo, Redo and Arrange, and the blocks that changed light up after **Apply**. If your system is set to reduce motion, all this happens at once.

**The way to the sub** can leave the main path after any block. Put an EQ with a low pass into it, or feed it from the output Low of a Crossover, otherwise the sub gets the full range. The app warns if there is none.

The sub output has two channels. The factory drawing has a **Mono** block on the way there, so both carry (L+R)/2. Remove it, and the sub output is stereo: left on one channel of the second DAC, right on the other. The classic ESP32 has only one channel there and mixes to mono by itself.

**Crossover** has an output for each band, **Low**, **Mid** and **High**. Drag a wire from the one you need; if you drop a wire on the block, it takes the nearest output. Put into the main path, the block hands on High, in the path to the sub it hands on Low. An output without a wire is heard nowhere. Mid is only shown with [three ways](./parameter-tuning.md#crossover); if you connect it before the first **Apply**, the block starts with three. Hold an output for half a second to change the places of Low and High, hold the input to have the outputs at the other side of the block. For a 2.1 system with three ways, connect Low to **Mono**, and Mid and High to a Mixer in front of Post Gain. Set both inputs of that Mixer to 0 dB.

**Mixer** adds signals, so that a part of the music can take another way, for example a strongly compressed branch next to the original. Put the Mixer into a wire, then draw further wires to it, up to four. Its panel has a switch, gain, phase and [Sync delay](./parameter-tuning.md#mixer) for each input. A new input starts at -6 dB. What you set there is heard at once if the input is on the device already, otherwise after **Apply**. The classic ESP32 cannot run mixers.

<a name="aux-in"></a>
**AUX IN** is the [second input](./getting-started.md#second-input). The list shows it if the firmware has one. To hear both inputs:

1. Drag a **Mixer** onto the wire between IN and MM Gain.
2. Drag **AUX IN** to an empty place, and draw a wire from it to the Mixer.
3. **Apply**. The panel of the Mixer has the gain and the switch of each input.

**Source** above the drawing chooses what is heard: Bluetooth or AUX. It acts at once and belongs to the device, not to the drawing or a preset. In the CLI it is `sys.source`, and there `mix` lets you hear both together. A new device plays Bluetooth.

- Effects for one input alone go into its wire to the Mixer. AUX IN can also join further down the path, or feed only the sub.
- When you add or remove it, the sound stops for a moment: the device opens the input only while the drawing uses it, because it takes 17 KB of memory. If there is not enough, the drawing is refused.
- The mute by level and the automatic switching off listen to the inputs that are heard.
- The [sounds](#sounds) are heard with every source.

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
| a Crossover | it is switched off, and each of its outputs carries the full range, or Mid has a wire while the block has only two ways |
| a core with almost no time left | its load is above 90 %, the sound can drop out |

<a name="a-and-b"></a>

#### A and B

**Compare** above the drawing keeps two settings side by side, each with its own drawing. At the beginning A and B are both what runs then.

1. Press **Compare**, then change what you want to try. That is A now, B is still as it was.
2. Press **B**, then **A**, as often as you like. The sound stops for a moment while the settings are sent.
3. Press the one that you like better, then **Compare** again. What runs stays, the other one is gone. **Save** keeps it in a preset.

- Of two sounds the louder one nearly always seems better. So the device measures the loudness of both and lowers the louder one. The numbers say by how much; they appear when both have been heard for a second. After **Compare** is off, nothing is lowered any more.
- What you load or change belongs to the one that runs: load a preset in B to compare it with A.
- **Copy A to B** makes the other one the same as the one that runs, for the next step.
- A and B wait while the drawing has changes that are not applied.
- The volume of the device and the system settings are not part of it. If the connection is lost, the comparison ends and what runs stays.

### 3. EQ graph

![Panel of an EQ](./images/eq-panel.png)

| To | Do |
|---|---|
| add a band | double-click an empty place in the graph, or **Add band** |
| set frequency and gain | drag the point |
| set Q, or the ripple of a Chebyshev | turn the mouse wheel over the selected point |
| set the gain to 0 dB | double-click the point |
| type exact values, change the filter or its slope | use the row of the band |
| see more or less gain | choose the range above the dB scale, ±3 to ±48 dB |
| make panel or graph larger | drag the bar at the edge |

The range only changes the view. A band can have up to ±24 dB in every range, and one outside the visible range is drawn as an arrow at the edge. The range and the sizes are remembered by the browser or app, not by the device.

A row only shows what its filter has: gain and Q, a slope, or a ripple. The point of a filter without a gain stays at 0 dB and can only be moved sideways. [Parameters](./parameter-tuning.md#eq) lists the filters.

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
- A new sample rate keeps all settings, also those that are not saved.
- A drawing that was not applied is not saved.

MM Gain, mute, the settings of `sys` and the WiFi settings are not part of a preset.

#### Files

**Export** in the Schematic tab saves the drawing and the settings of all blocks as a file on your computer, the same content as a preset. **Import** opens such a file.

- An opened file is a draft. Its blocks are marked `from file` and cannot be set until you press **Apply**. **Undo** brings the old drawing back.
- Both outputs are silent while a file is applied. Then **SAVE** stores it in a preset.
- Undo after Apply brings back the old drawing, but not the old settings. If you want to keep those, export them first.
- A file from a device with a sub output does not fit one without, and the other way round.
- The file is text (JSON) and can be edited. Values outside their range are limited, and the app lists what it changed or left out.

### 5. System tab

![The System tab](./images/system.png)

What belongs to the device and not to a preset. The tab shows only what your device has. Each change is stored on the device at once, and the status line says so. A change made elsewhere, in the CLI or with the encoder, appears by itself.

| Group | Contents |
|---|---|
| Input | the [source](#aux-in), the level of each input, and **Quiet below** on the same scale: what is left of the knob counts as silence, for the mute, for switching off by itself and for the [Bluetooth sounds](#bluetooth-sounds) |
| Mute | when the mute output is used, and for how long. **Output** shows what it does now |
| Power button, Battery | how long to hold the button, when to switch off without music; cells, capacity and shunt, and from which voltage on the [Limiters](./parameter-tuning.md#limiter) spare the battery |
| Sounds | **Load** asks for an audio file and stores its first 5 seconds, then **Play** and **Remove** work too. See [Sounds](#sounds) |
| Bluetooth | how the module is asked for the connected device, and what it answered |
| Encoder | what each [gesture](#encoder) does, the steps in dB, the AT commands it can send |
| Tone controls | how far bass, mid and treble go with a knob of the device or its display |
| Test signal | a sine, pink noise or a sweep in place of the music, see [Test signals](#test-signals) |
| Device | WiFi and its [password](#password), both cores, output guard; which firmware runs, why the device started and what switched it off before; [backup](#backup). **Restart** and **Reset settings** want a second click. Reset leaves WiFi, battery and the stored sounds as they are |

The table in the next chapter says what each setting does. The [hidden parameters](./parameter-tuning.md#hidden-parameters) of the effects are only in the CLI.

<a name="backup"></a>

#### Backup

**Save backup** writes all five presets with their schematics, what runs at the moment and the settings of this tab into one file. **Load backup** puts them on the device again, also on another one.

- The device only tells what runs, so the app loads one preset after the other. The outputs are silent meanwhile. Afterwards everything is as before.
- Not in the file: the sounds, the volume of the knob, the names and passwords of WiFi networks.
- What the device cannot take, such as a sub output it does not have, is listed at the end.
- If the connection is lost on the way, connect again: the app brings the device back to where it was.

<a name="firmware"></a>

#### Firmware

Over USB with the desktop app, or [over WiFi](#firmware-over-wifi) also from a phone.

**Over USB:** **Install firmware** is on the first screen, and **Install...** beside **Firmware** in the System tab. If GitHub has a newer version than the connected device, a button at the bottom right says so.

![Installing a firmware](./images/firmware.png)

1. **Device**: the port. **Check device** reads what is on the chip. It restarts for that.
2. **Channel**: **Release** has the finished versions, **Pre-release** also those in between. As long as there is no finished one, the app shows the pre-releases.
3. **Built for**: which chip, and what is connected to it, see [Flash a release](./getting-started.md#flash-a-release). For an update it is the same as before.
4. **Upgrade** keeps presets and settings. **Fresh install** erases the whole flash first.
5. **Install**. Leave the device connected until the app says that it is done. Then it connects again by itself.

Some versions cannot be installed over the old one, because the flash is divided in another way or presets are stored in another way. The app finds that out before it changes anything, lists what gets lost and offers **Save a backup**. After the installation it offers to load that backup again.

**Sound meanwhile:** the device fades out, and its mute output and data lines stay low until the new firmware runs. That needs an ESP32-S3 on its own USB port and firmware newer than build 69 on it. An upload with PlatformIO does the same. In all other cases the pins are open for as long as it takes, and the DAC may play noise, also without music: switch the amplifier off before, or put in the [two resistors](./getting-started.md#noise-resistors) that keep it silent.

**Power latch:** on the USB port of the ESP32-S3 the device stays on. With a USB-UART chip, and always on a classic ESP32, the latch lets go: hold the power button down unless the USB cable supplies the board.

If the app says that the chip does not answer: hold **BOOT**, press **RESET**, release **BOOT** and try again.

<a name="firmware-over-wifi"></a>

**Over WiFi:** in the browser of a phone or computer, or in the desktop app. Needs a firmware with WiFi, newer than build 70, that was installed once over USB: the flash is divided in another way since then.

1. Open the page of the device and choose **Install...** beside **Firmware** in the System tab.
2. Choose the version and what it is built for, or **Choose a file** for an `_update.bin` that you have. At the device's own network a phone often has no internet: download the file before.
3. **Install**. The sound is off meanwhile. Leave the page open. The device restarts, and the page connects again by itself.

Presets and settings stay. If the file arrives damaged, the connection is lost or the new firmware does not run properly, the device goes on with the one it had.

### 6. CLI tab

Everything can also be done with commands. `help` lists them, `help eq1` shows the parameters of a block and their ranges.

| Command | Does |
|---|---|
| `get comp`, `get eq1.b3` | show values |
| `set comp.threshold -20` | set one value |
| `set eq1.b1 type=hp freq=40 q=0.7 on` | set several values |
| `set eq1.b2 type=lp_bw slope=24 freq=90` | a Butterworth low pass with 24 dB per octave in one band |
| `enable drc`, `disable drc` | switch an effect |
| `save 1`, `load 1` | presets |
| `graph` | show the drawing and the load of its blocks |
| `graph add eq before drc`, then `graph apply` | add a block |
| `graph connect eq1 mono` | take the signal of the sub after EQ 1 |
| `graph remove mono` | make the sub output stereo |
| `graph add xover before post_gain`, `graph connect xover1.low mono` | a [crossover](./parameter-tuning.md#crossover): High goes on to Post Gain, Low to the sub |
| `graph add mix before drc`, `graph connect comp mix1` | a mixer in front of the DRC, and a second signal into it |
| `graph add comp before mix1.in2` | a block into the wire of its second input |
| `set mix1.in2 gain=-3 invert=on` | set an input of the mixer that is in use |
| `graph add mix before menu_gain`, `graph add aux`, `graph connect aux mix1` | mix the [second input](#aux-in) with the first |
| `set sys.source aux` | hear only the second one, `bt` only the first, `mix` both |
| `graph name eq3 Front speakers` | give a block a name; without a text the name is taken away |
| `set comp.k2 level=-50 gain=6 width=6` | second point of the curve of the Compander. `set comp.k2 off` removes it |
| `set eq1.filter svf` | how the filters of a block are calculated: `biquad` or `svf` |
| `get bassenh1.adv`, `set bassenh1.adv.gate -100` | [hidden parameters](./parameter-tuning.md#hidden-parameters) of an effect, which no panel shows. `set bassenh1.adv factory` puts them back |
| `yes` | after a warning: change the constant of an effect all the same. Any other line drops it |
| `test sine freq=1000`, `test stop` | a [test signal](#test-signals) in place of the music |
| `sys` | show the system settings |
| `password`, `password set <password>`, `password off` | the [password](#password) for apps that come over WiFi |
| `sound`, `sound startup load` | the [sounds](#sounds) for switching on and off, for Bluetooth and for the source |
| `crash` | what the device recorded when its firmware crashed: the task, the reason, the free internal RAM and the addresses. Look at it before the power is switched off: the core dump that stays after that is not always written. `crash forget` erases it |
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
| `sys.startup_db`, `sys.shutdown_db`, `sys.connect_db`, `sys.disconnect_db`, `sys.pairing_db`, `sys.source_db` | level of the [sounds](#sounds), -60 to 0 dB |
| `sys.pairing_s` | seconds between two [sounds while no Bluetooth device is connected](#bluetooth-sounds), up to 300. 0 = only once |
| `sys.bt_query`, `sys.bt_connected` | how the Bluetooth module is asked for the connected device, see [Sounds for Bluetooth](#bluetooth-sounds) |
| `sys.source` | what is heard: `bt`, `aux` or `mix`. Only with a [second input](#aux-in) |
| `sys.enc_turn` ... `sys.enc_long`, `sys.at1` ... `sys.at3`, `sys.bt_vol_up`, `sys.bt_vol_down`, `sys.tone_db` | the [encoder](#encoder) of a device without a display |
| `sys.bass_min`, `sys.bass_max`, `sys.mid_min`, `sys.mid_max`, `sys.treble_min`, `sys.treble_max` | how far bass, mid and treble go with a knob of the device or its display: lowest -24 to 0, highest 0 to 24 dB, at first ±16 |
| `sys.step_volume`, `sys.step_tone`, `sys.step_sub` | one step of the encoder in dB, 0.1 to 6. At first 2, 1 and 1 |
| `sys.batt_cells`, `sys.batt_mah`, `sys.batt_shunt` | battery: cells in series, capacity, shunt of the INA226. Only there when the device has one |
| `sys.batt_limit_v` | battery: below this voltage per cell each [Limiter](./parameter-tuning.md#limiter) with a **Low battery cut** lowers its ceiling, 3.6 to 4.2 V, at first 3.8. 3.6 = never. `sys.batt_limit` shows how far it is now |

`sys defaults` sets them back, except WiFi and battery. `reboot` restarts the device.

<a name="test-signals"></a>

#### Test signals

To check the wires and the speakers, or to measure. They take the place of the music until they end, in the System tab with **Start** and **Stop**, or here:

| Command | Plays |
|---|---|
| `test sine freq=50 level=-30` | a tone |
| `test pink out=left` | pink noise, on the left only |
| `test sweep from=20 to=20000 sec=10` | a tone that goes up, once |
| `test stop` | the music again |

- `out` is `both`, `left`, `right` or `sub`. The sub output has to be switched on.
- `at=input` sends it through the volume and all effects like music, `at=output` straight to the output, as it is for `out=sub`. There the volume of the device has no effect: **start low**. Without `level` it is -20 dB at the input and -40 dB at the output.
- `level` is the peak of the tone. Pink noise has as much power as a tone of the same level, but higher peaks, so it goes up to -12 dB. Without `sec` a tone lasts 30 s, pink noise 60 s and a sweep 10 s; the longest is 600.
- To hear whether the channels are the right way round: `test pink out=left`. To find rattling parts: a slow sweep from 20 to 200 Hz.
- High tones at a high level can destroy a tweeter.
- It ends when the clock stops, the sample rate changes or the device is switched off.

### 7. WiFi

WiFi needs a firmware without `ONLY_SERIAL`. It is off until you turn it on with `wifi on`.

1. The device opens the network `ESP32-DSP`, password `dsp12345`. Join it and open `http://192.168.4.1` or `http://esp32-dsp.local`.
2. To use your own network, open the WiFi settings in the app (📶 at the top), choose the network and enter its password. **Other network...** is for one that does not show its name. The device connects, saves the current preset and restarts after 5 seconds. The app shows its new address and goes on there, once your computer or phone is in that network too. Besides the address, `http://esp32-dsp.local` works.
3. If it does not reach that network within 10 seconds after the start, it opens `ESP32-DSP` again.

WiFi starts last and only takes the memory that the audio leaves. If a large effect graph leaves too little, it stays off while everything else works: the System tab, `sys` and the display then say `not enough memory`. Take a block out of the graph (AUX IN needs the most) and switch WiFi on again.

If the device is connected with USB and in your network, **Connect over WiFi** on the same page changes over without the cable.

Name and password of its own network can be changed on the same page.

<a name="password"></a>

#### Password

Without one, anybody in the network can open the page and change everything. Set one in the System tab under **Device**, **Password over WiFi**, or with `password set <password>`: 4 to 64 characters. From then on each new browser or app is asked once, and remembers it afterwards. Others that are connected at that moment are asked, too.

- A browser remembers it for the address it was opened with: `esp32-dsp.local` and `192.168.1.50` ask once each. A private window asks every time.
- After a wrong password you wait 2 seconds, after five of them 30.
- To lock a device out again, set a new password.
- Forgotten: connect with USB, which never asks, and choose **Remove** or type `password off`.
- It keeps others in your network from changing something. It does not encrypt: whoever records the WiFi while you set it can get in. Set it over USB if that matters.

### 8. Buttons, light and display

These depend on the board, see [pin_config.h](../include/pin_config.h).

**Power button**: hold it for a second to switch on. To switch off, hold it for 5 seconds and let go. After 30 minutes without music or without an input clock the device switches itself off, also while the app is connected. The three times are `sys.power_on_ms`, `sys.power_off_ms` and `sys.auto_off_min`. All this needs the [power latch](./getting-started.md#power-latch) of the board. Without one, or while USB supplies the board, the chip sleeps and its USB port disappears: the power button or a reset wakes it.

`sys` also shows why the device started (`sys.last_reset`), what switched it off before that (`sys.last_off`) and how long after the start the first input clock came (`sys.first_clock`).

<a name="sounds"></a>
**Sounds for switching on and off** (ESP32-S3 with 16 MB flash). In the System tab under **Sounds**, or in the CLI tab:

| Command | Does |
|---|---|
| `sound` | shows what is stored |
| `sound startup load` | asks for an audio file (WAV, MP3 and what else the browser can read) and stores the first 5 seconds. The music goes on while it is sent and stops for a few seconds while it is stored |
| `sound shutdown load` | the same for switching off |
| `sound startup play`, `sound startup remove` | play it now, remove it |
| `set sys.startup_db -20`, `set sys.shutdown_db -20` | level, -45 dB at first |

- All sounds and tones of the device go straight to the main output, behind the effects: volume, preset and drawing do not change them, only their own level does. 0 dB is as loud as the device can get, so go up in small steps. No crossover and no Limiter protects the speakers from them, and the sub does not play them.
- They are heard when the volume stands at "Silent", too.
- Levels from firmware up to 2026-12-31 counted in front of the volume. After the update those above -45 dB start at -45 dB.
- They need the clock of the source. If none comes within 10 seconds after switching on, or if there is none when the device switches off, there is no sound.
- The first one is only played after switching on, not after `reboot`. If a new sample rate cuts it off, for example because a phone connects, it is played again from its start.
- When switching off, the music fades out first. If the battery is empty the device switches off without a sound.

<a name="source-sounds"></a>
**Sounds for the source** (ESP32-S3 with 16 MB flash and a [second input](#aux-in)): one for Bluetooth, one for AUX.

| Command | What it does |
|---|---|
| `sound source_bt load`, `sound source_aux load` | store the first 5 seconds of a file. `play` and `remove` as above |
| `set sys.source_db -20` | level of both, -45 dB at first |

- They are played when the source changes, no matter whether by the app, the CLI or the encoder. The music is 20 dB lower until they are over. A new change ends the one before.
- `mix` has no sound, and there is none while the drawing has no AUX IN.

<a name="bluetooth-sounds"></a>
**Sounds for Bluetooth** (ESP32-S3 with 16 MB flash, and a module that takes AT commands): one for a device that connects, one for a device that disconnects, one that repeats while the device waits for a phone.

| Command | Does |
|---|---|
| `sound connect load`, `sound disconnect load`, `sound pairing load` | store the first 5 seconds of a file. `play` and `remove` as above |
| `set sys.connect_db -20`, `set sys.disconnect_db -20`, `set sys.pairing_db -20` | level, -45 dB at first |
| `set sys.pairing_s 10` | seconds from the end of the sound for waiting to its next start, up to 300. 0 = only once |
| `set sys.bt_query AT+GRBN` | the command that asks for the connected device |
| `set sys.bt_connected +REMOTE_NAME` | the text that its answer has when a device is connected |
| `sys` | `sys.bt_device` shows what the module answered last |

The module does not say by itself that a device came or went, so the ESP32 asks it. Each firmware of a module has commands of its own: try yours with `atcmd <command>`, once with a device and once without, and take a text that only comes with a device. Both texts can have up to 48 characters.

- It asks once per second while no device is connected. While one is, it asks only when the input has been quieter than `sys.mute_db` for a second, so never during music. Nothing is asked while none of the three sounds is stored.
- A device that goes away is noticed after two answers without it. No answer at all changes nothing.
- A second device that connects while the first one is still there has no sound.
- The sound for waiting starts about 3 seconds after the last device is gone, only while Bluetooth is the source. The music is 20 dB lower under it. It ends at once when a device connects, and after 3 minutes without one. Picking Bluetooth as the source again starts it again.
- The module only says that no device is connected, not whether a phone can find it now.
- If connecting changes the sample rate, the sound that was cut off is played again from its start. After switching on, the sound for that comes first.
- The music of a device that has just connected waits until the sound for connecting is over. If the module keeps saying that no device is there, or does not answer, the music is heard after 3 seconds at the latest. Without a sound for connecting nothing waits.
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

<a name="display"></a>
**Display** (ESP32-S3, `USING_DISPLAY`, see [Wiring](./getting-started.md#display-wiring)), with an encoder, a touch panel or both:

![Pages of the display](./images/display.png)

| | Encoder | Finger |
|---|---|---|
| volume | turn on the first page | drag up or down |
| bass, mid, treble | click until the one you want is amber, then turn. After 8 s it is the volume again | drag the point on the curve |
| open the menu | hold | the button with three lines |
| choose, open, switch on or off | turn, then click | tap |
| change a value | click, turn, click. Turned fast it goes further | tap the line, then − and +, or hold them |
| back | hold | tap the title |

- First page: the volume goes from 0 ("Silent") to 32 (0 dB), one is 2 dB. With another `sys.step_volume` it can stand between two numbers. Bass, mid and treble are in dB.
- The curve is the tone, as high as the volume is. The filled part below it is the music from 20 Hz on the left to 20 kHz on the right, as it comes in, with the tone added. Its loudest part is just below the curve, also with a quiet source: the page needs a few seconds to get used to one. **Settings > Spectrum** switches over to a single level for all of it. Where the curve is red, volume and tone together go above 0 dB.
- The curve, the box around the chosen line and the list glide to their new place. The sound and the numbers change at once, and you can turn on without waiting.
- **Effects** lists every block that runs, added ones and mixers too, in the order of the drawing and with their names. What only the sub needs is violet. Compressors and limiters show their curve, the level that comes in and how much they reduce it.
- Hidden parameters and the drawing itself can only be changed in the app.
- **Presets** loads one, or stores the settings with **Save**. Volume and tone are not part of a preset.
- **Settings**: brightness, spectrum, WiFi, battery and what the device says about itself. The WiFi page has a QR code: for the access point of the device it connects a phone, in your own network it opens the control app.
- A resistive touch panel (XPT2046) has to be set up once: the first touch opens a page with four crosses. **Settings > Touch panel** opens it again, the encoder or 20 s without a finger closes it.
- The steps of the encoder and the ranges of the tone are in the System tab under **Tone controls**.

<a name="encoder"></a>
**Encoder without a display** (`USING_ENCODER`, see [Wiring](./getting-started.md#encoder-and-potentiometers)). Every gesture has an action that you can change in the System tab or in the CLI:

| Gesture | Setting | At first |
|---|---|---|
| turn | `sys.enc_turn` | `volume` |
| turn while pressed | `sys.enc_push_turn` | `sub` |
| click once / twice / three times | `sys.enc_click1` / `click2` / `click3` | `tone` / `source` / `preset` |
| hold for 1 s | `sys.enc_hold` | `mute` |
| hold for 5 s | `sys.enc_long` | `wifi` |

| Action | What it does |
|---|---|
| `volume`, `bass`, `mid`, `treble`, `sub` | only for turning. One step is `sys.step_volume`, `sys.step_tone` or `sys.step_sub` |
| `bt_volume` | only for turning: the volume of the Bluetooth module, one AT command per step: `sys.bt_vol_up` or `sys.bt_vol_down` |
| `volume_both` | only for turning: `volume` and `bt_volume` together |
| `tone` | the knob changes bass, then mid, treble and then what `sys.enc_turn` says again, one further with each click. After 8 s without a turn it is back there, too |
| `source` | changes over between Bluetooth and AUX |
| `preset` | the next preset that was saved |
| `mute`, `wifi` | on and off |
| `at1`, `at2`, `at3` | send the AT command `sys.at1` ... `sys.at3` to the Bluetooth module, for example `set sys.at1 AT+PLAY` |
| `none` | nothing |

Example: `set sys enc_click1=at1 enc_hold=tone`. An action that the firmware cannot do is refused.

- **Volume of the Bluetooth module**: `set sys.enc_push_turn bt_volume` for turning while pressed, or `set sys.enc_turn volume_both` for both volumes with one knob. At first the commands are `AT+VUP` and `AT+VDN`; for another firmware of the module change them, for example `set sys.bt_vol_up <command>`. How much a step is, and whether the volume shown on the phone moves along, is up to the module. AUX does not go through it.
- Volume, tone and sub level belong to the device: they stay when the preset changes, and are stored 3 s after the last turn. If you set the gain of Sub Gain in the app, that of the presets counts again.
- Each click for `tone` answers with a short tone: low for bass, middle for mid, high for treble, two for back again. The music is 20 dB lower meanwhile. `sys.tone_db` is their level, -45 dB at first, -60 switches them off.
- With a double or triple click in use, a single click takes 0.3 s to act. `set sys enc_click2=none enc_click3=none` makes it immediate.
- With **tone potentiometers** (`USING_TONE_POTS`) bass, mid and treble are where the potentiometers stand: the middle is 0 dB, the ends are `sys.bass_min` and `sys.bass_max`, and so on. The encoder then has no tone, and one click mutes.

The status light answers (ESP32-S3):

| Light | Meaning |
|---|---|
| steady orange / green / blue | the knob changes bass / mid / treble |
| one white flash | back at the volume, or a command was sent |
| blue once, orange twice | source: Bluetooth, AUX |
| purple flashes | number of the preset |
| steady red | muted |
| two red flashes | not possible, for example no other preset saved |

### 9. If something is wrong

| Problem | Try |
|---|---|
| no device found | another USB cable or port, **Manual Selection**. On the ESP32-S3 it is the USB port of the chip itself |
| no device found with WiFi | is the computer in the same network? A device that does not reach its network opens `ESP32-DSP`. Guest networks often keep devices apart from each other |
| a firmware was only half written | install it again, the device does not start before that. If the chip does not answer: hold **BOOT**, press **RESET**, release **BOOT** |
| no sound | is the rate shown at the top? If not, there is no input clock. Otherwise look at Pre Gain, Post Gain and the source |
| no sub | switch of Sub Gain, drawing applied, way to **OUT SUB** complete |
| distorted when loud | lower Pre Gain or Post Gain, or add a Limiter between Post Gain and OUT |
| clicks or gaps | load of the cores near 100 %? Switch off or remove effects. The largest ones are shown by `graph` |
| the device restarts by itself | `sys.last_reset` in `sys` says why. After a crash, `crash` shows the record; keep it with the `firmware.elf` of that build, which turns the addresses into lines of the source |
| "The device does not answer" | the connection is there, but nothing comes back. After 15 seconds the app gives it up. Pull the USB cable out and in, or restart the device |
| the browser still shows the old app after an update | reload the page once. Firmware up to 2026-12-31 told the browser to keep it for 7 days |
| settings gone after a restart | press **SAVE** |
| no sound after a file was interrupted | connect again, the app switches the outputs back on. If it was closed meanwhile, switch off **Mute** in Post Gain and Sub Gain |

---

<a name="tiếng-việt"></a>

## Hướng Dẫn Sử Dụng (Tiếng Việt)

App điều khiển chạy dưới dạng ứng dụng trên máy tính (USB hoặc WiFi), hoặc trong trình duyệt mở địa chỉ của thiết bị (WiFi). Hai cách có giao diện giống nhau. Cách cài: [Bắt đầu](./getting-started.md#tiếng-việt).

### 1. Kết nối

**Connect via Serial (USB)** thử lần lượt các cổng cho đến khi có thiết bị trả lời. **Manual Selection** để tự chọn cổng.

**Connect via WiFi** liệt kê các thiết bị trong mạng, nếu chỉ có một thì kết nối luôn. **Search all addresses** dò lại kỹ hơn nhưng lâu hơn. Bạn cũng có thể tự nhập địa chỉ.

Mất kết nối WiFi thì app tìm lại thiết bị trong một phút rồi làm tiếp chỗ đang dở, kể cả những thay đổi chưa Apply. Trong trình duyệt thì app chờ đến khi thiết bị trở lại.

**Install firmware** nạp firmware cho chip, kể cả chip chưa có gì: [Firmware](#nap-firmware).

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
| tự đi một dây | bấm vào dây, rồi kéo một đoạn của nó. Trên điện thoại: chạm vào dây trước, rồi kéo |
| vẽ dây mới theo từng góc | bấm vào ngõ ra, bấm các góc ở chỗ trống, rồi bấm khối đích. **Cancel** hoặc Esc để thôi |
| để app tự đi lại một dây | bấm đúp vào dây, hoặc chọn dây rồi bấm **Auto wire** |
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
| nghe lần lượt hai bộ thiết lập | **Compare**, xem [A và B](#a-va-b) |

Khối mới thêm ở trạng thái tắt để chỉnh xong rồi mới bật. Riêng Gain, Crossover và Mixer bật sẵn.

**Dây tự đi** giữ nguyên đường khi bạn di chuyển khối, chỉ hai đầu dây chạy theo. Di chuyển cả hai khối ở hai đầu cùng lúc thì đường đi theo luôn. Nếu đường đó không còn hợp, ví dụ vì khối đã bị đổi chiều, app tự đi dây đó. Dây tự đi cũng có thể chạy phía sau khối khác. Đường đi thuộc về hình vẽ: **Apply** gửi nó đến thiết bị, preset và file đều lưu. Preset có dây như vậy thì firmware cũ hơn không đọc được. **Arrange** và **Factory** đi lại toàn bộ dây.

Các khối trượt đến chỗ mới sau Undo, Redo và Arrange, và khối nào vừa đổi thì sáng lên sau **Apply**. Nếu hệ điều hành đang đặt giảm chuyển động thì mọi thứ đổi ngay lập tức.

**Đường ra sub** có thể lấy tín hiệu sau bất kỳ khối nào của đường chính. Nên có một EQ low pass trên đường này, hoặc lấy tín hiệu từ ngõ ra Low của một Crossover, nếu không sub nhận cả dải tần. App sẽ cảnh báo khi thiếu.

Ngõ ra sub có hai kênh. Sơ đồ xuất xưởng có khối **Mono** trên đường này nên cả hai kênh đều là (L+R)/2. Xoá khối đó thì ngõ ra sub thành stereo: trái ra một kênh của DAC thứ hai, phải ra kênh kia. ESP32 đời cũ chỉ có một kênh ở đây và tự trộn thành mono.

**Crossover** có một ngõ ra cho mỗi dải: **Low**, **Mid** và **High**. Cần dải nào thì kéo dây từ ngõ ra đó; nếu kéo dây thả lên khối thì dây lấy ngõ ra gần nhất. Khi đặt khối vào đường chính thì High đi tiếp, đặt vào đường sub thì Low đi tiếp. Ngõ ra không có dây thì không nghe thấy ở đâu cả. Mid chỉ hiện khi chia [ba đường](./parameter-tuning.md#crossover-1); nếu bạn nối dây từ Mid trước lần **Apply** đầu tiên thì khối tự bắt đầu với ba đường. Giữ một ngõ ra nửa giây để đổi chỗ Low và High, giữ ngõ vào để chuyển các ngõ ra sang cạnh khác của khối. Với hệ 2.1 chia ba đường: nối Low vào **Mono**, còn Mid và High vào một Mixer đặt trước Post Gain. Hai ngõ vào của Mixer đó đặt 0 dB.

**Mixer** cộng các tín hiệu lại, để một phần nhạc đi theo đường khác, ví dụ một nhánh nén mạnh chạy song song với tín hiệu gốc. Đặt Mixer vào một dây rồi kéo thêm dây đến nó, tối đa bốn dây. Bảng chỉnh có công tắc, gain, đảo pha và [Sync delay](./parameter-tuning.md#mixer) cho từng ngõ vào, ngõ mới để sẵn -6 dB. Ngõ nào đã có trên thiết bị thì chỉnh là nghe thấy ngay, ngõ mới vẽ thì phải bấm **Apply**. ESP32 đời cũ không chạy được Mixer.

<a name="khoi-aux-in"></a>
**AUX IN** là [ngõ vào thứ hai](./getting-started.md#ngo-vao-thu-hai), chỉ có trong danh sách khi firmware hỗ trợ. Để nghe cả hai ngõ vào:

1. Kéo **Mixer** thả lên dây giữa IN và MM Gain.
2. Kéo **AUX IN** vào chỗ trống, rồi nối dây từ nó đến Mixer.
3. Bấm **Apply**. Bảng chỉnh của Mixer có gain và công tắc cho từng ngõ.

Ô **Source** phía trên hình vẽ chọn nghe Bluetooth hay AUX. Chọn là đổi ngay, và lựa chọn này thuộc về thiết bị chứ không thuộc hình vẽ hay preset. Trong CLI là `sys.source`, ở đó có thêm `mix` để nghe cả hai cùng lúc. Thiết bị mới thì phát Bluetooth.

- Hiệu ứng dành riêng cho một ngõ thì đặt trên dây từ ngõ đó đến Mixer. AUX IN cũng có thể vào ở đoạn sau của đường tín hiệu, hoặc chỉ ra sub.
- Khi thêm hoặc bỏ khối này, tiếng ngắt một lúc: ngõ vào tốn 17 KB bộ nhớ nên thiết bị chỉ mở khi hình vẽ có dùng. Không đủ bộ nhớ thì hình vẽ bị từ chối.
- Mute theo mức tín hiệu và tự tắt nguồn tính theo những ngõ vào đang được nghe.
- [Các âm báo](#am-bat-tat) luôn nghe được, chọn nguồn nào cũng vậy.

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
| Crossover | khối đang tắt nên ngõ ra nào cũng mang cả dải tần, hoặc Mid có dây trong khi khối chỉ chia hai đường |
| một nhân gần hết thời gian xử lý | tải trên 90 %, tiếng có thể bị ngắt |

<a name="a-va-b"></a>

#### A và B

Nút **Compare** phía trên hình vẽ giữ hai bộ thiết lập cạnh nhau, mỗi bộ có hình vẽ riêng. Lúc bắt đầu, A và B đều là những gì đang chạy.

1. Bấm **Compare**, rồi chỉnh những gì muốn thử. Đó là A, còn B vẫn như lúc đầu.
2. Bấm **B**, rồi **A**, bao nhiêu lần cũng được. Tiếng ngắt một chút trong lúc gửi thiết lập.
3. Bấm bên nào bạn thích hơn, rồi bấm **Compare** lần nữa. Bên đang chạy được giữ lại, bên kia mất. **Save** để lưu vào preset.

- Trong hai tiếng, tiếng nào to hơn thì hầu như lúc nào cũng có vẻ hay hơn. Vì vậy thiết bị đo độ to của cả hai rồi hạ bên to hơn xuống. Con số cho biết hạ bao nhiêu dB, và chỉ hiện khi đã nghe mỗi bên khoảng một giây. Tắt **Compare** thì không hạ gì nữa.
- Những gì bạn nạp hoặc chỉnh thuộc về bên đang chạy: nạp một preset trong lúc nghe B để so nó với A.
- **Copy A to B** làm cho bên kia giống hệt bên đang chạy, để thử bước tiếp theo.
- Khi hình vẽ còn thay đổi chưa Apply thì chưa chuyển A, B được.
- Âm lượng của thiết bị và cài đặt hệ thống không nằm trong A và B. Mất kết nối thì việc so sánh kết thúc, những gì đang chạy vẫn giữ nguyên.

### 3. Đồ thị EQ

![Bảng chỉnh của một EQ](./images/eq-panel.png)

| Muốn | Làm |
|---|---|
| thêm band | bấm đúp vào chỗ trống trên đồ thị, hoặc **Add band** |
| chỉnh tần số và gain | kéo điểm của band |
| chỉnh Q, hoặc ripple của Chebyshev | lăn chuột trên điểm đang chọn |
| đưa gain về 0 dB | bấm đúp vào điểm |
| nhập số chính xác, đổi loại filter hoặc độ dốc | dùng hàng của band đó |
| xem dải gain rộng hơn hoặc hẹp hơn | chọn mức phía trên thang dB, từ ±3 đến ±48 dB |
| làm bảng hoặc đồ thị lớn hơn | kéo thanh ở mép |

Mức này chỉ đổi cách hiển thị. Ở mức nào band cũng chỉnh được tối đa ±24 dB, band nằm ngoài phạm vi đang xem được vẽ thành mũi tên ở mép. Mức gain và các kích thước do trình duyệt hoặc app nhớ, không lưu trong thiết bị.

Mỗi hàng chỉ hiện những gì filter của nó có: gain và Q, độ dốc, hoặc ripple. Điểm của filter không có gain nằm yên ở 0 dB và chỉ kéo ngang được. Các loại filter được giải thích trong [Tham số](./parameter-tuning.md#eq-1).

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
- Đổi tần số lấy mẫu thì mọi thông số còn nguyên, kể cả phần chưa lưu.
- Hình vẽ chưa bấm Apply thì không được lưu.

MM Gain, mute, các cài đặt `sys` và cài đặt WiFi không nằm trong preset.

#### File

**Export** trong tab Schematic lưu sơ đồ và thông số của mọi khối thành một file trên máy, nội dung giống một preset. **Import** mở file đó.

- File vừa mở chỉ là bản nháp. Các khối có nhãn `from file` và chưa chỉnh được cho đến khi bấm **Apply**. **Undo** trả lại hình cũ.
- Hai ngõ ra im lặng trong lúc áp dụng file. Xong thì bấm **SAVE** để lưu vào preset.
- Undo sau khi đã Apply chỉ trả lại hình cũ, không trả lại thông số cũ. Muốn giữ thông số cũ thì Export trước.
- File của thiết bị có ngõ ra sub không dùng được cho thiết bị không có, và ngược lại.
- File là văn bản (JSON) nên sửa tay được. Giá trị ngoài phạm vi sẽ bị giới hạn lại, và app liệt kê những gì đã đổi hoặc bỏ qua.

### 5. Tab System

![Tab System](./images/system.png)

Tab này chứa những cài đặt của thiết bị, không thuộc preset nào. Tab chỉ hiện những gì thiết bị của bạn có. Mỗi thay đổi được lưu ngay vào thiết bị, dòng trạng thái ở dưới sẽ báo. Cài đặt bị đổi ở chỗ khác, trong CLI hay bằng núm xoay, cũng tự cập nhật ở đây.

| Nhóm | Nội dung |
|---|---|
| Input | chọn [nguồn](#khoi-aux-in), mức tín hiệu của từng ngõ vào, và ngưỡng **Quiet below** trên cùng thang đo: phần bên trái nút trượt được coi là im lặng, dùng cho mute, tự tắt nguồn và [âm Bluetooth](#am-bluetooth) |
| Mute | khi nào dùng ngõ mute và giữ bao lâu. **Output** cho biết lúc này đang mute hay không |
| Power button, Battery | giữ nút bao lâu, bao lâu không có nhạc thì tự tắt; số cell, dung lượng, điện trở shunt, và từ điện áp nào thì [Limiter](./parameter-tuning.md#limiter-1) bắt đầu giữ sức cho pin |
| Sounds | **Load** chọn file âm thanh và lưu 5 giây đầu, sau đó dùng được **Play** và **Remove**. Xem [Âm bật và âm tắt](#am-bat-tat) |
| Bluetooth | cách hỏi module xem thiết bị nào đang kết nối, và module đã trả lời gì |
| Encoder | mỗi [thao tác](#num-xoay) làm việc gì, mỗi nấc bao nhiêu dB, các lệnh AT gửi được |
| Tone controls | giới hạn của bass, mid, treble khi chỉnh bằng núm trên thiết bị hoặc màn hình |
| Test signal | phát sine, pink noise hoặc sweep thay cho nhạc, xem [Tín hiệu test](#tin-hieu-test) |
| Device | WiFi và [mật khẩu](#mat-khau), hai nhân, bảo vệ ngõ ra; đang chạy firmware nào, vì sao thiết bị khởi động và trước đó cái gì đã tắt nó; [sao lưu](#sao-luu). **Restart** và **Reset settings** phải bấm hai lần. Reset không động đến WiFi, pin và các âm đã lưu |

Bảng ở mục sau cho biết từng cài đặt có tác dụng gì. [Thông số ẩn](./parameter-tuning.md#thông-số-ẩn) của hiệu ứng chỉ có trong CLI.

<a name="sao-luu"></a>

#### Sao lưu

**Save backup** ghi cả năm preset kèm sơ đồ, phần đang chạy và các cài đặt của tab này vào một file. **Load backup** đưa chúng trở lại thiết bị, hoặc sang một thiết bị khác.

- Thiết bị chỉ cho biết preset đang chạy, nên app phải lần lượt mở từng preset. Trong lúc đó ngõ ra im lặng, xong thì mọi thứ trở lại như cũ.
- Không có trong file: các âm báo, âm lượng của núm xoay, tên và mật khẩu của các mạng WiFi.
- Những gì thiết bị không nhận được, ví dụ ngõ ra sub mà nó không có, sẽ được liệt kê khi xong.
- Mất kết nối giữa chừng thì kết nối lại, app sẽ đưa thiết bị về trạng thái ban đầu.

<a name="nap-firmware"></a>

#### Firmware

Nạp qua USB bằng app trên máy tính, hoặc [qua WiFi](#firmware-qua-wifi), dùng điện thoại cũng được.

**Qua USB:** nút **Install firmware** ở màn hình đầu tiên, hoặc nút **Install...** cạnh dòng **Firmware** trong tab System. Khi GitHub có bản mới hơn bản đang chạy trên thiết bị, một nút ở góc dưới bên phải sẽ báo.

![Nạp firmware](./images/firmware.png)

1. **Device**: cổng của thiết bị. **Check device** đọc xem trên chip có gì, thiết bị sẽ khởi động lại.
2. **Channel**: **Release** chỉ gồm các bản chính thức, **Pre-release** có thêm các bản thử. Khi chưa có bản chính thức nào thì app hiện các bản thử.
3. **Built for**: chip nào và gắn những gì, xem [Nạp bản release](./getting-started.md#nap-ban-release). Khi cập nhật thì giữ như cũ.
4. **Upgrade** giữ nguyên preset và cài đặt. **Fresh install** xoá sạch flash trước.
5. **Install**. Không rút thiết bị cho đến khi app báo xong. Sau đó app tự kết nối lại.

Có những bản không cài đè lên bản cũ được, vì flash được chia khác đi hoặc preset được lưu theo cách khác. App kiểm tra việc này trước khi thay đổi bất cứ thứ gì, liệt kê những gì sẽ mất và cho bấm **Save a backup**. Nạp xong, app hỏi có đưa bản sao lưu đó trở lại không.

**Âm thanh trong lúc nạp:** thiết bị giảm nhỏ dần rồi giữ ngõ mute và các chân data ở mức thấp cho tới khi firmware mới chạy. Cần ESP32-S3 cắm qua cổng USB có sẵn của nó, và firmware đang chạy phải mới hơn build 69. Nạp bằng PlatformIO cũng vậy. Các trường hợp khác thì những chân này thả nổi trong suốt lúc nạp, DAC có thể phát ra nhiễu dù không mở nhạc: hãy tắt ampli trước, hoặc gắn [hai điện trở](./getting-started.md#dien-tro-chong-re) để DAC luôn im.

**Khoá nguồn:** cắm qua cổng USB có sẵn của ESP32-S3 thì thiết bị vẫn giữ nguồn. Nếu qua chip USB-UART, và với ESP32 thường thì luôn luôn, khoá nguồn sẽ nhả: hãy giữ nút nguồn suốt lúc nạp, trừ khi cáp USB đã cấp nguồn cho board.

Nếu app báo chip không trả lời: giữ **BOOT**, nhấn **RESET**, thả **BOOT** rồi thử lại.

<a name="firmware-qua-wifi"></a>

**Qua WiFi:** dùng trình duyệt trên điện thoại hay máy tính, hoặc app trên máy tính. Cần firmware có WiFi, mới hơn build 70, và đã nạp qua USB một lần, vì từ bản đó flash được chia khác đi.

1. Mở trang của thiết bị, vào tab System, bấm **Install...** cạnh dòng **Firmware**.
2. Chọn phiên bản và loại board, hoặc bấm **Choose a file** để dùng file `_update.bin` có sẵn. Khi đang ở mạng do thiết bị phát, điện thoại thường không có internet: hãy tải file về trước.
3. Bấm **Install**. Trong lúc nạp không có tiếng. Cứ để trang mở, thiết bị khởi động lại rồi trang tự kết nối lại.

Preset và cài đặt còn nguyên. Nếu file bị hỏng, mất kết nối giữa chừng, hoặc firmware mới không chạy được bình thường, thiết bị dùng tiếp firmware cũ.

### 6. Tab CLI

Mọi thứ cũng làm được bằng lệnh. `help` liệt kê các lệnh, `help eq1` cho biết tham số của khối và phạm vi. Các lệnh thường dùng nằm trong [bảng ở phần tiếng Anh](#6-cli-tab).

- `graph add`, `graph connect`... chỉ là bản nháp, phải có `graph apply`.
- `graph add xover before post_gain` rồi `graph connect xover1.low mono` để [chia tần](./parameter-tuning.md#crossover-1): High đi tiếp vào Post Gain, Low ra sub.
- `graph add mix before drc` rồi `graph connect comp mix1` để trộn thêm tín hiệu sau Compander, `set mix1.in2 gain=-3` chỉnh ngõ vào thứ hai, `graph add comp before mix1.in2` đặt thêm khối vào nhánh đó.
- `graph add mix before menu_gain`, `graph add aux` rồi `graph connect aux mix1` để trộn [ngõ vào thứ hai](#khoi-aux-in) với ngõ thứ nhất, `set sys.source aux` để chỉ nghe ngõ thứ hai.
- `graph remove mono` cho ngõ ra sub thành stereo, `graph name eq3 Loa trước` đặt tên cho khối.
- `set eq1.b2 type=lp_bw slope=24 freq=90` đặt band 2 thành low pass Butterworth 24 dB mỗi octave.
- `set comp.k2 level=-50 gain=6 width=6` đặt điểm thứ hai trên đường cong của Compander, `set comp.k2 off` bỏ điểm đó.
- `get bassenh1.adv` xem, `set bassenh1.adv.gate -100` chỉnh [thông số ẩn](./parameter-tuning.md#thông-số-ẩn) của hiệu ứng, chỉ có trong CLI. `set bassenh1.adv factory` trả về giá trị xuất xưởng. Với hằng số của thuật toán, CLI cảnh báo trước rồi chờ bạn gõ `yes`.
- `test sine freq=1000` phát [tín hiệu test](#tin-hieu-test) thay cho nhạc, `test stop` để dừng.
- `password set <mật khẩu>` đặt [mật khẩu](#mat-khau) cho app kết nối qua WiFi, `password off` để bỏ.
- `sound` xem, `sound startup load` nạp [âm bật và âm tắt](#am-bat-tat), `sound connect load` nạp [âm Bluetooth](#am-bluetooth), `sound source_aux load` nạp [âm đổi nguồn](#am-doi-nguon).
- `crash` cho biết thiết bị đã ghi lại gì khi firmware bị crash: task, lý do, RAM nội còn trống và các địa chỉ. Hãy xem trước khi tắt nguồn: core dump còn lại sau đó không phải lúc nào cũng ghi được. `crash forget` xoá bản ghi đó.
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
| `sys.startup_db`, `sys.shutdown_db`, `sys.connect_db`, `sys.disconnect_db`, `sys.pairing_db`, `sys.source_db` | âm lượng của [âm bật, âm tắt](#am-bat-tat), [âm Bluetooth](#am-bluetooth) và [âm đổi nguồn](#am-doi-nguon), -60 đến 0 dB |
| `sys.pairing_s` | số giây giữa hai lần phát [âm chờ kết nối](#am-bluetooth), tối đa 300. 0 = chỉ phát một lần |
| `sys.bt_query`, `sys.bt_connected` | cách hỏi module Bluetooth xem có thiết bị nào đang kết nối, xem [Âm Bluetooth](#am-bluetooth) |
| `sys.source` | nghe nguồn nào: `bt`, `aux` hoặc `mix`. Chỉ có khi firmware có [ngõ vào thứ hai](#khoi-aux-in) |
| `sys.enc_turn` ... `sys.enc_long`, `sys.at1` ... `sys.at3`, `sys.bt_vol_up`, `sys.bt_vol_down`, `sys.tone_db` | [núm xoay](#num-xoay) của thiết bị không có màn hình |
| `sys.bass_min`, `sys.bass_max`, `sys.mid_min`, `sys.mid_max`, `sys.treble_min`, `sys.treble_max` | giới hạn của bass, mid, treble khi chỉnh bằng núm trên thiết bị hoặc màn hình: thấp nhất -24 đến 0, cao nhất 0 đến 24 dB, ban đầu ±16 |
| `sys.step_volume`, `sys.step_tone`, `sys.step_sub` | mỗi nấc của núm xoay là bao nhiêu dB, 0.1 đến 6. Ban đầu là 2, 1 và 1 |
| `sys.batt_cells`, `sys.batt_mah`, `sys.batt_shunt` | pin: số cell nối tiếp, dung lượng, điện trở shunt của INA226. Chỉ có khi thiết bị gắn INA226 |
| `sys.batt_limit_v` | pin: dưới điện áp này mỗi cell, [Limiter](./parameter-tuning.md#limiter-1) nào có đặt **Low battery cut** sẽ hạ Ceiling, 3.6 đến 4.2 V, ban đầu 3.8. 3.6 = không bao giờ. `sys.batt_limit` cho biết đang hạ đến đâu |

`sys defaults` đưa về mặc định, trừ WiFi và pin. `reboot` khởi động lại thiết bị.

<a name="tin-hieu-test"></a>

#### Tín hiệu test

Dùng để kiểm tra dây và loa, hoặc để đo. Tín hiệu thay chỗ cho nhạc đến khi kết thúc. Bấm **Start** và **Stop** trong tab System, hoặc gõ lệnh:

| Lệnh | Phát |
|---|---|
| `test sine freq=50 level=-30` | một âm đều |
| `test pink out=left` | pink noise, chỉ bên trái |
| `test sweep from=20 to=20000 sec=10` | một âm chạy từ thấp lên cao, một lần |
| `test stop` | trở lại nhạc |

- `out` là `both`, `left`, `right` hoặc `sub`. Ngõ ra sub phải đang bật.
- `at=input` cho tín hiệu đi qua âm lượng và mọi hiệu ứng như nhạc. `at=output` đưa thẳng ra ngõ ra, với `out=sub` thì luôn như vậy. Khi đó âm lượng của thiết bị không có tác dụng: **hãy bắt đầu ở mức nhỏ**. Không ghi `level` thì là -20 dB ở ngõ vào và -40 dB ở ngõ ra.
- `level` là đỉnh của âm. Pink noise có cùng công suất với âm cùng level nhưng đỉnh cao hơn, nên chỉ đặt được tới -12 dB. Không ghi `sec` thì sine phát 30 giây, pink noise 60 giây, sweep 10 giây; dài nhất là 600 giây.
- Kiểm tra trái phải có bị ngược không: `test pink out=left`. Tìm chỗ bị rung: cho sweep chậm từ 20 đến 200 Hz.
- Âm cao ở mức lớn có thể làm cháy loa treble.
- Tín hiệu dừng khi mất clock, khi đổi tần số lấy mẫu hoặc khi tắt thiết bị.

### 7. WiFi

Cần firmware không có `ONLY_SERIAL`. WiFi tắt cho đến khi bật bằng `wifi on`.

1. Thiết bị phát mạng `ESP32-DSP`, mật khẩu `dsp12345`. Vào mạng đó rồi mở `http://192.168.4.1` hoặc `http://esp32-dsp.local`.
2. Muốn dùng mạng nhà: mở cài đặt WiFi trong app (📶 ở phía trên), chọn mạng và nhập mật khẩu. **Other network...** dành cho mạng ẩn tên. Thiết bị kết nối, lưu preset hiện tại và khởi động lại sau 5 giây. App hiện địa chỉ mới và tự nối tới đó, khi máy tính hoặc điện thoại của bạn cũng đã vào mạng này. Ngoài địa chỉ còn dùng được `http://esp32-dsp.local`.
3. Nếu trong 10 giây sau khi khởi động không vào được mạng đó, thiết bị phát lại mạng `ESP32-DSP`.

WiFi khởi động sau cùng và chỉ dùng phần bộ nhớ mà âm thanh để lại. Nếu sơ đồ hiệu ứng lớn quá thì WiFi không bật, mọi thứ khác vẫn chạy: tab System, lệnh `sys` và màn hình sẽ báo `not enough memory`. Khi đó bỏ bớt khối trong sơ đồ (AUX IN tốn nhiều nhất) rồi bật WiFi lại.

Khi thiết bị đang cắm USB và đã vào mạng nhà, nút **Connect over WiFi** ở cùng trang chuyển sang dùng không cần cáp.

Tên và mật khẩu của mạng do thiết bị phát đổi được ở cùng trang này.

<a name="mat-khau"></a>

#### Mật khẩu

Nếu không đặt, ai ở trong mạng cũng mở được trang và chỉnh được mọi thứ. Đặt trong tab System, nhóm **Device**, dòng **Password over WiFi**, hoặc gõ `password set <mật khẩu>`, dài từ 4 đến 64 ký tự. Từ đó mỗi trình duyệt hay app mới sẽ bị hỏi một lần rồi được nhớ. Những máy khác đang kết nối lúc đó cũng bị hỏi.

- Trình duyệt nhớ theo địa chỉ dùng để mở trang: `esp32-dsp.local` và `192.168.1.50` mỗi nơi hỏi một lần. Cửa sổ ẩn danh thì lần nào cũng hỏi.
- Nhập sai phải chờ 2 giây, sai từ lần thứ năm liên tiếp phải chờ 30 giây.
- Muốn một máy đã được nhớ không vào được nữa thì đặt mật khẩu mới.
- Quên mật khẩu: cắm USB, kết nối kiểu này không bao giờ bị hỏi, rồi bấm **Remove** hoặc gõ `password off`.
- Mật khẩu ngăn người khác trong mạng chỉnh thiết bị của bạn, nhưng kết nối không được mã hoá: ai thu được sóng WiFi đúng lúc bạn đặt mật khẩu thì vẫn vào được. Nếu lo điều này, hãy đặt qua USB.

### 8. Nút, đèn và màn hình

Tuỳ board, xem [pin_config.h](../include/pin_config.h).

**Nút nguồn**: giữ một giây để bật, giữ 5 giây rồi thả ra để tắt. Sau 30 phút không có nhạc hoặc không có clock ngõ vào thì thiết bị tự tắt, kể cả khi app đang kết nối. Ba khoảng thời gian này là `sys.power_on_ms`, `sys.power_off_ms` và `sys.auto_off_min`. Tất cả cần [mạch chốt nguồn](./getting-started.md#mach-chot-nguon) trên board. Nếu không có mạch này, hoặc đang cấp nguồn bằng USB, thì chip ngủ và cổng USB của nó biến mất: nhấn nút nguồn hoặc reset để đánh thức.

Lệnh `sys` cũng cho biết vì sao thiết bị khởi động (`sys.last_reset`), trước đó cái gì đã tắt nó (`sys.last_off`) và clock ngõ vào đầu tiên đến sau khi khởi động bao lâu (`sys.first_clock`).

<a name="am-bat-tat"></a>
**Âm bật và âm tắt** (ESP32-S3 có flash 16 MB). Trong tab System, nhóm **Sounds**, hoặc trong tab CLI:

| Lệnh | Tác dụng |
|---|---|
| `sound` | xem đang lưu âm nào |
| `sound startup load` | chọn file âm thanh (WAV, MP3 và các loại trình duyệt đọc được), lưu 5 giây đầu. Nhạc vẫn phát trong lúc gửi, và dừng vài giây trong lúc lưu |
| `sound shutdown load` | tương tự, cho lúc tắt |
| `sound startup play`, `sound startup remove` | phát thử, xoá |
| `set sys.startup_db -20`, `set sys.shutdown_db -20` | âm lượng, ban đầu là -45 dB |

- Mọi âm và tiếng bíp của thiết bị ra thẳng ngõ ra main, sau các hiệu ứng: âm lượng, preset và sơ đồ không làm thay đổi chúng, chỉ có mức riêng của từng âm. 0 dB là to nhất mà thiết bị phát được, nên hãy tăng từng ít một. Không có crossover hay Limiter nào bảo vệ loa khỏi các âm này, và sub không phát chúng.
- Âm lượng để "Silent" thì các âm này vẫn nghe được.
- Mức chỉnh ở firmware đến ngày 2026-12-31 tính trước âm lượng. Sau khi nạp bản mới, mức nào lớn hơn -45 dB sẽ bắt đầu lại từ -45 dB.
- Cần có clock của nguồn phát. Nếu trong 10 giây sau khi bật không có clock, hoặc lúc tắt không có clock, thì không có âm.
- Âm bật chỉ phát khi bật máy, không phát sau `reboot`. Nếu bị ngắt vì đổi tần số lấy mẫu, ví dụ lúc điện thoại kết nối, âm này được phát lại từ đầu.
- Khi tắt, nhạc nhỏ dần rồi mới tới âm tắt. Hết pin thì tắt ngay, không có âm.

<a name="am-doi-nguon"></a>
**Âm đổi nguồn** (ESP32-S3 có flash 16 MB và [ngõ vào thứ hai](#khoi-aux-in)): một âm cho Bluetooth, một âm cho AUX.

| Lệnh | Tác dụng |
|---|---|
| `sound source_bt load`, `sound source_aux load` | lưu 5 giây đầu của file. `play` và `remove` như trên |
| `set sys.source_db -20` | âm lượng của cả hai, ban đầu là -45 dB |

- Âm phát khi đổi nguồn, dù đổi bằng app, CLI hay núm xoay. Nhạc nhỏ đi 20 dB cho tới khi hết âm. Đổi tiếp thì âm trước dừng lại.
- `mix` không có âm, và khi hình vẽ không có AUX IN thì cũng không có.

<a name="am-bluetooth"></a>
**Âm Bluetooth** (ESP32-S3 có flash 16 MB, và module nhận lệnh AT): một âm khi có thiết bị kết nối, một âm khi thiết bị ngắt kết nối, một âm lặp lại trong lúc chờ điện thoại kết nối.

| Lệnh | Tác dụng |
|---|---|
| `sound connect load`, `sound disconnect load`, `sound pairing load` | lưu 5 giây đầu của file. `play` và `remove` như trên |
| `set sys.connect_db -20`, `set sys.disconnect_db -20`, `set sys.pairing_db -20` | âm lượng, ban đầu là -45 dB |
| `set sys.pairing_s 10` | số giây từ lúc hết âm chờ kết nối tới lần phát sau, tối đa 300. 0 = chỉ phát một lần |
| `set sys.bt_query AT+GRBN` | lệnh dùng để hỏi thiết bị đang kết nối |
| `set sys.bt_connected +REMOTE_NAME` | đoạn chữ có trong câu trả lời khi có thiết bị kết nối |
| `sys` | `sys.bt_device` cho biết module trả lời gì lần gần nhất |

Module không tự báo khi có thiết bị kết nối hay ngắt, nên ESP32 phải hỏi. Mỗi firmware của module có lệnh riêng: thử lệnh của bạn bằng `atcmd <lệnh>`, một lần khi có thiết bị và một lần khi không có, rồi lấy đoạn chữ chỉ xuất hiện khi có thiết bị. Mỗi đoạn dài tối đa 48 ký tự.

- Khi chưa có thiết bị nào, mỗi giây hỏi một lần. Khi đã có, chỉ hỏi lúc tín hiệu nhỏ hơn `sys.mute_db` được một giây, nên không bao giờ hỏi trong lúc phát nhạc. Nếu chưa nạp âm nào trong ba âm này thì không hỏi.
- Thiết bị được coi là đã ngắt sau hai lần trả lời liên tiếp không có thiết bị. Không trả lời thì không thay đổi gì.
- Thiết bị thứ hai kết nối trong lúc thiết bị thứ nhất vẫn còn thì không có âm.
- Âm chờ kết nối phát sau khi không còn thiết bị nào khoảng 3 giây, chỉ khi nguồn đang chọn là Bluetooth. Nhạc nhỏ đi 20 dB trong lúc âm phát. Âm dừng ngay khi có thiết bị kết nối, hoặc sau 3 phút không có ai. Chọn lại nguồn Bluetooth thì âm phát lại.
- Module chỉ cho biết là không có thiết bị nào kết nối, không cho biết lúc này điện thoại có tìm thấy nó hay không.
- Nếu lúc kết nối bị đổi tần số lấy mẫu, âm bị ngắt giữa chừng sẽ được phát lại từ đầu. Khi vừa bật máy, âm bật phát xong rồi mới tới âm kết nối.
- Nhạc của thiết bị vừa kết nối chờ âm kết nối phát xong mới vào. Nếu module vẫn báo không có thiết bị, hoặc không trả lời, thì chậm nhất sau 3 giây sẽ nghe thấy nhạc. Chưa nạp âm kết nối thì nhạc không phải chờ.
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

<a name="man-hinh"></a>
**Màn hình** (ESP32-S3, `USING_DISPLAY`, cách nối dây ở [Nối dây](./getting-started.md#noi-man-hinh)), dùng với núm xoay, cảm ứng hoặc cả hai. Ảnh các trang: [phần tiếng Anh](#display).

| | Núm xoay | Ngón tay |
|---|---|---|
| âm lượng | vặn ở trang đầu | kéo lên hoặc xuống |
| bass, mid, treble | nhấn tới khi dải cần chỉnh có màu cam rồi vặn. Sau 8 giây sẽ về lại âm lượng | kéo điểm trên đường cong |
| mở menu | giữ | nút ba gạch |
| chọn, mở, bật tắt | vặn rồi nhấn | chạm |
| đổi một giá trị | nhấn, vặn, nhấn. Vặn nhanh thì nhảy xa hơn | chạm vào dòng, rồi chạm hoặc giữ − và + |
| quay lại | giữ | chạm vào tiêu đề |

- Trang đầu: âm lượng đi từ 0 ("Silent") đến 32 (0 dB), mỗi đơn vị là 2 dB. Nếu đổi `sys.step_volume` thì số có thể lẻ. Bass, mid, treble vẫn tính bằng dB.
- Đường cong là bass, mid, treble, cao thấp theo âm lượng. Phần tô màu bên dưới là nhạc đang vào, từ 20 Hz bên trái đến 20 kHz bên phải, có cộng tone. Chỗ to nhất luôn nằm sát dưới đường cong, kể cả khi nguồn nhỏ: màn hình cần vài giây để quen với mức mới. Tắt **Settings > Spectrum** thì chỉ còn một mức chung cho cả dải. Đoạn màu đỏ là chỗ âm lượng cộng với tone vượt 0 dB.
- Đường cong, khung quanh dòng đang chọn và danh sách trượt đến chỗ mới. Âm thanh và con số thì đổi ngay, và cứ vặn tiếp mà không cần chờ.
- **Effects** gồm mọi khối đang chạy, cả khối bạn thêm và mixer, theo thứ tự trong hình vẽ và đúng tên bạn đặt. Khối chỉ dùng cho sub có màu tím. Trang của compressor và limiter có đường cong, mức đang vào và mức đang giảm.
- Thông số ẩn và hình vẽ chỉ sửa được trong app.
- **Presets** nạp preset, hoặc lưu bằng **Save**. Âm lượng và tone không nằm trong preset.
- **Settings**: độ sáng, spectrum, WiFi, pin và thông tin của thiết bị. Trang WiFi có mã QR: khi thiết bị tự phát WiFi thì quét để kết nối, khi thiết bị ở trong mạng nhà bạn thì quét để mở app.
- Cảm ứng điện trở (XPT2046) phải hiệu chỉnh một lần: lần chạm đầu tiên mở trang có bốn dấu cộng. **Settings > Touch panel** mở lại trang đó, nhấn núm xoay hoặc 20 giây không chạm thì nó đóng.
- Bậc của núm xoay và giới hạn của tone chỉnh trong tab System, mục **Tone controls**.

<a name="num-xoay"></a>
**Núm xoay không cần màn hình** (`USING_ENCODER`, cách nối dây ở [Nối dây](./getting-started.md#num-xoay-va-chiet-ap)). Mỗi thao tác được gán một việc, đổi được trong tab System hoặc trong CLI:

| Thao tác | Cài đặt | Ban đầu |
|---|---|---|
| vặn | `sys.enc_turn` | `volume` |
| nhấn giữ và vặn | `sys.enc_push_turn` | `sub` |
| nhấn 1 / 2 / 3 lần | `sys.enc_click1` / `click2` / `click3` | `tone` / `source` / `preset` |
| giữ 1 giây | `sys.enc_hold` | `mute` |
| giữ 5 giây | `sys.enc_long` | `wifi` |

| Việc | Tác dụng |
|---|---|
| `volume`, `bass`, `mid`, `treble`, `sub` | chỉ gán được cho thao tác vặn. Mỗi nấc là `sys.step_volume`, `sys.step_tone` hoặc `sys.step_sub` |
| `bt_volume` | chỉ gán được cho thao tác vặn: âm lượng của module Bluetooth, mỗi nấc gửi một lệnh AT: `sys.bt_vol_up` hoặc `sys.bt_vol_down` |
| `volume_both` | chỉ gán được cho thao tác vặn: `volume` và `bt_volume` cùng lúc |
| `tone` | mỗi lần nhấn, núm chuyển sang chỉnh bass, mid, treble rồi về lại việc đặt ở `sys.enc_turn`. Không vặn trong 8 giây thì cũng tự về |
| `source` | đổi qua lại giữa Bluetooth và AUX |
| `preset` | preset kế tiếp đã được lưu |
| `mute`, `wifi` | bật và tắt |
| `at1`, `at2`, `at3` | gửi lệnh AT đặt ở `sys.at1` ... `sys.at3` đến module Bluetooth, ví dụ `set sys.at1 AT+PLAY` |
| `none` | không làm gì |

Ví dụ: `set sys enc_click1=at1 enc_hold=tone`. Việc nào firmware không làm được thì bị từ chối.

- **Âm lượng của module Bluetooth**: `set sys.enc_push_turn bt_volume` để chỉnh khi nhấn giữ và vặn, hoặc `set sys.enc_turn volume_both` để một núm chỉnh cả hai âm lượng. Ban đầu hai lệnh là `AT+VUP` và `AT+VDN`; firmware khác của module thì đổi lại, ví dụ `set sys.bt_vol_up <lệnh>`. Mỗi nấc to nhỏ bao nhiêu, và mức hiện trên điện thoại có chạy theo không, là do module. AUX không đi qua âm lượng này.
- Âm lượng, bass, mid, treble và mức sub thuộc về thiết bị: đổi preset vẫn giữ nguyên, và được lưu 3 giây sau lần vặn cuối. Nếu chỉnh gain của Sub Gain trong app thì mức sub lại theo preset.
- Mỗi lần nhấn để đổi `tone` có một tiếng ngắn báo lại: trầm là bass, vừa là mid, cao là treble, hai tiếng là đã về lại như cũ. Trong lúc đó nhạc nhỏ đi 20 dB. `sys.tone_db` là âm lượng của các tiếng này, ban đầu -45 dB, đặt -60 là tắt.
- Khi có dùng nhấn 2 hoặc 3 lần, nhấn 1 lần phải chờ 0.3 giây mới có tác dụng. `set sys enc_click2=none enc_click3=none` thì có tác dụng ngay.
- Có **chiết áp bass, mid, treble** (`USING_TONE_POTS`) thì ba mức này theo vị trí chiết áp: chính giữa là 0 dB, hai đầu là `sys.bass_min` và `sys.bass_max`, mid và treble cũng vậy. Khi đó núm xoay không chỉnh âm sắc nữa, và nhấn 1 lần là mute.

Đèn trạng thái báo lại (ESP32-S3):

| Đèn | Ý nghĩa |
|---|---|
| sáng cam / xanh lá / xanh dương | núm đang chỉnh bass / mid / treble |
| nháy trắng một lần | đã về lại âm lượng, hoặc đã gửi lệnh |
| xanh dương 1 lần, cam 2 lần | nguồn: Bluetooth, AUX |
| nháy tím | số lần nháy là số preset |
| sáng đỏ | đang mute |
| nháy đỏ hai lần | không làm được, ví dụ chưa lưu preset nào khác |

### 9. Khi có vấn đề

| Vấn đề | Thử |
|---|---|
| không tìm thấy thiết bị | đổi cáp hoặc cổng USB, dùng **Manual Selection**. Với ESP32-S3 phải cắm vào cổng USB của chính con chip |
| tìm bằng WiFi không thấy thiết bị | máy tính có ở cùng mạng không? Thiết bị không vào được mạng của nó sẽ phát mạng `ESP32-DSP`. Mạng dành cho khách thường không cho các máy thấy nhau |
| nạp firmware bị ngắt giữa chừng | nạp lại, trước đó thiết bị không khởi động được. Nếu chip không trả lời: giữ **BOOT**, nhấn **RESET**, thả **BOOT** |
| không có tiếng | phía trên có hiện tần số không? Không có là mất clock ngõ vào. Nếu có thì xem Pre Gain, Post Gain và nguồn phát |
| sub không có tiếng | công tắc của Sub Gain, đã bấm Apply chưa, đường đến **OUT SUB** có liền không |
| méo khi mở lớn | giảm Pre Gain hoặc Post Gain, hoặc thêm Limiter vào giữa Post Gain và OUT |
| tiếng lách tách hoặc bị ngắt | tải của nhân có gần 100 % không? Tắt hoặc bỏ bớt hiệu ứng, lệnh `graph` cho biết khối nào nặng nhất |
| thiết bị tự khởi động lại | `sys.last_reset` trong lệnh `sys` cho biết vì sao. Nếu là crash thì lệnh `crash` hiện bản ghi; hãy giữ nó cùng file `firmware.elf` của đúng bản build đó để đổi các địa chỉ ra dòng code |
| "The device does not answer" | cổng vẫn mở nhưng thiết bị không trả lời. Sau 15 giây app sẽ bỏ kết nối. Rút cáp USB rồi cắm lại, hoặc khởi động lại thiết bị |
| nạp firmware mới mà trình duyệt vẫn hiện app cũ | tải lại trang một lần. Firmware đến ngày 2026-12-31 bảo trình duyệt giữ trang trong 7 ngày |
| mất thông số sau khi khởi động lại | bấm **SAVE** |
| mất tiếng sau khi việc áp dụng file bị ngắt giữa chừng | kết nối lại, app sẽ bật ngõ ra trở lại. Nếu lúc đó app đã bị đóng thì tắt **Mute** trong Post Gain và Sub Gain |

# Hardware: ESP32-S3 + BTM395 amplifier board

[Tiếng Việt](README.vi.md)

2.1 amplifier with Bluetooth on one board, 100 x 90 mm, 4 layers, parts on the top side only. KiCad 10.

> **Nothing here has been built or measured.** The schematic and the board passed the checks of KiCad and were compared with the data sheets, no more. Order a few boards, and bring them up step by step as described below.

| Version | DAC for left and right | Folder |
|---|---|---|
| `pcm5102a` | PCM5102A | `esp32s3-btm395-mini-pcm5102a` |
| `es9018k2m` | ES9018K2M, balanced into the amplifier, own 49.152 MHz clock | `esp32s3-btm395-mini-es9018k2m` |

The sub channel has a PCM5102A in both. The ES9018K2M runs on its values after reset; the firmware has no driver for it.

## What is on it

| Block | Parts |
|---|---|
| Battery | 2S or 3S Li-ion, 15 A fuse, reverse polarity protection, INA226 with 5 mOhm |
| Charger | IP2326 with its own USB-C, about 1.2 A |
| Supplies | HT7178 boost to 19.3 V for the amplifiers, 5 V buck, AP2112K-3.3 regulators behind it: one for the ESP32 alone (`3V3_ESP`), one for display, encoder, ADC and battery monitor (`3V3`), separate ones for DAC and module |
| Power latch | button on J101, GPIO 38 and 39 as in the firmware |
| Control | ESP32-S3-WROOM-1-N16R8 with USB-C |
| Bluetooth | SJR-BTM395 (QCC3095) with USB-C, antenna on an IPEX connector |
| Input | PCM1808 for AUX, clocked by the module (MCLK) |
| Amplifiers | 2 x TPA3118D2: one BTL for left and right, one PBTL for the sub |

The pins of the ESP32 are those of `include/pin_config.h`.

## Connectors

| | Signal, pin 1 first |
|---|---|
| J1 | battery +, middle tap (2S only), battery - |
| J2, J3, J7 | USB-C: charger, ESP32, Bluetooth module |
| J4 encoder | 3V3, GND, A, B, SW |
| J5 display or potentiometers | 3V3, GND, IO10 (CS), IO9 (DC), IO46 (RESET), IO11 (SDI), IO12 (SCK), IO3 (LED), SDA, SCL |
| J6 touch | T_CLK (IO12), T_CS (IO17), T_DIN (IO11), T_DO (IO14): for a display with an XPT2046, in the order of its pins. T_IRQ stays open |
| J8 | IPEX, Bluetooth antenna |
| J9 | play button |
| J11 AUX | L, GND, R; full scale at about 1.6 Vrms |
| J12, J13, J14 | speakers left, right, sub: -, + |
| J101 | power button |
| J102 | 100k thermistor of the battery, see R of the charger |

Never connect a speaker wire to GND: all outputs are bridged.

## Jumpers

| | |
|---|---|
| JP101 | open = 2S (8.4 V), bridged = 3S (12.6 V). **Set it before a battery is connected** |
| JP501 | what the play button connects PIO2 to: GND or 3V3. Open when delivered, since the level the module wants is not known |

Test points: TP501 PIO36, TP502 PIO37, TP503 SYS_CTRL, TP504 reset of the module.

## Settings of the firmware

In the CLI: `set sys.batt_shunt 5`, `set sys.batt_cells 2` (or 3). In the build: `USING_AUX_IN`, `USING_SUB_OUT`, `USING_AT_COMMAND_FOR_BT`, `USING_BATTERY_MON`, `MUTE_PIN` 8 (low = muted).

The factory setting is 5 cells: set the right number within the first minute on battery, or the battery monitor switches the device off.

## Mute and noise

- The amplifiers are muted by their own supply: R704 pulls their MUTE pins up to PVCC, and GPIO 8 (`MUTE` high) has to hold them down while music plays. So they are silent while the ESP32 starts, and stay silent when the 3.3 V is gone and PVCC still runs down.
- R709 and C730 slow the edge at these pins down to about 2 V/ms; the TPA3118D2 allows 10 V/ms.
- The PCM1808 gets its 5 V through a filter of 22 ohm and 22 uF: R615 and C621 (`pcm5102a`), R613 and C624 (`es9018k2m`).

All of this is calculated, not measured.

## Large capacitors

| | Fitted | Room for |
|---|---|---|
| C310, input of the boost | 2200 uF 25 V | 12.5 mm, leads 5 mm |
| C318, output of the boost | 470 uF 35 V | 10 mm, leads 5 mm |
| C712, supply of the left and right amplifier | 220 uF 35 V | 10 to 16 mm, leads 5 or 7.5 mm, up to 2200 uF |
| C716, C814, supplies of the amplifiers | 220 uF 35 V | 8 mm, leads 3.5 mm |

- C712 has three holes: + is the square pad, both others are GND.
- **Begin with 220 uF at C712.** The data sheet of the HT7178 recommends 1000 uF at most at its output, and the board has 1130 uF already. Fit 2200 uF only after the load step (step 3 below) looks good, and change C302 from 47 nF to 470 nF with it: the boost then starts about ten times slower, else it draws an estimated 10 A from the battery while it charges the capacitor.
- C310 may be large without that: it stands in front of the boost.
- Take capacitors with low impedance for 105 °C, such as Nichicon HE.

## Heat

- The TPA3118D2 gives its heat to the board. Two frames of 20 x 20 mm on the bottom, free of leads, mark where a heat sink goes. **Use a thermal pad that insulates**; the board needs spacers higher than the heat sink.
- The TPA3116D2 fits the same pads, but its heat sink goes on top of the chip, between two tall capacitors.
- Boost converter and amplifiers get hot at high level for a long time. How hot has to be measured.

## Bringing it up

1. Without battery and speakers: 5 V on J3. Check V3IN, 3V3 (TP102), 3V3A and 3V3_ESP (at C401, it has no test point), then flash the firmware.
2. Laboratory supply with a current limit of 0.5 A at J1, 7.4 V. Hold the power button; check 5 V (TP101), then PVCC (TP104): 19.3 V, never above 20 V.
3. Load step at PVCC, 0.5 A to 2 A, with an oscilloscope: the compensation of the boost converter is only calculated.
4. Load resistors of 8 ohm instead of speakers, low level, look for noise and DC. Switch it on and off a few times and look for a pop at the outputs.
5. Then speakers, then a battery with its own protection.

## Not certain yet

- Which of PIO36 and PIO37 receives: fitted for PIO36 = RX. If AT commands get no answer, move the two 1k resistors to the free places beside them (R510, R511).
- The level of the play button (JP501), and whether SYS_CTRL needs the start pulse it gets.
- Whether MCLK of the module is 256, 384 or 512 fs at every rate. If not, the PCM1808 gives no signal.
- The charger has one middle tap and balances a 2S pack only. A 3S pack must balance itself. 4S does not work.
- The boost converter is limited to 12 A at its input: estimated 55 W with an empty 2S pack, 98 W with 3S, for all three channels together.
- The MODE pin of the boost converter is open, so it skips pulses at light load. That saves battery, but its ripple can come down into the audible range. With MODE at GND it keeps its frequency. Not decided yet.
- Antenna of the ESP32: it stands about 6 mm over the edge of the board. Keep metal and cables away from it.

## Files for the manufacturer

`gerber/<version>/` Gerber and drill files, `<version>-bom.csv` parts, `<version>-position.csv` positions as KiCad writes them, `<version>-cpl.csv` the same for an assembler (only parts that are fitted, same origin as the Gerber files), `<version>.pdf` schematic, `<version>-assembly.pdf` where each part goes. Order: 4 layers, 1.6 mm, copper 1 oz outside (2 oz helps the power part), smallest hole 0.3 mm, smallest track 0.15 mm. Where the parts stand close together, 50 to 60 small ones have no name on the board: look them up in the assembly drawing. The angles in the CPL file are those of KiCad. Some assemblers count them differently for some packages: check pin 1 of every IC, diode, transistor and the LED in their preview. Capacitors without a mark: X7R, 25 V or more. The BTM395 has to be dried before soldering, see its data sheet.

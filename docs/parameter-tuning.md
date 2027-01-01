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
- Post Gain is the last block, but for a [Limiter](#limiter) behind it. Without one, what is louder than full scale is cut off.
- Mono sends (L+R)/2 to both sides. The Mono block of the drawing does the same and has nothing to set.
- The switch of Sub Gain turns the sub output on and off. Phase invert helps when sub and speakers cancel each other around the crossover: use the setting with more bass.
- MM Gain is the volume of the display and has no settings here. At "Silent" 1/100000 of the music (-100 dB) is left, which nobody hears: a PCM5102A that gets only zeros switches its output off, with a click.

### Mixer

Adds up to four signals (`mix1`, ...). Every connected input has:

| Parameter | CLI, input 2 | Range | New input |
|---|---|---|---|
| On | `mix1.in2.enabled` | on / off | on |
| Gain | `mix1.in2.gain` | -60 to 24 dB | -6 |
| Phase invert | `mix1.in2.invert` | on / off | off |
| Sync delay | `mix1.in2.sync` | on / off | on |

- Two equal signals add up to 6 dB more. With -6 dB each, the sum is as loud as one of them.
- An effect with a lookahead puts its sound out later by that time. The device therefore delays the inputs that come earlier, so that all of them arrive together. With **Sync delay** off an input does not wait: it is heard earlier than the others, and two inputs with the same music then cancel out parts of the range (comb filter). That suits an input with a sound of its own, such as AUX IN.
- Filters shift the phase. If one input went through an EQ, a DRC with several bands, or a bass effect and the other did not, parts of the range can cancel out, most around the frequency of the filter. The app warns about it. A Compander, an Exciter or a DRC with one band does not shift it.

### EQ

`eq1`, `eq2`. Left/Right EQ: `lreq.left`, `lreq.right`. 10 bands each, `eq1.b1` to `eq1.b10`.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Pregain | `pregain` | ±24 dB | 0 |
| type | `type` | see the next table | `pk` |
| Hz | `freq` | 20 to 20000 Hz | 1000 |
| dB | `gain` | ±24 dB | 0 |
| Q | `q` | 0.1 to 20 | 0.707 |
| dB/oct | `slope` | `12`, `24`, `36`, `48` | `12` |
| dB, behind the slope | `ripple` | 0.1 to 3 dB | 0.5 |

| Filter | CLI | Has | For |
|---|---|---|---|
| PK, LS, HS | `pk`, `ls`, `hs` | gain, Q | peaking, low shelf and high shelf: raise or lower a range |
| LP, HP | `lp`, `hp` | Q | low pass and high pass with 12 dB per octave; the Q decides how the corner looks |
| BP, Notch | `bp`, `notch` | Q | band pass, and a narrow range taken out |
| LP1, HP1 | `lp1`, `hp1` | | first order, 6 dB per octave |
| LP / HP Butterworth | `lp_bw`, `hp_bw` | slope | flat up to the corner: the usual choice |
| LP / HP Bessel | `lp_bessel`, `hp_bessel` | slope | the softest corner, hardly any ringing on a beat |
| LP / HP Chebyshev | `lp_cheb`, `hp_cheb` | slope, ripple | the steepest corner, with waves up to there as high as the ripple |
| All-pass | `ap` | Q | leaves the level and turns the phase around its frequency, for example to match sub and speakers |

- Butterworth, Bessel and Chebyshev are 3 dB down at the frequency of the band, with every slope. One band is the whole filter.
- Each 12 dB of slope takes as much CPU as another band, about 1 % of a core at 96 kHz (an estimate).
- On a classic ESP32 an EQ has room for 6 steps of 12 dB besides the first one of each band, which is one low pass and one high pass with 48 dB. In a Left/Right EQ each side has that room. The device refuses what does not fit.
- In the bands of a Dynamic EQ and an ISF these filters always have 12 dB per octave.
- A high Q is narrow, a low Q is wide.
- Lower the Pregain by about as much as the highest point of the curve, so that the EQ does not push the signal over full scale.
- The sub EQ (`sub.eq`) has two low passes with Q 0.541 and 1.307 at 80 Hz from the factory. Together they are a Butterworth with 24 dB per octave, the same as one band `lp_bw` with `slope` 24.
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

- The level is the mean power of both channels.
- The preset with the highest threshold that the level reaches is used. The way back comes only 3 dB below that threshold (hidden parameter `hysteresis`), so that music near it does not go to and fro between two presets. Its bands are `isf1.p1.b1` and so on, as in an EQ.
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
| Oversampling | `oversample` | on, off | off |

Wet is the amount of added treble. Dry below 100 % takes away the range between 250 Hz and the cutoff. Below 250 Hz nothing changes.

- Harmonics above half the sample rate fold back to tones that are not in the music. **Oversampling** prevents that at 44.1 and 48 kHz: a 10 kHz tone at -6 dBFS and Wet 100 % leaves -75 dBFS of it instead of -39. It matters with loud treble, a high Wet or a high `drive`.
- It needs more CPU and delays the block by 11 samples (0.2 ms), which the device makes up for on the way to the sub and at mixers. At 96 kHz it changes nothing. Switching it interrupts the sound for about 10 ms.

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
| Lookahead | `lookahead` | 0 to 5 ms | 0 |

- Crossover: about the lowest frequency the speaker plays well. It splits the sound into bass and the rest, 18 dB per octave.
- High-pass corner: the lowest frequency the speaker can still move. Below it the bass falls steeply, whatever the other settings are.
- Low-pass corner: where the raised part ends at the top. The original bass is let through from there on.
- Effect strength: up to which level the bass gets the full boost, about 16 dB with the factory corners. At 50 % that is bass up to -47 dBFS, and every 10 % more add 13 dB. Above that level it gets 1 dB less for every 2 dB. From about 87 % on the boost is always complete.
- Harmonic content: 0 % raises the note itself, 100 % only its 2nd harmonic, one octave higher. The ear completes the low note, and the speaker is spared. In between, both.
- Mixing balance: 50 % leaves both parts as they are. Towards 100 % the bass gets up to twice as loud and the rest disappears, towards 0 % it is the other way round.
- Lookahead: with it a sudden loud bass is not raised as much as the quiet passage in front of it was. The boost goes down before the note is there; at 0 that takes about 100 ms, in which the note booms. 2 ms are enough, 5 ms do no harm. A beat has less bass energy with it, which more strength brings back.
- With strength 0 % there is less bass than without the block, since the corners still apply. To compare, switch the block off.
- However low the volume is, the bass is raised, down to -90 dBFS on average. Below that it counts as silence, so that noise is not raised. The hidden parameter `gate` moves this limit. What is raised never goes above full scale.
- After the volume has been turned down, the harmonics come back slowly: about 7 seconds down to -54 dBFS, below that about 1 second for every 2 dB. The hidden parameter `rise` changes that.
- The meters show the peak level of the bass and how much is being added between the corners.
- Dynamic Bass, in contrast, raises everything below a corner and adds no harmonics.

### DC Blocker

`dcblock1`, only as an added block. Takes out DC, an offset that cannot be heard but uses up headroom and pushes the cone of a speaker out of its middle. It is a high-pass of 1st order far below the music.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Cutoff | `freq` | 1 to 20 Hz | 5 |

- At 5 Hz, 20 Hz loses 0.3 dB and 50 Hz less than 0.05 dB. At 20 Hz, 20 Hz loses 3 dB and 50 Hz 0.6 dB.
- The lower, the longer an offset takes to go: to a tenth in about 0.07 s at 5 Hz and 0.4 s at 1 Hz.
- Useful for an analogue source or a recording that has an offset. Music from Bluetooth normally has none.
- Switching it on makes no thump. Switching it off while there is an offset brings the offset back at once, which can be heard.
- To protect a small speaker from low bass, use a high-pass of an EQ: this one is not steep enough.

### Limiter

`limiter1`, only as an added block. Nothing leaves it above the ceiling, however suddenly the level rises. It is the only effect that may stand between Post Gain and OUT, or between Sub Gain and OUT SUB: there it holds everything that comes before it.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Ceiling | `ceiling` | -24 to 0 dBTP | -1 |
| Release | `release` | 10 to 2000 ms | 100 |
| Lookahead | `lookahead` | 0.5 to 5 ms | 2 |
| Low battery cut | `battery` | 0 to 24 dB | 0 |

- It measures the true peak: the music between two samples can be louder than the samples, up to 3 dB with high tones. The samples never get above the ceiling. The peaks between them are read up to 0.4 dB too low at 15 kHz, and more above that, which is why the ceiling is -1 dB from the factory.
- Below the ceiling the sound is not changed at all, only later: by the lookahead and about 0.1 ms.
- Both channels always get the same gain, so the stereo picture stays.
- A short release is louder, and changes the sound of deep bass that is limited all the time. Then take 300 to 500 ms.
- The meter shows the true peak that comes in and how far the gain is taken down. If it is always at work by several dB, lower Pre Gain or Post Gain.
- Changing the lookahead, or switching the block on, interrupts the sound for a few ms.
- With a limiter only on the sub path, the sub comes later than the speakers by its lookahead. With one of the same lookahead on both, they are in time.
- It protects the DAC and the amplifier input from clipping. It does not know the speaker: for one that must get less, lower the ceiling.
- Low battery cut, only with a battery monitor: as the battery runs down, the ceiling goes down by up to so many dB, so that loud peaks no longer pull the voltage of a weak battery down. It begins at `sys.batt_limit_v` (3.8 V per cell from the factory) and is complete at 3.6 V. The voltage counts as an average over 10 s, the ceiling follows within seconds and comes back more slowly. `sys.batt_limit` shows how far it is now, 100 % = all of it.

### Crossover

`xover1`, only as an added block. Splits the music into two or three bands. It has an output for each of them, **Low**, **Mid** and **High**, and a wire takes the band it begins at.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| 2-way, 3-way | `ways` | 2, 3 | 2 |
| Link | `link` | on, off | on |
| Low: To | `f1`, `type1` | 20 to 20000 Hz, a filter | 80, `lr24` |
| Mid: From (with two ways High: From) | `f1_hi`, `type1_hi` | the same | 80, `lr24` |
| Mid: To | `f2`, `type2` | the same | 3000, `lr24` |
| High: From (three ways) | `f2_hi`, `type2_hi` | the same | 3000, `lr24` |
| Gain of a band | `low.gain`, `mid.gain`, `high.gain` | -24 to 24 dB | 0 |
| Phase invert of a band | `low.invert`, `mid.invert`, `high.invert` | on, off | off |

| Filter | dB per octave | At its frequency |
|---|---|---|
| Linkwitz-Riley: `lr12`, `lr24`, `lr48` | 12, 24, 48 | -6 dB |
| Butterworth: `bw12`, `bw18`, `bw24` | 12, 18, 24 | -3 dB |
| Bessel: `bessel12`, `bessel24` | 12, 24 | -3 dB |

Drag a point of the graph to change its frequency. Each band has its colour, the dashed line is all of them together.

- **Link** keeps the end of a band and the beginning of the next one at the same frequency and filter. Switched off, each edge is set for itself, for example to leave a gap between two speakers.
- With Link and Linkwitz-Riley filters the bands add up to the level that went in, also with three ways: the block corrects the phase of the lowest band for that. With `lr12`, switch on Phase invert of High (two ways) or Mid (three ways). Every other choice has a peak or a dip at the crossover, which the dashed line shows.
- Start with `lr24`. `lr48` separates more sharply, but shifts the phase twice as much. Bessel has the flattest delay and separates least.
- For a sub: Low to the **Mono** block, High to Post Gain. The factory EQ of the sub has a low pass at 80 Hz already, so switch it off: two in a row are too much.
- A new block starts switched on. Switched off, every output carries the full range.
- Each way of the speakers needs a channel of the amplifier. The ESP32-S3 has four outputs: left, right and the two of the sub DAC. Two of them can be woofers and two tweeters when the sub path has no Mono block. The classic ESP32 has three, and no Mixer to put two of the bands together again.
- A tweeter with a channel of its own still needs a capacitor in series. The [sounds](./usage-guide.md#sounds) of the device go past this block, and so does the music while the block is switched off or not in the drawing.
- Other filters, or a frequency far away, are faded over in two blocks of samples, about 5 to 11 ms.
- In firmware 2.0 a Crossover was one side only. Presets and files with such blocks are converted when they are loaded: a low-pass becomes the output Low of a new block, a high-pass the output High. They sound as before.

### Delay

`delay1`, only as an added block. Brings speakers in time that are not equally far away from the listener.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Left | `left` | 0 to 20 ms | 0 |
| Right | `right` | 0 to 20 ms | 0 |

- 1 ms is 34 cm. The speaker that is nearer gets the delay: distance in cm / 34 = ms.
- It works in whole samples: 0.02 ms at 48 kHz, 0.01 ms at 96 kHz.
- Speakers too early against the sub: Delay in the main path, behind the block where the sub leaves it. Sub too early: Delay in the path of the sub.
- The device makes up for the lookahead of effects by itself. It leaves this delay alone, also in front of a Mixer.

### Loudness

`loudness1`, only as an added block. At low volume the ear loses bass first, and some treble. This block measures how loud the music is and adds what is missing, after the equal-loudness curves of ISO 226. With strength 0 it is only a loudness meter.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Strength | `strength` | 0 to 100 % | 100 |
| SPL at 0 LUFS | `full_scale` | 70 to 120 dB SPL | 100 |
| Reference level | `reference` | 60 to 90 phon | 80 |
| Max boost | `max_boost` | 0 to 20 dB | 12 |

- **SPL at 0 LUFS** tells the block how loud your speakers are. Play music, read Short-term, and measure the level where you sit with a sound level meter or a phone app: the setting is dB SPL minus LUFS. Example: 78 dB at -18 LUFS gives 96.
- **Reference level** is how loud the music is meant to be. At that level or above nothing is added. Below it 20 Hz gets about half a dB for each dB that it is quieter, 100 Hz about 0.3 dB.
- **Max boost** limits the boost at 20 Hz, for small speakers. The rest of the curve gets smaller with it.
- The volume has to change in front of this block, as it does with the volume of the phone. An amplifier with its own volume control behind the device is not seen.
- ISF 1 does something similar with its factory values. Use one of the two.
- Put it into the main path in front of the block where the sub leaves it, then both get the same.
- When the music gets louder, the boost goes within a second; when it gets quieter it comes back over several seconds. In a pause it stays.
- Meter: Momentary is the last 0.4 s, Short-term the last 3 s, Integrated everything since the block was switched on, without pauses and very quiet parts (ITU-R BS.1770). To start again, switch the block off and on. It measures what comes in, without the boost.

### Leveler

`leveler1`, only as an added block. Brings quiet and loud songs to the same loudness. It measures how loud the music is over a long time (ITU-R BS.1770) and changes the gain slowly, so that the loud and quiet parts of one song stay as they are.

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Target | `target` | -40 to -8 LUFS | -16 |
| Max boost | `max_boost` | 0 to 20 dB | 6 |
| Max cut | `max_cut` | 0 to 24 dB | 12 |
| Response time | `time` | 1 to 60 s | 15 |

- The volume of the device (MM Gain) does not count: turning it down is not made up for. The volume of a phone that changes the music itself does count.
- A pause of 2 s or more counts as the end of a song. What was measured before is forgotten, and the gain is raised only after 3 s of the next song are known. If that is much louder, the gain goes down at once.
- In a pause the gain stands still, so noise is not raised. It is never raised so far that the peaks go above full scale.
- Put it in front of Compander, DRC and Loudness: their thresholds then fit every song.
- A shorter response time also levels the parts of a song, which takes dynamics away.
- The meters show the loudness of the last 3 s without the gain, and the gain.

### Stereo Width

`width1`, only as an added block. Makes the stereo picture narrower or wider, the bass mono if wanted, and gives two speakers that stand close together a wide stereo picture (3D).

| Panel | CLI | Range | Factory |
|---|---|---|---|
| Width | `width` | 0 to 200 % | 100 |
| Mono bass | `mono_bass` | off, 20 to 500 Hz | off |
| 3D | `3d` | 0 to 100 % | 0 |
| Speaker spacing | `spacing` | 5 to 100 cm | 30 |
| Listening distance | `distance` | 30 to 500 cm | 150 |

- Width is the level of the difference between the channels: 0 % is mono, 100 % leaves it as it is, 200 % doubles it. What both channels have in common never changes, so the music stays the same on a mono speaker.
- Mono bass takes the difference away below the frequency, 12 dB per octave. Two speakers then play the bass together instead of against each other. 80 to 150 Hz is usual. In the CLI 0 is off.
- 3D is for two speakers in one box. Each ear hears both of them nearly alike, so little is left of stereo, and Width hardly helps. 3D makes each ear hear mostly its own channel (crosstalk cancellation). What both channels have in common, such as a voice in the middle, is not changed.
- Measure Speaker spacing from the middle of one speaker to the middle of the other, and Listening distance from the box to the head. Begin with 3D at 50 %.
- 3D works for one listener straight in front of the box. About 5 cm to the side it gets weaker, at 10 cm close to the box most of it is gone, at 20 cm left and right can change places. It is not for a room full of people, and not for headphones.
- Calculated with a model of the head for speakers 30 cm apart, 1.5 m away: a sound of the left channel is 0.3 to 2 dB louder in the left ear than in the right one without 3D, 1 to 6 dB at 50 %, 4 to 14 dB at 100 %. Echoes in a room take away some of it.
- 3D makes the difference between the channels louder below 1 kHz, by up to 7 dB at 50 % and 15 dB at 100 %. At full volume there may be no room for that; then the block adds less of it, so that nothing goes above full scale.
- With Width above 100 % peaks can get higher. Lower Pre Gain, or put a Limiter at the end.

### Hidden parameters

Limits and times inside the effects. Only the CLI has them, as `<block>.adv.<name>`; the panels do not show them. They belong to the block like all the others: presets and exported files keep them.

- `help bassenh1` lists them with range and factory value, `get bassenh1.adv` shows all of them, and `get bassenh1` those that are not at the factory value.
- `set bassenh1.adv.gate -100`, `set dynbass.adv rms=50 ceiling=-6`.
- `set bassenh1.adv factory` puts all of a block back, `set bassenh1.adv.gate factory` a single one.
- With the factory values every effect sounds as it always did. EQ, Left/Right EQ, DC Blocker, Limiter, Delay, Gain and Mixer have none.
- Some of them, marked with ⚠ in the table, are constants of the algorithm. Another value can make an effect worse than it was, or wrong. Before the first change the CLI says what can happen and waits: `yes` makes the change, any other line drops it. Each of them asks once until the app is started again, and putting one back to `factory` never asks.

| Block | `adv.` | Range | Factory | What it does |
|---|---|---|---|---|
| Compander | `max_gain` | 0 to 36 dB | 36 | the curve never raises by more than this. The make-up gain comes on top |
| | `max_cut` | 0 to 96 dB | 96 | the curve never takes away more than this, for example 20 for a gate that does not close completely |
| | `glide` | 1 to 1000 ms | 20 | how long the gain takes to follow when a parameter is changed while music plays |
| | `measure` | `classic`, `exact` | `classic` | how the level is measured, see below |
| | ⚠ `hold` | 1 to 200 ms | 25 | with `exact`: how long a peak is held before it falls. Shorter than half a wave of the bass, the gain follows the wave itself and distorts it |
| DRC | `measure`, ⚠ `hold` | as for the Compander | `classic`, 25 | |
| Exciter | `bass_freq` | 50 to 300 Hz | 250 | what is below is not touched by Dry |
| | `drive` | 10 to 400 % | 90 | how hard the treble goes into the clipper: more is louder and has more harmonics |
| Dynamic Bass | `quiet_ratio` | 0 to 200 % | 90 | extra bass below the boost threshold, as a part of the gain boost |
| | `quiet_max` | 0 to 24 dB | 9 | that extra bass at most |
| | `punch` | 0 to 100 % | 35 | height of the peak of Boost enhanced, as a part of the gain boost |
| | `protect_freq` | 20 to 100 Hz | 35 | what is held back above the clip threshold lies around this frequency |
| | `slope` | 0.3 to 1 | 1 | how steeply the boost ends above the cutoff, 1 is the steepest |
| | `rms` | 1 to 500 ms | 20 | time over which the level of the bass is measured |
| | `guard_release` | 1 to 2000 ms | 40 | how fast the boost comes back after it had to give way at the ceiling |
| | `ceiling` | -24 to 0 dBFS | 0 | the boost gives way so that the sum stays below this level. Sound that is louder by itself is not limited |
| | ⚠ `zone_gap` | 0.1 to 12 dB | 0.5 | smallest distance between the three thresholds. Closer ones are moved apart by it |
| Dynamic EQ | `rms` | 1 to 500 ms | 20 | time over which the level is measured |
| ISF | `hysteresis` | 0 to 12 dB | 3 | the level must be this much below a threshold before the preset under it is used again |
| Bass Enhancer | `gate` | -120 to -40 dBFS | -90 | bass that is on average below this is not raised |
| | `start` | 1 to 2000 ms | 40 | how fast raising begins with the first note after silence |
| | `max_raise` | 0 to 24 dB | 14 | the largest raise. With the factory corners the bass ends up about 2 dB above this number |
| | `harm_gain` | -24 to 12 dB | 0 | level of the 2nd harmonic |
| | `rise`, `fall` | 10 to 1000 % | 100 | how fast the levelling for the harmonics follows when the bass gets quieter (`rise`) or louder (`fall`) |
| | `guard_release`, `ceiling` | as for Dynamic Bass | 40, 0 | |
| | ⚠ `average` | 10 to 10000 ms | 500 | over which time the bass is averaged for `gate` |
| | ⚠ `raise_time` | 1 to 1000 ms | 21 | how fast the raise follows the level |
| | ⚠ `change` | 1 to 1000 ms | 10 | how long a change of a parameter takes |
| | ⚠ `knee` | 100 to 20000 | 1930 | level from which on the levelling for the harmonics works faster |
| | ⚠ `floor` | 0 to 0.5 | 0.125 | so much of the bass below the high-pass corner is still raised |
| Crossover | ⚠ `lr24_q` | 0.3 to 4 | 0.70711 | Q of both filters of `lr24`. With another value the bands no longer add up to what went in |
| | ⚠ `lr48_q1`, ⚠ `lr48_q2` | 0.3 to 4 | 0.5412, 1.30656 | the same for `lr48` |
| Loudness | `average` | 200 to 20000 ms | 2000 | over which time the level for the boost is averaged |
| | `gate` | -90 to -40 LUFS | -70 | what is quieter counts as a pause: the boost stays as it is |
| | ⚠ `low_hz`, ⚠ `mid_hz` | 10 to 100, 50 to 1000 Hz | 27.5, 133.5 | corners of the two shelves that raise the bass |
| | ⚠ `treble_hz`, ⚠ `treble_q` | 2000 to 16000 Hz, 0.3 to 4 | 8988, 0.745 | the filter that raises the treble |
| | ⚠ `low_gain`, ⚠ `mid_gain`, ⚠ `treble_gain` | 0 to 200 % | 100 | so much of what ISO 226 asks for each of them |
| | ⚠ `per_phon` | 0.1 to 2 dB | 0.524 | boost at 20 Hz for each phon below the reference level |
| | ⚠ `offset` | -12 to 12 dB | -0.648 | what is added to the measured loudness, as BS.1770 says |
| Leveler | `gate` | -80 to -20 LUFS | -50 | what is quieter counts as a pause |
| | `gap` | 0.5 to 20 s | 2 | a pause of this length is the end of a song |
| | `jump` | 0 to 20 dB | 4 | music that is louder than the average by more than this brings the gain down at once |
| | `rise`, `fall` | 0.1 to 60, 0.1 to 100 dB/s | 3, 12 | how fast the gain goes at most |
| | `peak_fall` | 0.1 to 60 dB/s | 0.5 | how fast the highest peak is forgotten, which keeps the boost below full scale |
| Stereo Width | ⚠ `mono_q` | 0.3 to 2 | 0.70711 | Q of the filter of Mono bass |
| | ⚠ `3d_max` | 10 to 90 % | 75 | how much of the sound of the other speaker 3D takes away at 100 %. Higher needs much more level and fits only one place of the head |
| | ⚠ `3d_low` | 20 to 1000 Hz | 200 | below this 3D does less |
| | ⚠ `head` | 5 to 12 cm | 8.75 | radius of the head that 3D reckons with |

**`measure`.** `classic` is how these effects always measured. With `peak` it reads a steady tone up to 5 dB too low, depending on attack, release and the frequency, and with `rms` it takes the average of the samples, not their power. `exact` reads the top of the wave and the true RMS value, whatever the times are, and the gain changes more evenly. It needs more CPU. Since it reads higher, an effect with the same threshold does more: set the threshold again after changing it. Example: `set comp.adv.measure exact`.

A higher `gate` helps when the noise of a source is raised in pauses. High values of `max_raise`, `quiet_max` and `drive` can overload small speakers: change them in small steps, at low volume.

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
- Post Gain là khối cuối, chỉ có thể đặt thêm [Limiter](#limiter) sau nó. Không có Limiter thì phần vượt mức tối đa bị cắt.
- Mono đưa (L+R)/2 ra cả hai kênh. Khối Mono trong hình vẽ cũng làm đúng việc đó và không có gì để chỉnh.
- Công tắc của Sub Gain bật và tắt ngõ ra sub. Phase invert dùng khi sub và loa chính triệt nhau quanh điểm cắt: chọn vị trí nào nghe nhiều bass hơn.
- MM Gain là âm lượng trên màn hình, không có gì để chỉnh ở đây. Ở mức "Silent" vẫn còn 1/100000 tín hiệu (-100 dB), không ai nghe thấy: nếu chỉ nhận toàn số 0, PCM5102A sẽ tự ngắt ngõ ra và gây tiếng click.

### [Mixer](#mixer)

- Cộng tối đa bốn tín hiệu, mỗi ngõ vào có bật/tắt, gain và đảo pha riêng.
- Cộng hai tín hiệu giống nhau thì to thêm 6 dB. Ngõ mới để sẵn -6 dB nên tổng vẫn to bằng một tín hiệu.
- Hiệu ứng có lookahead đưa tiếng ra trễ đúng bằng thời gian đó. Vì vậy thiết bị làm trễ các ngõ đến sớm hơn để mọi ngõ đến cùng lúc. Tắt **Sync delay** (`mix1.in2.sync`) thì ngõ đó không chờ: nó ra sớm hơn các ngõ kia, và nếu hai ngõ cùng một bài nhạc thì một phần dải tần sẽ triệt nhau (comb filter). Chỉ nên tắt cho ngõ có âm thanh riêng, ví dụ AUX IN.
- Filter làm lệch pha. Một ngõ đã qua EQ, DRC nhiều dải hoặc hiệu ứng bass mà ngõ kia chưa qua thì có thể triệt tiêu một phần dải tần, rõ nhất quanh tần số của filter; app sẽ cảnh báo. Compander, Exciter và DRC một dải không làm lệch pha.

### [EQ](#eq)

- 10 band, Left/Right EQ có 10 band cho mỗi kênh. Q cao thì hẹp, Q thấp thì rộng.
- Nên giảm Pregain một lượng xấp xỉ điểm cao nhất của đường cong để EQ không gây quá mức.
- Các loại filter nằm trong bảng ở phần tiếng Anh. Cách chọn:
  - **Butterworth** (`lp_bw`, `hp_bw`): phẳng tới tận điểm cắt, dùng cho hầu hết trường hợp.
  - **Bessel** (`lp_bessel`, `hp_bessel`): góc cắt mềm nhất, gần như không ngân khi có tiếng trống.
  - **Chebyshev** (`lp_cheb`, `hp_cheb`): góc cắt gắt nhất, đổi lại dải giữ lại bị gợn sóng, cao bằng giá trị `ripple` (0.1 đến 3 dB).
  - **All-pass** (`ap`): giữ nguyên độ lớn, chỉ xoay pha quanh tần số đã đặt, ví dụ để khớp pha giữa sub và loa chính.
  - **LP1**, **HP1**: bậc 1, dốc 6 dB mỗi octave.
- Butterworth, Bessel và Chebyshev chọn được độ dốc 12, 24, 36 hoặc 48 dB mỗi octave (`slope`) ngay trong một band, và luôn giảm 3 dB tại tần số đã đặt. Mỗi 12 dB tốn CPU bằng một band, khoảng 1 % một nhân ở 96 kHz (ước tính).
- Trên ESP32 thường, mỗi EQ chỉ đủ chỗ cho thêm 6 nấc 12 dB ngoài nấc đầu của từng band, tức là một low pass và một high pass 48 dB. Left/Right EQ có chừng đó chỗ cho mỗi kênh. Quá mức đó thiết bị sẽ từ chối.
- Trong Dynamic EQ và ISF, các filter này luôn là 12 dB mỗi octave.
- EQ sub (`sub.eq`) xuất xưởng có hai low pass Q 0.541 và 1.307 ở 80 Hz. Hai band đó hợp thành Butterworth 24 dB mỗi octave, giống một band `lp_bw` với `slope` 24.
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

- **Oversampling** (`oversample`): hài âm cao hơn nửa sample rate sẽ gập ngược xuống thành những tần số không có trong nhạc. Bật lên thì ở 44.1 và 48 kHz phần này gần như mất: tone 10 kHz ở -6 dBFS, Wet 100 % còn -75 dBFS thay vì -39. Đáng bật khi treble lớn, Wet cao hoặc `drive` cao.
- Oversampling tốn thêm CPU và làm khối trễ 11 mẫu (0.2 ms), thiết bị tự bù ở đường sub và ở Mixer. Ở 96 kHz nó không thay đổi gì. Khi bật hoặc tắt, tiếng ngắt khoảng 10 ms.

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
- Lookahead (`lookahead`): 0 đến 5 ms, xuất xưởng 0. Khi bật, bass lớn vào đột ngột không còn bị nâng nhiều như đoạn nhỏ ngay trước nó: mức nâng hạ xuống trước khi nốt đó tới. Để 0 thì mất khoảng 100 ms mới hạ xong, trong lúc đó nốt bị ù. 2 ms là đủ, 5 ms cũng không hại gì. Nhạc có nhịp trống sẽ ít năng lượng bass hơn, tăng Effect strength để bù.
- Ở strength 0 % thì bass ít hơn lúc không có khối, vì hai tần số góc vẫn có tác dụng. Muốn so sánh thì tắt khối.
- Mở nhỏ đến đâu bass vẫn được nâng, cho tới mức trung bình -90 dBFS. Dưới mức đó coi như im lặng, để không nâng tiếng ồn. Thông số ẩn `gate` dời giới hạn này. Phần được nâng không bao giờ vượt full scale.
- Sau khi vặn nhỏ, hài âm trở lại từ từ: khoảng 7 giây cho tới mức -54 dBFS, dưới đó khoảng 1 giây cho mỗi 2 dB. Thông số ẩn `rise` chỉnh tốc độ này.
- Đồng hồ cho biết đỉnh của phần bass và lúc này đang được thêm bao nhiêu ở giữa hai góc.
- Dynamic Bass thì khác: nâng mọi thứ dưới một tần số và không thêm hài âm.

### [DC Blocker](#dc-blocker)

Chỉ có dạng khối thêm vào (`dcblock1`). Bỏ thành phần DC, là phần lệch không nghe được nhưng chiếm headroom và đẩy màng loa lệch khỏi vị trí giữa. Đây là high-pass bậc 1 nằm thấp hơn hẳn phần nhạc.

- Cutoff (`freq`): 1 đến 20 Hz, xuất xưởng 5 Hz. Ở 5 Hz thì 20 Hz giảm 0.3 dB, 50 Hz giảm chưa tới 0.05 dB. Ở 20 Hz thì 20 Hz giảm 3 dB, 50 Hz giảm 0.6 dB.
- Càng thấp thì DC mất càng chậm: còn một phần mười sau khoảng 0.07 giây ở 5 Hz, 0.4 giây ở 1 Hz.
- Dùng cho nguồn analog hoặc bản thu bị lệch DC. Nhạc qua Bluetooth bình thường không có DC.
- Bật khối thì không có tiếng bụp. Tắt khối lúc đang có DC thì phần lệch trở lại ngay, có thể nghe thấy.
- Muốn bảo vệ loa nhỏ khỏi bass thấp thì dùng high-pass của EQ, khối này không đủ dốc.

### [Limiter](#limiter)

Chỉ có dạng khối thêm vào (`limiter1`). Tín hiệu ra không bao giờ vượt Ceiling, dù mức vào tăng đột ngột đến đâu. Đây là hiệu ứng duy nhất được phép đứng giữa Post Gain và OUT, hoặc giữa Sub Gain và OUT SUB. Đặt ở đó thì nó chặn được mọi thứ phía trước.

- Ceiling (`ceiling`): -24 đến 0 dBTP, xuất xưởng -1. Release (`release`): 10 đến 2000 ms, xuất xưởng 100. Lookahead (`lookahead`): 0.5 đến 5 ms, xuất xưởng 2. Low battery cut (`battery`): 0 đến 24 dB, xuất xưởng 0.
- Khối đo true peak: tín hiệu giữa hai mẫu có thể lớn hơn chính các mẫu, tới 3 dB ở tần số cao. Các mẫu không bao giờ vượt Ceiling. Đỉnh giữa hai mẫu có thể bị đọc thấp hơn tối đa 0.4 dB ở 15 kHz, cao hơn nữa thì sai nhiều hơn, vì vậy giá trị xuất xưởng là -1 dB.
- Dưới Ceiling thì âm thanh giữ nguyên hoàn toàn, chỉ trễ thêm bằng Lookahead cộng khoảng 0.1 ms.
- Hai kênh luôn giảm như nhau nên hình ảnh stereo không lệch.
- Release ngắn thì nghe to hơn, nhưng làm đổi tiếng bass sâu khi khối phải giảm liên tục. Lúc đó nên đặt 300 đến 500 ms.
- Đồng hồ cho biết true peak đi vào và gain đang bị giảm bao nhiêu. Nếu lúc nào cũng giảm vài dB thì nên hạ Pre Gain hoặc Post Gain.
- Đổi Lookahead hoặc bật khối làm tiếng ngắt vài ms.
- Nếu chỉ đường sub có Limiter thì sub trễ hơn loa chính đúng bằng Lookahead. Đặt cùng Lookahead cho cả hai đường thì chúng khớp nhau.
- Khối bảo vệ DAC và ngõ vào ampli khỏi bị cắt đỉnh. Nó không biết loa chịu được bao nhiêu: loa yếu hơn thì hạ Ceiling.
- Low battery cut chỉ có khi thiết bị gắn mạch đo pin: pin càng yếu thì Ceiling càng hạ, tối đa bấy nhiêu dB, để những đỉnh lớn không kéo sụt điện áp của pin yếu. Bắt đầu hạ từ `sys.batt_limit_v` (xuất xưởng 3.8 V mỗi cell) và hạ hết mức ở 3.6 V. Điện áp được lấy trung bình 10 giây, Ceiling hạ trong vài giây và trở lại chậm hơn. `sys.batt_limit` cho biết đang hạ đến đâu, 100 % là hạ hết mức.

### [Crossover](#crossover)

Chỉ có dạng khối thêm vào (`xover1`). Khối chia nhạc thành hai hoặc ba dải. Mỗi dải có một ngõ ra riêng, **Low**, **Mid** và **High**; dây kéo từ ngõ ra nào thì mang dải đó.

- **2-way / 3-way** (`ways`): chia hai hay ba đường. Xuất xưởng: 2.
- **To** của Low (`f1`, `type1`) và **From** của dải kế tiếp (`f1_hi`, `type1_hi`): tần số 20 đến 20000 Hz và loại filter của điểm cắt thứ nhất. Xuất xưởng: 80 Hz, `lr24`.
- **To** của Mid (`f2`, `type2`) và **From** của High (`f2_hi`, `type2_hi`): điểm cắt thứ hai, chỉ dùng khi chia ba đường. Xuất xưởng: 3000 Hz, `lr24`.
- **Gain** (`low.gain`, `mid.gain`, `high.gain`) từ -24 đến 24 dB và **Phase invert** (`low.invert`...) cho từng dải.
- Filter: Linkwitz-Riley `lr12`, `lr24`, `lr48` (giảm 6 dB tại tần số cắt), Butterworth `bw12`, `bw18`, `bw24` và Bessel `bessel12`, `bessel24` (giảm 3 dB). Con số là độ dốc tính bằng dB mỗi octave.

Kéo các điểm trên đồ thị để đổi tần số. Mỗi dải một màu, đường nét đứt là tổng của tất cả các dải.

- **Link** giữ cho chỗ kết thúc của một dải và chỗ bắt đầu của dải kế tiếp cùng tần số, cùng filter. Tắt đi thì chỉnh riêng từng bên, ví dụ để chừa một khoảng trống giữa hai loa.
- Khi bật Link và dùng Linkwitz-Riley, các dải cộng lại đúng bằng mức ban đầu, kể cả khi chia ba đường, vì khối đã bù pha cho dải thấp nhất. Với `lr12` thì bật Phase invert của High (hai đường) hoặc của Mid (ba đường). Các lựa chọn khác có chỗ nhô lên hoặc lõm xuống ở điểm cắt, nhìn đường nét đứt là thấy.
- Nên bắt đầu với `lr24`. `lr48` tách gọn hơn nhưng xoay pha gấp đôi. Bessel có độ trễ đều nhất nhưng tách kém nhất.
- Dùng với sub: Low nối vào khối **Mono**, High nối vào Post Gain. EQ sub xuất xưởng đã có sẵn low pass 80 Hz nên hãy tắt nó đi, hai bộ nối tiếp là quá nhiều.
- Khối mới thêm đã bật sẵn. Khi tắt khối, ngõ ra nào cũng mang cả dải tần.
- Mỗi đường loa cần một kênh ampli riêng. ESP32-S3 có bốn ngõ ra: trái, phải và hai kênh của DAC sub. Bỏ khối Mono trên đường sub thì có thể dùng hai kênh cho loa trầm và hai kênh cho loa treble. ESP32 đời cũ có ba ngõ ra, và không có Mixer để ghép hai dải lại với nhau.
- Loa treble chạy bằng kênh ampli riêng vẫn phải có tụ nối tiếp. [Các âm báo](./usage-guide.md#am-bat-tat) của thiết bị không đi qua khối này, và khi khối bị tắt hoặc chưa có trong hình vẽ thì nhạc cũng vậy.
- Đổi filter hoặc nhảy tần số xa thì khối fade qua trong hai block mẫu, khoảng 5 đến 11 ms.
- Ở firmware 2.0, mỗi khối Crossover chỉ là một phía. Preset và file có khối như vậy được chuyển đổi khi nạp: low-pass thành ngõ ra Low của khối mới, high-pass thành ngõ ra High. Âm thanh không đổi.

### [Delay](#delay)

Chỉ có dạng khối thêm vào (`delay1`). Dùng để căn thời gian giữa các loa có khoảng cách tới người nghe khác nhau.

- Left (`left`), Right (`right`): 0 đến 20 ms, xuất xưởng 0.
- 1 ms ứng với 34 cm. Loa ở gần hơn thì được làm trễ: khoảng cách chênh lệch (cm) / 34 = ms.
- Độ trễ tính theo mẫu nguyên: 0.02 ms ở 48 kHz, 0.01 ms ở 96 kHz.
- Loa chính đến sớm hơn sub: đặt Delay trên đường chính, sau chỗ đường sub rẽ ra. Sub đến sớm hơn: đặt Delay trên đường sub.
- Thiết bị tự bù lookahead của các hiệu ứng, nhưng không bù độ trễ của khối này, kể cả trước Mixer.

### [Loudness](#loudness)

Chỉ có dạng khối thêm vào (`loudness1`). Khi nghe nhỏ, tai mất bass trước, rồi mất một phần treble. Khối này đo nhạc đang to bao nhiêu và bù phần bị mất theo đường đồng độ to của ISO 226. Strength 0 thì nó chỉ là đồng hồ đo.

- **SPL at 0 LUFS** (`full_scale`): cho khối biết loa của bạn to đến đâu. Mở nhạc, đọc Short-term, đo mức âm tại chỗ ngồi bằng máy đo hoặc app điện thoại, rồi đặt bằng dB SPL trừ LUFS. Ví dụ 78 dB ở -18 LUFS thì đặt 96. Xuất xưởng 100.
- **Reference level** (`reference`): độ to mà bản nhạc được làm ra để nghe, xuất xưởng 80 phon. Từ mức này trở lên khối không thêm gì. Nhỏ hơn 1 dB thì 20 Hz được bù khoảng nửa dB, 100 Hz khoảng 0.3 dB.
- **Max boost** (`max_boost`): giới hạn mức bù tại 20 Hz, dành cho loa nhỏ. Các tần số khác giảm theo. Xuất xưởng 12 dB.
- Volume phải thay đổi ở phía trước khối này, như volume của điện thoại. Khối không biết được volume của ampli nằm sau thiết bị.
- ISF 1 với giá trị xuất xưởng cũng làm việc gần giống. Chỉ nên dùng một trong hai.
- Đặt khối trên đường chính, trước chỗ đường sub rẽ ra, để cả hai cùng được bù như nhau.
- Nhạc to lên thì phần bù rút trong khoảng một giây, nhạc nhỏ đi thì phần bù trở lại trong vài giây. Lúc nghỉ giữa bài nó đứng yên.
- Đồng hồ: Momentary là 0.4 s gần nhất, Short-term là 3 s gần nhất, Integrated tính từ lúc bật khối, bỏ qua khoảng nghỉ và đoạn rất nhỏ (ITU-R BS.1770). Muốn đo lại từ đầu thì tắt rồi bật khối. Nó đo tín hiệu vào, chưa tính phần bù.

### [Leveler](#leveler)

Chỉ có dạng khối thêm vào (`leveler1`). Đưa bài nhỏ và bài to về cùng một độ to. Khối đo độ to trong thời gian dài (ITU-R BS.1770) rồi đổi gain từ từ, nên đoạn to và đoạn nhỏ trong cùng một bài vẫn giữ nguyên tương quan.

- Target (`target`): -40 đến -8 LUFS, xuất xưởng -16. Max boost (`max_boost`): 0 đến 20 dB, xuất xưởng 6. Max cut (`max_cut`): 0 đến 24 dB, xuất xưởng 12. Response time (`time`): 1 đến 60 giây, xuất xưởng 15.
- Âm lượng của thiết bị (MM Gain) không tính vào phép đo: vặn nhỏ thì khối không kéo to trở lại. Âm lượng của điện thoại nếu làm đổi chính tín hiệu nhạc thì có tính.
- Nghỉ từ 2 giây trở lên được coi là hết bài. Số đo cũ bị bỏ, và gain chỉ được tăng khi đã nghe 3 giây của bài mới. Bài mới to hơn hẳn thì gain hạ ngay.
- Lúc nghỉ gain đứng yên nên tiếng ồn không bị kéo to. Gain không bao giờ tăng đến mức đỉnh nhạc vượt full scale.
- Nên đặt trước Compander, DRC và Loudness: khi đó ngưỡng của chúng hợp với mọi bài.
- Response time ngắn thì các đoạn trong một bài cũng bị san bằng, nhạc mất độ động.
- Đồng hồ cho biết độ to của 3 giây gần nhất khi chưa tính gain, và gain đang dùng.

### [Stereo Width](#stereo-width)

Chỉ có dạng khối thêm vào (`width1`). Làm hình ảnh stereo hẹp lại hoặc rộng ra, có thể cho phần bass thành mono, và giúp hai loa đặt sát nhau nghe rộng ra (3D).

- Width (`width`): 0 đến 200 %, xuất xưởng 100. Đây là độ lớn của phần khác nhau giữa hai kênh: 0 % là mono, 100 % giữ nguyên, 200 % gấp đôi. Phần giống nhau ở hai kênh không bao giờ đổi, nên nghe qua loa mono vẫn như cũ.
- Mono bass (`mono_bass`): tắt, hoặc 20 đến 500 Hz, xuất xưởng tắt (trong CLI là 0). Dưới tần số này phần khác nhau bị bỏ đi, 12 dB/octave, để hai loa cùng đẩy bass thay vì chống nhau. Thường dùng 80 đến 150 Hz.
- 3D (`3d`): 0 đến 100 %, xuất xưởng 0. Dành cho hai loa chung một thùng. Khi đó mỗi tai nghe cả hai loa gần như nhau nên stereo gần như mất, và Width hầu như không giúp được. 3D làm mỗi tai chủ yếu chỉ nghe kênh của mình (khử xuyên âm). Phần giống nhau ở hai kênh, như giọng hát ở giữa, không bị đụng tới.
- Speaker spacing (`spacing`): 5 đến 100 cm, xuất xưởng 30, đo từ tâm loa này đến tâm loa kia. Listening distance (`distance`): 30 đến 500 cm, xuất xưởng 150, đo từ thùng loa đến đầu người nghe. Bắt đầu với 3D ở 50 %.
- 3D chỉ đúng cho một người ngồi chính giữa trước loa. Lệch khoảng 5 cm thì yếu đi, lệch 10 cm khi ngồi gần thì mất gần hết, lệch 20 cm thì trái và phải có thể đổi chỗ. Không hợp khi cả phòng cùng nghe, và không dùng cho tai nghe.
- Tính theo mô hình đầu người với hai loa cách nhau 30 cm, ngồi cách 1.5 m: âm của kênh trái ở tai trái to hơn tai phải 0.3 đến 2 dB khi tắt 3D, 1 đến 6 dB ở 50 %, 4 đến 14 dB ở 100 %. Tiếng dội trong phòng làm giảm bớt.
- 3D tăng phần khác nhau giữa hai kênh ở dưới 1 kHz, tới 7 dB ở 50 % và 15 dB ở 100 %. Khi mở hết cỡ có thể không đủ chỗ cho phần tăng này; lúc đó khối tự thêm ít hơn để không vượt full scale.
- Width trên 100 % thì đỉnh có thể cao hơn. Hạ Pre Gain, hoặc đặt Limiter ở cuối.

### [Thông số ẩn](#hidden-parameters)

Các giới hạn và thời gian nằm bên trong hiệu ứng, chỉ chỉnh được bằng CLI với tên `<khối>.adv.<tên>`, bảng chỉnh không hiện. Preset và file Export vẫn lưu chúng như mọi thông số khác. Phạm vi và giá trị xuất xưởng ở bảng phần tiếng Anh, hoặc gõ `help bassenh1`.

- `get bassenh1.adv` xem tất cả, `get bassenh1` chỉ hiện những thông số ẩn đã khác giá trị xuất xưởng.
- `set bassenh1.adv.gate -100`, `set dynbass.adv rms=50 ceiling=-6`.
- `set bassenh1.adv factory` trả cả khối về giá trị xuất xưởng, `set bassenh1.adv.gate factory` trả một thông số.
- Ở giá trị xuất xưởng, hiệu ứng nghe y như trước. EQ, Left/Right EQ, DC Blocker, Limiter, Delay, Gain và Mixer không có thông số ẩn.
- Những thông số có dấu ⚠ là hằng số của thuật toán. Đặt giá trị khác có thể làm hiệu ứng tệ hơn hoặc sai hẳn. Trước lần chỉnh đầu tiên CLI nói rõ điều gì có thể xảy ra rồi chờ: gõ `yes` thì mới đổi, gõ dòng khác thì bỏ. Mỗi thông số chỉ hỏi một lần cho đến khi mở lại app, và trả về `factory` thì không hỏi.

**Compander**

- `max_gain`, `max_cut`: đường cong không tăng quá, không giảm quá bấy nhiêu dB. Ví dụ `max_cut` 20 cho noise gate không đóng hẳn. Make-up gain cộng thêm bên ngoài.
- `glide`: gain mất bao lâu để theo kịp khi đổi thông số lúc đang phát.

**Compander và DRC**

- `measure`: cách đo mức. `classic` là cách đo từ trước đến nay: với `peak` nó đọc một âm đều thấp hơn thực tế tới 5 dB, tuỳ attack, release và tần số; với `rms` nó lấy trung bình biên độ chứ không phải công suất. `exact` đọc đúng đỉnh sóng và đúng giá trị RMS, dù các thời gian đặt bao nhiêu, và gain thay đổi đều hơn. Cách này tốn CPU hơn. Vì nó đọc cao hơn nên cùng một ngưỡng thì hiệu ứng làm việc nhiều hơn: đổi xong nên chỉnh lại ngưỡng. Ví dụ `set comp.adv.measure exact`.
- ⚠ `hold`: với `exact`, đỉnh được giữ bao lâu trước khi giảm. Ngắn hơn nửa chu kỳ của nốt bass thì gain chạy theo chính dạng sóng và làm méo bass.

**Exciter**

- `bass_freq`: phần dưới tần số này không bị Dry tác động.
- `drive`: treble vào bộ clip mạnh đến đâu. Càng cao càng to và càng nhiều hài.

**Dynamic Bass**

- `quiet_ratio`, `quiet_max`: phần bass thêm khi nhạc nhỏ, tính theo % của Gain boost, và tối đa bao nhiêu dB.
- `punch`: độ cao đỉnh của Boost enhanced, theo % của Gain boost.
- `protect_freq`: vùng tần số bị ghìm lại khi bass vượt Clip threshold.
- `slope`: độ dốc ở đầu trên của phần nâng, 1 là dốc nhất.
- `rms`: thời gian đo mức bass.
- `ceiling`: phần nâng tự nhường để tổng không vượt mức này. Tiếng gốc vốn đã to hơn thì không bị giới hạn. `guard_release`: sau khi nhường, phần nâng trở lại nhanh hay chậm.
- ⚠ `zone_gap`: khoảng cách nhỏ nhất giữa ba ngưỡng, đặt gần hơn thì bị tách ra bấy nhiêu.

**Dynamic EQ**

- `rms`: thời gian đo mức tín hiệu.

**ISF**

- `hysteresis`: mức phải xuống thấp hơn ngưỡng bấy nhiêu dB thì mới quay về preset bên dưới. Nhờ vậy nhạc có mức nằm sát ngưỡng không chuyển qua lại liên tục. Đặt 0 để tắt.

**Bass Enhancer**

- `gate`: bass có mức trung bình dưới đây thì không được nâng. Nâng cao lên nếu nguồn có tiếng ồn bị kéo to trong lúc nghỉ.
- `start`: nốt đầu tiên sau khoảng lặng được nâng nhanh hay chậm.
- `max_raise`: mức nâng lớn nhất. Với hai góc xuất xưởng, bass thực tế cao hơn con số này khoảng 2 dB.
- `harm_gain`: độ to của hài bậc 2.
- `rise`, `fall`: hài âm theo kịp nhanh hay chậm khi bass nhỏ đi (`rise`) hoặc to lên (`fall`).
- `ceiling`, `guard_release`: như của Dynamic Bass.
- ⚠ `average`: mức bass so với `gate` được lấy trung bình trong bao lâu. ⚠ `raise_time`: phần nâng chạy theo mức nhanh hay chậm. ⚠ `change`: một thay đổi thông số diễn ra trong bao lâu. ⚠ `knee`: từ mức nào thì bộ san mức cho hài âm chạy nhanh hơn. ⚠ `floor`: phần bass dưới High-pass corner vẫn còn được nâng.

**Crossover**

- ⚠ `lr24_q`, `lr48_q1`, `lr48_q2`: Q của các filter `lr24` và `lr48`. Đổi đi thì các dải không còn cộng lại đúng bằng tín hiệu ban đầu.

**Loudness**

- `average`: mức dùng để bù được lấy trung bình trong bao lâu.
- `gate`: nhỏ hơn mức này thì coi là khoảng nghỉ, phần bù giữ nguyên.
- ⚠ `low_hz`, `mid_hz`, `treble_hz`, `treble_q`: vị trí ba filter dùng để bù. ⚠ `low_gain`, `mid_gain`, `treble_gain`: mỗi filter bù bao nhiêu phần trăm so với ISO 226. ⚠ `per_phon`: bù bao nhiêu dB ở 20 Hz cho mỗi phon. ⚠ `offset`: số cộng thêm vào độ to đo được, theo BS.1770.

**Leveler**

- `gate`: nhỏ hơn mức này thì coi là khoảng nghỉ. `gap`: nghỉ bao lâu thì coi là hết bài.
- `jump`: nhạc to hơn mức trung bình quá bấy nhiêu dB thì gain hạ ngay.
- `rise`, `fall`: gain được tăng và giảm nhanh nhất bao nhiêu dB mỗi giây. `peak_fall`: đỉnh cao nhất được quên đi nhanh hay chậm, đỉnh này giữ cho phần nâng không vượt full scale.

**Stereo Width**

- ⚠ `mono_q`: Q của filter dùng cho Mono bass.
- ⚠ `3d_max`: ở 100 %, 3D khử bao nhiêu phần âm của loa bên kia. Cao hơn thì cần thêm rất nhiều mức và chỉ đúng với một vị trí đầu.
- ⚠ `3d_low`: dưới tần số này 3D làm ít đi. ⚠ `head`: bán kính đầu mà 3D dùng để tính.

`max_raise`, `quiet_max` và `drive` đặt cao có thể làm loa nhỏ quá tải: tăng từng chút một, ở âm lượng nhỏ.

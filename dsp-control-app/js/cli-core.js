/**
 * @file cli-core.js
 * @brief Command language of the CLI tab: parsing, ranges, and the frames each command turns into.
 *        No DOM here, so it can be tested in Node against a simulated device.
 *
 * The CLI never trusts what the sliders think: before a command it asks the device for a full state dump and
 * keeps its own copy of what the device REPORTED (real units), and after a change it reads the state again.
 *
 *   get [<group|path>]                 set <path> <value>          set <group> key=value key=value ...
 *   <group>.adv.<name>: hidden parameters, which no panel shows    set <group>.adv factory    yes: to the warning before a constant is changed
 *   enable|disable <module>            save <1-5>   load <1-5>
 *   graph [connect <a> <b> | cut <a> <b> | add <block> [before <block>] | move <block> before <block> | remove <block> |
 *          name <block> [<text>] | apply | revert | factory]
 *   sound [startup|shutdown load|play|remove]
 *   atcmd <AT command>                 sys   wifi on|off   reboot   help [<group>|set]   log on|off   prof on|off   clear
 */

import {
    CMD, MODULE, PARAM_FILTER_FORM, PARAM_HIDDEN, buildFrame, buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds,
    buildSetIsfPreset, buildSetIsfBandParams, buildSetIsfConfig,
    buildEnableModule, buildDisableModule, buildBtAtSend, buildBtAtProbe, floatToLE, leToFloat, leToInt32
} from './protocol.js';
import { graphCore } from './graph-core.js';
import { blockModel } from './block-model.js';
import { accessCore } from './access.js';
import { eqTypes } from './eq-types.js';
import { firmwareCore } from './firmware-core.js';

// Everything lives inside this function: scripts/build_webui.py concatenates the app's files into one script,
// so names at file level would collide between files.
const cliModule = (() => {
const SYS = { MUTE_SOURCE: 1, MUTE_DB: 2, MUTE_MS: 3, DUAL: 4, GUARD: 5, WIFI: 6, RATE_MUTE_MS: 7, BATT_CELLS: 8, BATT_MAH: 9, BATT_SHUNT: 10, POWER_ON_MS: 11, POWER_OFF_MS: 12, AUTO_OFF_MIN: 13, STARTUP_DB: 14, SHUTDOWN_DB: 15, CONNECT_DB: 16, DISCONNECT_DB: 17, SOURCE: 18, ENC_TURN: 19, ENC_PUSH_TURN: 20, ENC_CLICK1: 21, ENC_CLICK2: 22, ENC_CLICK3: 23, ENC_HOLD: 24, ENC_LONG: 25, TONE_DB: 26, SOURCE_DB: 27, PAIRING_DB: 28, PAIRING_S: 29, BASS_MIN: 30, BASS_MAX: 31, MID_MIN: 32, MID_MAX: 33, TREBLE_MIN: 34, TREBLE_MAX: 35, STEP_VOLUME: 36, STEP_TONE: 37, STEP_SUB: 38, BATT_LIMIT_V: 39, REBOOT: 0x70, DEFAULTS: 0x71,
              MUTED: 0x80, LEVEL: 0x81, PIN: 0x82, DUAL_AVAIL: 0x83, MASTER: 0x84, WIFI_AVAIL: 0x85, RESET_REASON: 0x86, LAST_OFF: 0x87, FIRST_CLOCK: 0x88, BT_DEVICE: 0x89, AUX_LEVEL: 0x8A, BATT_LIMIT: 0x8B };
const SYS_TEXTS = { bt_query: 1, bt_connected: 2, at1: 3, at2: 4, at3: 5, bt_vol_up: 6, bt_vol_down: 7 }, SYS_TEXT_MAX = 48;      // settings that are a text: how the Bluetooth module is asked for the connected device, AT commands for the encoder
const ENC_TURNS = ['none', 'volume', 'bass', 'mid', 'treble', 'sub', 'bt_volume', 'volume_both'], ENC_ACTIONS = ['none', 'tone', 'source', 'preset', 'mute', 'wifi', 'at1', 'at2', 'at3'];       // Panel::Turn, Panel::Action
const BT_DEVICE = ['not asked, there is no sound for it', 'none', 'connected', 'the module does not answer'];
const RESET_REASONS = ['unknown', 'power on', 'reset pin', 'restart by the firmware', 'crash', 'interrupt watchdog', 'task watchdog', 'watchdog', 'deep sleep', 'brownout', 'SDIO', 'USB', 'JTAG',
                       'eFuse error', 'power glitch', 'CPU lockup'];
const CRASH_CAUSES = { 0: 'illegal instruction', 2: 'instruction fetch error', 3: 'load or store error', 6: 'division by zero', 9: 'unaligned access', 20: 'jump to a bad address', 28: 'read from a bad address', 29: 'write to a bad address' };     // EXCCAUSE

/** The record of a crash as { task, reason, at: addresses, elf, same = by the firmware that runs now }, null = none */
function crashOf(model) {
    if (!model.crash) return null;
    const v = Object.fromEntries(model.crash.split('\n').filter(Boolean).map(l => [l.slice(0, l.indexOf('=')), l.slice(l.indexOf('=') + 1)]));
    const [cause, address] = (v.cause || '').split(' '), [elf, same] = (v.elf || '').split(' ');
    return { task: v.task || '?', reason: v.reason || `${CRASH_CAUSES[cause] ?? `exception ${cause}`} (0x${address})`,
             at: (v.at || '').split(' ').filter(Boolean).map(a => '0x' + a), elf, same: same === '1' };
}
const OFF_REASONS = ['not by the firmware', 'power button', 'no input clock', 'battery empty', 'no music'];
const SOUNDS = ['startup', 'shutdown', 'connect', 'disconnect', 'source_bt', 'source_aux', 'pairing'], SOUND_SECONDS = 5;      // SoundSlot; the longest
const soundLevel = (slot) => slot < 4 ? `${SOUNDS[slot]}_db` : slot < 6 ? 'source_db' : 'pairing_db';          // name of the setting

const NUM_BANDS = 10, NUM_PRESETS = 10;
const { emptyBand, emptyEq } = blockModel;
const ISF_AUTO = -9999;
const AT_FRAME = 64, AT_LINE = 1024;        // bytes in one frame to the Bluetooth module, and in a line from it before it is shown anyway
const AT_IDLE_MS = 150, AT_REPLY_MS = 2000;

// ─── Parameter specs ─────────────────────────────────────────────────────────
// num(min,max,unit) | int(min,max,unit) | flag() | pick([...names]).  More about a parameter:
//   id      in SET_PARAM                         scale   it is sent multiplied by this, as a whole number
//   grid    steps per unit that the device keeps; without it a num is a float there
//   usual   factory value, only of hidden parameters
//   risk    what can go wrong: it is a constant of the algorithm, and the first change of it needs a yes

const num  = (min, max, unit = '', extra = {}) => ({ kind: 'num', min, max, unit, ...extra });
const int  = (min, max, unit = '', extra = {}) => ({ kind: 'int', min, max, unit, ...extra });
const flag = (extra = {}) => ({ kind: 'flag', ...extra });
const pick = (names, extra = {}) => ({ kind: 'pick', names, ...extra });

// `test`: what a signal can be, by the numbers in its command
const TEST_KINDS = ['off', 'sine', 'pink', 'sweep'], TEST_PINK_MAX = -12;
const TEST_PARAMS = {
    freq: num(10, 22000, 'Hz'), from: num(10, 22000, 'Hz'), to: num(10, 22000, 'Hz'), level: num(-80, 0, 'dB'),
    out: pick(['both', 'left', 'right', 'sub']), at: pick(['input', 'output']), sec: num(0.1, 600, 's')
};

const GAIN_PARAMS = {
    gain: { ...num(-96, 24, 'dB', { grid: 256 }), id: 0 }, mute: { ...flag(), id: 1 }, mono: { ...flag(), id: 2 }
};
/** Point k of the curve of a Compander, from 0. The first one is always on, and its level is `threshold`. */
const kneeParams = (k, id = 0x20 + 4 * k) => ({
    ...(k && { enabled: { ...flag(), id }, level: { ...num(-90, 0, 'dB'), id: id + 1 } }),
    gain: { ...num(-60, 24, 'dB'), id: id + 2 }, width: { ...num(0, 24, 'dB'), id: id + 3 }
});
const COMP_PARAMS = {
    threshold:    { ...num(-90, 0, 'dB'), id: 0 },
    ratio_below:  { ...num(0.1, 10, ':1'), id: 1, scale: 100 },
    ratio_above:  { ...num(1, 100, ':1'), id: 2, scale: 100 },
    attack:       { ...num(0.01, 5000, 'ms'), id: 3 },
    release:      { ...num(0.01, 5000, 'ms'), id: 4 },
    pregain:      { ...num(0.01, 7.99, 'x linear', { grid: 4096 }), id: 5 },
    lookahead:    { ...num(0, 10, 'ms'), id: 6 },
    detector:     { ...pick(['peak', 'rms']), id: 0x10 },
    average:      { ...num(0.01, 5000, 'ms'), id: 0x11 },
    gain_attack:  { ...num(0, 5000, 'ms'), id: 0x12 },
    gain_release: { ...num(0, 5000, 'ms'), id: 0x13 },
    makeup:       { ...num(-24, 24, 'dB'), id: 0x14 },
    k1: kneeParams(0), k2: kneeParams(1), k3: kneeParams(2), k4: kneeParams(3), k5: kneeParams(4)
};
const EXCITER_PARAMS = {
    cutoff: { ...int(300, 10000, 'Hz'), id: 0 }, dry: { ...int(0, 100, '%'), id: 1 }, wet: { ...int(0, 100, '%'), id: 2 },
    oversample: { ...flag(), id: 3 }
};
const DYNBASS_PARAMS = {
    cutoff:       { ...int(30, 300, 'Hz'), id: 0 },
    boost:        { ...num(0, 24, 'dB', { grid: 100 }), id: 1 },
    enhanced:     { ...flag(), id: 2 },
    boost_thr:    { ...num(-60, 0, 'dB', { grid: 100 }), id: 3 },
    neutral_thr:  { ...num(-60, 0, 'dB', { grid: 100 }), id: 4 },
    clip_thr:     { ...num(-60, 0, 'dB', { grid: 100 }), id: 5 },
    clip_attack:  { ...int(1, 2000, 'ms'), id: 6 },
    clip_release: { ...int(1, 2000, 'ms'), id: 7 },
    lookahead:    { ...num(0, 10, 'ms'), id: 8 }
};
const BASSENH_PARAMS = {
    strength:  { ...int(0, 100, '%'), id: 0 },
    lowpass:   { ...int(40, 400, 'Hz'), id: 1 }, highpass: { ...int(20, 200, 'Hz'), id: 2 },
    harmonics: { ...int(0, 100, '%'), id: 3 },
    xover:     { ...int(40, 500, 'Hz'), id: 4 },
    balance:   { ...int(0, 100, '%'), id: 5 },
    lookahead: { ...num(0, 5, 'ms'), id: 6 }
};
const LIMITER_PARAMS = { ceiling: { ...num(-24, 0, 'dBTP'), id: 0 }, release: { ...num(10, 2000, 'ms'), id: 1 }, lookahead: { ...num(0.5, 5, 'ms'), id: 2 },
                         battery: { ...num(0, 24, 'dB'), id: 3 } };        // how much lower the ceiling is when it is empty
const DELAY_PARAMS = { left: { ...num(0, 20, 'ms'), id: 0 }, right: { ...num(0, 20, 'ms'), id: 1 } };
// A crossover has two points, each with the upper end of a band and the lower end of the next one, _hi. With `link` both are alike. The
// order is the one in which a file sends them: link comes before what it copies
const XOVER_FILTERS = ['lr12', 'lr24', 'lr48', 'bw12', 'bw18', 'bw24', 'bessel12', 'bessel24'];
const xoverBand = (i) => ({ gain: { ...num(-24, 24, 'dB'), id: 10 + i }, invert: { ...flag(), id: 13 + i } });
const XOVER_PARAMS = {
    ways:  { ...int(2, 3), id: 0 }, link: { ...flag(), id: 1 },
    f1:    { ...int(20, 20000, 'Hz'), id: 2 }, type1:    { ...pick(XOVER_FILTERS), id: 6 },
    f2:    { ...int(20, 20000, 'Hz'), id: 4 }, type2:    { ...pick(XOVER_FILTERS), id: 8 },
    f1_hi: { ...int(20, 20000, 'Hz'), id: 3 }, type1_hi: { ...pick(XOVER_FILTERS), id: 7 },
    f2_hi: { ...int(20, 20000, 'Hz'), id: 5 }, type2_hi: { ...pick(XOVER_FILTERS), id: 9 },
    low: xoverBand(0), mid: xoverBand(1), high: xoverBand(2)
};
const OLD_XOVER_PARAMS = { type: { ...pick(['lp', 'hp']), id: 0 }, slope: { ...pick(['lr4', 'lr8']), id: 1 }, freq: { ...int(20, 20000, 'Hz'), id: 2 } };     // firmware until January 2027
const LOUDNESS_PARAMS = {
    strength:  { ...int(0, 100, '%'), id: 0 }, full_scale: { ...num(70, 120, 'dB SPL'), id: 1 },
    reference: { ...num(60, 90, 'phon'), id: 2 }, max_boost: { ...num(0, 20, 'dB'), id: 3 }
};
const LEVELER_PARAMS = {
    target:  { ...num(-40, -8, 'LUFS'), id: 0 }, max_boost: { ...num(0, 20, 'dB'), id: 1 },
    max_cut: { ...num(0, 24, 'dB'), id: 2 }, time: { ...num(1, 60, 's'), id: 3 }
};
const WIDTH_PARAMS = {
    width: { ...int(0, 200, '%'), id: 0 }, mono_bass: { ...int(0, 500, 'Hz'), id: 1 },        // mono_bass: 0 = off
    '3d':  { ...int(0, 100, '%'), id: 2 }, spacing: { ...int(5, 100, 'cm'), id: 3 }, distance: { ...int(30, 500, 'cm'), id: 4 }
};
const DYNEQ_PARAMS = {
    low_thr:    num(-60, 0, 'dB', { grid: 100 }), normal_thr: num(-60, 0, 'dB', { grid: 100 }), high_thr: num(-60, 0, 'dB', { grid: 100 }),
    attack:     int(1, 2000, 'ms'), release: int(1, 2000, 'ms'), lookahead: num(0, 10, 'ms')
};
const DRC_PARAMS = {                            // the reports have other IDs, see block-model.js
    mode:  { ...pick(['full', '2band', '3band']), id: 0 },
    xover: { ...pick(['bw1', 'lr2', 'lr4', 'q']), id: 1 },
    fc1:   { ...int(20, 20000, 'Hz'), id: 2 }, fc2: { ...int(20, 20000, 'Hz'), id: 3 },
    q_lp:  { ...num(0.1, 10, '', { grid: 1024 }), id: 4 }, q_hp: { ...num(0.1, 10, '', { grid: 1024 }), id: 5 }
};
const DRC_BAND_PARAMS = {
    threshold: { ...num(-90, 0, 'dB'), id: 0 },
    ratio:     { ...num(1, 100, ':1'), id: 1, scale: 100 },
    attack:    { ...int(1, 2000, 'ms'), id: 2 },
    release:   { ...int(1, 2000, 'ms'), id: 3 },
    pregain:   { ...num(-72, 18, 'dB'), id: 4 },
    lookahead: { ...num(0, 10, 'ms'), id: 5 }
};
// Which filter has a slope, a ripple or a Q is in eq-types.js. Inside a Dynamic EQ or an ISF all of them have 12 dB per octave
const EQ_BAND_PARAMS = {
    enabled: flag(), type: pick(eqTypes.NAMES), freq: int(20, 20000, 'Hz'), gain: num(-24, 24, 'dB', { grid: 256 }), q: num(0.1, 20, '', { grid: 1024 }),
    slope: pick(eqTypes.SLOPES), ripple: num(0.1, 3, 'dB', { grid: 1024 })
};
const { slope: _, ...FLAT_BAND_PARAMS } = EQ_BAND_PARAMS;
const EQ_PREGAIN = num(-24, 24, 'dB', { grid: 256 });
const ISF_PARAMS = {
    presets:   int(1, NUM_PRESETS, ''),
    rms:       int(10, 30000, 'ms'), slew: int(10, 30000, 'ms'), lookahead: num(0, 10, 'ms'),
    override:  num(-96, 0, 'dB', { auto: true })
};
// An input of a mixer. The values are those of its wire in the graph; the ID is this plus the number of the input, from 0
const MIX_PARAMS = { enabled: { ...flag(), id: 0x20 }, gain: { ...num(-60, 24, 'dB', { grid: 256 }), id: 0 }, invert: { ...flag(), id: 0x10 }, sync: { ...flag(), id: 0x30 } };
const MIX_INPUTS = Object.fromEntries(Array.from({ length: graphCore.MIX_INPUTS }, (_, i) => [`in${i + 1}`, MIX_PARAMS]));
const FILTER_PARAM = { ...pick(['biquad', 'svf']), id: PARAM_FILTER_FORM };          // <group>.filter, see hasFilters()

// Hidden parameters, by the number that dsp_blocks.cpp gives them. Only for the CLI: no panel shows them
const hidden = (list) => Object.fromEntries(Object.entries(list).map(([k, [spec, usual, risk]], i) => [k, { ...spec, id: PARAM_HIDDEN + i, usual, ...(risk && { risk }) }]));
const HOLD = [num(1, 200, 'ms'), 25, 'only for measure=exact. Shorter than half a wave of the bass, the gain follows the wave itself and distorts it'];
const NOT_FLAT = 'the bands no longer add up to what went in: a peak or a dip at the crossover', NOT_ISO = 'what is added no longer follows ISO 226';
const COMP_HIDDEN = hidden({
    max_gain: [num(0, 36, 'dB'), 36], max_cut: [num(0, 96, 'dB'), 96],          // limits of the curve
    glide: [num(1, 1000, 'ms'), 20],                                            // of a change while it plays
    measure: [pick(['classic', 'exact']), 0],                                   // how it measures the level
    hold: HOLD
});
const DRC_HIDDEN = hidden({ measure: [pick(['classic', 'exact']), 0], hold: HOLD });
const XOVER_HIDDEN = hidden({ lr24_q: [num(0.3, 4), 0.70711, NOT_FLAT], lr48_q1: [num(0.3, 4), 0.5412, NOT_FLAT], lr48_q2: [num(0.3, 4), 1.30656, NOT_FLAT] });
const ISF_HIDDEN = hidden({ hysteresis: [num(0, 12, 'dB'), 3] });
const EXCITER_HIDDEN = hidden({ bass_freq: [num(50, 300, 'Hz'), 250], drive: [num(10, 400, '%'), 90] });
const DYNBASS_HIDDEN = hidden({
    quiet_ratio: [num(0, 200, '%'), 90], quiet_max: [num(0, 24, 'dB'), 9],      // more boost in the quiet zone: part of the boost, and at most
    punch: [num(0, 100, '%'), 35], protect_freq: [num(20, 100, 'Hz'), 35], slope: [num(0.3, 1), 1],
    rms: [num(1, 500, 'ms'), 20], guard_release: [num(1, 2000, 'ms'), 40], ceiling: [num(-24, 0, 'dBFS'), 0],
    zone_gap: [num(0.1, 12, 'dB'), 0.5, 'thresholds that are closer together are moved apart by it. Small, the bass jumps between boost and protection; large, the thresholds are not those that you set']
});
const DYNEQ_HIDDEN = hidden({ rms: [num(1, 500, 'ms'), 20] });
const LOUDNESS_HIDDEN = hidden({
    average: [num(200, 20000, 'ms'), 2000], gate: [num(-90, -40, 'LUFS'), -70],
    low_hz: [num(10, 100, 'Hz'), 27.5, NOT_ISO], mid_hz: [num(50, 1000, 'Hz'), 133.5, NOT_ISO], treble_hz: [num(2000, 16000, 'Hz'), 8988, NOT_ISO], treble_q: [num(0.3, 4), 0.745, NOT_ISO],
    per_phon: [num(0.1, 2, 'dB'), 0.524, 'max_boost and the boost that the meter shows are no longer those at 20 Hz'],
    offset: [num(-12, 12, 'dB'), -0.648, 'the meter no longer shows LUFS as in BS.1770, and the boost starts at another level'],
    low_gain: [num(0, 200, '%'), 100, NOT_ISO], mid_gain: [num(0, 200, '%'), 100, NOT_ISO], treble_gain: [num(0, 200, '%'), 100, NOT_ISO]
});
const LEVELER_HIDDEN = hidden({
    gate: [num(-80, -20, 'LUFS'), -50],                                         // what is quieter does not count
    jump: [num(0, 20, 'dB'), 4], gap: [num(0.5, 20, 's'), 2],                   // louder than the average by this counts at once; a pause that begins a new piece
    rise: [num(0.1, 60, 'dB/s'), 3], fall: [num(0.1, 100, 'dB/s'), 12], peak_fall: [num(0.1, 60, 'dB/s'), 0.5]        // speed of the gain, and of the room it leaves for peaks
});
const WIDTH_HIDDEN = hidden({
    mono_q:  [num(0.3, 2), 0.70711, 'high, the difference of the channels gets a peak above the corner of the mono bass; low, it falls more slowly'],
    '3d_max': [num(10, 90, '%'), 75, 'high, the difference of the channels gets up to 25 dB louder and fits only one place of the head; low, 3D does little'],
    '3d_low': [num(20, 1000, 'Hz'), 200, 'low, the bass of the two speakers works against each other and needs much level'],
    head:     [num(5, 12, 'cm'), 8.75, 'radius of the head: with a wrong one the delay of 3D does not fit']
});
const BASSENH_HIDDEN = hidden({
    gate: [num(-120, -40, 'dBFS'), -90], start: [num(1, 2000, 'ms'), 40],
    max_raise: [num(0, 24, 'dB'), 14], harm_gain: [num(-24, 12, 'dB'), 0],
    rise: [num(10, 1000, '%'), 100], fall: [num(10, 1000, '%'), 100],           // speed of the levelling for the harmonics
    guard_release: [num(1, 2000, 'ms'), 40], ceiling: [num(-24, 0, 'dBFS'), 0],
    average: [num(10, 10000, 'ms'), 500, 'short, the gate opens and closes with every beat; long, bass comes back late after a pause'],
    raise_time: [num(1, 1000, 'ms'), 21, 'short, the raise follows the wave and distorts the bass; long, loud notes come out too loud'],
    change: [num(1, 1000, 'ms'), 10, 'short, changes of parameters click'],
    knee: [num(100, 20000), 1930, 'another level from which the levelling gets faster: low, it pumps; high, quiet notes get their harmonics late'],
    floor: [num(0, 0.5), 0.125, 'more of the lowest bass goes to a speaker that cannot play it']
});
const ISF_PRESET_PARAMS = { threshold: num(-96, 0, 'dB', { grid: 256 }), pregain: num(-24, 24, 'dB', { grid: 256 }) };

const SYS_PARAMS = {
    mute_source: { ...pick(['off', 'clock', 'level']), key: SYS.MUTE_SOURCE },
    mute_db:     { ...num(-96, 0, 'dBFS'), key: SYS.MUTE_DB },
    mute_ms:     { ...int(100, 600000, 'ms'), key: SYS.MUTE_MS },
    rate_mute_ms: { ...int(100, 60000, 'ms'), key: SYS.RATE_MUTE_MS },
    dualcore:    { ...flag(), key: SYS.DUAL },
    guard:       { ...flag(), key: SYS.GUARD },
    wifi:        { ...flag(), key: SYS.WIFI },
    batt_cells:  { ...int(1, 6, ''), key: SYS.BATT_CELLS },          // only there with a battery monitor
    batt_mah:    { ...int(100, 20000, 'mAh'), key: SYS.BATT_MAH },
    batt_shunt:  { ...int(1, 1000, 'mOhm'), key: SYS.BATT_SHUNT },
    batt_limit_v: { ...num(3.6, 4.2, 'V', { grid: 1000 }), key: SYS.BATT_LIMIT_V },     // per cell: from here on the limiters spare it
    power_on_ms:  { ...int(0, 10000, 'ms'), key: SYS.POWER_ON_MS },     // only there with a power latch
    power_off_ms: { ...int(1000, 20000, 'ms'), key: SYS.POWER_OFF_MS },
    auto_off_min: { ...int(0, 1440, 'min'), key: SYS.AUTO_OFF_MIN },
    startup_db:   { ...int(-60, 0, 'dB'), key: SYS.STARTUP_DB },        // only there if the device can store sounds
    shutdown_db:  { ...int(-60, 0, 'dB'), key: SYS.SHUTDOWN_DB },
    connect_db:   { ...int(-60, 0, 'dB'), key: SYS.CONNECT_DB },
    disconnect_db: { ...int(-60, 0, 'dB'), key: SYS.DISCONNECT_DB },
    source_db:     { ...int(-60, 0, 'dB'), key: SYS.SOURCE_DB },
    pairing_db:    { ...int(-60, 0, 'dB'), key: SYS.PAIRING_DB },
    pairing_s:     { ...int(0, 300, 's'), key: SYS.PAIRING_S },                 // 0 = once
    source:        { ...pick(['bt', 'aux', 'mix']), key: SYS.SOURCE },          // only there with a second input
    enc_turn:      { ...pick(ENC_TURNS), key: SYS.ENC_TURN },                   // only there with an encoder and no display
    enc_push_turn: { ...pick(ENC_TURNS), key: SYS.ENC_PUSH_TURN },
    enc_click1:    { ...pick(ENC_ACTIONS), key: SYS.ENC_CLICK1 },
    enc_click2:    { ...pick(ENC_ACTIONS), key: SYS.ENC_CLICK2 },
    enc_click3:    { ...pick(ENC_ACTIONS), key: SYS.ENC_CLICK3 },
    enc_hold:      { ...pick(ENC_ACTIONS), key: SYS.ENC_HOLD },
    enc_long:      { ...pick(ENC_ACTIONS), key: SYS.ENC_LONG },
    tone_db:       { ...int(-60, 0, 'dB'), key: SYS.TONE_DB },                  // tones that say what the encoder changes now, -60 = none
    bass_min:      { ...int(-24, 0, 'dB'), key: SYS.BASS_MIN },                 // how far a knob on the device goes; not there without one
    bass_max:      { ...int(0, 24, 'dB'), key: SYS.BASS_MAX },
    mid_min:       { ...int(-24, 0, 'dB'), key: SYS.MID_MIN },
    mid_max:       { ...int(0, 24, 'dB'), key: SYS.MID_MAX },
    treble_min:    { ...int(-24, 0, 'dB'), key: SYS.TREBLE_MIN },
    treble_max:    { ...int(0, 24, 'dB'), key: SYS.TREBLE_MAX },
    step_volume:   { ...num(0.1, 6, 'dB', { grid: 10 }), key: SYS.STEP_VOLUME }, // one step of the encoder
    step_tone:     { ...num(0.1, 6, 'dB', { grid: 10 }), key: SYS.STEP_TONE },
    step_sub:      { ...num(0.1, 6, 'dB', { grid: 10 }), key: SYS.STEP_SUB }
};

// ─── Groups ──────────────────────────────────────────────────────────────────
// kind: flat (SET_PARAM; a table in its table is a part with parameters of its own, <group>.k2.gain) | eq | lr (two EQs) | dyneq | drc |
// isf | mix (a mixer) | sys.  mod = module that receives the frames.
// filters: a flat one that has some; all the other kinds do.  adv: hidden parameters.

const GROUPS = {
    pre_gain:  { kind: 'flat', mod: MODULE.PRE_GAIN, params: GAIN_PARAMS, locked: true, title: 'Pre Gain' },
    pre_eq:    { kind: 'eq', mod: MODULE.PRE_EQ, bands: 3, locked: true, title: 'Pre EQ (tone)' },
    comp:      { kind: 'flat', mod: MODULE.COMPANDER, params: COMP_PARAMS, adv: COMP_HIDDEN, title: 'Compander' },
    exciter:   { kind: 'flat', mod: MODULE.EXCITER, params: EXCITER_PARAMS, adv: EXCITER_HIDDEN, filters: true, title: 'Exciter' },
    dynbass:   { kind: 'flat', mod: MODULE.DYNAMIC_BASS, params: DYNBASS_PARAMS, adv: DYNBASS_HIDDEN, filters: true, title: 'Dynamic Bass' },
    dyneq:     { kind: 'dyneq', mod: MODULE.DYNAMIC_EQ, adv: DYNEQ_HIDDEN, title: 'Dynamic EQ' },
    isf1:      { kind: 'isf', mod: MODULE.ISF_1, adv: ISF_HIDDEN, title: 'ISF 1' },
    isf2:      { kind: 'isf', mod: MODULE.ISF_2, adv: ISF_HIDDEN, title: 'ISF 2' },
    eq1:       { kind: 'eq', mod: MODULE.EQ_DSP_1, title: 'Parametric EQ 1' },
    eq2:       { kind: 'eq', mod: MODULE.EQ_DSP_2, title: 'Parametric EQ 2' },
    lreq:      { kind: 'lr', mod: MODULE.LEFTRIGHT_EQ, title: 'Left/Right EQ' },
    eq_left:   { kind: 'eq', mod: MODULE.LEFTRIGHT_EQ, title: 'EQ Left (on/off shared with eq_right)' },
    eq_right:  { kind: 'eq', mod: MODULE.LEFTRIGHT_EQ, right: true, title: 'EQ Right (on/off shared with eq_left)' },
    drc:       { kind: 'drc', mod: MODULE.DRC, adv: DRC_HIDDEN, title: 'Multiband DRC' },
    post_gain: { kind: 'flat', mod: MODULE.POST_GAIN, params: GAIN_PARAMS, locked: true, title: 'Post Gain (left/right)' },

    'sub':         { kind: 'flat', mod: MODULE.SUB_GAIN, sub: true, title: 'Sub output (enable = on/off)',
                     params: { gain: GAIN_PARAMS.gain, mute: { ...flag(), id: 1 }, invert: { ...flag(), id: 2 } } },
    'sub.dynbass': { kind: 'flat', mod: MODULE.SUB_DYNAMIC_BASS, sub: true, params: DYNBASS_PARAMS, adv: DYNBASS_HIDDEN, filters: true, title: 'Sub Dynamic Bass' },
    'sub.eq':      { kind: 'eq', mod: MODULE.SUB_EQ, sub: true, title: 'Sub EQ' },
    'sub.dyneq':   { kind: 'dyneq', mod: MODULE.SUB_DYNAMIC_EQ, sub: true, adv: DYNEQ_HIDDEN, title: 'Sub Dynamic EQ' },
    'sub.drc':     { kind: 'drc', mod: MODULE.SUB_DRC, sub: true, adv: DRC_HIDDEN, title: 'Sub DRC' },
    'sub.isf':     { kind: 'isf', mod: MODULE.ISF_2, sub: true, adv: ISF_HIDDEN, title: 'Sub ISF (ISF 2)' },

    sys:       { kind: 'sys', title: 'System settings' }
};

// Blocks that were added to the graph, by type. Their name and module ID come from the graph: see allGroups()
const TYPE = graphCore.TYPE;
const TYPE_GROUPS = {
    [TYPE.VOLUME]:       { kind: 'flat', params: { ...GAIN_PARAMS, invert: { ...flag(), id: 3 } }, title: 'Gain' },
    [TYPE.EQ]:           { kind: 'eq', title: 'Parametric EQ' },
    [TYPE.COMPANDER]:    { kind: 'flat', params: COMP_PARAMS, adv: COMP_HIDDEN, title: 'Compander' },
    [TYPE.EXCITER]:      { kind: 'flat', params: EXCITER_PARAMS, adv: EXCITER_HIDDEN, filters: true, title: 'Exciter' },
    [TYPE.DYNAMIC_BASS]: { kind: 'flat', params: DYNBASS_PARAMS, adv: DYNBASS_HIDDEN, filters: true, title: 'Dynamic Bass' },
    [TYPE.DYNAMIC_EQ]:   { kind: 'dyneq', adv: DYNEQ_HIDDEN, title: 'Dynamic EQ' },
    [TYPE.ISF]:          { kind: 'isf', adv: ISF_HIDDEN, title: 'ISF' },
    [TYPE.LEFTRIGHT_EQ]: { kind: 'lr', title: 'Left/Right EQ' },
    [TYPE.DRC]:          { kind: 'drc', adv: DRC_HIDDEN, title: 'Multiband DRC' },
    [TYPE.BASS_ENHANCER]: { kind: 'flat', params: BASSENH_PARAMS, adv: BASSENH_HIDDEN, filters: true, title: 'Bass Enhancer' },
    [TYPE.DC_BLOCKER]:   { kind: 'flat', params: { freq: { ...num(1, 20, 'Hz'), id: 0 } }, title: 'DC Blocker' },
    [TYPE.LIMITER]:      { kind: 'flat', params: LIMITER_PARAMS, title: 'Limiter' },
    [TYPE.DELAY]:        { kind: 'flat', params: DELAY_PARAMS, title: 'Delay' },
    [TYPE.CROSSOVER]:    { kind: 'flat', params: XOVER_PARAMS, adv: XOVER_HIDDEN, filters: true, title: 'Crossover' },
    [TYPE.OLD_CROSSOVER]: { kind: 'flat', params: OLD_XOVER_PARAMS, filters: true, title: 'Crossover' },
    [TYPE.LOUDNESS]:     { kind: 'flat', params: LOUDNESS_PARAMS, adv: LOUDNESS_HIDDEN, filters: true, title: 'Loudness' },
    [TYPE.LEVELER]:      { kind: 'flat', params: LEVELER_PARAMS, adv: LEVELER_HIDDEN, filters: true, title: 'Leveler' },
    [TYPE.STEREO_WIDTH]: { kind: 'flat', params: WIDTH_PARAMS, adv: WIDTH_HIDDEN, filters: true, title: 'Stereo Width' }
};

const isSpec = (s) => typeof s?.kind === 'string';
/** What is behind a path in a group of kind flat: a parameter, a part of the block or nothing. */
const flatSpec = (g, rest) => rest.reduce((at, k) => at && !isSpec(at) && Object.hasOwn(at, k) ? at[k] : undefined, g.params);

/** Is a path in a group about its hidden parameters? */
const isHidden = (g, rest) => rest[0] === 'adv' && !!g.adv;

const hasFilters = (g) => g.kind !== 'sys' && g.kind !== 'mix' && (g.kind !== 'flat' || !!g.filters);

// Groups with two EQs: the side in a path -> the side in the model
const EQ_SIDES = { dyneq: { low: 'lo', high: 'hi' }, lr: { left: 'm', right: 'r' } };

/** The EQ that a path is about: that of the group, or one of its two. undefined: the path is about something else. */
function eqOf(name, g, rest) {
    const side = g.kind === 'eq' ? (g.right ? 'r' : 'm') : EQ_SIDES[g.kind]?.[rest[0]];
    if (!side) return undefined;
    const at = g.kind === 'eq' ? { prefix: name, rest } : { prefix: `${name}.${rest[0]}`, rest: rest.slice(1) };
    return { ...at, side, key: `${g.mod}:${side}` };
}

// Bit in the main enable mask (DspPipeline::getEnableMask) / in the sub mask
const MASK_BIT = {
    [MODULE.PRE_EQ]: 1, [MODULE.PRE_GAIN]: 2, [MODULE.COMPANDER]: 3, [MODULE.EXCITER]: 4, [MODULE.DYNAMIC_BASS]: 5,
    [MODULE.DYNAMIC_EQ]: 6, [MODULE.ISF_1]: 7, [MODULE.ISF_2]: 8, [MODULE.EQ_DSP_1]: 9, [MODULE.EQ_DSP_2]: 10,
    [MODULE.LEFTRIGHT_EQ]: 11, [MODULE.DRC]: 12, [MODULE.POST_GAIN]: 13
};
const SUB_MASK_BIT = {
    [MODULE.SUB_GAIN]: 0, [MODULE.SUB_DYNAMIC_BASS]: 1, [MODULE.SUB_EQ]: 2, [MODULE.SUB_DYNAMIC_EQ]: 3,
    [MODULE.SUB_DRC]: 4, [MODULE.ISF_2]: 6
};

// ─── Small helpers ───────────────────────────────────────────────────────────

class CliError extends Error {}
const fail = (msg) => { throw new CliError(msg); };

const fmtNum = (v) => {
    if (!Number.isFinite(v)) return String(v);
    const r = Math.round(v * 1000) / 1000;
    return String(Object.is(r, -0) ? 0 : r);
};

function describe(spec) {
    if (spec.kind === 'flag') return 'on|off';
    if (spec.kind === 'pick') return spec.names.join('|');
    const range = `${spec.min}..${spec.max}${spec.unit ? ' ' + spec.unit : ''}`;
    return spec.auto ? `auto | ${range}` : range;
}

function parseValue(spec, text, path) {
    const s = String(text).trim().toLowerCase();
    if (spec.kind === 'flag') {
        if (['on', '1', 'true', 'yes'].includes(s)) return 1;
        if (['off', '0', 'false', 'no'].includes(s)) return 0;
        return fail(`${path}: expected on or off, got "${text}"`);
    }
    if (spec.kind === 'pick') {
        let i = spec.names.indexOf(s);
        if (i < 0 && /^\d+$/.test(s)) i = Number(s);
        if (i < 0 || i >= spec.names.length) return fail(`${path}: expected ${spec.names.join(', ')}, got "${text}"`);
        return i;
    }
    if (spec.auto && s === 'auto') return ISF_AUTO;
    // accept "3k", "1.5khz", "-20db", "10ms"
    const m = s.match(/^([+-]?(?:\d+\.?\d*|\.\d+))\s*(k)?\s*(hz|db|dbfs|ms|%)?$/);
    if (!m) return fail(`${path}: "${text}" is not a number`);
    let v = Number(m[1]) * (m[2] ? 1000 : 1);
    if (spec.kind === 'int') v = Math.round(v);
    if (v < spec.min || v > spec.max) return fail(`${path}: ${fmtNum(v)} is outside ${describe(spec)}`);
    return v;
}

function formatValue(spec, v) {
    if (v === undefined || v === null) return '?';
    if (spec.kind === 'flag') return v ? 'on' : 'off';
    if (spec.kind === 'pick') return spec.names[v] ?? String(v);
    if (spec.auto && v <= ISF_AUTO) return 'auto';
    return `${fmtNum(v)}${spec.unit ? ' ' + spec.unit : ''}`;
}

// A band the device never had reports 0 Hz / q 0: switching it on must not design a filter from that
const usable = (b) => {
    if (b.enabled && !(b.freq >= 20)) b.freq = 1000;
    if (b.enabled && !(b.q >= 0.1)) b.q = 0.707;
    return b;
};

// Frames that only come as part of a state dump (REPORT_ISF also feeds the app's level meter, REPORT_BLOCKS the drawing)
const DUMP_FRAMES = new Set([CMD.SET_PARAM, CMD.SET_EQ_BAND, CMD.SET_DYNEQ_LOW_BAND, CMD.SET_DYNEQ_HIGH_BAND, CMD.SET_DYNEQ_THRESH,
                             CMD.REPORT_ISF_CONFIG, CMD.REPORT_ISF_PRESET, CMD.REPORT_ISF_BAND_PER_PRESET, CMD.REPORT_GRAPH]);

// ─── The CLI ─────────────────────────────────────────────────────────────────

/**
 * @param io.send(frame)            write one frame to the device
 * @param io.print(text, cls)       cls: '' | 'cli-ok' | 'cli-err' | 'cli-dim' | 'cli-at' = from the Bluetooth module, at any time
 * @param io.connected()            boolean
 * @param io.transport()            'serial' | 'websocket'
 * @param io.requestSync()          send GET_ALL_STATE
 * @param io.restarts()             the device restarts now
 * @param io.loadPreset(i) / savePreset(i)      0-based, keep the app's preset buttons in step
 * @param io.isfOverrides          { module ID: dB } of the ISFs that have one; the device does not report it
 * @param io.chooseSound() / readSound(file, s)      the user chooses an audio file; what is in it, see sound-file.js
 * @param io.password(text)        the frame that sets it, null = none, see AccessClient.change()
 * @param io.log(on) / profile(on) / clear()
 */
function createCli(io, opts = {}) {
    const timeoutMs = opts.timeoutMs ?? 3000;
    let model = blockModel.empty();
    let waiter = null;          // state dump in progress: { resolve, sawPreset, load = started by a load command }
    let acks = null;            // collecting ACKs: { want, list, resolve, sys = those of module SYSTEM only }
    let lastDump = 0;           // when the last frame of a state dump came
    let queue = Promise.resolve();
    let pendingOv = {};         // ISF override given on the line being planned, by module ID
    let soundNews = null;       // a sound is being sent or stored: called with every SOUND_REPORT about that
    let soundGot = 0;           // bytes of it that the device has
    const overrides = io.isfOverrides ?? {};
    let draft = null;           // edited graph that is not applied yet: { graph, base = the device's graph it started from }

    let out = null;             // where the line that runs now prints, if not in the CLI tab
    let soundFile = null;       // the file for that line, if it is `sound ... load`
    let held = null;            // the last line changes constants of an algorithm and waits for a yes: { args, risks }
    const known = new Set();    // those whose warning has got one

    const print = (t, c = '') => (out ?? io.print)(t, c);

    function onFrame(frame) {
        blockModel.update(model, frame);
        if (DUMP_FRAMES.has(frame.cmd)) lastDump = Date.now();
        if (frame.cmd === CMD.BT_AT_RX && frame.data[0] === 0) onAtBytes(frame.data.slice(1));
        if (frame.cmd === CMD.SOUND_REPORT) onSoundReport(frame.data);
        if (frame.cmd === CMD.REPORT_BT_AT) at.asked?.(frame.data[0] === 1);
        if (frame.cmd === CMD.REPORT_GRAPH && model.graph)
            for (const id in overrides) if (!model.graph.nodes.some(n => n.id === Number(id) && n.kind === TYPE.ISF)) delete overrides[id];
        const ack = frame.cmd === CMD.ACK_RESPONSE, sys = frame.moduleId === MODULE.SYSTEM;
        if (waiter) {
            if (frame.cmd === CMD.CURRENT_PRESET_INDEX) waiter.sawPreset = true;
            else if (ack && sys && (frame.data[0] === 0 ? waiter.sawPreset : waiter.load)) {
                const w = waiter; waiter = null; w.resolve(frame.data[0] === 0);
            }
        }
        if (acks && (frame.cmd === CMD.ERROR || (ack && (sys || !acks.sys)))) {
            acks.list.push({ mod: frame.moduleId, code: ack ? frame.data[0] : 0x100 + frame.data[0], data: Array.from(frame.data) });
            if (acks.list.length >= acks.want) { const a = acks; acks = null; a.resolve(a.list); }
        }
    }

    /** Waits for start(done), and gives up `ms` after the last sign of an answer: many blocks make a long state dump. */
    const withTimeout = (start, cancel, ms) => new Promise((resolve) => {
        const from = Date.now();
        let t;
        const check = () => {
            const left = Math.max(from, lastDump) + ms - Date.now();
            if (left > 0) t = setTimeout(check, left);
            else resolve(cancel());
        };
        t = setTimeout(check, ms);
        start((v) => { clearTimeout(t); resolve(v); });
    });

    /** Full state dump into a fresh model. true = complete, false = refused, undefined = no answer. */
    const dump = (request, load = false) => withTimeout((done) => {
        model = blockModel.empty();
        waiter = { resolve: done, sawPreset: false, load };
        request();
    }, () => { waiter = null; }, timeoutMs);

    const sync = () => dump(() => io.requestSync());

    const collectAcks = (want, sys, send, ms) => withTimeout((done) => {
        acks = { want, sys, list: [], resolve: done };
        send();
    }, () => { const l = acks ? acks.list : []; acks = null; return l; }, ms);

    function sendAndWait(frames) {
        if (!frames.length) return Promise.resolve([]);
        return collectAcks(frames.length, false, async () => { for (const fr of frames) await io.send(fr); },
                           Math.min(timeoutMs, 300 + frames.length * 100));
    }

    // ── Reading ────────────────────────────────────────────────────────────

    const hasSub = () => model.subMask !== null;

    /** The groups of this device: the built-in blocks, and those that were added to its graph. */
    function allGroups() {
        const all = { ...GROUPS };
        for (const n of model.graph ? model.graph.nodes : []) {
            const t = graphCore.isAdded(n.id) && TYPE_GROUPS[n.kind];
            if (t) all[graphCore.nameOf(model.graph, n.id)] = { ...t, mod: n.id, added: true, title: `${t.title} ${n.num || ''}`.trim() };
            if (n.kind === graphCore.KIND.MIXER) all[graphCore.nameOf(model.graph, n.id)] = { kind: 'mix', params: MIX_INPUTS, locked: true, mod: n.id, title: `Mixer ${n.num || ''}`.trim() };
        }
        return all;
    }

    function groupOf(name) {
        const g = allGroups()[name];
        if (!g) fail(`unknown group "${name}" (help lists them)`);
        if (g.sub && !hasSub()) fail('this firmware has no sub output (USING_SUB_OUT)');
        return g;
    }

    function enabledOf(g) {
        if (g.added) return model.blocks[g.mod]?.on;
        if (g.sub) return model.subMask === null ? undefined : (model.subMask >> SUB_MASK_BIT[g.mod]) & 1;
        if (hasSub() && g.mod === MODULE.ISF_2) return (model.subMask >> SUB_MASK_BIT[MODULE.ISF_2]) & 1;
        return model.mask === null ? undefined : (model.mask >> MASK_BIT[g.mod]) & 1;
    }

    const flatValue = (g, spec) => {
        const raw = model.flat[g.mod]?.[spec.id];
        if (raw === undefined) return undefined;
        return spec.scale ? raw / spec.scale : raw;
    };

    /** false: the block has reported others, but not this one: older firmware. */
    const reported = (g, spec) => !model.flat[g.mod] || Object.values(isSpec(spec) ? [spec] : spec).some(s => model.flat[g.mod][s.id] !== undefined);

    /** A parameter, or a part of a block with all of its own on one line. */
    function showFlat(g, path, spec) {
        if (isSpec(spec)) return print(`${path} = ${formatValue(spec, flatValue(g, spec))}`);
        const { enabled, ...own } = spec;
        if (enabled && !flatValue(g, enabled)) return print(`${path}  off`);
        return print(`${path}  ` + Object.entries(own).map(([k, s]) => { const v = flatValue(g, s); return `${k}=${v === undefined ? '?' : s.kind === 'flag' ? formatValue(s, v) : fmtNum(v)}`; }).join(' '));
    }

    /** The hidden parameters that a path like dynbass.adv or dynbass.adv.rms names, as [name, parameter]. */
    function hiddenOf(g, rest, path) {
        const list = Object.entries(g.adv).filter(([k]) => rest.length === 1 || rest.length === 2 && k === rest[1]);
        if (!list.length) fail(`unknown parameter ${path}`);
        const have = list.filter(([, spec]) => flatValue(g, spec) !== undefined);          // older firmware has fewer
        if (!have.length) fail(`this firmware has no ${path} (update the firmware)`);
        return have;
    }
    const isUsual = (g, spec) => Math.fround(spec.usual) === flatValue(g, spec);
    const factoryText = (spec) => `   (factory ${formatValue(spec, spec.usual)})`;
    const showHidden = (g, name, list) => list.forEach(([k, spec]) => print(`${name}.adv.${k} = ${formatValue(spec, flatValue(g, spec))}${isUsual(g, spec) ? '' : factoryText(spec)}`));

    /** The wire on an input of a mixer, in2. */
    const mixWire = (g, input) => graphCore.inputsOf(model.graph, g.mod).find(w => `in${w.pin + 1}` === input);
    const mixValue = (w, key) => key === 'enabled' ? Number(!w.off) : key === 'sync' ? Number(!w.early) : w[key];

    function showMix(g, name, rest) {
        const spec = flatSpec(g, rest), w = mixWire(g, rest[0]), path = [name, ...rest].join('.');
        if (!spec) fail(`unknown parameter ${path}`);
        if (!w) fail(`nothing is connected to ${name}.${rest[0]}`);
        if (isSpec(spec)) return print(`${path} = ${formatValue(spec, mixValue(w, rest[1]))}`);
        const { enabled, ...own } = MIX_PARAMS;
        print(`${path}  ${w.off ? 'off' : Object.entries(own).map(([k, s]) => `${k}=${formatValue(s, mixValue(w, k))}`).join('  ')}  from ${graphCore.nameOf(model.graph, w.src)}`);
    }

    const filterOf = (g) => model.flat[g.mod]?.[FILTER_PARAM.id];           // undefined: older firmware, or no filters
    const isfOf = (g) => (model.isf[g.mod] ||= { presets: [] });

    function isfValue(g, key) {
        const isf = isfOf(g);
        if (key === 'presets') return isf.presetsCount;
        if (key === 'override') return pendingOv[g.mod] ?? overrides[g.mod] ?? ISF_AUTO;
        return isf[key];
    }

    function bandLine(b) {
        const start = `${b.enabled ? 'on ' : 'off'}  ${eqTypes.NAMES[b.type] ?? b.type}  ${fmtNum(b.freq)} Hz`, has = (field) => eqTypes.has(b.type, field);
        if (!eqTypes.isNew(b.type)) return `${start}  ${fmtNum(b.gain)} dB  q ${fmtNum(b.q)}`;
        return start + (has('slope') ? `  ${eqTypes.SLOPES[b.slope]} dB/oct` : '') + (has('ripple') ? `  ripple ${fmtNum(b.ripple)} dB` : '') + (has('q') ? `  q ${fmtNum(b.q)}` : '');
    }

    /** Sets a field of a band and returns its spec. In a line the type comes before the others, see plan(). */
    function setField(b, field, value, path, steep) {
        const spec = (steep ? EQ_BAND_PARAMS : FLAT_BAND_PARAMS)[field];
        if (field === 'slope' && !spec) fail(`${path}: a band in here always has 12 dB/oct`);
        if (!spec) fail(`${path}: band fields are ${Object.keys(steep ? EQ_BAND_PARAMS : FLAT_BAND_PARAMS).join(', ')}`);
        const v = parseValue(spec, value, path), old = !eqTypes.isNew(b.type);
        if (field === 'type' && eqTypes.isNew(v) && model.graph?.canSlope === false) fail(`${path}: this firmware has no ${eqTypes.NAMES[v]} (update the firmware)`);
        if ((field === 'slope' || field === 'ripple' || field === 'q' && !old) && !eqTypes.has(b.type, field))
            fail(`${path}: ${eqTypes.NAMES[b.type]} has no ${field}${field === 'q' ? '' : `, these have one: ${eqTypes.NAMES.filter((_, t) => eqTypes.has(t, field)).join(' ')}`}`);
        b[field] = v;
        return spec;
    }

    function showEq(prefix, key, maxBands, onlyBand) {
        const eq = model.eq[key] || emptyEq();
        if (onlyBand === undefined) print(`${prefix}.pregain = ${fmtNum(eq.pregain)} dB`);
        let shown = 0;
        for (let i = 0; i < maxBands; i++) {
            const b = eq.bands[i] || emptyBand();
            if (onlyBand !== undefined ? i !== onlyBand : !b.enabled) continue;
            print(`${prefix}.b${i + 1}  ${bandLine(b)}`); shown++;
        }
        if (!shown && onlyBand === undefined) print(`${prefix}: all ${maxBands} bands off`, 'cli-dim');
    }

    function drcBandIndex(g, name, mode) {
        if (name === 'full') { if (mode !== 0) fail(`drc.full only exists in mode=full (mode is ${DRC_PARAMS.mode.names[mode]})`); return 0; }
        if (mode === 0) fail(`mode is full: use drc.full (or set mode=2band / 3band first)`);
        if (name === 'low') return 1;
        if (name === 'mid') { if (mode !== 2) fail('drc.mid only exists in mode=3band'); return 2; }
        return mode === 1 ? 2 : 3;          // high
    }

    const drcBandNames = (mode) => mode === 0 ? ['full'] : mode === 1 ? ['low', 'high'] : ['low', 'mid', 'high'];

    function showGroup(name) {
        const g = groupOf(name);
        if (g.kind === 'sys') return showSys();
        const on = enabledOf(g), label = model.graph?.nodes.find(n => n.id === g.mod)?.label;
        print(`# ${g.title}${label ? ` "${label}"` : ''}${g.locked ? '  (always on)' : `  — ${on === undefined ? '?' : on ? 'ENABLED' : 'disabled'}`}` +
              (model.graph && !model.graph.nodes.some(n => n.id === g.mod) ? '  (not in the effect graph)' : ''), 'cli-dim');
        if (filterOf(g) !== undefined) print(`${name}.filter = ${formatValue(FILTER_PARAM, filterOf(g))}`);
        if (g.kind === 'flat') {
            for (const [k, spec] of Object.entries(g.params)) if (reported(g, spec)) showFlat(g, `${name}.${k}`, spec);
        } else if (g.kind === 'mix') {
            graphCore.inputsOf(model.graph, g.mod).forEach(w => showMix(g, name, [`in${w.pin + 1}`]));
        } else if (g.kind === 'eq') {
            showEq(name, eqOf(name, g, []).key, g.bands || NUM_BANDS);
        } else if (EQ_SIDES[g.kind]) {
            const v = model.dyneq[g.mod] || {};
            if (g.kind === 'dyneq') for (const [k, spec] of Object.entries(DYNEQ_PARAMS)) print(`${name}.${k} = ${formatValue(spec, v[k])}`);
            for (const side of Object.keys(EQ_SIDES[g.kind])) showEq(`${name}.${side}`, eqOf(name, g, [side]).key, NUM_BANDS);
        } else if (g.kind === 'drc') {
            const v = model.drcG[g.mod] || {};
            for (const [k, spec] of Object.entries(DRC_PARAMS)) print(`${name}.${k} = ${formatValue(spec, v[k])}`);
            const mode = v.mode ?? 0;
            for (const bn of drcBandNames(mode)) showDrcBand(g, name, bn, mode);
        } else if (g.kind === 'isf') {
            for (const [k, spec] of Object.entries(ISF_PARAMS)) print(`${name}.${k} = ${formatValue(spec, isfValue(g, k))}`);
            const count = isfOf(g).presetsCount || 0;
            for (let p = 0; p < count; p++) showIsfPreset(g, name, p);
        }
        if (g.adv) showHidden(g, name, Object.entries(g.adv).filter(([, spec]) => flatValue(g, spec) !== undefined && !isUsual(g, spec)));
    }

    function showDrcBand(g, name, bn, mode) {
        const b = model.drcB[g.mod]?.[drcBandIndex(g, bn, mode)] || {};
        print(`${name}.${bn}  ` + Object.entries(DRC_BAND_PARAMS).map(([k, s]) => `${k}=${b[k] === undefined ? '?' : fmtNum(b[k])}`).join(' '));
    }

    function showIsfPreset(g, name, p) {
        const pr = isfOf(g).presets[p];
        if (!pr) return print(`${name}.p${p + 1}: not set`, 'cli-dim');
        print(`${name}.p${p + 1}  threshold=${fmtNum(pr.threshold)} dB  pregain=${fmtNum(pr.pregain)} dB`);
        pr.bands.forEach((b, i) => { if (b && b.enabled) print(`${name}.p${p + 1}.b${i + 1}  ${bandLine(b)}`); });
    }

    function getIsfPreset(g, name, p, rest, path) {
        if (!rest.length) return showIsfPreset(g, name, p);
        const pr = isfOf(g).presets[p];
        const bm = rest[0].match(/^b(\d+)$/);
        if (!bm && (rest.length !== 1 || !ISF_PRESET_PARAMS[rest[0]])) fail(`unknown parameter ${path}`);
        if (bm && (Number(bm[1]) < 1 || Number(bm[1]) > NUM_BANDS)) fail(`${path}: band must be b1..b${NUM_BANDS}`);
        if (!pr) return print(`${name}.p${p + 1}: not set`, 'cli-dim');
        if (!bm) return print(`${name}.p${p + 1}.${rest[0]} = ${formatValue(ISF_PRESET_PARAMS[rest[0]], pr[rest[0]])}`);
        return print(`${name}.p${p + 1}.b${bm[1]}  ${bandLine(pr.bands[bm[1] - 1] || emptyBand())}`);
    }

    function sysAvailable() {
        if (model.sys[SYS.MUTE_SOURCE] === undefined) fail('this firmware has no system settings (update the firmware)');
    }

    function showSys() {
        sysAvailable();
        const s = model.sys;
        print('# System settings', 'cli-dim');
        for (const [k, spec] of Object.entries(SYS_PARAMS)) {
            if (s[spec.key] === undefined) continue;        // older firmware
            let note = '';
            if (k === 'mute_source' && s[SYS.MASTER] && s[spec.key] === 1) note = '   (master mode: works on the input level)';
            if (k === 'wifi' && !s[SYS.WIFI_AVAIL]) note = '   (ONLY_SERIAL firmware)';
            if (k === 'wifi' && s[SYS.WIFI_AVAIL] === 2) note = '   (did not start: not enough memory)';
            if (k === 'dualcore' && !s[SYS.DUAL_AVAIL]) note = '   (not available in this firmware)';
            print(`sys.${k} = ${formatValue(spec, s[spec.key])}${note}`);
        }
        for (const [k, id] of Object.entries(SYS_TEXTS)) if (model.sysText[id] !== undefined) print(`sys.${k} = ${model.sysText[id]}`);
        const dBFS = (level) => level <= -139 ? 'silent / not measured yet' : fmtNum(level) + ' dBFS';
        if (model.firmware) print(`sys.firmware = ${firmwareCore.text(model.firmware)}`, 'cli-dim');
        print(`sys.mute_pin = ${s[SYS.PIN] < 0 ? 'none (define MUTE_PIN in pin_config.h)' : 'GPIO ' + fmtNum(s[SYS.PIN])}`, 'cli-dim');
        print(`sys.muted = ${s[SYS.MUTED] ? 'yes' : 'no'}`, 'cli-dim');
        print(`sys.input_level = ${dBFS(s[SYS.LEVEL])}`, 'cli-dim');
        const auxUsed = !model.graph || model.graph.nodes.some(n => n.kind === graphCore.KIND.IN_AUX);
        if (blockModel.hasAux(model)) print(`sys.aux_level = ${auxUsed ? dBFS(s[SYS.AUX_LEVEL]) : 'not used (graph add aux)'}`, 'cli-dim');
        if (s[SYS.BATT_LIMIT] !== undefined) print(`sys.batt_limit = ${s[SYS.BATT_LIMIT]} %`, 'cli-dim');
        print(`sys.master_mode = ${s[SYS.MASTER] ? 'yes' : 'no'}`, 'cli-dim');
        if (s[SYS.BT_DEVICE] !== undefined) print(`sys.bt_device = ${BT_DEVICE[s[SYS.BT_DEVICE]] || s[SYS.BT_DEVICE]}`, 'cli-dim');
        if (s[SYS.RESET_REASON] === undefined) return;      // older firmware
        print(`sys.last_reset = ${RESET_REASONS[s[SYS.RESET_REASON]] || s[SYS.RESET_REASON]}`, 'cli-dim');
        print(`sys.last_off = ${OFF_REASONS[s[SYS.LAST_OFF]] || s[SYS.LAST_OFF]}`, 'cli-dim');
        print(`sys.first_clock = ${s[SYS.FIRST_CLOCK] < 0 ? 'none yet' : fmtNum(s[SYS.FIRST_CLOCK]) + ' ms after the start'}`, 'cli-dim');
    }

    function sysText(key) {
        const text = model.sysText[SYS_TEXTS[key]];
        if (text === undefined) fail(`this firmware has no sys.${key} (update the firmware; it needs USING_AT_COMMAND_FOR_BT and ${/^(at|bt_vol)/.test(key) ? 'USING_ENCODER' : 'room for sounds'})`);
        return text;
    }

    /** The text as it was typed: capitals, spaces and = count. */
    async function setSysText(key, text) {
        const bytes = new TextEncoder().encode(text);
        await refreshed(); sysAvailable(); sysText(key);
        if (bytes.length > SYS_TEXT_MAX) fail(`sys.${key}: ${SYS_TEXT_MAX} characters at most`);
        await commit([buildFrame(CMD.SYS_TEXT_SET, MODULE.SYSTEM, [SYS_TEXTS[key], ...bytes])]);
        print(`ok  sys.${key} = ${sysText(key)}`, 'cli-ok');
    }

    /** Split "sub.eq.b3.freq" into the group and the rest. */
    function resolve(path) {
        const parts = path.toLowerCase().split('.');
        let name = parts[0], rest = parts.slice(1);
        if (name === 'sub' && rest.length && GROUPS[`sub.${rest[0]}`]) { name = `sub.${rest[0]}`; rest = rest.slice(1); }
        const g = groupOf(name);
        if (g.params?.k1 && rest.join('.') === 'k1.level') rest = ['threshold'];
        return { name, g, rest };
    }

    function getCommand(args) {
        if (!args.length) {
            print('groups: ' + Object.entries(allGroups()).filter(([, g]) => !g.sub || hasSub()).map(([n]) => n).join(' '));
            print(`preset ${model.preset === null ? '?' : model.preset + 1}    (get <group>, graph, sys)`, 'cli-dim');
            return;
        }
        for (const path of args) {
            const { name, g, rest } = resolve(path);
            if (!rest.length) { showGroup(name); continue; }
            const key = rest[rest.length - 1];
            if (g.kind === 'sys') {
                sysAvailable();
                if (SYS_TEXTS[key]) { print(`sys.${key} = ${sysText(key)}`); continue; }
                if (!SYS_PARAMS[key]) fail(`unknown setting sys.${key}`);
                print(`sys.${key} = ${formatValue(SYS_PARAMS[key], model.sys[SYS_PARAMS[key].key])}`);
                continue;
            }
            if (rest.length === 1 && key === 'enable') { print(`${name}.enable = ${enabledOf(g) ? 'on' : 'off'}`); continue; }
            if (rest.length === 1 && key === 'filter' && hasFilters(g)) { print(`${name}.filter = ${formatValue(FILTER_PARAM, filterOf(g))}`); continue; }
            if (isHidden(g, rest)) { showHidden(g, name, hiddenOf(g, rest, path)); continue; }
            const eq = eqOf(name, g, rest);
            if (eq) {
                const bands = g.bands || NUM_BANDS, bm = eq.rest[0]?.match(/^b(\d+)$/);
                if (!eq.rest.length) showEq(eq.prefix, eq.key, bands);
                else if (eq.rest[0] === 'pregain') print(`${eq.prefix}.pregain = ${fmtNum((model.eq[eq.key] || emptyEq()).pregain)} dB`);
                else if (bm && Number(bm[1]) >= 1 && Number(bm[1]) <= bands) showEq(eq.prefix, eq.key, bands, Number(bm[1]) - 1);
                else fail(`unknown parameter ${path}`);
            } else if (g.kind === 'flat') {
                const spec = flatSpec(g, rest);
                if (!spec) fail(`unknown parameter ${path}`);
                showFlat(g, path.toLowerCase(), spec);
            } else if (g.kind === 'mix') {
                showMix(g, name, rest);
            } else if (g.kind === 'lr') {
                fail(`${path}: use ${name}.left or ${name}.right`);
            } else if (g.kind === 'dyneq') {
                if (rest.length !== 1 || !DYNEQ_PARAMS[key]) fail(`unknown parameter ${path}`);
                print(`${name}.${key} = ${formatValue(DYNEQ_PARAMS[key], (model.dyneq[g.mod] || {})[key])}`);
            } else if (g.kind === 'drc') {
                const v = model.drcG[g.mod] || {};
                if (['full', 'low', 'mid', 'high'].includes(rest[0])) showDrcBand(g, name, rest[0], v.mode ?? 0);
                else if (rest.length === 1 && DRC_PARAMS[key]) print(`${name}.${key} = ${formatValue(DRC_PARAMS[key], v[key])}`);
                else fail(`unknown parameter ${path}`);
            } else if (g.kind === 'isf') {
                const pm = rest[0].match(/^p(\d+)$/);
                if (pm && Number(pm[1]) >= 1 && Number(pm[1]) <= NUM_PRESETS) getIsfPreset(g, name, Number(pm[1]) - 1, rest.slice(1), path);
                else if (rest.length === 1 && ISF_PARAMS[key]) print(`${name}.${key} = ${formatValue(ISF_PARAMS[key], isfValue(g, key))}`);
                else fail(`unknown parameter ${path}`);
            }
        }
    }

    // ── Writing ────────────────────────────────────────────────────────────

    /**
     * "set a.b 1" or "set a.b c=1 d=2 on" → [[fullPath, valueText], ...]
     * A bare on/off after a prefix means <prefix>.enabled (EQ band, point of a curve, input of a mixer) or <prefix>.enable (module).
     */
    function assignments(args) {
        if (!args.length) fail('usage: set <path> <value>   or   set <group> key=value key=value');
        const out = [];
        const head = args[0];
        if (head.includes('=')) {
            for (const a of args) {
                const i = a.indexOf('=');
                if (i <= 0 || i === a.length - 1) fail(`"${a}": expected path=value`);
                out.push([a.slice(0, i).toLowerCase(), a.slice(i + 1)]);
            }
            return out;
        }
        const prefix = head.toLowerCase();
        const rest = args.slice(1);
        if (!rest.length) fail(`set ${head}: no value given`);
        if (rest.length === 1 && !rest[0].includes('=')) return [[prefix, rest[0]]];
        for (const a of rest) {
            const i = a.indexOf('=');
            if (i < 0) {
                if (!['on', 'off'].includes(a.toLowerCase())) fail(`"${a}": expected key=value`);
                out.push([`${prefix}.${/\.([bk]|in)\d+$/.test(prefix) ? 'enabled' : 'enable'}`, a]);
            } else {
                if (i === 0 || i === a.length - 1) fail(`"${a}": expected key=value`);
                out.push([`${prefix}.${a.slice(0, i).toLowerCase()}`, a.slice(i + 1)]);
            }
        }
        return out;
    }

    /**
     * Turn assignments into frames. Everything is checked before anything is sent: one bad value refuses the line.
     * Later assignments see earlier ones, and several fields of one EQ band become one frame.
     */
    function plan(list) {
        const jobs = new Map();         // key → () => frame(s); insertion order = send order
        const changed = [];             // [path, spec, value] for the echo
        const notes = [];
        const after = [];               // app-side bookkeeping once sent
        pendingOv = {};
        const job = (key, build) => { if (!jobs.has(key)) jobs.set(key, build); };

        // drc.mode must be applied before band values of the same line are mapped to band numbers, the type of a band before what only some types have
        list = [...list].sort((a, b) => (/\.(mode|type)$/.test(b[0]) ? 1 : 0) - (/\.(mode|type)$/.test(a[0]) ? 1 : 0));

        const eqWrite = (g, { key: k, side, prefix, rest }, path, value) => {
            const eq = (model.eq[k] ||= emptyEq());
            const maxBands = g.bands || NUM_BANDS;
            const sendBand = (i) => job(`${k}#${i}`, () => {
                const b = usable(eq.bands[i] || emptyBand());
                const own = [b.enabled, eqTypes.byteOf(b), b.freq, Math.round(b.gain * 256), Math.round(eqTypes.qOf(b) * 1024)];    // wire format of the SET commands
                if (g.kind === 'dyneq') return buildSetDynEqBand(side === 'hi', i, eq.pregain, ...own, g.mod);
                return buildSetEqBand(g.mod, side === 'r' ? i | 0x80 : i, eq.pregain, ...own);
            });
            if (rest.length === 1 && rest[0] === 'pregain') {
                eq.pregain = parseValue(EQ_PREGAIN, value, path);
                sendBand(0);            // the pregain travels with a band frame
                changed.push([`${prefix}.pregain`, EQ_PREGAIN, eq.pregain]);
                return;
            }
            const bm = rest[0]?.match(/^b(\d+)$/);
            const n = bm ? Number(bm[1]) : 0;
            const field = rest[1] === 'on' ? 'enabled' : rest[1];
            if (!bm || n < 1 || n > maxBands) fail(`${path}: band must be b1..b${maxBands}`);
            if (rest.length === 1) {                       // set eq1.b3 on|off
                const v = parseValue(EQ_BAND_PARAMS.enabled, value, path);
                (eq.bands[n - 1] ||= emptyBand()).enabled = v;
                sendBand(n - 1);
                changed.push([`${prefix}.b${n}.enabled`, EQ_BAND_PARAMS.enabled, v]);
                return;
            }
            const b = (eq.bands[n - 1] ||= emptyBand()), spec = setField(b, rest.length === 2 ? field : '', value, path, g.kind !== 'dyneq');
            const explicit = list.some(([p]) => p === `${prefix}.b${n}.enabled` || p === `${prefix}.b${n}`);
            if (field !== 'enabled' && !b.enabled && !explicit) {
                b.enabled = 1;
                notes.push(`${prefix}.b${n} was off: turned on`);
            }
            sendBand(n - 1);
            changed.push([`${prefix}.b${n}.${field}`, spec, b[field]]);
        };

        for (let [path, value] of list) {
            let { name, g, rest } = resolve(path);
            if (!rest.length && g.kind !== 'sys' && /^(on|off)$/i.test(value)) { rest = ['enable']; path = `${name}.enable`; }   // set comp on
            if (!rest.length) fail(`${path}: what should be set? (help ${name})`);
            const key = rest[rest.length - 1];

            if (g.kind === 'sys') {
                sysAvailable();
                const spec = SYS_PARAMS[rest[0]];
                if (!spec || rest.length !== 1) fail(`unknown setting ${path} (${Object.keys(SYS_PARAMS).join(', ')})`);
                if (model.sys[spec.key] === undefined) fail(/^batt_/.test(rest[0]) ? `${path}: no battery monitor (INA226) found on this device` : /^(power|auto)_/.test(rest[0]) ? `this firmware has no ${path} (needs a power latch and new firmware)` : /^(startup|shutdown|connect|disconnect|pairing)_/.test(rest[0]) && !model.sounds ? `${path}: this device cannot store sounds` : /^(enc_|tone_db)/.test(rest[0]) ? `this firmware has no ${path} (needs USING_ENCODER and no display)` : /^(bass|mid|treble|step)_/.test(rest[0]) ? `this firmware has no ${path} (needs an encoder, tone potentiometers or a display)` : /^source/.test(rest[0]) ? `this firmware has no ${path} (needs a second input)` : `this firmware has no ${path} (update the firmware)`);
                const v = parseValue(spec, value, path);
                if (spec.key === SYS.WIFI && !model.sys[SYS.WIFI_AVAIL]) fail('this firmware is ONLY_SERIAL: no WiFi');
                if (spec.key === SYS.DUAL && !model.sys[SYS.DUAL_AVAIL]) fail('dual core is not available in this firmware');
                job(`sys#${spec.key}`, () => buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [spec.key, ...floatToLE(v)]));
                changed.push([path, spec, v]);
                continue;
            }

            if (rest.length === 1 && key === 'enable') {
                if (g.locked) fail(`${name} is always on`);
                const v = parseValue(flag(), value, path);
                job(`en#${g.mod}`, () => (v ? buildEnableModule(g.mod) : buildDisableModule(g.mod)));
                changed.push([path, flag(), v]);
                continue;
            }

            if (rest.length === 1 && key === 'filter' && hasFilters(g)) {
                if (filterOf(g) === undefined) fail(`this firmware has no ${path} (update the firmware)`);
                const id = FILTER_PARAM.id, v = model.flat[g.mod][id] = parseValue(FILTER_PARAM, value, path);
                job(`p#${g.mod}#${id}`, () => buildSetParam(g.mod, id, model.flat[g.mod][id]));
                changed.push([path, FILTER_PARAM, v]);
                continue;
            }

            if (isHidden(g, rest)) {
                const back = /^factory$/i.test(value);
                if (rest.length === 1 && !back) fail(`unknown parameter ${path} (help ${name})`);
                for (const [k, spec] of hiddenOf(g, rest, path)) {
                    const at = `${name}.adv.${k}`, v = model.flat[g.mod][spec.id] = back ? spec.usual : parseValue(spec, value, at);
                    job(`p#${g.mod}#${spec.id}`, () => buildSetParam(g.mod, spec.id, model.flat[g.mod][spec.id]));
                    changed.push([at, spec, v]);
                }
                continue;
            }

            const eq = eqOf(name, g, rest);
            if (eq) {
                eqWrite(g, eq, path, value);
            } else if (g.kind === 'lr') {
                fail(`${path}: use ${name}.left or ${name}.right`);
            } else if (g.kind === 'flat') {
                const part = flatSpec(g, rest);
                if (part?.enabled && /^(on|off)$/i.test(value)) { rest = [...rest, 'enabled']; path = `${path}.enabled`; }        // set comp.k2 on
                const spec = flatSpec(g, rest);
                if (!isSpec(spec)) fail(`unknown parameter ${path} (help ${name})`);
                if (!reported(g, spec)) fail(`this firmware has no ${path} (update the firmware)`);
                const on = rest.length > 1 && flatSpec(g, rest.slice(0, -1)).enabled, own = `${name}.${rest[0]}`;
                if (on && spec !== on && !flatValue(g, on) && !list.some(([p]) => p === own || p === `${own}.enabled`)) {
                    model.flat[g.mod][on.id] = 1;
                    job(`p#${g.mod}#${on.id}`, () => buildSetParam(g.mod, on.id, 1));
                    notes.push(`${own} was off: turned on`);
                }
                const v = parseValue(spec, value, path);
                const wire = spec.scale ? Math.round(v * spec.scale) : v;
                (model.flat[g.mod] ||= {})[spec.id] = wire;
                job(`p#${g.mod}#${spec.id}`, () => buildSetParam(g.mod, spec.id, wire));
                changed.push([path, spec, v]);
            } else if (g.kind === 'mix') {
                if (rest.length === 1 && /^(on|off)$/i.test(value)) { rest = [...rest, 'enabled']; path = `${path}.enabled`; }          // set mix1.in2 off
                const spec = flatSpec(g, rest), w = mixWire(g, rest[0]);
                if (!isSpec(spec)) fail(`unknown parameter ${path} (help ${name})`);
                if (!w) fail(`nothing is connected to ${name}.${rest[0]}`);
                const v = parseValue(spec, value, path), id = spec.id + w.pin;
                job(`p#${g.mod}#${id}`, () => buildSetParam(g.mod, id, v));
                changed.push([path, spec, v]);
            } else if (g.kind === 'dyneq') {
                const spec = DYNEQ_PARAMS[key];
                if (!spec || rest.length !== 1) fail(`unknown parameter ${path} (help ${name})`);
                const v = (model.dyneq[g.mod] ||= {});
                v[key] = parseValue(spec, value, path);
                job(`dyneq#${g.mod}`, () => buildSetDynEqThresholds(v.low_thr, v.normal_thr, v.high_thr, v.attack, v.release, v.lookahead, g.mod));
                changed.push([path, spec, v[key]]);
            } else if (g.kind === 'drc') {
                const glob = (model.drcG[g.mod] ||= {});
                if (['full', 'low', 'mid', 'high'].includes(rest[0])) {
                    const spec = DRC_BAND_PARAMS[rest[1]];
                    if (!spec || rest.length !== 2) fail(`${path}: band fields are ${Object.keys(DRC_BAND_PARAMS).join(', ')}`);
                    const band = drcBandIndex(g, rest[0], glob.mode ?? 0);
                    const v = parseValue(spec, value, path);
                    const paramId = 0x20 + band * 8 + spec.id;
                    const wire = spec.scale ? Math.round(v * spec.scale) : v;
                    job(`p#${g.mod}#${paramId}`, () => buildSetParam(g.mod, paramId, wire));
                    changed.push([path, spec, v]);
                } else {
                    const spec = DRC_PARAMS[key];
                    if (!spec || rest.length !== 1) fail(`unknown parameter ${path} (help ${name})`);
                    const v = parseValue(spec, value, path);
                    glob[key] = v;
                    job(`p#${g.mod}#${spec.id}`, () => buildSetParam(g.mod, spec.id, v));
                    changed.push([path, spec, v]);
                }
            } else if (g.kind === 'isf') {
                planIsf(g, name, rest, path, value, { job, changed, notes, after, list });
            }
        }

        // cross-field rules
        for (const g of Object.values(allGroups())) {
            if (g.kind !== 'dyneq' || !jobs.has(`dyneq#${g.mod}`)) continue;
            const v = model.dyneq[g.mod];
            if (!(v.low_thr <= v.normal_thr && v.normal_thr <= v.high_thr))
                fail(`dynamic EQ thresholds must be low_thr <= normal_thr <= high_thr (would be ${fmtNum(v.low_thr)}, ${fmtNum(v.normal_thr)}, ${fmtNum(v.high_thr)})`);
        }

        const frames = [];
        for (const build of jobs.values()) {
            const r = build();
            if (r) frames.push(r);
        }
        return { frames, changed, notes, after };
    }

    function planIsf(g, name, rest, path, value, { job, changed, notes, after }) {
        const isf = isfOf(g);
        const count = () => isf.presetsCount || 1;
        const sendConfig = () => job(`isfcfg#${g.mod}`, () => {
            const ov = isfValue(g, 'override');
            return buildSetIsfConfig(g.mod, count(), isf.rms, isf.slew, ov <= ISF_AUTO ? null : ov, isf.lookahead);
        });
        const commonFrame = (p) => job(`isfp#${g.mod}#${p}`, () => {
            const pr = isf.presets[p];
            return buildSetIsfPreset(g.mod, p, { thresholdDb: pr.threshold, pregainDb: pr.pregain });
        });
        // a preset the device has not been given yet needs threshold/pregain once to become valid
        const ensurePreset = (p) => {
            if (!isf.presets[p]) {
                isf.presets[p] = { threshold: Math.min(0, -96 + p * 5), pregain: 0, bands: [] };
                commonFrame(p);
            }
            return isf.presets[p];
        };

        const pm = rest[0].match(/^p(\d+)$/);
        if (!pm) {
            const key = rest[0];
            const spec = ISF_PARAMS[key];
            if (!spec || rest.length !== 1) fail(`unknown parameter ${path} (help ${name})`);
            const v = parseValue(spec, value, path);
            if (key === 'presets') {
                const old = count();
                isf.presetsCount = v;
                sendConfig();
                for (let p = old; p < v; p++) ensurePreset(p);
            } else if (key === 'override') {
                pendingOv[g.mod] = v;
                sendConfig();
                after.push(() => { if (v <= ISF_AUTO) delete overrides[g.mod]; else overrides[g.mod] = v; });
            } else {
                isf[key] = v;
                sendConfig();
            }
            changed.push([path, spec, v]);
            return;
        }

        const n = Number(pm[1]);
        if (n < 1 || n > NUM_PRESETS) fail(`${path}: preset must be p1..p${NUM_PRESETS}`);
        if (n > count()) fail(`${path}: only ${count()} preset(s) in use — set ${name}.presets ${n} first`);
        const p = n - 1;
        const pr = ensurePreset(p);
        const bm = rest[1]?.match(/^b(\d+)$/);
        if (!bm) {
            const spec = ISF_PRESET_PARAMS[rest[1]];
            if (!spec || rest.length !== 2) fail(`${path}: preset fields are threshold, pregain, b1..b10`);
            pr[rest[1]] = parseValue(spec, value, path);
            commonFrame(p);
            changed.push([path, spec, pr[rest[1]]]);
            return;
        }
        const bn = Number(bm[1]);
        if (bn < 1 || bn > NUM_BANDS) fail(`${path}: band must be b1..b${NUM_BANDS}`);
        const field = rest.length === 2 ? 'enabled' : (rest[2] === 'on' ? 'enabled' : rest[2]);
        const b = (pr.bands[bn - 1] ||= emptyBand()), spec = setField(b, rest.length > 3 ? '' : field, value, path, false);
        if (field !== 'enabled' && !b.enabled) {
            b.enabled = 1;
            notes.push(`${name}.p${n}.b${bn} was off: turned on`);
        }
        job(`isfb#${g.mod}#${p}#${bn - 1}`, () => { usable(b); return buildSetIsfBandParams(g.mod, p, bn - 1, pr); });
        changed.push([`${name}.p${n}.b${bn}.${field}`, spec, b[field]]);
    }

    async function refreshed() {
        if (!(await sync())) fail('no answer from the device (state request timed out)');
    }

    /** Send, report refusals, then read the state back and redraw the app's controls. */
    async function commit(frames) {
        const replies = await sendAndWait(frames);
        const bad = replies.filter(r => r.code !== 0);
        const missing = frames.length - replies.length;
        const readBack = await sync();
        if (bad.length) fail(`device refused ${bad.length} of ${frames.length} command(s): ` +
            bad.map(r => `module 0x${r.mod.toString(16)} code 0x${r.code.toString(16)}`).join(', '));
        if (missing > 0) print(`warning: no acknowledge for ${missing} command(s)`, 'cli-err');
        if (!readBack) fail('sent, but reading the state back timed out');
    }

    /** Warns of the constants on a line that nobody has said yes to yet. true: it did, and the line has to wait. */
    function warned(list, args) {
        const risks = [], lines = [];
        for (const [path, value] of list) {
            const { name, g, rest } = resolve(path);
            if (!isHidden(g, rest) || rest.length !== 2 || /^factory$/i.test(value)) continue;
            const [[k, spec]] = hiddenOf(g, rest, path), at = `${name}.adv.${k}`;
            if (parseValue(spec, value, at) === spec.usual || !spec.risk || known.has(spec)) continue;
            lines.push(`warning: ${at} is a constant of the algorithm (now ${formatValue(spec, flatValue(g, spec))}, factory ${formatValue(spec, spec.usual)}): ${spec.risk}`);
            risks.push(spec);
        }
        if (!risks.length) return false;
        lines.forEach(l => print(l, 'cli-err'));
        print('nothing has been changed yet:  yes  changes it, any other line drops it', 'cli-dim');
        held = { args, risks };
        return true;
    }

    async function setCommand(args) {
        const list = assignments(args);
        const force = list.length === 1 && list[0][0] === 'sys.wifi' && /\s*force$/i.test(list[0][1]);
        await refreshed();
        if (io.transport?.() === 'websocket' && !force &&
            list.some(([p, v]) => p === 'sys.wifi' && /^(off|0|false|no)$/i.test(v))) {
            fail('you are connected over WiFi: turning it off disconnects this app.  Type:  wifi off force');
        }
        if (force) list[0][1] = list[0][1].replace(/\s*force$/i, '');
        if (warned(list, args)) return;
        const p = plan(list);
        if (force && io.transport?.() === 'websocket') {     // the link goes down with the command: nothing to read back
            await sendAndWait(p.frames);
            return print('WiFi is being switched off — reconnect over USB, or turn it on from the display menu', 'cli-ok');
        }
        p.after.forEach(fn => fn());                    // before the state is read back: the panels are drawn from it
        pendingOv = {};
        await commit(p.frames);
        p.notes.forEach(n => print(n, 'cli-dim'));
        // echo what the device holds now, so a value it clamped or ignored is visible
        for (const [path, spec, wanted] of p.changed) {
            const got = readBack(path);
            if (got === undefined) print(`ok  ${path} = ${formatValue(spec, wanted)}`, 'cli-ok');
            else {
                const same = spec.kind === 'num' ? Math.abs(got - wanted) <= Math.max(0.051, Math.abs(wanted) * 0.002)
                           : Math.round(got) === Math.round(wanted);
                if (same) print(`ok  ${path} = ${formatValue(spec, got)}`, 'cli-ok');
                else print(`!!  ${path} = ${formatValue(spec, got)}  (asked for ${formatValue(spec, wanted)})`, 'cli-err');
            }
        }
    }

    /** Current value of a path in the model (undefined: not reported). */
    function readBack(path) {
        const { name, g, rest } = resolve(path);
        const key = rest[rest.length - 1];
        if (g.kind === 'sys') return model.sys[SYS_PARAMS[rest[0]].key];
        if (rest.length === 1 && key === 'enable') return enabledOf(g);
        if (rest.length === 1 && key === 'filter') return filterOf(g);
        if (isHidden(g, rest)) return flatValue(g, g.adv[key]);
        if (g.kind === 'flat') return flatValue(g, flatSpec(g, rest));
        if (g.kind === 'mix') return mixValue(mixWire(g, rest[0]) ?? {}, rest[1]);
        const at = eqOf(name, g, rest);
        if (at) {
            const eq = model.eq[at.key], [what, field = 'enabled'] = at.rest;
            return what === 'pregain' ? eq?.pregain : eq?.bands[Number(what.slice(1)) - 1]?.[field];
        }
        if (g.kind === 'dyneq') return model.dyneq[g.mod]?.[key];
        if (g.kind === 'drc') {
            if (rest.length === 2) return model.drcB[g.mod]?.[drcBandIndex(g, rest[0], model.drcG[g.mod]?.mode ?? 0)]?.[rest[1]];
            return model.drcG[g.mod]?.[key];
        }
        const pm = rest[0].match(/^p(\d+)$/);
        if (!pm) return key === 'override' ? undefined : isfValue(g, key);
        const pr = isfOf(g).presets[Number(pm[1]) - 1];
        if (rest.length === 2 && !/^b\d+$/.test(rest[1])) return pr?.[rest[1]];
        return pr?.bands[Number(rest[1].slice(1)) - 1]?.[rest[2] || 'enabled'];
    }

    // ── Effect graph ───────────────────────────────────────────────────────

    const GRAPH_USAGE = 'graph add <block> [before <block>]   graph move <block> before <block>   graph remove <block>   ' +
                        'graph connect <a> <b>   graph cut <a> <b>   graph name <block> [<text>]   graph apply | revert | factory';

    /** What the blocks of the graph in use need, the largest first. */
    function showLoad() {
        const all = Object.entries(model.blocks).filter(([, b]) => b.runs).sort((a, b) => b[1].load - a[1].load);
        if (all.length) print(`cpu: ${all.reduce((sum, [, b]) => sum + b.load, 0).toFixed(1)} % of one core = ` +
            all.map(([id, b]) => `${graphCore.nameOf(model.graph, Number(id))} ${b.load.toFixed(1)}`).join(', '));
    }

    function showGraph() {
        graphCore.describe(draft ? draft.graph : model.graph).forEach(l => print(l));
        if (draft) print('draft: graph apply sends it to the device, graph revert drops it', 'cli-dim');
    }

    async function sendGraph(graph) {
        // One frame at a time: a refused one ends the transfer
        for (const f of graphCore.buildFrames(graph)) {
            const [r] = await collectAcks(1, true, () => io.send(f), timeoutMs);
            if (!r) fail('no answer to the graph command');
            if (r.code !== 0) fail(`the device refused the graph: ${graph ? graphCore.errorText(graph, r.data) : `error ${r.data[1]}`}`);
        }
        if (!(await sync())) fail('sent, but reading the state back timed out');
        if (graph && !graphCore.same(graph, model.graph)) fail('the device holds another graph than the one sent');
    }

    async function graphCommand(args) {
        await refreshed();
        if (!model.graph) fail('this firmware has no effect graph (update the firmware)');
        if (draft && graphCore.takeInputs(draft.graph, draft.base, model.graph)) draft.base = model.graph;           // no more than a mixer was set
        if (draft && !graphCore.same(draft.base, model.graph)) {
            draft = null;
            print('the graph on the device has changed: the draft was dropped', 'cli-dim');
        }
        const word = (args.shift() || '').toLowerCase();
        const names = args.map(a => a.toLowerCase());
        const count = (...n) => { if (!n.includes(names.length)) fail(`usage: ${GRAPH_USAGE}`); };
        let edit;
        switch (word) {
            case '': showGraph(); showLoad(); print(GRAPH_USAGE, 'cli-dim'); return;
            case 'connect': count(2); edit = (g) => graphCore.connect(g, names[0], names[1]); break;
            case 'cut':     count(2); edit = (g) => graphCore.cut(g, names[0], names[1]); break;
            case 'remove':  count(1); edit = (g) => graphCore.remove(g, names[0]); break;
            case 'add': case 'move':
                if (word === 'add') count(1, 3); else count(3);
                if (names.length === 3 && names[1] !== 'before') fail(`usage: ${GRAPH_USAGE}`);
                if (word === 'add') edit = (g) => print(`added: ${graphCore.add(g, names[0], names[2], model.graph)}`);
                else                edit = (g) => graphCore.move(g, names[0], names[2]);
                break;
            case 'name':                                        // as it was typed, in quotation marks or not
                if (!names.length) count(1);
                edit = (g) => graphCore.setLabel(g, names[0], args.slice(1).join(' ').replace(/^"(.*)"$/, '$1'));
                break;
            case 'revert': count(0); draft = null; return showGraph();
            case 'factory':
                count(0);
                draft = null;
                await sendGraph(null);
                print('ok  factory graph in use', 'cli-ok');
                return showGraph();
            case 'apply':
                count(0);
                if (!draft) fail('nothing to apply');
                await sendGraph(draft.graph);
                draft = null;
                print('ok  graph in use (save <1-5> keeps it in a preset)', 'cli-ok');
                return showGraph();
            default: fail(`usage: ${GRAPH_USAGE}`);
        }
        const g = graphCore.clone(draft ? draft.graph : model.graph);
        try { edit(g); } catch (e) { fail(e.message); }
        draft = { graph: g, base: model.graph };
        showGraph();
    }

    // ── Bluetooth module ───────────────────────────────────────────────────

    const at = { bytes: [], timer: null, asked: null, got: null };      // asked: waits for REPORT_BT_AT, got: for a line

    /** What the module sends, by lines. It also speaks without being asked, and does not end every line. */
    function onAtBytes(bytes) {
        clearTimeout(at.timer);
        for (const b of bytes) {
            if (b !== 10 && b !== 13) at.bytes.push(b);
            if (b === 10 || b === 13 || at.bytes.length >= AT_LINE) atLine();
        }
        if (at.bytes.length) at.timer = setTimeout(atLine, AT_IDLE_MS);
    }

    function atLine() {
        const text = new TextDecoder().decode(Uint8Array.from(at.bytes));
        at.bytes = [];
        if (!text) return;
        io.print('AT: ' + text.replace(/[\u0000-\u001F\u007F]/g, c => '\\x' + c.charCodeAt(0).toString(16).padStart(2, '0')), 'cli-at');
        at.got?.();
    }

    async function atCommand(text) {
        if (!text) fail('usage: atcmd <AT command>');
        const there = await withTimeout((done) => { at.asked = done; io.send(buildBtAtProbe()); }, () => undefined, timeoutMs);
        at.asked = null;
        if (there === undefined) fail('no answer from the device');
        if (!there) fail('this firmware has no connection to the Bluetooth module (USING_AT_COMMAND_FOR_BT)');
        const bytes = new TextEncoder().encode(text + '\r\n');
        const reply = await withTimeout(async (done) => {
            at.got = () => done(true);
            for (let i = 0; i < bytes.length; i += AT_FRAME) await io.send(buildBtAtSend(bytes.slice(i, i + AT_FRAME)));
        }, () => false, Math.min(timeoutMs, AT_REPLY_MS));
        at.got = null;
        if (!reply) print('no answer from the Bluetooth module', 'cli-dim');
    }

    // ── Sounds for switching on and off, for Bluetooth and for the source ──────────────────

    const SOUND_USAGE = 'usage: sound startup|shutdown|connect|disconnect|pairing|source_bt|source_aux load | play | remove';
    const SOUND_PIECE = 60, SOUND_REPORT = 16 * SOUND_PIECE, SOUND_AHEAD = 2 * SOUND_REPORT;   // the device reports every 16 pieces
    const u32 = (v) => [v & 255, v >>> 8 & 255, v >>> 16 & 255, v >>> 24 & 255];
    const soundFrame = (op, slot, rest = []) => buildFrame(CMD.SOUND, MODULE.SYSTEM, [op, slot, ...rest]);

    function onSoundReport(d) {
        if (d[0] === 1) { soundGot = leToInt32(d, 1) >>> 0; soundNews?.({}); }
        else if (d[0] === 2) soundNews?.({ result: d[1] });
    }

    /** Resolves with the next report about a transfer, or when none comes. */
    const nextSoundNews = (ms) => new Promise((resolve) => {
        const t = setTimeout(() => { soundNews = null; resolve(); }, ms);
        soundNews = () => { clearTimeout(t); soundNews = null; resolve(); };
    });

    const soundText = (s) => !s?.frames ? 'none' : `${fmtNum(s.frames / 48000)} s, ${s.channels === 2 ? 'stereo' : 'mono'}`;

    function crc32(bytes) {
        let crc = ~0;
        for (const b of bytes) { crc ^= b; for (let k = 0; k < 8; k++) crc = crc >>> 1 ^ (crc & 1 ? 0xEDB88320 : 0); }
        return ~crc >>> 0;
    }

    async function soundOrder(frame, refused) {
        const r = await sendAndWait([frame]);
        if (!r.length) fail('no answer from the device');
        if (r[0].code !== 0) fail(refused);
    }

    /** Waits until the device has stored or removed something. */
    async function soundStored(frame) {
        let result = null;
        const wait = new Promise((resolve) => {
            const t = setTimeout(resolve, 30000);
            soundNews = (n) => { if (n.result === undefined) return; result = n.result; clearTimeout(t); resolve(); };
        });
        try { await soundOrder(frame, 'the device refused that'); await wait; } finally { soundNews = null; }
        if (result !== 0) fail(result === null ? 'the device did not finish it' : result === 1 ? 'the sound arrived damaged, try again' : 'the flash of the device could not be written');
    }

    async function sendSound(slot, sound) {
        const { pcm, channels } = sound, bytes = new Uint8Array(pcm.buffer, pcm.byteOffset, pcm.byteLength), total = bytes.length;
        await soundOrder(soundFrame(1, slot, [channels, ...u32(pcm.length / channels)]), 'the device has no memory for this sound');
        let got = 0, pos = 0, losses = 0, told = 0;
        soundGot = 0;
        while (got < total) {
            for (; pos < Math.min(total, got + SOUND_AHEAD); pos += SOUND_PIECE)
                await io.send(buildFrame(CMD.SOUND_DATA, MODULE.SYSTEM, [...u32(pos), ...bytes.subarray(pos, pos + SOUND_PIECE)]));
            if (soundGot <= got) await nextSoundNews(1000);
            if (!io.connected()) fail('connection lost');
            const lost = soundGot <= got || (soundGot % SOUND_REPORT && soundGot < total);   // silence, or the report of a gap
            got = soundGot;
            if (lost) {
                if (++losses > 5 + got / 10000) fail('the device loses parts of the sound, does its firmware belong to this app?');
                pos = got;                                              // again from there
            }
            if (got * 10 / total >= told + 1 && got < total) { told = Math.floor(got * 10 / total); print(`${told * 10} %`, 'cli-dim'); }
        }
        print('storing it, the music stops for a few seconds...', 'cli-dim');
        await soundStored(soundFrame(2, slot, u32(crc32(bytes))));
    }

    async function soundCommand(args) {
        const slot = SOUNDS.indexOf((args[0] || '').toLowerCase()), what = (args[1] || '').toLowerCase();
        if (args.length && (slot < 0 || args.length !== 2 || !['load', 'play', 'remove'].includes(what))) fail(SOUND_USAGE);
        await refreshed();
        if (!model.sounds) fail('this device cannot store sounds (needs an ESP32-S3 with 16 MB and the partition table of this firmware: flash its _install.bin once)');
        const name = SOUNDS[slot];
        if (!args.length) {
            model.sounds.forEach((s, i) => print(`${SOUNDS[i]}: ${soundText(s)}${s.frames ? `, ${fmtNum(model.sys[SYS_PARAMS[soundLevel(i)].key])} dB` : ''}`));
            return print(SOUND_USAGE.replace('usage: ', '') + '      set sys.startup_db <dB>', 'cli-dim');
        }
        if (!model.sounds[slot]) fail(`this firmware has no ${name} sound (${/^source/.test(name) ? 'needs a second input' : 'update the firmware'})`);
        if (what !== 'load' && !model.sounds[slot].frames) fail(`there is no ${name} sound`);
        if (what === 'play') {
            await soundOrder(soundFrame(3, slot), 'the device cannot play it now');
            return print(`playing the ${name} sound (only heard while there is an input clock)`, 'cli-ok');
        }
        if (what === 'load') {
            if (!soundFile) fail('the device had not reported its sounds yet, try again');
            let sound;
            try { sound = await io.readSound(soundFile, SOUND_SECONDS); } catch (e) { fail(e.message); }
            if (!sound.pcm.length) fail(`${sound.name} is empty`);
            print(`${sound.name}: ${Math.round(sound.pcm.length * 2 / 1024)} KB to send${sound.cut ? ', only the first ' + SOUND_SECONDS + ' s' : ''}`);
            await sendSound(slot, sound);
        } else await soundStored(soundFrame(4, slot));
        await refreshed();
        print(`ok  ${name}: ${soundText(model.sounds?.[slot])}`, 'cli-ok');
    }

    // ── Test signals ───────────────────────────────────────────────────────

    const TEST_USAGE = 'usage: test sine [freq=1000]|pink|sweep [from=20] [to=20000]  [level=-20] [out=both|left|right|sub] [at=input|output] [sec=30]     test stop';

    function testText(t) {
        if (!t.kind) return 'no test signal';
        const hz = t.kind === 1 ? ` ${fmtNum(t.from)} Hz` : t.kind === 3 ? ` ${fmtNum(t.from)} to ${fmtNum(t.to)} Hz` : '';
        return `${TEST_KINDS[t.kind]}${hz}, ${fmtNum(t.level)} dB, out=${TEST_PARAMS.out.names[t.out]}, at=${TEST_PARAMS.at.names[t.behind]}, ${fmtNum(Math.round(t.ms / 100) / 10)} s left`;
    }

    async function testCommand(args) {
        const word = (args[0] || '').toLowerCase(), kind = TEST_KINDS.indexOf(word), stop = word === 'stop';
        if (args.length && !(stop ? args.length === 1 : kind > 0)) fail(TEST_USAGE);
        const v = {};
        for (const a of args.slice(1)) {
            const [, key, value] = a.toLowerCase().match(/^(\w+)=(.+)$/) ?? [];
            if (!TEST_PARAMS[key] || (key === 'freq' && kind !== 1) || ((key === 'from' || key === 'to') && kind !== 3)) fail(`test ${word}: "${a}"?  ${TEST_USAGE}`);
            v[key] = parseValue(TEST_PARAMS[key], value, key);
        }
        const sub = v.out === 3, out = v.out ?? 0, at = v.at ?? Number(sub), level = v.level ?? (at ? -40 : -20);         // straight to the output: no volume in between
        if (sub && !at) fail('out=sub: only with at=output');
        if (kind === 2 && level > TEST_PINK_MAX) fail(`pink: up to ${TEST_PINK_MAX} dB, or its peaks clip`);
        await refreshed();
        if (!model.test) fail('this firmware has no test signals (update the firmware)');
        if (!args.length) { print(testText(model.test)); return print(TEST_USAGE.replace('usage: ', ''), 'cli-dim'); }
        if (sub && !hasSub()) fail('this firmware has no sub output (USING_SUB_OUT)');
        const from = kind === 3 ? v.from ?? 20 : v.freq ?? (sub ? 50 : 1000), to = kind === 3 ? v.to ?? 20000 : from, ms = Math.round(1000 * (v.sec ?? [0, 30, 60, 10][kind]));
        const r = await sendAndWait([buildFrame(CMD.TEST, MODULE.SYSTEM, stop ? [0] : [kind, out, at, 0, ...floatToLE(level), ...floatToLE(from), ...floatToLE(to), ...u32(ms)])]);
        if (!r.length) fail('no answer from the device');
        if (r[0].code !== 0) fail(`the device refused that: it needs an input clock${sub ? ', and the sub output has to be on' : ''}`);
        print(stop ? 'the test signal is off' : `playing: ${testText({ kind, out, behind: at, level, from, to, ms })}`, 'cli-ok');
    }

    const HELP = [
        'get                               list the groups',
        'get <group|path>                  show values        e.g. get comp    get eq1.b3    get sys',
        'set <path> <value>                e.g. set comp.threshold -20',
        'set <group|band> k=v k=v ...      e.g. set eq1.b1 type=hp freq=40 q=0.7 on',
        'set <block>.adv k=v ...           hidden parameters, in no panel    e.g. get bassenh1.adv    set bassenh1.adv.gate -100    set bassenh1.adv factory',
        'yes                               to the warning that comes before the first change of a constant (help <block> marks them)',
        'enable <module> / disable <module>',
        'save <1-5> / load <1-5>           device presets (changes are not saved until you save)',
        'graph                             show the effect graph, and what its blocks need',
        'graph add <block> [before <block>]    e.g. graph add eq before drc    (it gets its own name, eq3, and starts switched off; gain, a crossover and a mixer are on)',
        'graph move <block> before <block>     graph remove <block>     graph connect|cut <a> <b>',
        'graph connect <block> <mixer>     to its next free input, or to one of them: mix1.in2    (graph add eq before mix1.in2, set mix1.in2 gain=-3 invert=on)',
        'graph connect <crossover>.<low|mid|high> <b>     one of its outputs    e.g. graph add xover before post_gain, graph connect xover1.low sub, set xover1 f1=100 type1=lr24',
        'graph add aux                     the second input, if the firmware has one    e.g. graph add mix before menu_gain, graph connect aux mix1',
        'graph name <block> [<text>]       what you call it    e.g. graph name eq3 Front speakers',
        'graph apply|revert|factory        edits are a draft until apply',
        'sys                               mute, dual core, output guard, WiFi (stored at once, not part of presets)',
        'wifi on|off      sys defaults      reboot',
        'crash [forget]                    what the device recorded when its firmware crashed',
        'sound                             your own sounds    sound startup|shutdown|connect|disconnect|pairing|source_bt|source_aux load | play | remove    set sys.connect_db -10    set sys.pairing_s 10',
        'test                              a signal in place of the music    test sine|pink|sweep [freq=] [from=] [to=] [level=] [out=both|left|right|sub] [at=input|output] [sec=]    test stop',
        'set sys.bt_query <AT command>     asks the Bluetooth module for the connected device; set sys.bt_connected <text>: in its answer when there is one',
        'set sys.source bt|aux|mix     what is heard when the graph has an AUX IN; mix = both, only here',
        'set sys.enc_<turn|push_turn|click1|click2|click3|hold|long> <action>     encoder of a device without a display (help sys); set sys.at1 <AT command>: for the actions at1 to at3; sys.bt_vol_up, sys.bt_vol_down: for bt_volume and volume_both; sys.tone_db: level of its tones, -60 = none',
        'set sys.step_<volume|tone|sub> <dB>     one step of the encoder    set sys.<bass|mid|treble>_<min|max> <dB>: range of the tone on the device',
        'password [set <password> | off]   for apps that come over WiFi; over USB nobody is asked',
        'atcmd <AT command>                send it to the Bluetooth module; what comes back is shown as  AT: ...',
        'log on|off       prof on|off       clear',
        'help <group>                      parameters and ranges of a group'
    ];

    async function helpCommand(args) {
        const name = (args[0] || '').toLowerCase();
        if (name && !GROUPS[name] && io.connected()) await sync();         // the blocks of its graph
        if (!name) { HELP.forEach(l => print(l)); print('groups: ' + Object.keys(allGroups()).join(' '), 'cli-dim'); return; }
        if (name === 'set' || name === 'atcmd') { HELP.filter(l => l.startsWith(name)).forEach(l => print(l)); return; }
        if (name === 'graph') {
            HELP.filter(l => l.startsWith('graph')).forEach(l => print(l));
            if (model.graph) print('blocks to add: ' + graphCore.addNames(draft ? draft.graph : model.graph, blockModel.hasAux(model)).join(' '), 'cli-dim');
            print('sub source: graph connect <block> mono     stereo sub: graph remove mono', 'cli-dim');
            return;
        }
        const g = allGroups()[name];
        if (!g) fail(`no help for "${args[0]}"`);
        print(`# ${g.title}`, 'cli-dim');
        const table = (prefix, params) => Object.entries(params).forEach(([k, s]) => print(`${prefix}.${k}   ${describe(s)}`));
        const bandHelp = (steep) => (steep ? ['slope', 'ripple'] : ['ripple']).forEach(f => print(`${f} (dB${f === 'slope' ? ' per octave' : ''}): only ${eqTypes.NAMES.filter((_, t) => eqTypes.has(t, f)).join(' ')}`, 'cli-dim'));
        if (!g.locked && g.kind !== 'sys') print(`${name}.enable   on|off`);
        if (hasFilters(g)) print(`${name}.filter   ${describe(FILTER_PARAM)}`);
        if (g.kind === 'flat') {
            table(name, Object.fromEntries(Object.entries(g.params).filter(([, s]) => isSpec(s))));
            if (g.params.k1) { table(`${name}.k1`, g.params.k1); table(`${name}.k2..k5`, g.params.k2); }
            if (g.params.low) table(`${name}.<low|mid|high>`, g.params.low);
        } else if (g.kind === 'mix') { table(`${name}.in1..in${graphCore.MIX_INPUTS}`, MIX_PARAMS);
        } else if (g.kind === 'eq') { print(`${name}.pregain   ${describe(EQ_PREGAIN)}`); table(`${name}.b1..b${g.bands || NUM_BANDS}`, EQ_BAND_PARAMS); bandHelp(true); }
        else if (EQ_SIDES[g.kind]) {
            const [a, b] = Object.keys(EQ_SIDES[g.kind]);
            if (g.kind === 'dyneq') table(name, DYNEQ_PARAMS);
            print(`${name}.${a}.pregain, ${name}.${b}.pregain   ${describe(EQ_PREGAIN)}`);
            table(`${name}.${a}.b1..b10`, g.kind === 'dyneq' ? FLAT_BAND_PARAMS : EQ_BAND_PARAMS);
            print(`${name}.${b}.b1..b10   (same fields as ${a})`, 'cli-dim');
            bandHelp(g.kind !== 'dyneq');
        } else if (g.kind === 'drc') {
            table(name, DRC_PARAMS);
            table(`${name}.<full|low|mid|high>`, DRC_BAND_PARAMS);
            print('bands: mode=full has "full"; 2band has low, high; 3band has low, mid, high', 'cli-dim');
        } else if (g.kind === 'isf') {
            table(name, ISF_PARAMS);
            print('override is not reported by the device: get shows the value last set from this app', 'cli-dim');
            table(`${name}.p1..p10`, ISF_PRESET_PARAMS);
            table(`${name}.p1..p10.b1..b10`, FLAT_BAND_PARAMS);
            bandHelp(false);
        } else {
            table('sys', SYS_PARAMS);
            Object.keys(SYS_TEXTS).forEach(k => print(`sys.${k}   text, ${SYS_TEXT_MAX} characters at most`));
            print('sys defaults    reboot', 'cli-dim');
            print('mute_source level: mute when the input stays below mute_db for mute_ms (in master mode "clock" means level too)', 'cli-dim');
            print('wifi off force: needed when you are connected over WiFi yourself', 'cli-dim');
        }
        if (g.adv) Object.entries(g.adv).forEach(([k, s]) => print(`${name}.adv.${k}   ${describe(s)}${factoryText(s)}${s.risk ? '   constant' : ''}`));
    }

    function slotArg(args) {
        const n = Number(args[0]);
        if (args.length !== 1 || !Number.isInteger(n) || n < 1 || n > 5) fail('preset number is 1..5');
        return n - 1;
    }

    async function run(line) {
        const args = line.trim().split(/\s+/).filter(Boolean);
        if (!args.length) return;
        const word = args.shift().toLowerCase(), waits = held;
        held = null;
        const text = line.trim().match(/^(?:set\s+)?sys[.\s]\s*(bt_query|bt_connected|bt_vol_up|bt_vol_down|at[123])(?:\s*=\s*|\s+)(\S.*)$/i);

        switch (word) {
            case 'help': case '?': return helpCommand(args);
            case 'clear': case 'cls': return io.clear?.();
        }
        if (!io.connected()) fail('not connected');

        switch (word) {
            case 'log':
            case 'prof': {
                const v = parseValue(flag(), args[0] ?? '', `${word}`);
                (word === 'log' ? io.log : io.profile)?.(!!v);
                return print(`${word === 'log' ? 'firmware log' : 'CPU profile'} ${v ? 'on' : 'off'}`, 'cli-ok');
            }
            case 'get': case 'show':
                await refreshed();
                return getCommand(args);
            case 'set':
                return text ? setSysText(text[1].toLowerCase(), text[2]) : setCommand(args);
            case 'yes':
                if (!waits || args.length) fail('there is nothing to say yes to');
                waits.risks.forEach(r => known.add(r));
                return setCommand(waits.args);
            case 'enable': case 'disable': {
                if (args.length !== 1) fail(`usage: ${word} <module>`);
                return setCommand([`${args[0]}.enable`, word === 'enable' ? 'on' : 'off']);
            }
            case 'wifi':
                if (!args.length) { await refreshed(); return getCommand(['sys.wifi']); }
                return setCommand(['sys.wifi', args.join(' ')]);
            case 'sys':
                if (args[0] === 'defaults') {
                    await refreshed(); sysAvailable();
                    await commit([buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [SYS.DEFAULTS, ...floatToLE(0)])]);
                    print('mute, dual core, output guard, power button, automatic off, the level of the sounds, the question to the Bluetooth module, the source and the encoder are back to the config.h defaults', 'cli-ok');
                    return showSys();
                }
                if (text) return setSysText(text[1].toLowerCase(), text[2]);
                if (args.length) return setCommand([`sys.${args[0]}`, ...args.slice(1)]);
                await refreshed(); return showSys();
            case 'reboot': {
                await refreshed(); sysAvailable();
                const r = await sendAndWait([buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [SYS.REBOOT, ...floatToLE(0)])]);
                if (!r.length || r[0].code !== 0) fail('the device did not accept the reboot command');
                io.restarts?.();
                return print('rebooting...', 'cli-ok');
            }
            case 'crash': {
                if (args.length > 1 || (args.length && args[0].toLowerCase() !== 'forget')) fail('usage: crash [forget]');
                await refreshed();
                const c = crashOf(model);
                if (!c) return print('no crash recorded', 'cli-dim');
                if (args.length) {
                    const r = await sendAndWait([buildFrame(CMD.CRASH, MODULE.SYSTEM, [1])]);
                    if (!r.length || r[0].code !== 0) fail('the device could not erase it');
                    return print('forgotten', 'cli-ok');
                }
                print(`crash.task = ${c.task}`);
                print(`crash.reason = ${c.reason}`);
                print(`crash.firmware = ${c.elf}${c.same ? '' : '   (not the firmware that runs now)'}`);
                return print(`crash.at = ${c.at.join(' ')}`);
            }
            case 'save': {
                const i = slotArg(args);
                await refreshed();
                const r = await collectAcks(1, true, () => io.savePreset(i), timeoutMs);
                if (!r.length) fail('no answer to the save command');
                if (r[0].code !== 0) fail('the device could not save the preset');
                return print(`preset ${i + 1} saved`, 'cli-ok');
            }
            case 'load': {
                const i = slotArg(args);
                const ok = await dump(() => io.loadPreset(i), true);        // the device answers with a full state dump
                if (!ok) fail(ok === false ? 'the device could not load the preset' : 'no answer to the load command');
                return print(`preset ${i + 1} loaded`, 'cli-ok');
            }
            case 'graph':
                return graphCommand(args);
            case 'sound':
                return soundCommand(args);
            case 'password':
                return passwordCommand(line.trim().slice(word.length).trim());
            case 'test':
                return testCommand(args);
            case 'atcmd':                                       // as it was typed: capitals and spaces count
                return atCommand(line.trim().slice(word.length).trim());
            default:
                fail(`unknown command "${word}" (help)`);
        }
    }

    async function passwordCommand(rest) {
        const [, what, text = ''] = /^(\S*)\s*(.*)$/.exec(rest), op = what.toLowerCase();
        await refreshed();
        if (model.access === undefined) fail('this firmware asks for no password (it has no WiFi, or is an older one)');
        if (!op) return print(`password = ${model.access ? 'set' : 'none'}`);
        if (!(op === 'set' && text) && !(op === 'off' && !text)) fail('usage: password [set <password> | off]');
        const wrong = op === 'set' ? accessCore.wrong(text) : '';
        if (wrong) fail(wrong);
        const r = await sendAndWait([io.password(op === 'set' ? text : null)]);
        if (!r.length || r[0].code !== 0) fail('the device did not store it');
        return print(op === 'set' ? 'ok  password set, this app is remembered' : 'ok  no password any more', 'cli-ok');
    }

    /** `sound ... load`, and the device can have that sound as far as it is known */
    function wantsSound(line) {
        const w = line.trim().toLowerCase().split(/\s+/), slot = SOUNDS.indexOf(w[1]);
        return w.length === 3 && w[0] === 'sound' && w[2] === 'load' && slot >= 0 && io.connected() && (waiter || !lastDump || model.sounds?.[slot]);
    }

    /**
     * Run one line; lines are executed one after another. Never rejects. to(text, cls): takes what it prints instead of io.print.
     * The file for a sound is asked for at once, in the click or key press that this comes from (see chooseSound()), and the line gets
     * in the queue when there is one.
     */
    function exec(line, to = null, file = null) {
        if (!file && wantsSound(line)) return io.chooseSound().then((f) => f ? exec(line, to, f) : (to ?? io.print)('nothing was chosen', 'cli-dim'));
        queue = queue.then(() => { out = to; soundFile = file; return run(line); }).catch((e) => {
            print(e instanceof CliError ? e.message : `internal error: ${e && e.message}`, 'cli-err');
            if (!(e instanceof CliError)) console.error(e);
        }).then(() => { out = null; });
        return queue;
    }

    /** Tab completion of the last word. Returns the candidates. */
    function complete(text) {
        const words = text.split(/\s+/);
        const last = words[words.length - 1].toLowerCase();
        let list;
        if (words.length === 1) list = ['get', 'set', 'enable', 'disable', 'save', 'load', 'graph', 'atcmd', 'sys', 'sound', 'test', 'wifi', 'password', 'reboot', 'crash', 'log', 'prof', 'help', 'clear'];
        else if (words[0].toLowerCase() === 'atcmd') list = [];
        else if (words[0].toLowerCase() === 'password') list = words.length === 2 ? ['set', 'off'] : [];
        else if (words[0].toLowerCase() === 'sound') list = words.length === 2 ? SOUNDS : words.length === 3 ? ['load', 'play', 'remove'] : [];
        else if (words[0].toLowerCase() === 'test') {
            const kind = TEST_KINDS.indexOf((words[1] || '').toLowerCase()), key = last.split('=')[0];
            if (words.length === 2) list = [...TEST_KINDS.slice(1), 'stop'];
            else if (kind < 1) list = [];
            else list = last.includes('=') ? (TEST_PARAMS[key]?.names ?? []).map(n => `${key}=${n}`) : [...[[], ['freq'], [], ['from', 'to']][kind], 'level', 'out', 'at', 'sec'].map(k => `${k}=`);
        }
        else if (words[0].toLowerCase() === 'graph') {
            const g = draft ? draft.graph : model.graph;
            if (words.length === 2) list = ['connect', 'cut', 'add', 'move', 'remove', 'name', 'apply', 'revert', 'factory'];
            else if (words.length > 3 && words[1] === 'name') list = [];
            else if (words.length === 4 && /^(add|move)$/.test(words[1])) list = ['before'];
            else list = !g ? [] : words.length === 3 && words[1] === 'add' ? graphCore.addNames(g, blockModel.hasAux(model)) : /^(remove|name)$/.test(words[1]) ? graphCore.blockNames(g)
                      : g.nodes.flatMap(n => [graphCore.nameOf(g, n.id), ...(graphCore.isSplit(n) ? graphCore.OUTS.map(o => `${graphCore.nameOf(g, n.id)}.${o}`) : []), ...(n.kind === graphCore.KIND.MIXER ? graphCore.inputsOf(g, n.id).map(w => graphCore.inputName(g, w)) : [])]);
        } else {
            list = [];
            for (const [name, g] of Object.entries(allGroups())) {
                list.push(name);
                const add = (o, at = name) => Object.entries(o).forEach(([k, s]) => { list.push(`${at}.${k}`); if (!isSpec(s)) add(s, `${at}.${k}`); });
                const addEq = (at) => { list.push(`${at}.pregain`); for (let i = 1; i <= (g.bands || NUM_BANDS); i++) list.push(`${at}.b${i}`); };
                if (g.kind === 'flat') add(g.params);
                else if (g.kind === 'mix') graphCore.inputsOf(model.graph, g.mod).forEach(w => { list.push(`${name}.in${w.pin + 1}`); add(MIX_PARAMS, `${name}.in${w.pin + 1}`); });
                else if (g.kind === 'eq') addEq(name);
                else if (EQ_SIDES[g.kind]) { if (g.kind === 'dyneq') add(DYNEQ_PARAMS); Object.keys(EQ_SIDES[g.kind]).forEach(side => addEq(`${name}.${side}`)); }
                else if (g.kind === 'drc') { add(DRC_PARAMS); ['full', 'low', 'mid', 'high'].forEach(b => add(DRC_BAND_PARAMS, `${name}.${b}`)); }
                else if (g.kind === 'isf') add(ISF_PARAMS);
                else { add(SYS_PARAMS); Object.keys(SYS_TEXTS).forEach(k => list.push(`${name}.${k}`)); }
                if (!g.locked && g.kind !== 'sys') list.push(`${name}.enable`);
                if (hasFilters(g)) list.push(`${name}.filter`);
                if (g.adv) { list.push(`${name}.adv`); add(g.adv, `${name}.adv`); }
            }
        }
        return list.filter(c => c.startsWith(last));
    }

    return { onFrame, exec, complete };
}

return { createCli, tables: { GROUPS, TYPE_GROUPS, EQ_BAND_PARAMS, FLAT_BAND_PARAMS, EQ_PREGAIN, DYNEQ_PARAMS, DRC_PARAMS, DRC_BAND_PARAMS, ISF_PARAMS, ISF_PRESET_PARAMS,
                              MIX_PARAMS, FILTER_PARAM, hasFilters, NUM_BANDS, NUM_PRESETS, DUMP_FRAMES, flag,
                              SYS, SYS_PARAMS, SYS_TEXTS, SYS_TEXT_MAX, SOUNDS, soundLevel, TEST_PARAMS, TEST_PINK_MAX, RESET_REASONS, OFF_REASONS, crashOf } };
})();

export const createCli = cliModule.createCli;
export const cliTables = cliModule.tables;      // the one list of all parameters: a file with a drawing uses it too, block-settings.js

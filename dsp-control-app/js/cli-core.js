/**
 * @file cli-core.js
 * @brief Command language of the CLI tab: parsing, ranges, and the frames each command turns into.
 *        No DOM here, so it can be tested in Node against a simulated device.
 *
 * The CLI never trusts what the sliders think: before a command it asks the device for a full state dump and
 * keeps its own copy of what the device REPORTED (real units), and after a change it reads the state again.
 *
 *   get [<group|path>]                 set <path> <value>          set <group> key=value key=value ...
 *   enable|disable <module>            save <1-5>   load <1-5>     chain [sub] [set a,b,c | move <m> <pos|up|down>]
 *   graph [connect <a> <b> | cut <a> <b> | add <block> [before <block>] | move <block> before <block> | remove <block> |
 *          apply | revert | factory]
 *   sys   wifi on|off   reboot         help [<group>|set]          log on|off   prof on|off   clear
 */

import {
    CMD, MODULE, buildFrame, buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds,
    buildSetIsfPreset, buildSetIsfBandParams, buildSetIsfConfig, buildSetChainOrder,
    buildEnableModule, buildDisableModule, floatToLE, leToFloat
} from './protocol.js';
import { graphCore } from './graph-core.js';

// Everything lives inside this function: scripts/build_webui.py concatenates the app's files into one script,
// so names at file level would collide between files.
const cliModule = (() => {
const SYS = { MUTE_SOURCE: 1, MUTE_DB: 2, MUTE_MS: 3, DUAL: 4, GUARD: 5, WIFI: 6, RATE_MUTE_MS: 7, REBOOT: 0x70, DEFAULTS: 0x71,
              MUTED: 0x80, LEVEL: 0x81, PIN: 0x82, DUAL_AVAIL: 0x83, MASTER: 0x84, WIFI_AVAIL: 0x85 };

const EQ_TYPE_NAMES = ['pk', 'ls', 'hs', 'lp', 'hp', 'bp', 'notch', 'lp1', 'hp1'];
const NUM_BANDS = 10, NUM_PRESETS = 10;
const ISF_AUTO = -9999;

// ─── Parameter specs ─────────────────────────────────────────────────────────
// num(min,max,unit) | int(min,max,unit) | flag() | pick([...names])

const num  = (min, max, unit = '', extra = {}) => ({ kind: 'num', min, max, unit, ...extra });
const int  = (min, max, unit = '', extra = {}) => ({ kind: 'int', min, max, unit, ...extra });
const flag = (extra = {}) => ({ kind: 'flag', ...extra });
const pick = (names, extra = {}) => ({ kind: 'pick', names, ...extra });

const GAIN_PARAMS = {
    gain: { ...num(-96, 24, 'dB'), id: 0 }, mute: { ...flag(), id: 1 }, mono: { ...flag(), id: 2 }
};
const COMP_PARAMS = {
    threshold:   { ...num(-60, 0, 'dB'), id: 0 },
    ratio_below: { ...num(0.1, 10, ':1'), id: 1, scale: 100 },
    ratio_above: { ...num(1, 10, ':1'), id: 2, scale: 100 },
    attack:      { ...int(1, 2000, 'ms'), id: 3 },
    release:     { ...int(1, 2000, 'ms'), id: 4 },
    pregain:     { ...num(0.01, 7.99, 'x linear'), id: 5 },
    lookahead:   { ...num(0, 10, 'ms'), id: 6 }
};
const EXCITER_PARAMS = {
    cutoff: { ...int(300, 10000, 'Hz'), id: 0 }, dry: { ...int(0, 100, '%'), id: 1 }, wet: { ...int(0, 100, '%'), id: 2 }
};
const DYNBASS_PARAMS = {
    cutoff:       { ...int(30, 300, 'Hz'), id: 0 },
    boost:        { ...num(0, 24, 'dB'), id: 1 },
    enhanced:     { ...flag(), id: 2 },
    boost_thr:    { ...num(-60, 0, 'dB'), id: 3 },
    neutral_thr:  { ...num(-60, 0, 'dB'), id: 4 },
    clip_thr:     { ...num(-60, 0, 'dB'), id: 5 },
    clip_attack:  { ...int(1, 2000, 'ms'), id: 6 },
    clip_release: { ...int(1, 2000, 'ms'), id: 7 },
    lookahead:    { ...num(0, 10, 'ms'), id: 8 }
};
const VBASS_PARAMS = {
    xover:     { ...int(40, 250, 'Hz'), id: 0 },
    intensity: { ...int(0, 100, '%'), id: 1 },
    gain:      { ...num(-12, 12, 'dB'), id: 2 },
    even_mix:  { ...int(0, 100, '%'), id: 3 },
    fund_cut:  { ...int(0, 200, 'Hz', { hint: '0 = off, else 20..200' }), id: 4 }
};
const DYNEQ_PARAMS = {
    low_thr:    num(-60, 0, 'dB'), normal_thr: num(-60, 0, 'dB'), high_thr: num(-60, 0, 'dB'),
    attack:     int(1, 2000, 'ms'), release: int(1, 2000, 'ms'), lookahead: num(0, 10, 'ms')
};
const DRC_PARAMS = {
    mode:  pick(['full', '2band', '3band']),
    xover: pick(['bw1', 'lr2', 'lr4', 'q']),
    fc1:   int(20, 20000, 'Hz'), fc2: int(20, 20000, 'Hz'),
    q_lp:  num(0.1, 10, ''), q_hp: num(0.1, 10, '')
};
const DRC_BAND_PARAMS = {
    threshold: { ...num(-90, 0, 'dB'), id: 0 },
    ratio:     { ...num(1, 100, ':1'), id: 1, scale: 100 },
    attack:    { ...int(1, 2000, 'ms'), id: 2 },
    release:   { ...int(1, 2000, 'ms'), id: 3 },
    pregain:   { ...num(-72, 18, 'dB'), id: 4 },
    lookahead: { ...num(0, 10, 'ms'), id: 5 }
};
const EQ_BAND_PARAMS = {
    enabled: flag(), type: pick(EQ_TYPE_NAMES), freq: int(20, 20000, 'Hz'), gain: num(-24, 24, 'dB'), q: num(0.1, 20, '')
};
const EQ_PREGAIN = num(-24, 24, 'dB');
const ISF_PARAMS = {
    presets:   int(1, NUM_PRESETS, ''),
    rms:       int(10, 30000, 'ms'), slew: int(10, 30000, 'ms'), lookahead: num(0, 10, 'ms'),
    override:  num(-96, 0, 'dB', { auto: true })
};
const ISF_PRESET_PARAMS = { threshold: num(-96, 0, 'dB'), pregain: num(-24, 24, 'dB') };

const SYS_PARAMS = {
    mute_source: { ...pick(['off', 'clock', 'level']), key: SYS.MUTE_SOURCE },
    mute_db:     { ...num(-96, 0, 'dBFS'), key: SYS.MUTE_DB },
    mute_ms:     { ...int(100, 600000, 'ms'), key: SYS.MUTE_MS },
    rate_mute_ms: { ...int(100, 60000, 'ms'), key: SYS.RATE_MUTE_MS },
    dualcore:    { ...flag(), key: SYS.DUAL },
    guard:       { ...flag(), key: SYS.GUARD },
    wifi:        { ...flag(), key: SYS.WIFI }
};

// ─── Groups ──────────────────────────────────────────────────────────────────
// kind: flat (SET_PARAM) | eq | lr (two EQs) | dyneq | drc | isf | sys.  mod = module that receives the frames.

const GROUPS = {
    pre_gain:  { kind: 'flat', mod: MODULE.PRE_GAIN, params: GAIN_PARAMS, locked: true, title: 'Pre Gain' },
    pre_eq:    { kind: 'eq', mod: MODULE.PRE_EQ, bands: 3, locked: true, title: 'Pre EQ (tone)' },
    comp:      { kind: 'flat', mod: MODULE.COMPANDER, params: COMP_PARAMS, title: 'Compander' },
    exciter:   { kind: 'flat', mod: MODULE.EXCITER, params: EXCITER_PARAMS, title: 'Exciter' },
    dynbass:   { kind: 'flat', mod: MODULE.DYNAMIC_BASS, params: DYNBASS_PARAMS, title: 'Dynamic Bass' },
    vbass:     { kind: 'flat', mod: MODULE.VIRTUAL_BASS, params: VBASS_PARAMS, title: 'Virtual Bass' },
    dyneq:     { kind: 'dyneq', mod: MODULE.DYNAMIC_EQ, title: 'Dynamic EQ' },
    isf1:      { kind: 'isf', mod: MODULE.ISF_1, which: 'isf1', title: 'ISF 1' },
    isf2:      { kind: 'isf', mod: MODULE.ISF_2, which: 'isf2', title: 'ISF 2' },
    eq1:       { kind: 'eq', mod: MODULE.EQ_DSP_1, title: 'Parametric EQ 1' },
    eq2:       { kind: 'eq', mod: MODULE.EQ_DSP_2, title: 'Parametric EQ 2' },
    lreq:      { kind: 'lr', mod: MODULE.LEFTRIGHT_EQ, title: 'Left/Right EQ' },
    eq_left:   { kind: 'eq', mod: MODULE.LEFTRIGHT_EQ, title: 'EQ Left (on/off shared with eq_right)' },
    eq_right:  { kind: 'eq', mod: MODULE.LEFTRIGHT_EQ, right: true, title: 'EQ Right (on/off shared with eq_left)' },
    drc:       { kind: 'drc', mod: MODULE.DRC, title: 'Multiband DRC' },
    post_gain: { kind: 'flat', mod: MODULE.POST_GAIN, params: GAIN_PARAMS, locked: true, title: 'Post Gain (left/right)' },

    'sub':         { kind: 'flat', mod: MODULE.SUB_GAIN, sub: true, title: 'Sub output (enable = on/off)',
                     params: { gain: { ...num(-96, 24, 'dB'), id: 0 }, mute: { ...flag(), id: 1 }, invert: { ...flag(), id: 2 } } },
    'sub.dynbass': { kind: 'flat', mod: MODULE.SUB_DYNAMIC_BASS, sub: true, params: DYNBASS_PARAMS, title: 'Sub Dynamic Bass' },
    'sub.vbass':   { kind: 'flat', mod: MODULE.SUB_VIRTUAL_BASS, sub: true, params: VBASS_PARAMS, title: 'Sub Virtual Bass' },
    'sub.eq':      { kind: 'eq', mod: MODULE.SUB_EQ, sub: true, title: 'Sub EQ' },
    'sub.dyneq':   { kind: 'dyneq', mod: MODULE.SUB_DYNAMIC_EQ, sub: true, title: 'Sub Dynamic EQ' },
    'sub.drc':     { kind: 'drc', mod: MODULE.SUB_DRC, sub: true, title: 'Sub DRC' },
    'sub.isf':     { kind: 'isf', mod: MODULE.ISF_2, which: 'isf2', sub: true, title: 'Sub ISF (ISF 2)' },

    sys:       { kind: 'sys', title: 'System settings' }
};

// Blocks that were added to the graph, by type. Their name and module ID come from the graph: see allGroups()
const TYPE = graphCore.TYPE;
const TYPE_GROUPS = {
    [TYPE.VOLUME]:       { kind: 'flat', params: { ...GAIN_PARAMS, invert: { ...flag(), id: 3 } }, title: 'Gain' },
    [TYPE.EQ]:           { kind: 'eq', title: 'Parametric EQ' },
    [TYPE.COMPANDER]:    { kind: 'flat', params: COMP_PARAMS, title: 'Compander' },
    [TYPE.EXCITER]:      { kind: 'flat', params: EXCITER_PARAMS, title: 'Exciter' },
    [TYPE.DYNAMIC_BASS]: { kind: 'flat', params: DYNBASS_PARAMS, title: 'Dynamic Bass' },
    [TYPE.VIRTUAL_BASS]: { kind: 'flat', params: VBASS_PARAMS, title: 'Virtual Bass' },
    [TYPE.DYNAMIC_EQ]:   { kind: 'dyneq', title: 'Dynamic EQ' },
    [TYPE.ISF]:          { kind: 'isf', title: 'ISF' },
    [TYPE.LEFTRIGHT_EQ]: { kind: 'lr', title: 'Left/Right EQ' },
    [TYPE.DRC]:          { kind: 'drc', title: 'Multiband DRC' }
};

// Groups with two EQs: the side in a path -> the side in the model
const EQ_SIDES = { dyneq: { low: 'lo', high: 'hi' }, lr: { left: 'm', right: 'r' } };

/** The EQ that a path is about: that of the group, or one of its two. undefined: the path is about something else. */
function eqOf(name, g, rest) {
    const side = g.kind === 'eq' ? (g.right ? 'r' : 'm') : EQ_SIDES[g.kind]?.[rest[0]];
    if (!side) return undefined;
    const at = g.kind === 'eq' ? { prefix: name, rest } : { prefix: `${name}.${rest[0]}`, rest: rest.slice(1) };
    return { ...at, side, key: `${g.mod}:${side}` };
}

// Names used in the chain commands, per chain
const CHAIN_IDS = {
    main: { comp: MODULE.COMPANDER, exciter: MODULE.EXCITER, dynbass: MODULE.DYNAMIC_BASS, vbass: MODULE.VIRTUAL_BASS,
            dyneq: MODULE.DYNAMIC_EQ, isf1: MODULE.ISF_1, isf2: MODULE.ISF_2, eq1: MODULE.EQ_DSP_1, eq2: MODULE.EQ_DSP_2,
            lreq: MODULE.LEFTRIGHT_EQ, drc: MODULE.DRC },
    sub:  { dynbass: MODULE.SUB_DYNAMIC_BASS, vbass: MODULE.SUB_VIRTUAL_BASS, eq: MODULE.SUB_EQ,
            dyneq: MODULE.SUB_DYNAMIC_EQ, isf: MODULE.ISF_2, drc: MODULE.SUB_DRC }
};
const chainName = (chain, id) =>
    Object.keys(CHAIN_IDS[chain]).find(k => CHAIN_IDS[chain][k] === id) ||
    ({ [MODULE.PRE_EQ]: 'pre_eq', [MODULE.PRE_GAIN]: 'pre_gain', [MODULE.POST_GAIN]: 'post_gain',
       [MODULE.MMPARAMGAIN]: 'menu_gain', [MODULE.SUB_GAIN]: 'sub' })[id] || `0x${id.toString(16)}`;

// Bit in the main enable mask (DspPipeline::getEnableMask) / in the sub mask
const MASK_BIT = {
    [MODULE.PRE_EQ]: 1, [MODULE.PRE_GAIN]: 2, [MODULE.COMPANDER]: 3, [MODULE.EXCITER]: 4, [MODULE.DYNAMIC_BASS]: 5,
    [MODULE.DYNAMIC_EQ]: 6, [MODULE.ISF_1]: 7, [MODULE.ISF_2]: 8, [MODULE.EQ_DSP_1]: 9, [MODULE.EQ_DSP_2]: 10,
    [MODULE.LEFTRIGHT_EQ]: 11, [MODULE.DRC]: 12, [MODULE.POST_GAIN]: 13, [MODULE.VIRTUAL_BASS]: 14
};
const SUB_MASK_BIT = {
    [MODULE.SUB_GAIN]: 0, [MODULE.SUB_DYNAMIC_BASS]: 1, [MODULE.SUB_EQ]: 2, [MODULE.SUB_DYNAMIC_EQ]: 3,
    [MODULE.SUB_DRC]: 4, [MODULE.SUB_VIRTUAL_BASS]: 5, [MODULE.ISF_2]: 6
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
    return spec.auto ? `auto | ${range}` : (spec.hint ? `${range} (${spec.hint})` : range);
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

const emptyBand = () => ({ enabled: 0, type: 0, freq: 1000, gain: 0, q: 0.707 });
const emptyEq = () => ({ pregain: 0, bands: [] });
// A band the device never had reports 0 Hz / q 0: switching it on must not design a filter from that
const usable = (b) => {
    if (b.enabled && !(b.freq >= 20)) b.freq = 1000;
    if (b.enabled && !(b.q >= 0.1)) b.q = 0.707;
    return b;
};

// ─── Model of what the device reported ───────────────────────────────────────

function emptyModel() {
    return {
        flat: {},           // flat[mod][paramId] = value (as reported)
        eq: {},             // eq[key] = { pregain, bands[] }      key: `${mod}:${'m'|'r'|'lo'|'hi'}`
        dyneq: {},          // dyneq[mod] = { low_thr, ... }
        drcG: {},           // drc globals, per module
        drcB: {},           // drcB[mod][band] = { threshold, ... }
        isf: { [MODULE.ISF_1]: { presets: [] }, [MODULE.ISF_2]: { presets: [] } },
        mask: null, subMask: null, preset: null,
        chain: { main: null, sub: null },
        graph: null, graphRx: graphCore.createReceiver(),
        blocks: {},         // blocks[mod] = { on, runs, load in % of one core }: every effect of the graph
        sys: {}
    };
}

const isDrc = (model, mod) => mod === MODULE.DRC || mod === MODULE.SUB_DRC ||
    !!model.graph?.nodes.some(n => n.id === mod && n.kind === TYPE.DRC);        // added: the graph comes first

function updateModel(model, frame) {
    const d = frame.data, mod = frame.moduleId;
    const f = (o) => leToFloat(d, o);
    const isf = (id) => (model.isf[id] ||= { presets: [] });
    switch (frame.cmd) {
        case CMD.SET_PARAM: {
            if (d.length < 5) return;
            const p = d[0], v = f(1);
            if (isDrc(model, mod)) {
                // report layout: 0 mode, 1 xover, 2 fc1, 3 Q(LP) Q6.10, 4 fc2, 5 Q(HP) Q6.10, 0x20.. bands
                if (p >= 0x20 && p <= 0x3F) {
                    const bands = (model.drcB[mod] ||= []);
                    const band = (bands[(p - 0x20) >> 3] ||= {});
                    const key = Object.keys(DRC_BAND_PARAMS)[(p - 0x20) & 7];
                    if (key) band[key] = v;         // reported in real units (ratio too)
                } else {
                    const g = (model.drcG[mod] ||= {});
                    const key = ['mode', 'xover', 'fc1', 'q_lp', 'fc2', 'q_hp'][p];
                    if (key) g[key] = (p === 3 || p === 5) ? v / 1024 : v;
                }
            } else {
                (model.flat[mod] ||= {})[p] = v;
            }
            return;
        }
        case CMD.SET_EQ_BAND:
        case CMD.SET_DYNEQ_LOW_BAND:
        case CMD.SET_DYNEQ_HIGH_BAND: {
            if (d.length < 19) return;
            let idx = d[4], side = 'm';
            if (frame.cmd === CMD.SET_DYNEQ_LOW_BAND) side = 'lo';
            else if (frame.cmd === CMD.SET_DYNEQ_HIGH_BAND) side = 'hi';
            else if (idx & 0x80) { side = 'r'; idx &= 0x7F; }
            const eq = (model.eq[`${mod}:${side}`] ||= emptyEq());
            eq.pregain = f(0);
            eq.bands[idx] = { enabled: d[5] ? 1 : 0, type: d[6], freq: f(7), gain: f(11), q: f(15) };
            return;
        }
        case CMD.SET_DYNEQ_THRESH:
            if (d.length >= 24) model.dyneq[mod] = { low_thr: f(0), normal_thr: f(4), high_thr: f(8),
                                                     attack: f(12), release: f(16), lookahead: f(20) };
            return;
        case CMD.REPORT_ISF_CONFIG:
            if (d.length >= 13) Object.assign(isf(mod), { rms: f(1), slew: f(5), lookahead: f(9) });
            return;
        case CMD.REPORT_ISF:
            if (d.length >= 16) Object.assign(isf([MODULE.ISF_1, MODULE.ISF_2][d[0]] ?? d[0]), { presetsCount: d[15], lookahead: f(9) });
            return;
        case CMD.REPORT_ISF_PRESET:
            if (d.length >= 9) Object.assign(isf(mod).presets[d[0]] ||= { bands: [] }, { threshold: f(1), pregain: f(5) });
            return;
        case CMD.REPORT_ISF_BAND_PER_PRESET:
            if (d.length >= 16)
                (isf(mod).presets[d[0]] ||= { bands: [] }).bands[d[1]] = { enabled: d[2] ? 1 : 0, type: d[3], freq: f(4), gain: f(8), q: f(12) };
            return;
        case CMD.REPORT_ENABLE_MASK:
            if (mod === MODULE.SUB_GAIN && d.length === 1) model.subMask = d[0];
            else if (d.length >= 2) model.mask = d[0] | (d[1] << 8);
            return;
        case CMD.CURRENT_PRESET_INDEX:
            if (d.length >= 1) model.preset = d[0];
            return;
        case CMD.REPORT_CHAIN_ORDER:
            if (d.length >= 2) model.chain[mod === MODULE.SUB_GAIN ? 'sub' : 'main'] =
                { head: d[0], tail: d[1], ids: Array.from(d).slice(2) };     // no IDs: the graph is not two plain chains
            return;
        case CMD.REPORT_GRAPH:
            model.graph = model.graphRx.push(d) || model.graph;
            return;
        case CMD.REPORT_BLOCKS:
            for (let o = 2; o + 5 <= d.length; o += 5)
                model.blocks[d[o]] = { on: d[o + 2] & 1, runs: (d[o + 2] >> 1) & 1, load: (d[o + 3] | (d[o + 4] << 8)) / 10 };
            return;
        case CMD.SYS_REPORT:
            if (d.length >= 5) model.sys[d[0]] = f(1);
            return;
        default:
            return;
    }
}

// Frames that only come as part of a state dump (REPORT_ISF also feeds the app's level meter)
const DUMP_FRAMES = new Set([CMD.SET_PARAM, CMD.SET_EQ_BAND, CMD.SET_DYNEQ_LOW_BAND, CMD.SET_DYNEQ_HIGH_BAND, CMD.SET_DYNEQ_THRESH,
                             CMD.REPORT_ISF_CONFIG, CMD.REPORT_ISF_PRESET, CMD.REPORT_ISF_BAND_PER_PRESET, CMD.REPORT_GRAPH, CMD.REPORT_BLOCKS]);

// ─── The CLI ─────────────────────────────────────────────────────────────────

/**
 * @param io.send(frame)            write one frame to the device
 * @param io.print(text, cls)       cls: '' | 'cli-ok' | 'cli-err' | 'cli-dim'
 * @param io.connected()            boolean
 * @param io.transport()            'serial' | 'websocket'
 * @param io.requestSync(rebuild)   send GET_ALL_STATE; rebuild = true also redraws the app's controls
 * @param io.loadPreset(i) / savePreset(i)      0-based, keep the app's preset buttons in step
 * @param io.getIsfOverride(which) / setIsfOverride(which, v)   the device does not report it
 * @param io.log(on) / profile(on) / clear()
 */
function createCli(io, opts = {}) {
    const timeoutMs = opts.timeoutMs ?? 3000;
    let model = emptyModel();
    let waiter = null;          // state dump in progress: { resolve, sawPreset, load = started by a load command }
    let acks = null;            // collecting ACKs: { want, list, resolve, sys = those of module SYSTEM only }
    let lastDump = 0;           // when the last frame of a state dump came
    let queue = Promise.resolve();
    let pendingOv = {};         // ISF override given on the line being planned, by module ID
    const addedOv = {};         // ISF override of added blocks, which the app does not know
    let draft = null;           // edited graph that is not applied yet: { graph, base = the device's graph it started from }

    const print = (t, c = '') => io.print(t, c);

    function onFrame(frame) {
        updateModel(model, frame);
        if (DUMP_FRAMES.has(frame.cmd)) lastDump = Date.now();
        if (frame.cmd === CMD.REPORT_GRAPH && model.graph)
            for (const id in addedOv) if (!model.graph.nodes.some(n => n.id === Number(id) && n.kind === TYPE.ISF)) delete addedOv[id];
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
        model = emptyModel();
        waiter = { resolve: done, sawPreset: false, load };
        request();
    }, () => { waiter = null; }, timeoutMs);

    const sync = (rebuild = false) => dump(() => io.requestSync(rebuild));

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

    const isfOf = (g) => (model.isf[g.mod] ||= { presets: [] });

    function isfValue(g, key) {
        const isf = isfOf(g);
        if (key === 'presets') return isf.presetsCount;
        if (key === 'override') return pendingOv[g.mod] ?? (g.added ? addedOv[g.mod] : io.getIsfOverride?.(g.which)) ?? ISF_AUTO;
        return isf[key];
    }

    function bandLine(b) {
        return `${b.enabled ? 'on ' : 'off'}  ${EQ_TYPE_NAMES[b.type] ?? b.type}  ${fmtNum(b.freq)} Hz  ${fmtNum(b.gain)} dB  q ${fmtNum(b.q)}`;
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
        const on = enabledOf(g);
        print(`# ${g.title}${g.locked ? '  (always on)' : `  — ${on === undefined ? '?' : on ? 'ENABLED' : 'disabled'}`}` +
              (model.graph && !model.graph.nodes.some(n => n.id === g.mod) ? '  (not in the effect graph)' : ''), 'cli-dim');
        if (g.kind === 'flat') {
            for (const [k, spec] of Object.entries(g.params)) print(`${name}.${k} = ${formatValue(spec, flatValue(g, spec))}`);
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
            if (k === 'dualcore' && !s[SYS.DUAL_AVAIL]) note = '   (not available in this firmware)';
            print(`sys.${k} = ${formatValue(spec, s[spec.key])}${note}`);
        }
        const level = s[SYS.LEVEL];
        print(`sys.mute_pin = ${s[SYS.PIN] < 0 ? 'none (define MUTE_PIN in pin_config.h)' : 'GPIO ' + fmtNum(s[SYS.PIN])}`, 'cli-dim');
        print(`sys.muted = ${s[SYS.MUTED] ? 'yes' : 'no'}`, 'cli-dim');
        print(`sys.input_level = ${level <= -139 ? 'silent / not measured yet' : fmtNum(level) + ' dBFS'}`, 'cli-dim');
        print(`sys.master_mode = ${s[SYS.MASTER] ? 'yes' : 'no'}`, 'cli-dim');
    }

    /** Split "sub.eq.b3.freq" into the group and the rest. */
    function resolve(path) {
        const parts = path.toLowerCase().split('.');
        let name = parts[0], rest = parts.slice(1);
        if (name === 'sub' && rest.length && GROUPS[`sub.${rest[0]}`]) { name = `sub.${rest[0]}`; rest = rest.slice(1); }
        return { name, g: groupOf(name), rest };
    }

    function getCommand(args) {
        if (!args.length) {
            print('groups: ' + Object.entries(allGroups()).filter(([, g]) => !g.sub || hasSub()).map(([n]) => n).join(' '));
            print(`preset ${model.preset === null ? '?' : model.preset + 1}    (get <group>, chain, sys)`, 'cli-dim');
            return;
        }
        for (const path of args) {
            const { name, g, rest } = resolve(path);
            if (!rest.length) { showGroup(name); continue; }
            const key = rest[rest.length - 1];
            if (g.kind === 'sys') {
                sysAvailable();
                if (!SYS_PARAMS[key]) fail(`unknown setting sys.${key}`);
                print(`sys.${key} = ${formatValue(SYS_PARAMS[key], model.sys[SYS_PARAMS[key].key])}`);
                continue;
            }
            if (rest.length === 1 && key === 'enable') { print(`${name}.enable = ${enabledOf(g) ? 'on' : 'off'}`); continue; }
            const eq = eqOf(name, g, rest);
            if (eq) {
                const bands = g.bands || NUM_BANDS, bm = eq.rest[0]?.match(/^b(\d+)$/);
                if (!eq.rest.length) showEq(eq.prefix, eq.key, bands);
                else if (eq.rest[0] === 'pregain') print(`${eq.prefix}.pregain = ${fmtNum((model.eq[eq.key] || emptyEq()).pregain)} dB`);
                else if (bm && Number(bm[1]) >= 1 && Number(bm[1]) <= bands) showEq(eq.prefix, eq.key, bands, Number(bm[1]) - 1);
                else fail(`unknown parameter ${path}`);
            } else if (g.kind === 'flat') {
                if (rest.length !== 1 || !g.params[key]) fail(`unknown parameter ${path}`);
                print(`${name}.${key} = ${formatValue(g.params[key], flatValue(g, g.params[key]))}`);
            } else if (g.kind === 'lr') {
                fail(`${path}: use ${name}.left or ${name}.right`);
            } else if (g.kind === 'dyneq') {
                if (rest.length !== 1 || !DYNEQ_PARAMS[key]) fail(`unknown parameter ${path}`);
                print(`${name}.${key} = ${formatValue(DYNEQ_PARAMS[key], (model.dyneq[g.mod] || {})[key])}`);
            } else if (g.kind === 'drc') {
                const v = model.drcG[g.mod] || {};
                if (['full', 'low', 'mid', 'high'].includes(rest[0])) showDrcBand(g, name, rest[0], v.mode ?? 0);
                else if (DRC_PARAMS[key]) print(`${name}.${key} = ${formatValue(DRC_PARAMS[key], v[key])}`);
                else fail(`unknown parameter ${path}`);
            } else if (g.kind === 'isf') {
                const pm = rest[0].match(/^p(\d+)$/);
                if (pm && Number(pm[1]) >= 1 && Number(pm[1]) <= NUM_PRESETS) getIsfPreset(g, name, Number(pm[1]) - 1, rest.slice(1), path);
                else if (ISF_PARAMS[key]) print(`${name}.${key} = ${formatValue(ISF_PARAMS[key], isfValue(g, key))}`);
                else fail(`unknown parameter ${path}`);
            }
        }
    }

    // ── Writing ────────────────────────────────────────────────────────────

    /**
     * "set a.b 1" or "set a.b c=1 d=2 on" → [[fullPath, valueText], ...]
     * A bare on/off after a prefix means <prefix>.enabled (EQ band) or <prefix>.enable (module).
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
                out.push([`${prefix}.${/\.b\d+$/.test(prefix) ? 'enabled' : 'enable'}`, a]);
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

        // drc.mode must be applied before band values of the same line are mapped to band numbers
        list = [...list].sort((a, b) => (/\.mode$/.test(b[0]) ? 1 : 0) - (/\.mode$/.test(a[0]) ? 1 : 0));

        const eqWrite = (g, { key: k, side, prefix, rest }, path, value) => {
            const eq = (model.eq[k] ||= emptyEq());
            const maxBands = g.bands || NUM_BANDS;
            const sendBand = (i) => job(`${k}#${i}`, () => {
                const b = usable(eq.bands[i] || emptyBand());
                const q88 = Math.round(b.gain * 256), q610 = Math.round(b.q * 1024);    // wire format of the SET commands
                if (g.kind === 'dyneq') return buildSetDynEqBand(side === 'hi', i, eq.pregain, b.enabled, b.type, b.freq, q88, q610, g.mod);
                return buildSetEqBand(g.mod, side === 'r' ? i | 0x80 : i, eq.pregain, b.enabled, b.type, b.freq, q88, q610);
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
            const spec = EQ_BAND_PARAMS[field];
            if (!spec || rest.length !== 2) fail(`${path}: band fields are ${Object.keys(EQ_BAND_PARAMS).join(', ')}`);
            const b = (eq.bands[n - 1] ||= emptyBand());
            b[field] = parseValue(spec, value, path);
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
                if (model.sys[spec.key] === undefined) fail(`this firmware has no ${path} (update the firmware)`);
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

            const eq = eqOf(name, g, rest);
            if (eq) {
                eqWrite(g, eq, path, value);
            } else if (g.kind === 'lr') {
                fail(`${path}: use ${name}.left or ${name}.right`);
            } else if (g.kind === 'flat') {
                const spec = g.params[key];
                if (!spec || rest.length !== 1) fail(`unknown parameter ${path} (help ${name})`);
                const v = parseValue(spec, value, path);
                if (key === 'fund_cut' && v > 0 && v < 20) fail(`${path}: 0 (off) or 20..200 Hz`);
                const wire = spec.scale ? Math.round(v * spec.scale) : v;
                (model.flat[g.mod] ||= {})[spec.id] = wire;
                job(`p#${g.mod}#${spec.id}`, () => buildSetParam(g.mod, spec.id, wire));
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
                    // SET ids differ from the report ids
                    const paramId = { mode: 0, xover: 1, fc1: 2, fc2: 3, q_lp: 4, q_hp: 5 }[key];
                    job(`p#${g.mod}#${paramId}`, () => buildSetParam(g.mod, paramId, v));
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
                after.push(() => { if (g.added) addedOv[g.mod] = v; else io.setIsfOverride?.(g.which, v <= ISF_AUTO ? null : v); });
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
        const spec = EQ_BAND_PARAMS[field];
        if (!spec || rest.length > 3) fail(`${path}: band fields are ${Object.keys(EQ_BAND_PARAMS).join(', ')}`);
        const b = (pr.bands[bn - 1] ||= emptyBand());
        b[field] = parseValue(spec, value, path);
        if (field !== 'enabled' && !b.enabled) {
            b.enabled = 1;
            notes.push(`${name}.p${n}.b${bn} was off: turned on`);
        }
        job(`isfb#${g.mod}#${p}#${bn - 1}`, () => { usable(b); return buildSetIsfBandParams(g.mod, p, bn - 1, pr); });
        changed.push([`${name}.p${n}.b${bn}.${field}`, spec, b[field]]);
    }

    async function refreshed() {
        if (!(await sync(false))) fail('no answer from the device (state request timed out)');
    }

    /** Send, report refusals, then read the state back and redraw the app's controls. */
    async function commit(frames) {
        const replies = await sendAndWait(frames);
        const bad = replies.filter(r => r.code !== 0);
        const missing = frames.length - replies.length;
        const readBack = await sync(true);
        if (bad.length) fail(`device refused ${bad.length} of ${frames.length} command(s): ` +
            bad.map(r => `module 0x${r.mod.toString(16)} code 0x${r.code.toString(16)}`).join(', '));
        if (missing > 0) print(`warning: no acknowledge for ${missing} command(s)`, 'cli-err');
        if (!readBack) fail('sent, but reading the state back timed out');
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
        const p = plan(list);
        if (force && io.transport?.() === 'websocket') {     // the link goes down with the command: nothing to read back
            await sendAndWait(p.frames);
            return print('WiFi is being switched off — reconnect over USB, or turn it on from the display menu', 'cli-ok');
        }
        await commit(p.frames);
        p.after.forEach(fn => fn());
        pendingOv = {};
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
        if (g.kind === 'flat') return flatValue(g, g.params[key]);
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

    async function chainCommand(args) {
        await refreshed();
        let chain = 'main';
        if (args[0] === 'sub' || args[0] === 'main') chain = args.shift();
        const show = () => {
            const c = model.chain[chain];
            if (!c) fail(chain === 'sub' ? 'this firmware has no sub chain' : 'the device did not report its chain order');
            if (!c.ids.length) fail('the effect graph is not two plain chains: use the graph commands (graph factory brings the chains back)');
            const fixed = (i) => i < c.head || i >= c.ids.length - c.tail;
            print(`${chain} chain: ` + c.ids.map((id, i) => fixed(i) ? `[${chainName(chain, id)}]` : chainName(chain, id)).join(' > '));
        };
        if (!args.length) { show(); print('[..] = fixed.   chain [sub] move <module> <position|up|down>   chain [sub] set a,b,c,...', 'cli-dim'); return; }
        const c = model.chain[chain];
        if (!c || !c.ids.length) show();
        const movable = c.ids.slice(c.head, c.ids.length - c.tail);
        const idOf = (n) => {
            const id = CHAIN_IDS[chain][String(n).toLowerCase()];
            if (id === undefined || !movable.includes(id)) fail(`"${n}" is not a movable module of the ${chain} chain (${movable.map(m => chainName(chain, m)).join(', ')})`);
            return id;
        };
        let order;
        const sub = args.shift().toLowerCase();
        if (sub === 'set') {
            const names = args.join(' ').split(/[\s,>]+/).filter(Boolean);
            order = names.map(idOf);
            const missing = movable.filter(m => !order.includes(m));
            if (missing.length || order.length !== movable.length || new Set(order).size !== order.length)
                fail(`list every movable module exactly once (missing: ${missing.map(m => chainName(chain, m)).join(', ') || 'none'})`);
        } else if (sub === 'move') {
            if (args.length !== 2) fail('usage: chain [sub] move <module> <position|up|down>');
            const id = idOf(args[0]);
            const from = movable.indexOf(id);
            const to = args[1] === 'up' ? from - 1 : args[1] === 'down' ? from + 1 : Number(args[1]) - 1;
            if (!Number.isInteger(to) || to < 0 || to >= movable.length) fail(`position must be 1..${movable.length}`);
            order = movable.filter(m => m !== id);
            order.splice(to, 0, id);
        } else fail('usage: chain [sub] | chain [sub] set a,b,c | chain [sub] move <module> <position|up|down>');

        await commit([buildSetChainOrder(order, chain === 'sub' ? MODULE.SUB_GAIN : MODULE.SYSTEM)]);
        show();
        if (order.indexOf(chain === 'sub' ? MODULE.SUB_DRC : MODULE.DRC) !== order.length - 1)
            print('note: DRC is no longer the last effect — peaks after it are not limited', 'cli-err');
    }

    // ── Effect graph ───────────────────────────────────────────────────────

    const GRAPH_USAGE = 'graph add <block> [before <block>]   graph move <block> before <block>   graph remove <block>   ' +
                        'graph connect <a> <b>   graph cut <a> <b>   graph apply | revert | factory';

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
        if (!(await sync(true))) fail('sent, but reading the state back timed out');
        if (graph && !graphCore.same(graph, model.graph)) fail('the device holds another graph than the one sent');
    }

    async function graphCommand(args) {
        await refreshed();
        if (!model.graph) fail('this firmware has no effect graph (update the firmware)');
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

    const HELP = [
        'get                               list the groups',
        'get <group|path>                  show values        e.g. get comp    get eq1.b3    get sys',
        'set <path> <value>                e.g. set comp.threshold -20',
        'set <group|band> k=v k=v ...      e.g. set eq1.b1 type=hp freq=40 q=0.7 on',
        'enable <module> / disable <module>',
        'save <1-5> / load <1-5>           device presets (changes are not saved until you save)',
        'chain [sub] [move <m> <pos> | set a,b,c]',
        'graph                             show the effect graph, and what its blocks need',
        'graph add <block> [before <block>]    e.g. graph add eq before drc    (it gets its own name, eq3, and starts switched off)',
        'graph move <block> before <block>     graph remove <block>     graph connect|cut <a> <b>',
        'graph apply|revert|factory        edits are a draft until apply',
        'sys                               mute, dual core, output guard, WiFi (stored at once, not part of presets)',
        'wifi on|off      sys defaults      reboot',
        'log on|off       prof on|off       clear',
        'help <group>                      parameters and ranges of a group'
    ];

    async function helpCommand(args) {
        const name = (args[0] || '').toLowerCase();
        if (name && !GROUPS[name] && io.connected()) await sync();         // the blocks of its graph
        if (!name) { HELP.forEach(l => print(l)); print('groups: ' + Object.keys(allGroups()).join(' '), 'cli-dim'); return; }
        if (name === 'set') { HELP.slice(2, 4).forEach(l => print(l)); return; }
        if (name === 'graph') {
            HELP.filter(l => l.startsWith('graph')).forEach(l => print(l));
            if (model.graph) print('blocks to add: ' + graphCore.addNames(draft ? draft.graph : model.graph).join(' '), 'cli-dim');
            print('sub source: graph connect <block> mono', 'cli-dim');
            return;
        }
        const g = allGroups()[name];
        if (!g) fail(`no help for "${args[0]}"`);
        print(`# ${g.title}`, 'cli-dim');
        const table = (prefix, params) => Object.entries(params).forEach(([k, s]) => print(`${prefix}.${k}   ${describe(s)}`));
        if (!g.locked && g.kind !== 'sys') print(`${name}.enable   on|off`);
        if (g.kind === 'flat') table(name, g.params);
        else if (g.kind === 'eq') { print(`${name}.pregain   ${describe(EQ_PREGAIN)}`); table(`${name}.b1..b${g.bands || NUM_BANDS}`, EQ_BAND_PARAMS); }
        else if (EQ_SIDES[g.kind]) {
            const [a, b] = Object.keys(EQ_SIDES[g.kind]);
            if (g.kind === 'dyneq') table(name, DYNEQ_PARAMS);
            print(`${name}.${a}.pregain, ${name}.${b}.pregain   ${describe(EQ_PREGAIN)}`);
            table(`${name}.${a}.b1..b10`, EQ_BAND_PARAMS);
            print(`${name}.${b}.b1..b10   (same fields as ${a})`, 'cli-dim');
        } else if (g.kind === 'drc') {
            table(name, DRC_PARAMS);
            table(`${name}.<full|low|mid|high>`, DRC_BAND_PARAMS);
            print('bands: mode=full has "full"; 2band has low, high; 3band has low, mid, high', 'cli-dim');
        } else if (g.kind === 'isf') {
            table(name, ISF_PARAMS);
            print('override is not reported by the device: get shows the value last set from this app', 'cli-dim');
            table(`${name}.p1..p10`, ISF_PRESET_PARAMS);
            table(`${name}.p1..p10.b1..b10`, EQ_BAND_PARAMS);
        } else {
            table('sys', SYS_PARAMS);
            print('sys defaults    reboot', 'cli-dim');
            print('mute_source level: mute when the input stays below mute_db for mute_ms (in master mode "clock" means level too)', 'cli-dim');
            print('wifi off force: needed when you are connected over WiFi yourself', 'cli-dim');
        }
    }

    function slotArg(args) {
        const n = Number(args[0]);
        if (args.length !== 1 || !Number.isInteger(n) || n < 1 || n > 5) fail('preset number is 1..5');
        return n - 1;
    }

    async function run(line) {
        const args = line.trim().split(/\s+/).filter(Boolean);
        if (!args.length) return;
        const word = args.shift().toLowerCase();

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
                return setCommand(args);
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
                    print('mute, dual core and output guard are back to the config.h defaults', 'cli-ok');
                    return showSys();
                }
                if (args.length) return setCommand([`sys.${args[0]}`, ...args.slice(1)]);
                await refreshed(); return showSys();
            case 'reboot': {
                await refreshed(); sysAvailable();
                const r = await sendAndWait([buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [SYS.REBOOT, ...floatToLE(0)])]);
                if (!r.length || r[0].code !== 0) fail('the device did not accept the reboot command');
                return print('rebooting...', 'cli-ok');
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
            case 'chain':
                return chainCommand(args);
            case 'graph':
                return graphCommand(args);
            default:
                fail(`unknown command "${word}" (help)`);
        }
    }

    /** Run one line; lines are executed one after another. Never rejects. */
    function exec(line) {
        queue = queue.then(() => run(line)).catch((e) => {
            print(e instanceof CliError ? e.message : `internal error: ${e && e.message}`, 'cli-err');
            if (!(e instanceof CliError)) console.error(e);
        });
        return queue;
    }

    /** Tab completion of the last word. Returns the candidates. */
    function complete(text) {
        const words = text.split(/\s+/);
        const last = words[words.length - 1].toLowerCase();
        let list;
        if (words.length === 1) list = ['get', 'set', 'enable', 'disable', 'save', 'load', 'chain', 'graph', 'sys', 'wifi', 'reboot', 'log', 'prof', 'help', 'clear'];
        else if (words[0].toLowerCase() === 'graph') {
            const g = draft ? draft.graph : model.graph;
            if (words.length === 2) list = ['connect', 'cut', 'add', 'move', 'remove', 'apply', 'revert', 'factory'];
            else if (words.length === 4 && /^(add|move)$/.test(words[1])) list = ['before'];
            else list = !g ? [] : words.length === 3 && words[1] === 'add' ? graphCore.addNames(g) : graphCore.blockNames(g);
        } else {
            list = [];
            for (const [name, g] of Object.entries(allGroups())) {
                list.push(name);
                const add = (o, at = name) => Object.keys(o).forEach(k => list.push(`${at}.${k}`));
                const addEq = (at) => { list.push(`${at}.pregain`); for (let i = 1; i <= (g.bands || NUM_BANDS); i++) list.push(`${at}.b${i}`); };
                if (g.kind === 'flat') add(g.params);
                else if (g.kind === 'eq') addEq(name);
                else if (EQ_SIDES[g.kind]) { if (g.kind === 'dyneq') add(DYNEQ_PARAMS); Object.keys(EQ_SIDES[g.kind]).forEach(side => addEq(`${name}.${side}`)); }
                else if (g.kind === 'drc') { add(DRC_PARAMS); ['full', 'low', 'mid', 'high'].forEach(b => add(DRC_BAND_PARAMS, `${name}.${b}`)); }
                else if (g.kind === 'isf') add(ISF_PARAMS);
                else add(SYS_PARAMS);
                if (!g.locked && g.kind !== 'sys') list.push(`${name}.enable`);
            }
        }
        return list.filter(c => c.startsWith(last));
    }

    return { onFrame, exec, complete };
}

return { createCli };
})();

export const createCli = cliModule.createCli;

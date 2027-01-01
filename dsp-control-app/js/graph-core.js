/**
 * @file graph-core.js
 * @brief The effect graph on the app's side: block names, transfer format (src/control/graph_cmd.h, dsp_graph.h) and edits.
 *        No DOM. Whether a graph is allowed is decided by the device alone; it answers with an error and a block.
 *
 * Graph: { nodes: [{ id, kind, x, y, num, flip, label }], wires: [{ src, out, dst, pin, invert, gain, off, early, course }], canLay, canSplit, canSlope }
 *   id:   address of the block in every command. Built-in blocks have their MODULE.* ID, added ones a free one from 0x20 on.
 *   kind: what it does, graphCore.TYPE.* or KIND.*
 *   num:  the 3 of "eq3", up to 63; 0 for built-in blocks
 *   flip: which way it is turned in the drawing, see sides() in schem-core.js; 0 or undefined: not
 *   label: what the user calls it, for the drawing only; '' or undefined: nothing. Commands and files use nameOf()
 *   out:  output of a crossover that the wire comes from, 0 to 2 as in OUTS; 0 at any other block
 *   pin, invert, gain (dB), off, early: input of a mixer that the wire leads to, from 0, and how it is set; 0 at any other block.
 *        early: it does not wait for the inputs that come later because of a lookahead
 *   course: undefined, or how the user has laid the wire: { from, to, at }, see laid() in schem-core.js. Never changed, only replaced
 *   canLay: the device that sent the graph keeps the courses of wires
 *   canSplit: it has the crossover with an output for each band. false: it has the one of before, TYPE.OLD_CROSSOVER
 *   canSlope: its EQs have Butterworth, Bessel, Chebyshev and an all-pass, see eq-types.js
 */

import { CMD, MODULE, buildFrame } from './protocol.js';

export const graphCore = (() => {
const KIND = { IN: 0x80, OUT: 0x81, OUT_SUB: 0x82, MIXER: 0x83, MONO: 0x84, IN_AUX: 0x85 };
const TYPE = { VOLUME: 1, EQ: 2, COMPANDER: 3, EXCITER: 4, DYNAMIC_BASS: 5, DYNAMIC_EQ: 7, ISF: 8, LEFTRIGHT_EQ: 9, DRC: 10, BASS_ENHANCER: 11, DC_BLOCKER: 12, LIMITER: 13, DELAY: 14, OLD_CROSSOVER: 15, LOUDNESS: 16, LEVELER: 17, STEREO_WIDTH: 18, CROSSOVER: 19 };      // 6 was Virtual Bass. 15: one side of a crossover, in firmware until January 2027
const PLAIN = 2, WITH_LABELS = 3, WITH_COURSES = 4, FRAME_DATA = 60;       // versions of the transfer format
const STEREO_SUB = 1;                                   // its flag: a sub path without a Mono block is meant to be stereo
const KEEPS_COURSES = 2;                                // others, set by the device: see canLay, canSplit, canSlope
const HAS_OUTPUTS = 4, HAS_SLOPES = 8;
const SIDES = ['left', 'right', 'top', 'bottom'];       // their numbers in a course
const MAX_COURSES = 512, MAX_CORNERS = 12;              // bytes for all courses, and coordinates of one
const MAX_NODES = 48, MAX_WIRES = 64, MAX_NUM = 63, MAX_LABEL = 32;      // MAX_LABEL: bytes
const ADDED = 0x20, PORT = 0x80, PORT_ID = 0x83;        // first ID of added blocks, of ports, of those that can be added: Mono blocks, mixers, AUX IN
const MIX_INPUTS = 4, MIX_GAIN = -6;                    // of a mixer: how many, and the dB of a new one: two equal signals give the level of one
const OUTS = ['low', 'mid', 'high'];                    // outputs of a crossover, xover1.low
const COLUMN = 10, ROW = 4;                             // spacing of blocks in the drawing

// Built-in blocks: name -> ID. The names that are looked up here are typed or come from a file: nothing inherited (constructor) is one
const BUILT_IN = {
    __proto__: null, menu_gain: MODULE.MMPARAMGAIN, pre_eq: MODULE.PRE_EQ, pre_gain: MODULE.PRE_GAIN, comp: MODULE.COMPANDER,
    exciter: MODULE.EXCITER, dynbass: MODULE.DYNAMIC_BASS, dyneq: MODULE.DYNAMIC_EQ,
    isf1: MODULE.ISF_1, isf2: MODULE.ISF_2, eq1: MODULE.EQ_DSP_1, eq2: MODULE.EQ_DSP_2, lreq: MODULE.LEFTRIGHT_EQ,
    drc: MODULE.DRC, post_gain: MODULE.POST_GAIN,
    'sub.dynbass': MODULE.SUB_DYNAMIC_BASS, 'sub.eq': MODULE.SUB_EQ,
    'sub.dyneq': MODULE.SUB_DYNAMIC_EQ, 'sub.drc': MODULE.SUB_DRC, sub: MODULE.SUB_GAIN
};
// Added blocks are called by type and number, eq3 or drc2: name -> [type, number of the first one]
const TYPES = {
    __proto__: null, gain: [TYPE.VOLUME, 1], eq: [TYPE.EQ, 3], comp: [TYPE.COMPANDER, 2], exciter: [TYPE.EXCITER, 2], dynbass: [TYPE.DYNAMIC_BASS, 2],
    dyneq: [TYPE.DYNAMIC_EQ, 2], isf: [TYPE.ISF, 3], lreq: [TYPE.LEFTRIGHT_EQ, 2], drc: [TYPE.DRC, 2],
    bassenh: [TYPE.BASS_ENHANCER, 1], dcblock: [TYPE.DC_BLOCKER, 1], limiter: [TYPE.LIMITER, 1], delay: [TYPE.DELAY, 1], xover: [TYPE.CROSSOVER, 1], loudness: [TYPE.LOUDNESS, 1],
    leveler: [TYPE.LEVELER, 1], width: [TYPE.STEREO_WIDTH, 1],
    mix: [KIND.MIXER, 1], mono: [KIND.MONO, 2], aux: [KIND.IN_AUX, MAX_NUM + 1]        // there is only one aux: never a number
};
const PORTS = { __proto__: null, in: KIND.IN, out: KIND.OUT, out_sub: KIND.OUT_SUB };
const ALIASES = { __proto__: null, 'sub.isf': 'isf2', input: 'in', output: 'out' };
// Blocks that keep their place; they cannot be taken out
const FIXED = new Set([KIND.IN, KIND.OUT, KIND.OUT_SUB, MODULE.MMPARAMGAIN, MODULE.PRE_EQ, MODULE.POST_GAIN, MODULE.SUB_GAIN]);

const isPort  = (n) => n.kind >= PORT;
const isSplit = (n) => n?.kind === TYPE.CROSSOVER;         // it has an output for each band
const isInput = (n) => n.kind === KIND.IN || n.kind === KIND.IN_AUX;      // nothing leads to it
const isAdded = (id) => id >= ADDED && id < PORT;
const isFixed = (n) => FIXED.has(isPort(n) ? n.kind : n.id);
const hasSub  = (g) => g.nodes.some(n => n.kind === KIND.OUT_SUB);
const keyOf   = (table, test) => Object.keys(table).find(k => test(table[k]));

/** Type of a built-in block, by its name: eq2, pre_eq and sub.eq are an eq. */
const typeName = (name) => name.replace(/^(sub\.|\w+_)/, '').replace(/\d$/, '');
/** Only there in a firmware with a sub output. */
const ofSub = (name) => /^(sub|mono|out_sub)/.test(name);

// GraphError of the firmware
const ERRORS = {
    1: () => 'too many blocks or wires',
    2: (b) => `${b}: a block of its kind cannot have this ID, or it is there twice`,
    3: (b) => `${b}: not in this firmware`,
    4: () => 'in, out and out_sub must be there once each, aux at most once',
    5: () => 'a wire begins or ends at a block or an output that does not exist',
    6: (b) => `${b}: two wires on one input`,
    7: (b) => `${b}: nothing is connected to its input`,
    8: (b) => `${b}: loop`,
    9: (b) => `${b}: fixed block, not in its place (in > menu_gain > pre_eq, post_gain > out, sub > out_sub; only a mixer may stand before menu_gain, only a limiter before out and out_sub)`,
    10: () => 'the sub leaves the main path at several places: lead them through one mono block',
    11: (b) => `${b}: more parallel branches than this device can run`,
    12: () => 'too many blocks for one pass',
    13: () => 'the transfer was damaged, try again',
    14: (b) => `${b}: not enough memory on the device`
};

// ─── Names ───────────────────────────────────────────────────────────────────

function plainName(n) {
    const own = isPort(n) ? keyOf(PORTS, k => k === n.kind) : keyOf(BUILT_IN, id => id === n.id);
    return own || (keyOf(TYPES, t => t[0] === n.kind) || (n.kind === TYPE.OLD_CROSSOVER ? 'xover' : 'block')) + (n.num || '');
}

/** Name of a block, another one for each: with its ID if the number is missing or taken, eq3_x25. */
function nameOf(g, id) {
    const n = g.nodes.find(b => b.id === id);
    if (!n) return `block 0x${id.toString(16)}`;
    const name = plainName(n);
    const taken = isAdded(id) && (!n.num || BUILT_IN[name] !== undefined) || g.nodes.some(b => b !== n && plainName(b) === name);
    return taken ? `${name}_x${id.toString(16)}` : name;
}

/** Block with this name in the graph, or undefined. */
function find(g, name) {
    const want = ALIASES[name] || name;
    return g.nodes.find(n => nameOf(g, n.id) === want);
}

/** What a name can stand for: { id } of a port or a built-in block, { kind, first, num } of a type, or both (drc). Else undefined. */
function meaningOf(name) {
    const s = ALIASES[name] || name, id = PORTS[s] ?? BUILT_IN[s];
    const m = s.match(/^([a-z]+)([1-9]\d{0,2})?$/), t = m && TYPES[m[1]], num = m && m[2] ? Number(m[2]) : undefined;
    const type = t && !(num < t[1] || num > MAX_NUM) && { kind: t[0], first: t[1], num };
    return id !== undefined || type ? { id, ...type } : undefined;
}

const bytesOf = (text) => new TextEncoder().encode(text);

/** As much of a text as fits into a label. */
function cutLabel(text, max = MAX_LABEL) {
    let out = '', size = 0;
    for (const c of text.normalize('NFC')) {
        size += bytesOf(c).length;
        if (size > max) break;
        out += c;
    }
    return out;
}
const cleanLabel = (text, max) => cutLabel(text.replace(/[\s\u0000-\u001F\u007F]+/g, ' ').trim(), max).trim();

// ─── Transfer format ─────────────────────────────────────────────────────────

function crc16(b) {                             // CRC-16/CCITT without the CRC field (bytes 6, 7)
    let crc = 0xFFFF;
    b.forEach((v, i) => {
        if (i === 6 || i === 7) return;
        crc ^= v << 8;
        for (let k = 0; k < 8; k++) crc = ((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1) & 0xFFFF;
    });
    return crc;
}

/** The wires that the user has laid: [dst][pin, bits 2-3 from, bits 4-5 to][number of coordinates][int16 each] */
const packCourses = (g) => g.wires.filter(w => w.course).flatMap(({ dst, pin, course: { from, to, at } }) =>
    [dst, pin | SIDES.indexOf(from) << 2 | SIDES.indexOf(to) << 4, at.length, ...at.flatMap(v => [v & 0xFF, v >> 8 & 0xFF])]);

function unpackCourses(g, b) {
    for (let o = 0; o + 2 < b.length; o += 3 + 2 * b[o + 2]) {
        const w = g.wires.find(w => w.dst === b[o] && w.pin === (b[o + 1] & 3)), at = b.slice(o + 3, o + 3 + 2 * b[o + 2]);
        if (w && at.length === 2 * b[o + 2]) w.course = { from: SIDES[b[o + 1] >> 2 & 3], to: SIDES[b[o + 1] >> 4 & 3], at: Array.from({ length: b[o + 2] }, (_, i) => (at[2 * i] | at[2 * i + 1] << 8) << 16 >> 16) };
    }
}

function pack(g) {
    const courses = packCourses(g), size = courses.length;
    const b = [size ? WITH_COURSES : g.nodes.some(n => n.label) ? WITH_LABELS : PLAIN, g.nodes.length, g.wires.length, STEREO_SUB, size & 0xFF, size >> 8, 0, 0];
    for (const n of g.nodes) b.push(n.id, n.kind, n.x, n.y, n.num | n.flip << 6);
    for (const w of g.wires) {
        const q = Math.round(w.gain * 256) & 0xFFFF;
        b.push(w.src, w.dst, w.pin | w.out << 3 | (w.early ? 0x20 : 0) | (w.off ? 0x40 : 0) | (w.invert ? 0x80 : 0), q & 0xFF, q >> 8);
    }
    for (const n of g.nodes) if (n.label) { const text = bytesOf(n.label); b.push(n.id, text.length, ...text); }
    b.push(...courses);
    const crc = crc16(b);
    b[6] = crc & 0xFF; b[7] = crc >> 8;
    return b;
}

/** null: damaged, or another version. */
function unpack(b) {
    const plain = 8 + 5 * b[1] + 5 * b[2], end = b.length - (b[0] === WITH_COURSES ? b[4] | b[5] << 8 : 0);     // where the courses begin
    if (b.length < 8 || b[1] > MAX_NODES || b[2] > MAX_WIRES || !(b[0] === PLAIN ? b.length === plain : (b[0] === WITH_LABELS || b[0] === WITH_COURSES) && end >= plain)) return null;
    if (crc16(b) !== (b[6] | (b[7] << 8))) return null;
    const g = { nodes: [], wires: [], canLay: !!(b[3] & KEEPS_COURSES), canSplit: !!(b[3] & HAS_OUTPUTS), canSlope: !!(b[3] & HAS_SLOPES) };
    let o = 8;
    for (let i = 0; i < b[1]; i++, o += 5) g.nodes.push({ id: b[o], kind: b[o + 1], x: b[o + 2], y: b[o + 3], num: b[o + 4] & MAX_NUM, flip: b[o + 4] >> 6 });
    for (let i = 0; i < b[2]; i++, o += 5)
        g.wires.push({ src: b[o], out: b[o + 2] >> 3 & 3, dst: b[o + 1], pin: b[o + 2] & 7, invert: b[o + 2] >> 7, gain: (((b[o + 3] | (b[o + 4] << 8)) << 16) >> 16) / 256, off: b[o + 2] >> 6 & 1, early: b[o + 2] >> 5 & 1 });
    for (; o < end; o += 2 + b[o + 1]) {
        const n = g.nodes.find(n => n.id === b[o]);
        if (n) n.label = new TextDecoder().decode(Uint8Array.from(b.slice(o + 2, o + 2 + b[o + 1])));
    }
    unpackCourses(g, b.slice(end));
    return g;
}

/** CMD_SET_GRAPH frames. Send one at a time and wait for its ACK. No graph = the factory graph. */
function buildFrames(g) {
    if (!g) return [buildFrame(CMD.SET_GRAPH, MODULE.SYSTEM, [])];
    const b = pack(g), count = Math.ceil(b.length / FRAME_DATA);
    return Array.from({ length: count }, (_, i) =>
        buildFrame(CMD.SET_GRAPH, MODULE.SYSTEM, [i, count, ...b.slice(i * FRAME_DATA, (i + 1) * FRAME_DATA)]));
}

/** Joins REPORT_GRAPH frames: push(frame data) returns the graph after the last one, otherwise null. */
function createReceiver() {
    let next = 0, count = 0, buf = [];
    return {
        push(d) {
            if (d.length < 3) return null;
            if (d[0] === 0) { next = 0; count = d[1]; buf = []; }
            if (!count || d[0] !== next || d[1] !== count) { count = 0; return null; }
            buf.push(...Array.from(d).slice(2));
            if (++next < count) return null;
            count = 0;
            return unpack(buf);
        }
    };
}

const same = (a, b) => !!a && !!b && pack(a).join() === pack(b).join();
const clone = (g) => ({ nodes: g.nodes.map(n => ({ ...n })), wires: g.wires.map(w => ({ ...w })), canLay: g.canLay, canSplit: g.canSplit, canSlope: g.canSlope });

/** `now` is the graph `was` with other settings of the inputs of its mixers, no more: `g`, an edited `was`, gets them for the wires that it
 *  has as they were there. false: there is more that is different. */
function takeInputs(g, was, now) {
    const bare = (v) => ({ ...v, wires: v.wires.map(w => ({ ...w, invert: 0, gain: 0, off: 0, early: 0 })) }), set = (w) => [w.src, w.out ?? 0, w.invert, w.gain, w.off ?? 0, w.early ?? 0].join();
    if (!same(bare(was), bare(now))) return false;
    const old = was.wires.map(set);                     // g can be `was` itself
    now.wires.forEach(({ dst, pin, invert, gain, off, early }, i) => {
        const w = g.wires.find(v => v.dst === dst && v.pin === pin);
        if (w && set(w) === old[i]) Object.assign(w, { invert, gain, off, early });
    });
    return true;
}

/** Text for an ACK [1][GraphError][node ID]. label(g, id): what the blocks are called in it. */
function errorText(g, ack, label = nameOf) {
    const make = ERRORS[ack[1]];
    if (!make) return `error ${ack[1] ?? '?'}`;
    return make(ack[2] === 0xFF || ack[2] === undefined ? 'a block' : label(g, ack[2]));
}

// ─── Edits: change `g`, return nothing, throw an Error with a readable text ──

const refuse = (msg) => { throw new Error(msg); };
const need = (g, name) => find(g, name) || refuse(meaningOf(name) === undefined ? `unknown block "${name}"` : `${name} is not in the graph (graph add ${name})`);
/** The wires that lead to a block, a mixer can have several. */
const inputsOf = (g, id) => g.wires.filter(w => w.dst === id).sort((v, w) => v.pin - w.pin);
const inputOf = (g, id) => inputsOf(g, id)[0];
/** What a wire comes from, as the edits take it: comp, or xover1.low. */
const sourceName = (g, w) => nameOf(g, w.src) + (isSplit(g.nodes.find(n => n.id === w.src)) ? `.${OUTS[w.out ?? 0]}` : '');
/** What a wire leads to, as the edits take it: comp, or mix1.in2. */
const inputName = (g, w) => nameOf(g, w.dst) + (g.nodes.some(n => n.id === w.dst && n.kind === KIND.MIXER) ? `.in${w.pin + 1}` : '');

/** The block that an edit names, and the input if it says which one of a mixer. */
function target(g, name) {
    const m = name.match(/^(.+)\.in(\d)$/), known = m && meaningOf(m[1])?.kind === KIND.MIXER && m[2] >= 1 && m[2] <= MIX_INPUTS;
    return known ? { d: need(g, m[1]), pin: m[2] - 1 } : { d: need(g, name) };
}

/** The block that an edit names as a source, and the output if it says which one of a crossover. */
function source(g, name) {
    const m = name.match(/^(.+)\.(low|mid|high)$/), known = m && isSplit(find(g, m[1]) ?? meaningOf(m[1]));
    return known ? { s: need(g, m[1]), out: OUTS.indexOf(m[2]) } : { s: need(g, name) };
}

/** Wire a -> b. It replaces the wire that was on the input of b. A mixer without a number: its next free input. */
function connect(g, a, b) {
    const { s, out } = source(g, a), { d, pin } = target(g, b);
    if (isSplit(s) && out === undefined) refuse(`${a} has several outputs: ${OUTS.map(o => `${a}.${o}`).join(', ')}`);
    if (s.kind === KIND.OUT || s.kind === KIND.OUT_SUB) refuse(`${a} has no output`);
    if (isInput(d)) refuse(`${b} has no input`);
    if (s === d) refuse(`${a} cannot feed itself`);
    const wires = inputsOf(g, d.id), mixer = d.kind === KIND.MIXER, from = { src: s.id, out: out ?? 0 };
    if (mixer && pin === undefined && wires.some(w => w.src === s.id && (w.out ?? 0) === from.out)) return;
    const free = pin ?? [...Array(mixer ? MIX_INPUTS : 1).keys()].find(k => !wires.some(w => w.pin === k)), w = mixer ? wires.find(w => w.pin === free) : wires[0];
    if (w) { Object.assign(w, from); delete w.course; }
    else if (free === undefined) refuse(`${b} has no free input`);
    else g.wires.push({ ...from, dst: d.id, pin: free, invert: 0, gain: mixer ? MIX_GAIN : 0, off: 0, early: 0 });
}

/** How a wire of the graph is laid; undefined: the app looks for its way. */
function lay(g, w, course) {
    if (course && course.at.length > MAX_CORNERS) refuse('This wire has too many corners');
    if (course) w.course = course; else delete w.course;
    if (packCourses(g).length > MAX_COURSES) refuse('The device cannot keep more wires that are laid by hand');
}

function cut(g, a, b) {
    const { s, out } = source(g, a), { d, pin } = target(g, b);
    const w = inputsOf(g, d.id).find(w => w.src === s.id && (out === undefined || (w.out ?? 0) === out) && (pin === undefined || w.pin === pin));
    if (!w) refuse(`there is no wire from ${a} to ${b}`);
    g.wires.splice(g.wires.indexOf(w), 1);
}

/** A block for `name`: a built-in one, or a new one of a type. An unused built-in block of the type comes first, it needs no memory.
 *  `device`: the graph in use. A new block gets none of its IDs, otherwise the device would take it for the old one. */
function newBlock(g, name, device) {
    const own = ALIASES[name] || name, what = meaningOf(own);
    if (!what) refuse(`unknown block "${name}"`);
    if (!hasSub(g) && ofSub(own)) refuse('this firmware has no sub output (USING_SUB_OUT)');
    if (g.nodes.length >= MAX_NODES) refuse('too many blocks');
    if (isSplit(what) && g.canSplit === false) refuse('this firmware has no crossover with several outputs (update the firmware)');
    const has = (id) => g.nodes.some(n => n.id === id);

    // A built-in block: by its name, or a free one of the type (never one of the sub's)
    const spare = BUILT_IN[own] !== undefined ? own : what.num ? undefined
                : Object.keys(BUILT_IN).find(k => k.replace(/\d$/, '') === own && !has(BUILT_IN[k]));
    if (spare && !has(BUILT_IN[spare])) return builtIn(spare);
    if (what.kind === undefined || ((what.num || what.kind === KIND.IN_AUX) && find(g, own))) refuse(`${name} is in the graph already`);
    return numbered(g.nodes, what, device);
}

const builtIn = (name) => ({ id: BUILT_IN[name], kind: TYPES[typeName(name)]?.[0] ?? TYPE.VOLUME, num: 0 });

/** An added block next to `nodes`: a free ID, also on the `device`, and its number or the next free one. */
function numbered(nodes, { kind, first, num }, device) {
    const mono = kind === KIND.MONO, port = kind >= PORT, taken = (k) => nodes.some(n => n.kind === kind && n.id >= ADDED && n.num === k);
    let id = port ? PORT_ID : ADDED, next = num ?? (kind === KIND.IN_AUX || mono && !taken(0) ? 0 : first);
    while (nodes.some(n => n.id === id) || (!port && device?.nodes.some(n => n.id === id))) id++;
    if (!port && id >= PORT) refuse('too many blocks');
    if (!num) while (taken(next)) next++;
    return { id, kind, num: next };
}

/** The blocks that the names in a file stand for, in their order: Map name -> { id, kind, num }. An added block that `device` has
 *  under the same name is that one, with the settings it has there; not if `isNew(name)`. On a device with the crossover of before, a
 *  crossover is one of those. */
function named(names, device, isNew) {
    const out = new Map(names.map(name => [name, null])), all = () => [...out.values()].filter(Boolean);
    const put = (name, n) => { if (all().some(b => b.id === n.id)) refuse(`${name} is there twice`); out.set(name, n); };
    const added = [];
    for (const name of names) {
        const own = ALIASES[name] || name, port = PORTS[own], there = find(device, own);
        // a block whose number was missing or taken has its ID in the name, eq3_x25: it gets a number
        const what = meaningOf(own) ?? meaningOf(own.replace(/\d*_x[0-9a-f]+$/, ''));
        if (!what) refuse(`unknown block "${name}"`);
        if (isSplit(what) && device.canSplit === false) what.kind = TYPE.OLD_CROSSOVER;
        if (port !== undefined) put(name, { id: port, kind: port, num: 0 });
        else if (BUILT_IN[own] !== undefined) put(name, builtIn(own));
        else if (there?.kind === what.kind && (there.kind >= PORT || !isNew(name))) put(name, { id: there.id, kind: there.kind, num: there.num });
        else added.push([name, what]);
    }
    for (const [name, what] of added.sort((a, b) => !a[1].num - !b[1].num)) put(name, numbered(all(), what, device));
    return out;
}

/** Does what goes into a block come out at the main output? */
function reachesOut(g, id, seen = []) {
    if (seen.includes(id)) return false;
    return g.nodes.find(n => n.id === id)?.kind === KIND.OUT || g.wires.some(w => w.src === id && reachesOut(g, w.dst, [...seen, id]));
}

/** Into the wire that leads to `before`, or next to the others without a wire. */
function insert(g, node, before) {
    if (before === undefined) {
        Object.assign(node, isInput(node) ? { x: 0, y: ROW } : { x: 4 * COLUMN, y: 0 });
        while (g.nodes.some(n => n.x === node.x && n.y === node.y)) node.y += ROW;
    } else {
        const { d, pin } = target(g, before), wires = inputsOf(g, d.id);
        for (const n of [node, d]) if (isInput(n)) refuse(`${n === d ? before : plainName(n)} has no input`);
        if (pin === undefined && wires.length > 1) refuse(`${before} has several inputs: before ${wires.map(w => inputName(g, w)).join(', ')}`);
        const w = pin === undefined ? wires[0] : wires.find(w => w.pin === pin);
        if (!w) refuse(`nothing is connected to ${before}`);
        Object.assign(node, { x: d.x, y: d.y, flip: node.flip ?? ([node, d].some(n => n.kind === KIND.MIXER || isSplit(n)) ? 0 : d.flip) });
        if (w !== wires[0]) {                    // another branch of a mixer: beside the first one, below what comes before it there
            const from = g.nodes.find(n => n.id === w.src);
            node.x += d.x < COLUMN ? COLUMN : -COLUMN;
            node.y = from.x === node.x ? Math.min(255, from.y + ROW) : Math.max(0, d.y - ROW);
        }
        g.nodes.forEach(n => { if (n.x === node.x && n.y >= node.y) n.y = Math.min(255, n.y + ROW); });
        delete w.course;
        // new -> before keeps the input of the old wire and its settings. Of a crossover, the sub gets the low band
        g.wires.push({ ...w, src: node.id, out: isSplit(node) && reachesOut(g, d.id) ? OUTS.indexOf('high') : 0 });
        Object.assign(w, { dst: node.id, pin: 0, invert: 0, gain: node.kind === KIND.MIXER ? MIX_GAIN : 0, off: 0, early: 0 });
    }
    g.nodes.push(node);
}

/** New block, see newBlock() and insert(). Returns its name. */
function add(g, name, before, device) {
    const node = newBlock(g, name, device);
    insert(g, node, before);
    return nameOf(g, node.id);
}

/** Take a block to another place, with its settings. */
function move(g, name, before) {
    const n = need(g, name);
    if (n === target(g, before).d) refuse(`${name} cannot be moved before itself`);
    if (inputsOf(g, n.id).length > 1) refuse(`${name} has several inputs, it cannot go into another wire`);
    remove(g, name);
    insert(g, n, before);
}

/** Take a block out and close the gap. The first input of a mixer goes on. */
function remove(g, name) {
    const n = need(g, name);
    if (isFixed(n)) refuse(`${name} is fixed`);
    const w = inputOf(g, n.id);
    g.wires = g.wires.filter(v => v.dst !== n.id && (w || v.src !== n.id));
    g.wires.forEach(v => { if (v.src === n.id) { Object.assign(v, { src: w.src, out: w.out ?? 0 }); delete v.course; } });
    g.nodes = g.nodes.filter(b => b !== n);
    const below = g.nodes.filter(b => b.x === n.x && b.y > n.y), by = Math.min(ROW, ...below.map(b => b.y - n.y));
    below.forEach(b => { b.y -= by; });
}

/** For a drawing from before the sub output had two channels: the sub was mono without a Mono block on its way, too. Adds the block
 *  that it was played with and returns its name; undefined: there is nothing to do. The firmware does the same, addSubMono(). */
function addSubMono(g) {
    const way = (kind) => {                     // up from an output
        const out = [];
        for (let n = g.nodes.find(b => b.kind === kind); n && !out.includes(n);) {
            out.push(n);
            const w = inputOf(g, n.id);
            n = w && g.nodes.find(b => b.id === w.src);
        }
        return out;
    };
    const main = way(KIND.OUT), sub = way(KIND.OUT_SUB), at = sub.findIndex(n => main.includes(n));
    if (at < 1 || sub.slice(0, at).some(n => n.kind === KIND.MONO) || g.nodes.length >= MAX_NODES) return undefined;
    return add(g, 'mono', nameOf(g, sub[at - 1].id));
}

const hasLabel = (n) => !isPort(n) || n.kind === KIND.MONO || n.kind === KIND.MIXER;

/** What the user calls a block. An empty text: nothing. */
function setLabel(g, name, text) {
    const n = need(g, name), label = cleanLabel(text);
    if (!hasLabel(n)) refuse(`${name} keeps its name`);
    if (label) n.label = label; else delete n.label;
}

// ─── Text ────────────────────────────────────────────────────────────────────

const levelText = (w) => w.off ? 'off' : `${Number(w.gain.toFixed(2))} dB${w.invert ? ' inverted' : ''}${w.early ? ' without sync' : ''}`;

/** Lines for the CLI: both paths read back from their output, the other ways into their mixers, and the blocks that are on none. */
function describe(g) {
    const label = (n, w) => isFixed(n) && !isPort(n) ? `[${nameOf(g, n.id)}]` : w ? sourceName(g, w) : nameOf(g, n.id);        // w: the wire that leads on from it
    const used = new Set(), lines = [];
    const path = (title, end, names = [], w = undefined) => {
        const here = new Set();
        for (let n = end; n;) {
            if (here.has(n)) { names.unshift('(loop)'); break; }
            if (used.has(n)) { names.unshift(w ? sourceName(g, w) : nameOf(g, n.id)); break; }          // where the sub or a branch leaves the main path
            here.add(n);
            names.unshift(label(n, w));
            if (isInput(n)) break;
            w = inputOf(g, n.id);
            if (!w) { names.unshift('(open)'); break; }
            n = g.nodes.find(b => b.id === w.src);
        }
        here.forEach(n => used.add(n));
        lines.push(`${title}: ${names.join(' > ')}`);
        for (const n of here) if (n.kind === KIND.MIXER) inputsOf(g, n.id).slice(1).forEach(w => path(inputName(g, w), g.nodes.find(b => b.id === w.src), [nameOf(g, n.id)], w));
    };
    const out = g.nodes.find(n => n.kind === KIND.OUT), outSub = g.nodes.find(n => n.kind === KIND.OUT_SUB);
    if (out) path('main', out);
    if (outSub) path('sub', outSub);
    const levels = g.nodes.filter(n => n.kind === KIND.MIXER && used.has(n)).flatMap(n => inputsOf(g, n.id)).map(w => `${inputName(g, w)} ${levelText(w)}`);
    if (levels.length) lines.push('levels: ' + levels.join(', '));
    const rest = Object.keys(BUILT_IN).filter(k => (outSub || !ofSub(k)) && ![...used].some(n => n.id === BUILT_IN[k]));
    g.nodes.forEach(n => { if ((isPort(n) || isAdded(n.id)) && !used.has(n)) rest.push(nameOf(g, n.id)); });
    if (rest.length) lines.push('not used: ' + rest.join(', '));
    const labels = g.nodes.filter(n => n.label).map(n => `${nameOf(g, n.id)} = ${n.label}`);
    if (labels.length) lines.push('names: ' + labels.join(', '));
    return lines;
}

/** Names of the blocks in a graph. */
const blockNames = (g) => g.nodes.map(n => nameOf(g, n.id));
/** What add() takes: every type, and the built-in blocks that are not in the graph. aux: the device has a second input. */
const addNames = (g, aux = false) => [...Object.keys(TYPES), ...Object.keys(BUILT_IN).filter(k => !TYPES[k] && !g.nodes.some(n => n.id === BUILT_IN[k]))]
    .filter(k => k === 'aux' ? aux && !find(g, k) : k === 'xover' ? g.canSplit !== false : hasSub(g) || !ofSub(k));

return { KIND, TYPE, SIDES, OUTS, MAX_CORNERS, MAX_NODES, MIX_INPUTS, MIX_GAIN, isInput, isSplit, inputsOf, inputName, sourceName, takeInputs, isFixed, nameOf, isAdded, pack, unpack, buildFrames, createReceiver, same, clone, errorText,
         connect, lay, cut, add, move, remove, addSubMono, named, cutLabel, cleanLabel, hasLabel, setLabel, describe, blockNames, addNames };
})();

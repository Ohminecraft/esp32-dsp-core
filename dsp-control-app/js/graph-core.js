/**
 * @file graph-core.js
 * @brief The effect graph on the app's side: block names, transfer format (src/control/graph_cmd.h, dsp_graph.h) and edits.
 *        No DOM. Whether a graph is allowed is decided by the device alone; it answers with an error and a block.
 *
 * Graph: { nodes: [{ id, kind, x, y }], wires: [{ src, dst, pin, invert, gain }] }   kind = module ID or graphCore.KIND.*
 */

import { CMD, MODULE, buildFrame } from './protocol.js';

export const graphCore = (() => {
const KIND = { IN: 0x80, OUT: 0x81, OUT_SUB: 0x82, MIXER: 0x83, MONO: 0x84 };
const VERSION = 1, FRAME_DATA = 60;
const MAX_NODES = 32, MAX_WIRES = 40;

const NAMES = {
    in: KIND.IN, out: KIND.OUT, out_sub: KIND.OUT_SUB, mix: KIND.MIXER, mono: KIND.MONO,
    menu_gain: MODULE.MMPARAMGAIN, pre_eq: MODULE.PRE_EQ, pre_gain: MODULE.PRE_GAIN, comp: MODULE.COMPANDER,
    exciter: MODULE.EXCITER, dynbass: MODULE.DYNAMIC_BASS, vbass: MODULE.VIRTUAL_BASS, dyneq: MODULE.DYNAMIC_EQ,
    isf1: MODULE.ISF_1, isf2: MODULE.ISF_2, eq1: MODULE.EQ_DSP_1, eq2: MODULE.EQ_DSP_2, lreq: MODULE.LEFTRIGHT_EQ,
    drc: MODULE.DRC, post_gain: MODULE.POST_GAIN,
    'sub.dynbass': MODULE.SUB_DYNAMIC_BASS, 'sub.vbass': MODULE.SUB_VIRTUAL_BASS, 'sub.eq': MODULE.SUB_EQ,
    'sub.dyneq': MODULE.SUB_DYNAMIC_EQ, 'sub.drc': MODULE.SUB_DRC, sub: MODULE.SUB_GAIN
};
const ALIASES = { 'sub.isf': 'isf2', input: 'in', output: 'out' };
const SUB_ONLY = new Set([KIND.OUT_SUB, KIND.MONO, MODULE.SUB_DYNAMIC_BASS, MODULE.SUB_VIRTUAL_BASS, MODULE.SUB_EQ,
                          MODULE.SUB_DYNAMIC_EQ, MODULE.SUB_DRC, MODULE.SUB_GAIN]);
// Blocks that keep their place; they cannot be taken out
const FIXED = new Set([KIND.IN, KIND.OUT, KIND.OUT_SUB, MODULE.MMPARAMGAIN, MODULE.PRE_EQ, MODULE.POST_GAIN, MODULE.SUB_GAIN]);

const isModule = (kind) => kind < 0x80;

// GraphError of the firmware
const ERRORS = {
    1: () => 'too many blocks or wires',
    2: (b) => `${b}: unknown block`,
    3: (b) => `${b}: not in this firmware, or used twice`,
    4: () => 'in, out and out_sub must be there once each',
    5: () => 'a wire leads to a block that does not exist',
    6: (b) => `${b}: two wires on one input`,
    7: (b) => `${b}: nothing is connected to its input`,
    8: (b) => `${b}: loop`,
    9: (b) => `${b}: fixed block, not in its place (in > menu_gain > pre_eq, post_gain > out, sub > out_sub)`,
    10: () => 'one mono block must be between the main path and out_sub',
    11: () => 'this firmware has no mixers or parallel branches',
    12: () => 'too many blocks for one pass',
    13: () => 'the transfer was damaged, try again',
    14: () => 'not enough memory on the device'
};

// ─── Names ───────────────────────────────────────────────────────────────────

function nameOfKind(kind) { return Object.keys(NAMES).find(n => NAMES[n] === kind) || `0x${kind.toString(16)}`; }

/** Name of a block. The second mono or mixer is called mono2, mix2, ... */
function nameOf(g, id) {
    const n = g.nodes.find(b => b.id === id);
    if (!n) return `block ${id}`;
    if (isModule(n.kind)) return nameOfKind(n.kind);
    const i = g.nodes.filter(b => b.kind === n.kind).indexOf(n);
    return nameOfKind(n.kind) + (i > 0 ? i + 1 : '');
}

/** Block with this name in the graph, or undefined. */
function find(g, name) {
    const s = String(name).toLowerCase();
    const want = ALIASES[s] || s;
    return g.nodes.find(n => nameOf(g, n.id) === want);
}

/** Kind for a block name that need not be in the graph, or undefined. */
function kindOf(name) { const s = String(name).toLowerCase(); return NAMES[ALIASES[s] || s]; }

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

function pack(g) {
    const b = [VERSION, g.nodes.length, g.wires.length, 0, 0, 0, 0, 0];
    for (const n of g.nodes) b.push(n.id, n.kind, n.x, n.y);
    for (const w of g.wires) {
        const q = Math.round(w.gain * 256) & 0xFFFF;
        b.push(w.src, w.dst, w.pin | (w.invert ? 0x80 : 0), q & 0xFF, q >> 8);
    }
    const crc = crc16(b);
    b[6] = crc & 0xFF; b[7] = crc >> 8;
    return b;
}

/** null: damaged, or another version. */
function unpack(b) {
    if (b.length < 8 || b[0] !== VERSION || b[1] > MAX_NODES || b[2] > MAX_WIRES || b.length !== 8 + 4 * b[1] + 5 * b[2]) return null;
    if (crc16(b) !== (b[6] | (b[7] << 8))) return null;
    const g = { nodes: [], wires: [] };
    let o = 8;
    for (let i = 0; i < b[1]; i++, o += 4) g.nodes.push({ id: b[o], kind: b[o + 1], x: b[o + 2], y: b[o + 3] });
    for (let i = 0; i < b[2]; i++, o += 5)
        g.wires.push({ src: b[o], dst: b[o + 1], pin: b[o + 2] & 0x7F, invert: b[o + 2] >> 7, gain: (((b[o + 3] | (b[o + 4] << 8)) << 16) >> 16) / 256 });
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
const clone = (g) => ({ nodes: g.nodes.map(n => ({ ...n })), wires: g.wires.map(w => ({ ...w })) });

/** Text for an ACK [1][GraphError][node ID]. */
function errorText(g, ack) {
    const make = ERRORS[ack[1]];
    if (!make) return `error ${ack[1] ?? '?'}`;
    return make(ack[2] === 0xFF || ack[2] === undefined ? 'a block' : nameOf(g, ack[2]));
}

// ─── Edits: change `g`, return nothing, throw an Error with a readable text ──

const refuse = (msg) => { throw new Error(msg); };
const need = (g, name) => find(g, name) || refuse(kindOf(name) === undefined ? `unknown block "${name}"` : `${name} is not in the graph (graph add ${name})`);
const inputOf = (g, id) => g.wires.find(w => w.dst === id);

/** Wire a -> b. It replaces the wire that was on the input of b. */
function connect(g, a, b) {
    const s = need(g, a), d = need(g, b);
    if (s.kind === KIND.OUT || s.kind === KIND.OUT_SUB) refuse(`${a} has no output`);
    if (d.kind === KIND.IN) refuse(`${b} has no input`);
    if (s === d) refuse(`${a} cannot feed itself`);
    const w = inputOf(g, d.id);
    if (w) w.src = s.id;
    else g.wires.push({ src: s.id, dst: d.id, pin: 0, invert: 0, gain: 0 });
}

function cut(g, a, b) {
    const s = need(g, a), d = need(g, b);
    const i = g.wires.findIndex(w => w.src === s.id && w.dst === d.id);
    if (i < 0) refuse(`there is no wire from ${a} to ${b}`);
    g.wires.splice(i, 1);
}

/** New block; with `before` it goes into the wire that leads there. */
function add(g, name, before) {
    const kind = kindOf(name);
    if (kind === undefined) refuse(`unknown block "${name}"`);
    if (kind === KIND.MIXER) refuse('this firmware has no mixers');
    if (kind !== KIND.MONO && g.nodes.some(n => n.kind === kind)) refuse(`${nameOfKind(kind)} is in the graph already`);
    if (SUB_ONLY.has(kind) && !g.nodes.some(n => n.kind === KIND.OUT_SUB)) refuse('this firmware has no sub output (USING_SUB_OUT)');
    if (g.nodes.length >= MAX_NODES) refuse('too many blocks');
    let id = 0;
    while (g.nodes.some(n => n.id === id)) id++;
    const node = { id, kind, x: 4, y: 0 };
    if (before === undefined) {
        while (g.nodes.some(n => n.x === node.x && n.y === node.y)) node.y++;
    } else {
        const d = need(g, before);
        if (d.kind === KIND.IN) refuse(`${before} has no input`);
        const w = inputOf(g, d.id);
        if (!w) refuse(`nothing is connected to ${before}`);
        Object.assign(node, { x: d.x, y: d.y });
        g.nodes.forEach(n => { if (n.x === node.x && n.y >= node.y && n.y < 255) n.y++; });
        g.wires.push({ ...w, src: id });         // new -> before keeps pin and gain of the old wire
        Object.assign(w, { dst: id, pin: 0, invert: 0, gain: 0 });
    }
    g.nodes.push(node);
}

/** Take a block out and close the gap. */
function remove(g, name) {
    const n = need(g, name);
    if (FIXED.has(n.kind)) refuse(`${name} is fixed`);
    const w = inputOf(g, n.id);
    g.wires = g.wires.filter(v => v.dst !== n.id && (w || v.src !== n.id));
    g.wires.forEach(v => { if (v.src === n.id) v.src = w.src; });
    g.nodes = g.nodes.filter(b => b !== n);
    g.nodes.forEach(b => { if (b.x === n.x && b.y > n.y) b.y--; });
}

// ─── Text ────────────────────────────────────────────────────────────────────

/** Lines for the CLI: both paths read back from their output, and the blocks that are on none. */
function describe(g) {
    const label = (n) => (FIXED.has(n.kind) && isModule(n.kind) ? `[${nameOf(g, n.id)}]` : nameOf(g, n.id));
    const used = new Set();
    const path = (end) => {
        const names = [], here = new Set();
        for (let n = end; n;) {
            if (here.has(n)) { names.unshift('(loop)'); break; }
            if (used.has(n)) { names.unshift(nameOf(g, n.id)); break; }          // where the sub leaves the main path
            here.add(n);
            names.unshift(label(n));
            if (n.kind === KIND.IN) break;
            const w = inputOf(g, n.id);
            if (!w) { names.unshift('(open)'); break; }
            n = g.nodes.find(b => b.id === w.src);
        }
        here.forEach(n => used.add(n));
        return names.join(' > ');
    };
    const lines = [];
    const out = g.nodes.find(n => n.kind === KIND.OUT), outSub = g.nodes.find(n => n.kind === KIND.OUT_SUB);
    if (out) lines.push('main: ' + path(out));
    if (outSub) lines.push('sub: ' + path(outSub));
    const rest = Object.keys(NAMES).filter(k => isModule(NAMES[k]) && (outSub || !SUB_ONLY.has(NAMES[k])) &&
        ![...used].some(n => n.kind === NAMES[k]));
    g.nodes.forEach(n => { if (!isModule(n.kind) && !used.has(n)) rest.push(nameOf(g, n.id)); });
    if (rest.length) lines.push('not used: ' + rest.join(', '));
    return lines;
}

const blockNames = () => Object.keys(NAMES).filter(n => NAMES[n] !== KIND.MIXER);

return { KIND, nameOf, find, kindOf, isModule, pack, unpack, buildFrames, createReceiver, same, clone, errorText,
         connect, cut, add, remove, describe, blockNames };
})();

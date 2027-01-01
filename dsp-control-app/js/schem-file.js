/**
 * @file schem-file.js
 * @brief The drawing with the settings of its blocks as a text file: the same content as a preset. No DOM.
 *
 *   { "format": "esp32-dsp-core schematic", "version": 2,
 *     "blocks": { "eq1": { "x": 30, "y": 36, "settings": { "enable": true, "pregain": 0, "b1": { "enabled": true, "type": "hp", ... } } }, ... },
 *     "wires": [ { "from": "in", "to": "menu_gain" }, { "from": "xover1.low", "to": "sub" }, { "from": "eq3", "to": "mix1", "input": 2, "enabled": true, "gain": -6, "invert": false, "sync": true }, ... ] }
 *
 * Only a wire to a mixer has more than its ends; what is missing there is the next free input, -6 dB, not inverted, on, with
 * sync (it waits for the inputs that come later because of a lookahead).
 * "course" of a wire is there if the user has laid it, "right 254 104 left": the sides it begins and ends at, and between them the x and y of
 * its pieces by turns, see schem-core.js. A device that does not keep it gets the wire without.
 * Blocks have the names of the CLI and no ID: read() finds one that is free. What a block can have is in block-settings.js. Bands, points
 * of a curve (k1 to k5) and hidden parameters (adv) that are not in the file are untouched ones; any other parameter that is missing stays
 * as the device has it. "slope" and "ripple" of a band are only there for the filters that have them, and "q" is not there with a ripple. A block without settings was never on a device, or has none. "name" is what the user calls a block, if anything. Version 1 is from before the sub output had two
 * channels, see graphCore.addSubMono(). A Virtual Bass, which there was until December 2026, is left out and the gap closed. Until January
 * 2027 a crossover was one side of it with a single output: see newCrossovers().
 */

import { graphCore } from './graph-core.js';
import { schemCore } from './schem-core.js';
import { blockModel } from './block-model.js';
import { blockSettings } from './block-settings.js';
import { eqTypes } from './eq-types.js';
import { cliTables } from './cli-core.js';

export const schemFile = (() => {
const { KIND, TYPE, OUTS, MIX_INPUTS, MIX_GAIN, nameOf, hasLabel, cleanLabel, isSplit } = graphCore;
const { treeOf, isParameter, kept } = blockSettings;
const FORMAT = 'esp32-dsp-core schematic', VERSION = 2;
const MAX_SIZE = 1 << 20;                               // a full drawing has less than 200 000 characters
const LIMIT = 255;                                      // last step of the drawing
const NEW_PRESET = { threshold: -96, pregain: 0 };      // of an ISF

const isMixer = (n) => n?.kind === KIND.MIXER;
const isGone = (name) => /^(sub\.)?vbass\d*(_x[0-9a-f]+)?$/.test(name);
const isPart = (key) => /^([bk]\d+|adv)$/.test(key), isPreset = (key) => /^p\d+$/.test(key);          // a part that is left out while it is untouched
const EMPTY = { ...blockModel.emptyKnee(), ...blockModel.emptyBand() };
/** A field of a band that its filter does not have. */
const isSpare = (tree, band, k) => !!tree.ripple && (k === 'q' ? eqTypes.has(band.type, 'ripple') : (k === 'slope' || k === 'ripple') && !eqTypes.has(band.type, k));
const hasNewTypes = (s) => Object.entries(s).some(([k, v]) => typeof v === 'object' && (/^b\d+$/.test(k) ? eqTypes.isNew(v.type) : hasNewTypes(v)));
const untouched = (tree) => Object.fromEntries(Object.entries(tree).map(([k, spec]) => [k, kept(spec, spec.usual ?? EMPTY[k])]));

// ─── Writing ─────────────────────────────────────────────────────────────────

/** The shortest number that the device takes for the same value. */
function short(spec, v) {
    for (let digits = 0; digits < 12; digits++) {
        const r = Number(v.toFixed(digits));
        if (kept(spec, r) === kept(spec, v)) return r;
    }
    return v;
}

function toFile(tree, settings) {
    const out = {};
    for (const [k, spec] of Object.entries(tree)) {
        const v = settings[k];
        if (v === undefined || isPart(k) && Object.entries(untouched(spec)).every(([f, u]) => v[f] === u) || isSpare(tree, settings, k)) continue;
        if (!isParameter(spec)) out[k] = toFile(spec, v);
        else out[k] = spec.kind === 'flag' ? !!v : spec.kind === 'pick' ? spec.names[v] : short(spec, v);
    }
    return out;
}

/** JSON; what holds nothing with a content of its own stands on one line. */
function print(v, indent = '') {
    if (typeof v !== 'object') return JSON.stringify(v);
    const list = Array.isArray(v), [open, close] = list ? '[]' : '{}', inner = `${indent}  `;
    const parts = Object.entries(v).map(([k, x]) => (list ? '' : `${JSON.stringify(k)}: `) + print(x, inner));
    if (!parts.length) return open + close;
    return Object.values(v).some(x => typeof x === 'object') ? `${open}\n${inner}${parts.join(`,\n${inner}`)}\n${indent}${close}` : `${open} ${parts.join(', ')} ${close}`;
}

/** settings: of the blocks by ID, see blockSettings.ofGraph(). */
function write(g, settings) {
    const blocks = {}, name = (id) => nameOf(g, id);
    for (const n of g.nodes) {
        const s = settings[n.id];
        blocks[name(n.id)] = { ...(n.label ? { name: n.label } : {}), x: n.x, y: n.y, ...(n.flip ? { flip: n.flip } : {}), ...(s ? { settings: toFile(treeOf(n), s) } : {}) };
    }
    const wires = g.wires.map(w => ({ from: graphCore.sourceName(g, w), to: name(w.dst),
        ...(isMixer(g.nodes.find(n => n.id === w.dst)) ? { input: w.pin + 1, ...toFile(cliTables.MIX_PARAMS, { gain: w.gain, invert: w.invert, enabled: !w.off, sync: !w.early }) } : {}),
        ...(w.course ? { course: [w.course.from, ...w.course.at, w.course.to].join(' ') } : {}) }));
    return `${print({ format: FORMAT, version: VERSION, blocks, wires })}\n`;
}

// ─── Reading ─────────────────────────────────────────────────────────────────

const fail = (text) => { throw new Error(text); };

/** An object with at least the keys `need`. Others than those and `may` are left out, and `notes` says so. */
function object(v, path, need, may, notes) {
    if (!v || typeof v !== 'object' || Array.isArray(v)) fail(`${path}: { ... } expected`);
    for (const k of need) if (!Object.hasOwn(v, k)) fail(`${path}: "${k}" is missing`);
    for (const k of Object.keys(v)) if (!need.includes(k) && !may.includes(k)) notes.push(`${path}: unknown "${k}" left out`);
    return v;
}

function number(v, path, [min, max]) {
    if (!Number.isFinite(v)) fail(`${path}: a number expected`);
    return Math.max(min, Math.min(max, v));
}

function label(v, path, notes) {
    if (typeof v !== 'string') fail(`${path}: a text expected`);
    const r = cleanLabel(v);
    if (r !== cleanLabel(v, Infinity)) notes.push(`${path}: too long, "${r}" is used`);
    return r;
}

function parameter(spec, v, path, notes) {
    if (spec.kind === 'flag') return typeof v === 'boolean' ? Number(v) : fail(`${path}: true or false expected`);
    if (spec.kind === 'pick') return spec.names.includes(v) ? spec.names.indexOf(v) : fail(`${path}: one of ${spec.names.join(', ')} expected`);
    const r = number(v, path, [spec.min, spec.max]);
    if (r !== v) notes.push(`${path}: ${v} is not possible, ${r} is used`);
    return kept(spec, r);
}

function fromFile(tree, v, path, notes) {
    object(v, path, [], Object.keys(tree), notes);
    const out = {}, presets = Object.keys(tree).filter(k => isPreset(k) && Object.hasOwn(v, k)).length;
    for (const [k, spec] of Object.entries(tree)) {
        const at = `${path}.${k}`, there = Object.hasOwn(v, k);
        if (isPreset(k) && Number(k.slice(1)) <= presets && !there) fail(`${at} is missing`);
        if (isPart(k)) out[k] = { ...untouched(spec), ...(there ? fromFile(spec, v[k], at, notes) : {}) };
        else if (there) out[k] = isParameter(spec) ? parameter(spec, v[k], at, notes) : { ...(isPreset(k) ? NEW_PRESET : {}), ...fromFile(spec, v[k], at, notes) };
    }
    const thresholds = [out.low_thr, out.normal_thr, out.high_thr].filter(t => t !== undefined);
    if (thresholds.some((t, i) => t < thresholds[i - 1])) fail(`${path}: low_thr, normal_thr and high_thr have to be in this order`);
    return out;
}

/** The crossovers of older files as one with two bands each, which sounds the same. Changes their settings in `blocks`.
 *  Returns Map name -> number of the output that the block was. Without settings it was never on a device: as it came, a low-pass. */
function newCrossovers(nodes, blocks, notes) {
    const was = new Map();
    for (const [name, n] of nodes) {
        const s = blocks[name].settings, old = ['type', 'slope', 'freq'].filter(k => Object.hasOwn(s ?? {}, k));
        if (n.kind === TYPE.OLD_CROSSOVER && s && !old.length) fail(`${name}: this firmware has no crossover with several outputs (update the firmware)`);
        if (!isSplit(n) || s && !old.length) continue;
        if (!s) { was.set(name, OUTS.indexOf('low')); continue; }
        const { type = 'lp', slope = 'lr4', freq = 80, ...own } = s;
        for (const [k, v, names] of [['type', type, ['lp', 'hp']], ['slope', slope, ['lr4', 'lr8']]]) if (!names.includes(v)) fail(`${name}.${k}: one of ${names.join(', ')} expected`);
        const even = { gain: 0, invert: false };
        blocks[name] = { ...blocks[name], settings: { ...own, ways: 2, link: true, f1: freq, type1: slope === 'lr8' ? 'lr48' : 'lr24', f2: 3000, type2: 'lr24', low: even, mid: even, high: even } };
        was.set(name, OUTS.indexOf(type === 'hp' ? 'high' : 'low'));
        notes.push(`${name}: was one side of a crossover, now it is the output ${OUTS[was.get(name)]} of one`);
    }
    return was;
}

const COURSE = new RegExp(`^(${graphCore.SIDES.join('|')})((?: -?\\d{1,4})*) (${graphCore.SIDES.join('|')})$`);
/** How a wire is laid. It is only a matter of the drawing: what cannot be used is left out. */
function course(v, path, notes) {
    const m = typeof v === 'string' && v.match(COURSE);
    if (m) return { from: m[1], to: m[3], at: m[2].trim().split(' ').filter(Boolean).map(Number) };
    notes.push(`${path}: not understood, left out`);
    return undefined;
}

/**
 * The drawing in a file, for a device whose graph is `base`. An added block that is on the device with the same name and type is that
 * one. Whether the graph is allowed is left to the device.
 * Returns { graph, settings: { block ID: { ... } }, notes: [what was changed or left out] }. An Error with a readable text: it cannot be used.
 */
function read(text, base) {
    const notes = [];
    let f = null;
    if (text.length > MAX_SIZE) fail('this is no schematic, it is too large');
    try { f = JSON.parse(text); } catch { /* not JSON */ }
    if (f?.format !== FORMAT) fail('this is no schematic');
    if (f.version !== 1 && f.version !== VERSION) fail(f.version > VERSION ? 'it was made by a later version of the app' : 'its version is unknown');
    object(f, 'file', ['blocks', 'wires'], ['format', 'version'], notes);

    const blocks = { ...object(f.blocks, 'blocks', [], Object.keys(f.blocks ?? {}), notes) };
    const names = Object.keys(blocks).filter(name => !isGone(name)), gone = Object.keys(blocks).filter(isGone);
    gone.forEach(name => notes.push(`${name}: left out, there is no Virtual Bass any more`));
    if (names.length > graphCore.MAX_NODES) fail('too many blocks');
    const hasSub = base.nodes.some(n => n.kind === KIND.OUT_SUB);
    if (names.includes('out_sub') !== hasSub) fail(hasSub ? 'it was made for a device without a sub output' : 'it needs a sub output, and this device has none');
    for (const name of names) object(blocks[name], name, [], ['name', 'x', 'y', 'flip', 'settings'], notes);
    const nodes = graphCore.named(names, base, (name) => !Object.hasOwn(blocks[name], 'settings'));
    const sides = newCrossovers(nodes, blocks, notes);
    for (const n of base.nodes) if (graphCore.isFixed(n) && ![...nodes.values()].some(b => b.id === n.id)) fail(`${nameOf(base, n.id)} is missing`);

    const graph = { nodes: [], wires: [], canLay: base.canLay, canSplit: base.canSplit, canSlope: base.canSlope }, settings = {};
    for (const [name, n] of nodes) {
        const b = blocks[name], tree = treeOf(n), called = Object.hasOwn(b, 'name') && label(b.name, `${name}.name`, notes), place = (k, max) => Math.round(number(b[k] ?? 0, `${name}.${k}`, [0, max]));
        graph.nodes.push({ ...n, x: place('x', LIMIT), y: place('y', LIMIT), flip: place('flip', 3), ...(called && hasLabel(n) ? { label: called } : {}) });
        if (called && !hasLabel(n)) notes.push(`${name}: it keeps its name, "${called}" was left out`);
        if (tree && Object.hasOwn(b, 'settings')) {
            settings[n.id] = fromFile(tree, b.settings, name, notes);
            if (base.canSlope === false && hasNewTypes(settings[n.id])) fail(`${name}: this firmware has no Butterworth, Bessel, Chebyshev or all-pass in an EQ (update the firmware)`);
        } else if (Object.hasOwn(b, 'settings')) notes.push(`${name}: it has no settings, they were left out`);
    }
    if (!Array.isArray(f.wires)) fail('wires: [ ... ] expected');
    // What feeds a block that was left out, or undefined
    const source = (name, left = gone.length) => !gone.includes(name) ? name : left ? source(f.wires.find(w => w?.to === name)?.from, left - 1) : undefined;
    const lay = (w, at) => {
        if (!Object.hasOwn(w, 'course') || !graph.canLay || gone.includes(w.from)) return;
        const wire = graph.wires.at(-1);
        try { graphCore.lay(graph, wire, course(w.course, `${at}.course`, notes)); }
        catch (e) { delete wire.course; notes.push(`${at}.course: left out. ${e.message}`); }
    };
    if (!graph.canLay && f.wires.some(w => w?.course !== undefined)) notes.push('The device does not keep how wires are laid. The app looks for their way');
    // A block and its output
    const start = (name, at) => {
        const m = typeof name === 'string' && name.match(/^(.+)\.(low|mid|high)$/);
        if (m && isSplit(nodes.get(m[1]))) return [nodes.get(m[1]), OUTS.indexOf(m[2])];
        const n = nodes.get(name) ?? fail(`${at}: there is no block ${JSON.stringify(name)}`);
        if (isSplit(n) && !sides.has(name)) fail(`${at}: ${name} has several outputs, ${OUTS.map(o => `${name}.${o}`).join(', ')}`);
        return [n, sides.get(name) ?? 0];
    };
    f.wires.forEach((w, i) => {
        const mixer = isMixer(nodes.get(w?.to)), at = `wire ${i + 1}`;
        object(w, at, ['from', 'to'], ['course', ...(mixer ? ['input', ...Object.keys(cliTables.MIX_PARAMS)] : [])], notes);
        if (gone.includes(w.to) || gone.includes(w.from) && source(w.from) === undefined) return;
        const [from, out] = start(source(w.from), at), to = nodes.get(w.to) ?? fail(`${at}: there is no block ${JSON.stringify(w.to)}`);
        if (from === to || from.kind === KIND.OUT || from.kind === KIND.OUT_SUB || graphCore.isInput(to)) fail(`a wire from ${w.from} to ${w.to} is not possible`);
        if (mixer) {
            if (Object.hasOwn(w, 'input') && !(Number.isInteger(w.input) && w.input >= 1 && w.input <= MIX_INPUTS)) fail(`${at}.input: one of 1 to ${MIX_INPUTS} expected`);
            const set = (k, usual) => Object.hasOwn(w, k) ? parameter(cliTables.MIX_PARAMS[k], w[k], `${at}.${k}`, notes) : usual;
            graph.wires.push({ src: from.id, out, dst: to.id, pin: w.input - 1, invert: set('invert', 0), gain: set('gain', MIX_GAIN), off: Number(!set('enabled', 1)), early: Number(!set('sync', 1)) });
            lay(w, at);
            return;
        }
        if (graph.wires.some(v => v.dst === to.id)) fail(`${w.to}: two wires on one input`);
        graph.wires.push({ src: from.id, out, dst: to.id, pin: 0, invert: 0, gain: 0, off: 0, early: 0 });
        lay(w, at);
    });
    for (const [name, n] of nodes) {
        const wires = graph.wires.filter(w => w.dst === n.id), pins = wires.map(w => w.pin).filter(p => !Number.isNaN(p)), twice = pins.find((p, i) => pins.indexOf(p) < i);
        if (wires.length > MIX_INPUTS) fail(`${name}: more than ${MIX_INPUTS} wires`);
        if (twice !== undefined) fail(`${name}: two wires on input ${twice + 1}`);
        for (const w of wires) if (Number.isNaN(w.pin)) pins.push(w.pin = [...Array(MIX_INPUTS).keys()].find(p => !pins.includes(p)));
    }
    const mono = f.version === 1 && graphCore.addSubMono(graph);
    if (mono) notes.push(`${mono}: added, the file is from when the sub was always mono`);
    schemCore.spread(graph);
    return { graph, settings, notes };
}

return { read, write, MAX_SIZE };
})();

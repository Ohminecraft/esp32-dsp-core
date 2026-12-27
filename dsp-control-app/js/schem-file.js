/**
 * @file schem-file.js
 * @brief The drawing with the settings of its blocks as a text file: the same content as a preset. No DOM.
 *
 *   { "format": "esp32-dsp-core schematic", "version": 1,
 *     "blocks": { "eq1": { "x": 30, "y": 36, "settings": { "enable": true, "pregain": 0, "b1": { "enabled": true, "type": "hp", ... } } }, ... },
 *     "wires": [ { "from": "in", "to": "menu_gain" }, ... ] }
 *
 * Blocks have the names of the CLI and no ID: read() finds one that is free. What a block can have is in block-settings.js. Bands that
 * are not in the file are untouched ones; any other parameter that is missing stays as the device has it. A block without settings was
 * never on a device, or has none.
 */

import { graphCore } from './graph-core.js';
import { schemCore } from './schem-core.js';
import { blockModel } from './block-model.js';
import { blockSettings } from './block-settings.js';

export const schemFile = (() => {
const { KIND, nameOf } = graphCore;
const { treeOf, isParameter, kept } = blockSettings;
const FORMAT = 'esp32-dsp-core schematic', VERSION = 1;
const MAX_SIZE = 1 << 20;                               // a full drawing has less than 200 000 characters
const LIMIT = 255;                                      // last step of the drawing
const NEW_PRESET = { threshold: -96, pregain: 0 };      // of an ISF

const isBand = (key) => /^b\d+$/.test(key), isPreset = (key) => /^p\d+$/.test(key);
const untouched = (tree) => Object.fromEntries(Object.entries(blockModel.emptyBand()).map(([k, v]) => [k, kept(tree[k], v)]));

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
        if (v === undefined || isBand(k) && Object.entries(untouched(spec)).every(([f, u]) => v[f] === u)) continue;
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
        blocks[name(n.id)] = { x: n.x, y: n.y, ...(n.flip ? { flip: n.flip } : {}), ...(s ? { settings: toFile(treeOf(n), s) } : {}) };
    }
    return `${print({ format: FORMAT, version: VERSION, blocks, wires: g.wires.map(w => ({ from: name(w.src), to: name(w.dst) })) })}\n`;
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

function parameter(spec, v, path, notes) {
    if (spec.kind === 'flag') return typeof v === 'boolean' ? Number(v) : fail(`${path}: true or false expected`);
    if (spec.kind === 'pick') return spec.names.includes(v) ? spec.names.indexOf(v) : fail(`${path}: one of ${spec.names.join(', ')} expected`);
    let r = number(v, path, [spec.min, spec.max]);
    if (r > 0 && r < spec.lowest) r = spec.lowest;
    if (r !== v) notes.push(`${path}: ${v} is not possible, ${r} is used`);
    return kept(spec, r);
}

function fromFile(tree, v, path, notes) {
    object(v, path, [], Object.keys(tree), notes);
    const out = {}, presets = Object.keys(tree).filter(k => isPreset(k) && Object.hasOwn(v, k)).length;
    for (const [k, spec] of Object.entries(tree)) {
        const at = `${path}.${k}`, there = Object.hasOwn(v, k);
        if (isPreset(k) && Number(k.slice(1)) <= presets && !there) fail(`${at} is missing`);
        if (isBand(k)) out[k] = { ...untouched(spec), ...(there ? fromFile(spec, v[k], at, notes) : {}) };
        else if (there) out[k] = isParameter(spec) ? parameter(spec, v[k], at, notes) : { ...(isPreset(k) ? NEW_PRESET : {}), ...fromFile(spec, v[k], at, notes) };
    }
    const thresholds = [out.low_thr, out.normal_thr, out.high_thr].filter(t => t !== undefined);
    if (thresholds.some((t, i) => t < thresholds[i - 1])) fail(`${path}: low_thr, normal_thr and high_thr have to be in this order`);
    return out;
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
    if (f.version !== VERSION) fail(f.version > VERSION ? 'it was made by a later version of the app' : 'its version is unknown');
    object(f, 'file', ['blocks', 'wires'], ['format', 'version'], notes);

    const blocks = object(f.blocks, 'blocks', [], Object.keys(f.blocks ?? {}), notes), names = Object.keys(blocks);
    if (names.length > graphCore.MAX_NODES) fail('too many blocks');
    const hasSub = base.nodes.some(n => n.kind === KIND.OUT_SUB);
    if (names.includes('out_sub') !== hasSub) fail(hasSub ? 'it was made for a device without a sub output' : 'it needs a sub output, and this device has none');
    for (const name of names) object(blocks[name], name, [], ['x', 'y', 'flip', 'settings'], notes);
    const nodes = graphCore.named(names, base, (name) => !Object.hasOwn(blocks[name], 'settings'));
    for (const n of base.nodes) if (graphCore.isFixed(n) && ![...nodes.values()].some(b => b.id === n.id)) fail(`${nameOf(base, n.id)} is missing`);

    const graph = { nodes: [], wires: [] }, settings = {};
    for (const [name, n] of nodes) {
        const b = blocks[name], tree = treeOf(n), place = (k, max) => Math.round(number(b[k] ?? 0, `${name}.${k}`, [0, max]));
        graph.nodes.push({ ...n, x: place('x', LIMIT), y: place('y', LIMIT), flip: place('flip', 3) });
        if (tree && Object.hasOwn(b, 'settings')) settings[n.id] = fromFile(tree, b.settings, name, notes);
        else if (Object.hasOwn(b, 'settings')) notes.push(`${name}: it has no settings, they were left out`);
    }
    if (!Array.isArray(f.wires)) fail('wires: [ ... ] expected');
    f.wires.forEach((w, i) => {
        object(w, `wire ${i + 1}`, ['from', 'to'], [], notes);
        const [from, to] = [w.from, w.to].map(name => nodes.get(name) ?? fail(`wire ${i + 1}: there is no block ${JSON.stringify(name)}`));
        if (from === to || from.kind === KIND.OUT || from.kind === KIND.OUT_SUB || to.kind === KIND.IN) fail(`a wire from ${w.from} to ${w.to} is not possible`);
        if (graph.wires.some(v => v.dst === to.id)) fail(`${w.to}: two wires on one input`);
        graph.wires.push({ src: from.id, dst: to.id, pin: 0, invert: 0, gain: 0 });
    });
    schemCore.spread(graph);
    return { graph, settings, notes };
}

return { read, write, MAX_SIZE };
})();

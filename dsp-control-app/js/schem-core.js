/**
 * @file schem-core.js
 * @brief What the Schematic tab decides without the page: titles, ways through the graph, automatic drawing, warnings, inputs
 *        and outputs, the course of a wire, found or laid by hand, and the draft with undo and redo. No DOM; the graph itself and its edits are in
 *        graph-core.js.
 *
 * Coordinates of a block (x, y in the graph) are steps of UNIT pixels, at 100 % zoom.
 */

import { MODULE } from './protocol.js';
import { graphCore } from './graph-core.js';

export const schemCore = (() => {
const { KIND, TYPE, isInput, isSplit, nameOf, clone, same } = graphCore;
const UNIT = 20, WIDTH = 168, HEIGHT = 48;              // a block in the drawing
const PORT_WIDTH = 96, PORT_HEIGHT = 32;                // IN, AUX IN, OUT, OUT SUB, Mono, Mixer: in the middle of the same place
const TALL = 68;                                        // a crossover with its outputs at the right, in the middle of the same place
const BANDS = ['Low', 'Mid', 'High'];                   // its outputs
const MAX = 255;                                        // last step of the drawing
const STUB = 16;                                        // pixels a wire goes straight on from a block, and its distance from one it passes
const OUTWARD = { left: { x: -1, y: 0 }, right: { x: 1, y: 0 }, top: { x: 0, y: -1 }, bottom: { x: 0, y: 1 } };
const COLUMN = 10, ROW = 4, HEAD = 4, LOOSE_ROWS = 12;  // automatic drawing, as graphFromChains() of the firmware does it

const TITLES = {                                        // by the names of the CLI
    in: 'IN', aux: 'AUX IN', out: 'OUT L/R', out_sub: 'OUT SUB', mono: 'Mono', mix: 'Mixer',
    menu_gain: 'MM Gain', pre_eq: 'Pre EQ', pre_gain: 'Pre Gain', post_gain: 'Post Gain', sub: 'Sub Gain',
    gain: 'Gain', eq: 'EQ', comp: 'Compander', exciter: 'Exciter', dynbass: 'Dynamic Bass',
    dyneq: 'Dynamic EQ', isf: 'ISF', lreq: 'Left/Right EQ', drc: 'DRC', bassenh: 'Bass Enhancer', dcblock: 'DC Blocker', limiter: 'Limiter', delay: 'Delay', xover: 'Crossover', loudness: 'Loudness', leveler: 'Leveler', width: 'Stereo Width'
};

function titleOf(g, id) {
    const name = nameOf(g, id);
    if (TITLES[name]) return TITLES[name];
    if (name.startsWith('sub.')) return `Sub ${TITLES[name.slice(4)]}`;
    const [, type, rest] = name.match(/^([a-z]+)_?(.*)$/) || [];
    return TITLES[type] ? `${TITLES[type]} ${rest}` : name;
}

/** For messages: also what the user calls the block. */
function labelOf(g, id) {
    const label = g.nodes.find(n => n.id === id)?.label;
    return label ? `${label} (${titleOf(g, id)})` : titleOf(g, id);
}

/** The same for what a wire comes from. */
const sourceLabel = (g, w) => `${isSplit(g.nodes.find(n => n.id === w.src)) ? `${BANDS[w.out ?? 0]} of ` : ''}${labelOf(g, w.src)}`;

// ─── Ways through the graph ──────────────────────────────────────────────────

/** The blocks that feed one, by all ways, with itself. through(n): false = not further up than this one. goes(w): false = not by
 *  this wire. */
function above(g, id, through = () => true, goes = () => true) {
    const out = new Set([id]);
    for (const at of out) if (at === id || through(g.nodes.find(n => n.id === at))) for (const w of g.wires) if (w.dst === at && goes(w)) out.add(w.src);
    return out;
}

/** main, sub: IDs from the input to each output, as far as they are connected; at a mixer by its first input. whole: both begin at an
 *  input, with all of their branches. lane[id]: the output a block works for, main comes first; undefined: none. */
function paths(g) {
    const way = (kind) => {
        const ids = [];
        for (let id = g.nodes.find(b => b.kind === kind)?.id; id !== undefined && !ids.includes(id); id = graphCore.inputsOf(g, id)[0]?.src) ids.unshift(id);
        return ids;
    };
    const main = way(KIND.OUT), sub = way(KIND.OUT_SUB), lane = {};
    if (sub.length) above(g, sub.at(-1)).forEach(id => { lane[id] = 'sub'; });
    if (main.length) above(g, main.at(-1)).forEach(id => { lane[id] = 'main'; });
    return { main, sub, lane, whole: main.length > 0 && !!depths(g, Object.keys(lane).map(Number)) };
}

/** How many blocks there are between an input and each of these, by the longest way: a Map. null: one is open, or in a loop. */
function depths(g, ids) {
    const out = new Map(), begins = (id) => g.nodes.some(n => n.id === id && isInput(n));
    for (let left = ids, before = Infinity; left.length < before;) {
        before = left.length;
        left = left.filter(id => {
            const from = graphCore.inputsOf(g, id).map(w => out.get(w.src));
            if (from.length ? from.includes(undefined) : !begins(id)) return true;
            out.set(id, from.length ? Math.max(...from) + 1 : 0);
            return false;
        });
        if (!left.length) return out;
    }
    return null;
}

// ─── Drawing by itself ───────────────────────────────────────────────────────

/** IN and the first blocks in a row, the main path down from there. Next to it its branches and the sub, each in the first column
 *  that has room, from where it leaves. Below the row: AUX IN with its effects if it leads to a mixer there, then what is not
 *  connected. Every block is below all that feed it, but for such a mixer. */
function arrange(g) {
    const p = paths(g);
    if (!p.whole) throw new Error('Connect both outputs first');
    const nodeOf = (id) => g.nodes.find(n => n.id === id);
    const place = (id, col, row, flip = 0) => Object.assign(nodeOf(id), { x: Math.min(MAX, col * COLUMN), y: Math.min(MAX, row * ROW), flip });
    const used = (id) => g.wires.filter(w => w.src === id && p.lane[w.dst]).length;
    const fork = p.main.findIndex(id => used(id) > 1), head = fork < 0 ? HEAD : Math.min(HEAD, fork + 1);
    const first = p.main.slice(0, head), low = new Set(first.flatMap(id => [...above(g, id)]).filter(id => !first.includes(id)));     // low: leads to the row
    const rows = new Map(first.map(id => [id, 0]));
    const rowOf = (id) => {
        if (!rows.has(id)) rows.set(id, Math.max(low.has(id) ? 1 : 0, ...graphCore.inputsOf(g, id).map(w => rowOf(w.src) + 1)));
        return rows.get(id);
    };
    Object.keys(p.lane).map(Number).forEach(rowOf);
    for (const n of g.nodes)                            // another input: right above what it feeds
        if (isInput(n) && p.lane[n.id] && !rows.get(n.id)) rows.set(n.id, Math.max(0, Math.min(...g.wires.filter(w => w.src === n.id && p.lane[w.dst]).map(w => rowOf(w.dst))) - 1));
    const done = new Set(), columns = [];               // [column]: rows that are taken, [first, last]
    const branches = (ids) => ids.forEach(id => graphCore.inputsOf(g, id).slice(1).forEach(w => branch(w.src)));
    const branch = (end) => {
        const ids = [];
        for (let id = end; id !== undefined && !done.has(id); id = graphCore.inputsOf(g, id)[0]?.src) { done.add(id); ids.unshift(id); }
        if (!ids.length) return;
        const [a, b] = [rowOf(ids[0]), rowOf(ids.at(-1))];
        let col = low.has(ids[0]) ? 0 : head;
        while (col === head - 1 || columns[col]?.some(([c, d]) => a <= d && c <= b)) col++;
        (columns[col] ??= []).push([a, b]);
        ids.forEach(id => place(id, col, rowOf(id)));
        branches(ids);
    };
    p.main.forEach((id, i) => { done.add(id); place(id, Math.min(i, head - 1), rowOf(id), nodeOf(id).kind === KIND.MIXER && i < head - 1 ? 1 : 0); });      // in the row a mixer leads to the right
    branches(p.main);
    if (p.sub.length) branch(p.sub.at(-1));
    const beside = Math.max(head + 1, columns.length), under = 2 + Math.max(0, ...[...low].map(rowOf));
    g.nodes.filter(n => !p.lane[n.id]).forEach((n, i) => {
        const col = Math.floor(i / LOOSE_ROWS);
        place(n.id, col < head - 1 ? col : col - head + 1 + beside, under + i % LOOSE_ROWS);
    });
    for (const n of g.nodes.filter(isSplit)) {          // its outputs in the order in which the blocks behind it stand
        const k = n.flip & 2 ? 'y' : 'x', to = (out) => nodeOf(g.wires.find(w => w.src === n.id && w.out === out)?.dst)?.[k] ?? n[k];
        if (to(0) > to(2)) n.flip |= 1;
    }
    g.wires.forEach(w => { delete w.course; });
}

/** The factory graph, as DspPipeline::factoryGraph() of the firmware builds it. */
function factory(withSub) {
    const M = MODULE, g = { nodes: [], wires: [] };
    const main = [M.MMPARAMGAIN, M.PRE_EQ, M.PRE_GAIN, M.COMPANDER, M.EXCITER, M.DYNAMIC_BASS, M.DYNAMIC_EQ, M.ISF_1,
                  ...(withSub ? [] : [M.ISF_2]), M.EQ_DSP_1, M.EQ_DSP_2, M.LEFTRIGHT_EQ, M.DRC, M.POST_GAIN];
    const sub = [M.SUB_DYNAMIC_BASS, M.SUB_EQ, M.SUB_DYNAMIC_EQ, M.ISF_2, M.SUB_DRC, M.SUB_GAIN];
    const kindOf = {
        [M.PRE_EQ]: TYPE.EQ, [M.EQ_DSP_1]: TYPE.EQ, [M.EQ_DSP_2]: TYPE.EQ, [M.SUB_EQ]: TYPE.EQ, [M.COMPANDER]: TYPE.COMPANDER, [M.EXCITER]: TYPE.EXCITER,
        [M.DYNAMIC_BASS]: TYPE.DYNAMIC_BASS, [M.SUB_DYNAMIC_BASS]: TYPE.DYNAMIC_BASS,
        [M.DYNAMIC_EQ]: TYPE.DYNAMIC_EQ, [M.SUB_DYNAMIC_EQ]: TYPE.DYNAMIC_EQ, [M.ISF_1]: TYPE.ISF, [M.ISF_2]: TYPE.ISF, [M.LEFTRIGHT_EQ]: TYPE.LEFTRIGHT_EQ,
        [M.DRC]: TYPE.DRC, [M.SUB_DRC]: TYPE.DRC
    };
    const line = (nodes, from) => nodes.reduce((src, [id, kind = kindOf[id] ?? TYPE.VOLUME]) => {
        g.nodes.push({ id, kind, x: 0, y: 0, num: 0 });
        if (src !== undefined) g.wires.push({ src, dst: id, pin: 0, invert: 0, gain: 0 });
        return id;
    }, from);
    const port = (kind) => [kind, kind];                // the ports have their kind as ID
    const mono = [KIND.MIXER, KIND.MONO];               // the first free ID behind the ports
    line([port(KIND.IN), ...main.map(id => [id]), port(KIND.OUT)]);
    if (withSub) line([mono, ...sub.map(id => [id]), port(KIND.OUT_SUB)], M.PRE_GAIN);
    arrange(g);
    return g;
}

// ─── Warnings ────────────────────────────────────────────────────────────────

/** Things that are allowed and probably not wanted. hasLowPass(id): is there a low-pass in the block that is on?
 *  For a crossover hasLowPass(id, out) is about one of its outputs. shiftsPhase(id): does it have filters that are on? raises(id): is it a
 *  gain above 0 dB, or a crossover with one? cross(id): { on, ways } of a crossover. */
function warnings(g, hasLowPass, shiftsPhase = () => false, raises = () => false, cross = () => ({ on: true, ways: 3 })) {
    const { main, sub, whole } = paths(g), out = [];
    if (!whole) return out;                             // half a drawing: too early
    const heard = (id, goes = () => true, through = undefined) => [...above(g, id, through, w => !w.off && goes(w))], kind = (id) => g.nodes.find(n => n.id === id).kind;
    const protects = (id) => [TYPE.DRC, TYPE.LIMITER].includes(kind(id));
    /** The DRC or limiter that comes before effects which none follows. The gain at the end is no such effect: see raises(). Nor is a
     *  crossover that does not raise a band. */
    const passed = (ids) => ids.length < 3 || protects(ids.at(-2)) ? undefined
        : heard(ids.at(-2), undefined, n => !protects(n.id)).filter(id => kind(id) < KIND.IN && !protects(id) && id !== ids.at(-2) && (kind(id) !== TYPE.CROSSOVER || raises(id))).flatMap(id => heard(id)).find(protects);
    const inputs = g.nodes.filter(isInput).map(n => n.id);
    const straight = (ids, goes) => ids.length > 0 && heard(ids.at(-1), goes).some(id => inputs.includes(id));        // from an input to the output, not only by certain wires
    for (const [ids, name] of [[main, 'main'], [sub, 'sub']]) {
        const drc = passed(ids), end = ids.at(-2);
        if (drc !== undefined) out.push(`${titleOf(g, drc)} is not the last effect of the ${name} path. Effects after it can raise the level again, its protection does not cover them.`);
        else if (ids.length > 2 && raises(end) && heard(end).some(id => kind(id) === TYPE.LIMITER)) out.push(`${titleOf(g, end)} raises what the limiter before it has limited.`);
    }
    if (straight(sub, w => !hasLowPass(w.src, w.out ?? 0))) out.push('No low-pass on the way to the sub: it gets the full range.');
    if (straight(main) && !straight(main, w => kind(w.src) !== KIND.MONO)) out.push('The main output is mono: its signal comes from a Mono block.');
    const played = new Set([main, sub].flatMap(ids => ids.length ? heard(ids.at(-1)) : []));
    for (const n of g.nodes.filter(n => isSplit(n) && played.has(n.id))) {
        const { on, ways } = cross(n.id);
        if (!on) out.push(`${labelOf(g, n.id)} is off: each of its outputs gets the full range.`);
        else if (ways < 3 && g.wires.some(w => w.src === n.id && w.out === 1 && !w.off && played.has(w.dst))) out.push(`${labelOf(g, n.id)} has two ways: its output Mid is silent.`);
    }
    for (const n of g.nodes) {
        if (n.kind !== KIND.MIXER || !played.has(n.id)) continue;
        const wires = graphCore.inputsOf(g, n.id).filter(w => !w.off), ways = wires.map(w => heard(w.src));
        // Two bands of a crossover have little in common, whatever comes behind them
        const bands = ways.map((ids, i) => [wires[i], ...g.wires.filter(w => !w.off && ids.includes(w.dst))].filter(w => isSplit(g.nodes.find(b => b.id === w.src)) && cross(w.src).on));
        const parted = (a, b) => bands[a].some(({ src }) => { const [x, y] = [a, b].map(i => bands[i].filter(w => w.src === src).map(w => w.out)); return y.length && !x.some(out => y.includes(out)); });
        const differ = inputs.some(from => {            // each input on its own: two signals that have nothing in common cancel nothing
            const own = ways.map(ids => ids.includes(from) && ids.some(id => shiftsPhase(id) && heard(id).includes(from) && !ways.every(way => !way.includes(from) || way.includes(id))));        // filters that not all of them have
            return own.some((yes, a) => yes && own.some((other, b) => !other && ways[b].includes(from) && !parted(a, b)));
        });
        if (differ) out.push(`${labelOf(g, n.id)} adds a signal from an effect with filters to one without. Their phases differ, so parts of the range can cancel out.`);
    }
    return out;
}

/** The cores with almost no time left, above 90 %. `before`: those of the last time, they have to come down to 85 %. */
const overload = (cores, before = []) => (cores ?? []).flatMap((load, i) => load !== null && load > (before.includes(i) ? 85 : 90) ? [i] : []);

// ─── Geometry ────────────────────────────────────────────────────────────────

const ACROSS = { left: 'right', right: 'left', top: 'bottom', bottom: 'top' };
const MIXER_OUT = ['bottom', 'right', 'top', 'left'];   // by n.flip

/** Which sides of a block are inputs and which are outputs, the preferred one first. Inputs and OUT have only one kind, the other
 *  blocks an output across from every input. n.flip swaps them: 1 left and right, 2 top and bottom. A mixer has one output, and
 *  n.flip says where. A crossover has all of its outputs on one side: with 2 at the right, else at the bottom; 1 turns their order round. */
function sides(n) {
    if (n.kind === KIND.MIXER) {
        const out = MIXER_OUT[n.flip | 0];
        return { in: [ACROSS[out], ...['left', 'right', 'top', 'bottom'].filter(s => s !== out && s !== ACROSS[out])], out: [out] };
    }
    if (isSplit(n)) return n.flip & 2 ? { in: ['left', 'top'], out: ['right'] } : { in: ['top', 'left'], out: ['bottom'] };
    if (isInput(n)) return { in: [], out: ['right', 'bottom', 'left', 'top'] };
    if (n.kind === KIND.OUT || n.kind === KIND.OUT_SUB) return { in: ['top', 'left', 'bottom', 'right'], out: [] };
    const x = n.flip & 1, y = n.flip & 2;
    return { in: [y ? 'bottom' : 'top', x ? 'right' : 'left'], out: [x ? 'left' : 'right', y ? 'top' : 'bottom'] };
}
/** Input and output change places, on this side and the one across. An input of a mixer becomes its output. The outputs of a crossover change
 *  places with each other, and its input with the one of the other side. */
function turn(n, side) {
    if (n.kind === KIND.MIXER) n.flip = MIXER_OUT.indexOf(sides(n).out[0] === side ? ACROSS[side] : side);
    else if (isSplit(n)) n.flip ^= sides(n).out[0] === side ? 1 : 2;
    else n.flip ^= side === 'left' || side === 'right' ? 1 : 2;
}

/** Place of a block in pixels, and its sides. outs: where a crossover has its outputs, along their side. */
function rect(n) {
    const port = n.kind >= KIND.IN, tall = isSplit(n) && n.flip & 2, w = port ? PORT_WIDTH : WIDTH, h = port ? PORT_HEIGHT : tall ? TALL : HEIGHT;
    const outs = tall ? [14, 34, 54] : [34, 84, 134];
    return { x: n.x * UNIT + (WIDTH - w) / 2, y: n.y * UNIT + (HEIGHT - h) / 2, w, h, ...sides(n), ...(isSplit(n) && { outs: n.flip & 1 ? outs.reverse() : outs }) };
}
/** The same place, for a wire that comes from this output of the block. */
const outOf = (r, out) => r.outs ? { ...r, at: r.outs[out ?? 0] } : r;

const over = (a, b) => a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;

/** Blocks that were put onto others go down together to where there is room. */
function settle(g, ...moved) {
    const rest = g.nodes.filter(n => !moved.includes(n)).map(rect);
    while (moved.every(n => n.y < MAX) && moved.map(rect).some(a => rest.some(b => over(a, b)))) moved.forEach(n => n.y++);
}

/** After any edit: a block that covers one above it goes down. */
function spread(g) {
    const done = [];
    for (const n of [...g.nodes].sort((a, b) => a.y - b.y)) {
        while (n.y < MAX && done.some(r => over(r, rect(n)))) n.y++;
        done.push(rect(n));
    }
}

/** The blocks that are new in g, or get their signal from somewhere else than in `was`. */
const changed = (g, was) => g.nodes.filter(n => { const from = (v) => graphCore.inputsOf(v, n.id).map(w => `${w.pin} ${w.src} ${w.out ?? 0}`).join();
    return !was?.nodes.some(b => b.id === n.id && b.kind === n.kind) || from(g) !== from(was); }).map(n => n.id);

/** Moves blocks together, as far as the drawing goes. */
function shift(g, ids, dx, dy) {
    const own = g.nodes.filter(n => ids.includes(n.id));
    const by = (d, k) => Math.max(-Math.min(...own.map(n => n[k])), Math.min(MAX - Math.max(...own.map(n => n[k])), d));
    const [x, y] = [by(dx, 'x'), by(dy, 'y')];
    own.forEach(n => { n.x += x; n.y += y; });
    settle(g, ...own);
}

/** Where a side of a block has its pin. */
const pinAt = (r, side) => { const at = r.at !== undefined && r.out.includes(side) ? [r.at, r.at] : [r.w / 2, r.h / 2];
    return { x: side === 'left' ? r.x : side === 'right' ? r.x + r.w : r.x + at[0], y: side === 'top' ? r.y : side === 'bottom' ? r.y + r.h : r.y + at[1] }; };

/** A line of horizontal and vertical pieces with these corners, rounded. */
function rounded(p) {
    let d = `M${p[0].x},${p[0].y}`;
    for (let i = 1; i < p.length - 1; i++) {
        const [a, b, c] = [p[i - 1], p[i], p[i + 1]];
        const r = Math.min(10, Math.hypot(b.x - a.x, b.y - a.y) / 2, Math.hypot(c.x - b.x, c.y - b.y) / 2);
        const to = (q) => { const l = Math.hypot(q.x - b.x, q.y - b.y); return `${b.x + (q.x - b.x) * r / l},${b.y + (q.y - b.y) * r / l}`; };
        d += ` L${to(a)} Q${b.x},${b.y} ${to(c)}`;
    }
    return `${d} L${p.at(-1).x},${p.at(-1).y}`;
}

/** The corners of a line through these points. null: somewhere it goes back the way it came. */
function corners(points) {
    const way = [points[0]];
    for (const p of points) {
        const q = way.at(-1), o = way.at(-2);
        if (p.x === q.x && p.y === q.y) continue;
        if (!o || (o.x === q.x) !== (q.x === p.x)) way.push(p);
        else if ((q.x - o.x) * (p.x - q.x) + (q.y - o.y) * (p.y - q.y) < 0) return null;
        else way[way.length - 1] = p;
    }
    return way;
}

/** How many pieces of a line run through a block. */
const through = (r, way) => way.filter((q, i) => { const p = way[i - 1] ?? q;
    return Math.max(p.x, q.x) > r.x + 1 && Math.min(p.x, q.x) < r.x + r.w - 1 && Math.max(p.y, q.y) > r.y + 1 && Math.min(p.y, q.y) < r.y + r.h - 1; }).length;

/** Course of a wire between two blocks, a short one with few corners: { way: its corners, d: SVG path, from, to: sides }.
 *  others: blocks it does not run behind if there is a way round them. taken: sides of b that are not as good, another wire is there.
 *  apart: pixels between it and one that goes the same way. */
function route(a, b, { others = [], taken = [], apart = 0 } = {}) {
    const past = [];                                    // blocks that were in the way
    for (;;) {
        const best = shortest(a, b, others, past, taken, apart), hit = others.filter(r => !past.includes(r) && through(r, best.way));
        if (!hit.length || past.length > 12) return { way: best.way, d: rounded(best.way), from: best.from, to: best.to };
        past.push(...hit);
    }
}

function shortest(a, b, others, past, taken, apart) {
    // lines it can take: past both blocks and what is in the way, or between them
    const lines = (at, size) => [(Math.max(a[at], b[at]) + Math.min(a[at] + a[size], b[at] + b[size])) / 2,
                                 Math.min(a[at], b[at]) - STUB, Math.max(a[at] + a[size], b[at] + b[size]) + STUB,
                                 ...past.flatMap(r => [r[at] - STUB, r[at] + r[size] + STUB])].map((v, i) => i ? v + apart : v);
    const xs = lines('x', 'w'), ys = lines('y', 'h');
    const length = (way) => way.reduce((sum, q, i) => sum + (i ? Math.abs(q.x - way[i - 1].x) + Math.abs(q.y - way[i - 1].y) : 0), 0);
    let best = { cost: Infinity };
    a.out.forEach((from, i) => b.in.forEach((to, k) => {
        const s = pinAt(a, from), e = pinAt(b, to), u = OUTWARD[from], v = OUTWARD[to];
        const ahead = (e.x - s.x) * u.x + (e.y - s.y) * u.y, facing = u.x === -v.x && u.y === -v.y && ahead > 0;
        // The outputs of a crossover: the one that has the others behind it turns first, so that their wires do not lie on each other
        const aside = a.at === undefined ? 0 : u.x ? e.y - s.y : e.x - s.x, place = a.at === undefined ? 0 : Math.sign(a.at - (u.x ? a.h : a.w) / 2), step = aside < 0 ? place * 0.5 - 0.125 : -place * 0.5;
        const stub = facing ? Math.min(STUB, ahead / 2) : STUB, off = a.at === undefined ? stub : stub * (1 + step), on = a.at === undefined || !facing ? stub : ahead - off <= 1.5 * STUB ? ahead - off : STUB;
        const s1 = { x: s.x + u.x * off, y: s.y + u.y * off }, e1 = { x: e.x + v.x * on, y: e.y + v.y * on };
        const [p, q] = a.at === undefined || !u.x ? [e1, s1] : [s1, e1];            // of two as short: the one that turns at s1
        for (const middle of [...[p.x, q.x, ...xs].map(x => [{ x, y: s1.y }, { x, y: e1.y }]), ...[p.y, q.y, ...ys].map(y => [{ x: s1.x, y }, { x: e1.x, y }])]) {
            const way = corners([s, s1, ...middle, e1, e]);
            if (!way) continue;
            const near = length(way) + 100 * way.length + 30 * (i + k) + (taken.includes(to) ? 600 : 0);
            if (near >= best.cost) continue;
            const cost = near + 3000 * (through(a, way) + through(b, way)) + 1000 * others.reduce((sum, r) => sum + through(r, way), 0);
            if (cost < best.cost) best = { cost, way, from, to };
        }
    }));
    return best;
}

/** The course of every wire: a Map. at: a Map with the place of every block, see rect(). away: a Map with { x, y }, how many pixels a block
 *  is from its place in the graph. */
function routes(g, at, away) {
    const out = new Map(), all = [...at.entries()];
    for (const n of g.nodes) {
        const taken = [], outer = (w) => at.get(w.src)?.outs && w.out !== 1 ? 1 : 0;       // the middle output of a crossover has the shortest way to the best side
        for (const w of graphCore.inputsOf(g, n.id).sort((v, w) => outer(v) - outer(w))) {
            if (!at.has(w.src)) continue;
            const [s, d] = [w.src, w.dst].map(id => away?.get(id)), together = s && d && Math.abs(s.x - d.x) + Math.abs(s.y - d.y) < 0.01;
            const course = w.course && together ? carry(w.course, s.x, s.y) : w.course;
            const a = outOf(at.get(w.src), w.out), b = at.get(w.dst), aside = a.at === undefined ? 0 : [-5, 0, 5][w.out ?? 0];
            const r = course && laid(a, b, course) || route(a, b, { others: all.filter(([id]) => id !== w.src && id !== w.dst).map(([, r]) => r), taken, apart: [0, 0, -6, 6][w.pin] + aside });
            taken.push(r.to);
            out.set(w, r);
        }
    }
    return out;
}

/** How far a point is from a wire. All of its pieces are horizontal or vertical. */
function distance(way, x, y) {
    let min = Infinity;
    for (let i = 1; i < way.length; i++) {
        const [a, b] = [way[i - 1], way[i]];
        const nx = Math.max(Math.min(a.x, b.x), Math.min(Math.max(a.x, b.x), x)), ny = Math.max(Math.min(a.y, b.y), Math.min(Math.max(a.y, b.y), y));
        min = Math.min(min, Math.hypot(x - nx, y - ny));
    }
    return min;
}

// ─── Wires that are laid by hand ─────────────────────────────────────────────
//
// A course is { from, to, at }: the sides it begins and ends at, and the coordinates of the pieces between the first and the last one, x
// and y by turns. The first and the last piece have those of their pins, so the ends of a wire follow its blocks.

const GRID = 10, PIN = 4;                               // pieces lie on lines; every pin is on one of them: 4, 14, 24 ...
const MIN_STUB = 6;                                     // pixels a wire at least goes straight on from a block
const put = (v) => Math.round((v - PIN) / GRID) * GRID + PIN;
const flat = (side) => OUTWARD[side].x !== 0, sign = (side) => OUTWARD[side].x + OUTWARD[side].y;
/** The next line that is at least d pixels away from the pin p, outwards. */
const outward = (p, side, d) => sign(side) * Math.ceil((sign(side) * ((flat(side) ? p.x : p.y) - PIN) + d) / GRID) * GRID + PIN;
const linesOf = (way) => way.slice(1).map((q, i) => q.y === way[i].y ? q.y : q.x);

/** Two pieces on one line with a jump of nothing between them are one. */
function tidy(lines) {
    const c = [...lines];
    for (let k = 0; k + 2 < c.length;) if (c[k] === c[k + 2]) { c.splice(k + 1, 2); k = Math.max(0, k - 2); } else k++;
    return c;
}

/** As route(), for a course. null: it does not fit any more, a block has been turned or is where the wire would have to be. */
function laid(a, b, { from, to, at }) {
    if (!a.out.includes(from) || !b.in.includes(to) || at.length % 2 !== Number(flat(from) === flat(to))) return null;
    const s = pinAt(a, from), e = pinAt(b, to), u = sign(from), v = sign(to), out = outward(s, from, MIN_STUB), back = outward(e, to, MIN_STUB);
    let c = [flat(from) ? s.y : s.x, ...at, flat(to) ? e.y : e.x];
    for (let before = ''; c.join() !== before;) {       // away from both blocks before the first corner
        c = tidy(c);
        before = c.join();
        if (c.length < 3) break;
        c[1] = u * Math.max(u * c[1], u * out);
        c[c.length - 2] = v * Math.max(v * c.at(-2), v * back);
        if (u * (c[1] - out) < 0) return null;
    }
    if (c.length === 1 ? u !== -v || u * (flat(from) ? e.x - s.x : e.y - s.y) <= 0 : c.length === 2 && (u * (c[1] - out) < 0 || v * (c[0] - back) < 0)) return null;
    const way = [s, ...c.slice(1).map((q, i) => (i % 2 === 0) === flat(from) ? { x: q, y: c[i] } : { x: c[i], y: q }), e];
    return { way, d: rounded(way), from, to };
}

/** The course of a wire that goes along as its blocks do. */
const carry = ({ from, to, at }, dx, dy) => ({ from, to, at: at.map((v, i) => v + ((i % 2 === 0) === flat(from) ? dx : dy)) });

/** After an edit of `was`: wires whose blocks have both gone the same way go with them. */
function follow(g, was) {
    const by = (id) => { const [n, o] = [g, was].map(v => v.nodes.find(b => b.id === id)); return n && o ? [n.x - o.x, n.y - o.y] : [0, 0]; };
    for (const w of g.wires) {
        if (!w.course || !was.wires.some(v => v.course === w.course)) continue;
        const [x, y] = by(w.src);
        if ((x || y) && by(w.dst).join() === [x, y].join()) w.course = carry(w.course, x * UNIT, y * UNIT);
    }
}

/** Number of the piece of a wire that is closest to a point, and whether it lies flat. */
function pieceAt(way, x, y) {
    const far = way.slice(1).map((q, i) => distance([way[i], q], x, y)), piece = far.indexOf(Math.min(...far));
    return { piece, flat: way[piece].y === way[piece + 1].y };
}

/** The course of a wire, see route(), when one of its pieces is pulled to the line v. The first and the last piece stay at their pins, a new
 *  one comes beside them. undefined: it is straight. */
function pull({ way, from, to }, piece, v) {
    const c = linesOf(way), [s, e] = [way[0], way.at(-1)], [p, q] = [way[piece], way[piece + 1]], at = c.slice(1, -1).map(put);
    const stub = Math.abs(p.x - q.x) + Math.abs(p.y - q.y) >= 2 * STUB + GRID ? STUB : MIN_STUB, first = piece === 0, last = piece === c.length - 1;
    if (first || last) at.splice(first ? 0 : at.length, 0, ...(first ? [outward(s, from, stub)] : []), put(v), ...(last ? [outward(e, to, stub)] : []));
    else at[piece - 1] = put(v);
    const line = tidy([c[0], ...at, c.at(-1)]);
    return line.length > 1 ? { from, to, at: line.slice(1, -1) } : undefined;
}

/** A wire that is laid corner by corner goes on to p: it turns at each corner. way: so far, from the pin on. null: not possible. */
function onward(way, side, p) {
    const [a, b] = [way.at(-1), way.at(-2)], q = { x: put(p.x), y: put(p.y) };
    if (b) return corners([...way, a.y === b.y ? { x: a.x, y: q.y } : { x: q.x, y: a.y }, q]);
    const line = flat(side) ? q.x : q.y, near = outward(a, side, MIN_STUB), ahead = sign(side) * (line - near) >= 0, to = ahead ? line : outward(a, side, STUB);
    return corners([...way, ...(flat(side) ? [{ x: to, y: a.y }, { x: to, y: q.y }] : [{ x: a.x, y: to }, { x: q.x, y: to }]), q]);
}

/** The course of such a wire when it ends at the block b, see rect(); undefined: there is none. */
function finish(way, side, b) {
    let best = { cost: Infinity };
    const a = way.at(-1);
    for (const to of b.in) for (const d of [STUB, MIN_STUB]) {
        const e = pinAt(b, to), line = outward(e, to, d), e1 = flat(to) ? { x: line, y: e.y } : { x: e.x, y: line };
        for (const middle of [{ x: a.x, y: e1.y }, { x: e1.x, y: a.y }]) {
            const all = corners([...way, middle, e1, e]);
            if (!all) continue;
            const cost = linesOf(all).reduce((sum, _, i) => sum + Math.abs(all[i + 1].x - all[i].x) + Math.abs(all[i + 1].y - all[i].y) + 100, 0) + 3000 * through(b, all) + (all.includes(a) ? 0 : 1000);        // it turns at the last corner too
            if (cost < best.cost) best = { cost, course: { from: side, to, at: linesOf(all).slice(1, -1) } };
        }
    }
    return best.course;
}

// ─── Draft ───────────────────────────────────────────────────────────────────

/** The drawing on the page: the graph of the device (base), the edits that are not applied yet, and what came with a file:
 *  { settings: { block ID: { ... } }, notes }. Settings wait for Apply like the drawing, and go with their block. */
function createDraft(steps = 100) {
    let base = null, list = [], now = 0;                // list: { graph, file, key }
    const push = (graph, file, key) => { list = [...list.slice(0, now + 1), { graph, file, key }].slice(-steps); now = list.length - 1; };
    const only = (file, g) => file && { ...file, settings: Object.fromEntries(Object.entries(file.settings).filter(([id]) => g.nodes.some(n => n.id === Number(id)))) };
    /** Every step gets the inputs of mixers as they are in `g`. false: that is another graph. */
    const take = (g) => !!base && graphCore.takeInputs(clone(base), base, g) && list.every(l => l.graph === base || graphCore.takeInputs(l.graph, base, g));
    const draft = {
        get graph()   { return list[now]?.graph ?? null; },
        get file()    { return list[now]?.file ?? null; },
        get base()    { return base; },
        get changed() { return !!base && (!same(base, draft.graph) || Object.keys(draft.file?.settings ?? {}).length > 0); },
        get canUndo() { return now > 0; },
        get canRedo() { return now < list.length - 1; },
        undo() { if (draft.canUndo) now--; },
        redo() { if (draft.canRedo) now++; },
        /** fn changes the graph it is given. It throws: nothing has happened. Returns what fn returns.
         *  key: edits with the same one in a row are one step. */
        edit(fn, key) {
            const g = clone(draft.graph), r = fn(g), file = draft.file;
            if (same(g, draft.graph)) return r;
            if (key !== undefined && list[now].key === key && now) list.length = now--;
            if (!same(g, draft.graph)) push(g, only(file, g), key);
            return r;
        },
        /** An input of a mixer is set. true: the device has it as it is drawn. Then the change is one of the device, and there is nothing to apply or
         *  to undo; it is up to the caller to send it. false: nothing has happened, it takes an edit. */
        input(mixer, pin, change) {
            const at = (g) => g.nodes.some(n => n.id === mixer && n.kind === KIND.MIXER) && g.wires.find(w => w.dst === mixer && w.pin === pin);
            const own = base && at(base), drawn = at(draft.graph), is = (w) => [w.src, w.out ?? 0, w.invert, w.gain, w.off ?? 0, w.early ?? 0].join();
            if (!own || !drawn || is(own) !== is(drawn)) return false;
            const now = clone(base);
            Object.assign(at(now), change);
            take(now);
            Object.assign(own, change);
            return true;
        },
        /** Another drawing, from a file. */
        open(g, file) { push(g, file); },
        /** The device has the drawing and the settings. */
        applied() { list[now] = { graph: draft.graph, file: null }; },
        /** The device reported its graph. true: edits were given up, it is neither the drawing nor what that started from.
         *  keep: they are not, the drawing is on its way to the device. */
        load(g, keep = false) {
            const was = base;
            if (same(g, was)) return false;
            if (take(g)) {                              // the CLI has set a mixer
                list.forEach(l => { if (l.graph === was) l.graph = g; });
                base = g;
                return false;
            }
            const other = !same(g, draft.graph), lost = !keep && draft.changed && other;
            base = g;
            if (other && !keep) { list = [{ graph: g, file: null }]; now = 0; }
            return lost;
        },
        clear() { base = null; list = []; now = 0; }
    };
    return draft;
}

return { UNIT, WIDTH, HEIGHT, BANDS, titleOf, labelOf, sourceLabel, paths, arrange, factory, warnings, overload, sides, turn, rect, outOf, settle, spread, changed, shift, pinAt, rounded, route, routes, distance,
         laid, follow, pieceAt, pull, onward, finish, createDraft };
})();

/**
 * @file schem-core.js
 * @brief What the Schematic tab decides without the page: titles, ways through the graph, automatic drawing, warnings, inputs
 *        and outputs, the course of a wire, and the draft with undo and redo. No DOM; the graph itself and its edits are in
 *        graph-core.js.
 *
 * Coordinates of a block (x, y in the graph) are steps of UNIT pixels, at 100 % zoom.
 */

import { MODULE } from './protocol.js';
import { graphCore } from './graph-core.js';

export const schemCore = (() => {
const { KIND, TYPE, nameOf, clone, same } = graphCore;
const UNIT = 20, WIDTH = 168, HEIGHT = 48;              // a block in the drawing
const PORT_WIDTH = 96, PORT_HEIGHT = 32;                // IN, OUT, OUT SUB, Mono: in the middle of the same place
const MAX = 255;                                        // last step of the drawing
const STUB = 16;                                        // pixels a wire goes straight on from a block, and its distance from one it passes
const OUTWARD = { left: { x: -1, y: 0 }, right: { x: 1, y: 0 }, top: { x: 0, y: -1 }, bottom: { x: 0, y: 1 } };
const COLUMN = 10, ROW = 4, HEAD = 4, LOOSE_ROWS = 12;  // automatic drawing, as graphFromChains() of the firmware does it

const TITLES = {                                        // by the names of the CLI
    in: 'IN', out: 'OUT L/R', out_sub: 'OUT SUB', mono: 'Mono', mix: 'Mixer',
    menu_gain: 'MM Gain', pre_eq: 'Pre EQ', pre_gain: 'Pre Gain', post_gain: 'Post Gain', sub: 'Sub Gain',
    gain: 'Gain', eq: 'EQ', comp: 'Compander', exciter: 'Exciter', dynbass: 'Dynamic Bass',
    dyneq: 'Dynamic EQ', isf: 'ISF', lreq: 'Left/Right EQ', drc: 'DRC', bassenh: 'Bass Enhancer'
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

// ─── Ways through the graph ──────────────────────────────────────────────────

/** main, sub: IDs from the input to each output, as far as they are connected. whole: both begin at IN.
 *  lane[id]: the output a block works for, main comes first; undefined: none. */
function paths(g) {
    const byId = new Map(g.nodes.map(n => [n.id, n]));
    const way = (kind) => {
        const ids = [], seen = new Set();
        for (let n = g.nodes.find(b => b.kind === kind); n && !seen.has(n.id); n = byId.get(g.wires.find(w => w.dst === n.id)?.src)) {
            seen.add(n.id);
            ids.unshift(n.id);
        }
        return ids;
    };
    const main = way(KIND.OUT), sub = way(KIND.OUT_SUB), lane = {};
    sub.forEach(id => { lane[id] = 'sub'; });
    main.forEach(id => { lane[id] = 'main'; });
    const fromIn = (ids) => byId.get(ids[0])?.kind === KIND.IN;
    return { main, sub, lane, whole: fromIn(main) && (!sub.length || fromIn(sub)) };
}

// ─── Drawing by itself ───────────────────────────────────────────────────────

/** IN and the first blocks in a row, the main path down from there, the sub next to it from where it leaves; what is not
 *  connected goes below the row. */
function arrange(g) {
    const p = paths(g);
    if (!p.whole) throw new Error('Connect both outputs first');
    const place = (id, col, row) => Object.assign(g.nodes.find(n => n.id === id), { x: col * COLUMN, y: row * ROW, flip: 0 });
    const shared = p.sub.filter(id => p.lane[id] === 'main').length;
    const head = shared ? Math.min(HEAD, shared) : HEAD;
    const rowOf = (i) => Math.max(0, i - head + 1);
    p.main.forEach((id, i) => place(id, Math.min(i, head - 1), rowOf(i)));
    p.sub.slice(shared).forEach((id, i) => place(id, head, rowOf(shared - 1) + 1 + i));
    g.nodes.filter(n => !p.lane[n.id]).forEach((n, i) => {
        const col = Math.floor(i / LOOSE_ROWS);
        place(n.id, col < head - 1 ? col : col + 2, 2 + i % LOOSE_ROWS);
    });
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

/** Things that are allowed and probably not wanted. hasLowPass(id): is the block an EQ with a low-pass that is on? */
function warnings(g, hasLowPass) {
    const { main, sub, whole } = paths(g), out = [];
    if (!whole) return out;                             // half a drawing: too early
    const kind = (id) => g.nodes.find(n => n.id === id).kind;
    const late = (ids) => {                             // effects between the last DRC and the gain in front of the output
        const drc = ids.findLastIndex(id => kind(id) === TYPE.DRC);
        return drc >= 0 && drc < ids.length - 3;
    };
    if (late(main)) out.push('DRC is not the last effect of the main path. Effects after it can raise the level again, its protection does not cover them.');
    if (late(sub)) out.push('DRC is not the last effect of the sub path. Effects after it can raise the level again, its protection does not cover them.');
    if (sub.length && !sub.some(hasLowPass)) out.push('No EQ with a low-pass on the way to the sub: it gets the full range.');
    if (main.some(id => kind(id) === KIND.MONO)) out.push('The main output is mono: its signal comes from a Mono block.');
    return out;
}

// ─── Geometry ────────────────────────────────────────────────────────────────

/** Which sides of a block are inputs and which are outputs, the preferred one first. IN and OUT have only one kind, the other
 *  blocks an output across from every input. n.flip swaps them: 1 left and right, 2 top and bottom. */
function sides(n) {
    if (n.kind === KIND.IN) return { in: [], out: ['right', 'bottom', 'left', 'top'] };
    if (n.kind === KIND.OUT || n.kind === KIND.OUT_SUB) return { in: ['top', 'left', 'bottom', 'right'], out: [] };
    const x = n.flip & 1, y = n.flip & 2;
    return { in: [y ? 'bottom' : 'top', x ? 'right' : 'left'], out: [x ? 'left' : 'right', y ? 'top' : 'bottom'] };
}
/** Input and output change places, on this side and the one across. */
const turn = (n, side) => { n.flip ^= side === 'left' || side === 'right' ? 1 : 2; };

/** Place of a block in pixels, and its sides. */
function rect(n) {
    const port = n.kind >= KIND.IN, w = port ? PORT_WIDTH : WIDTH, h = port ? PORT_HEIGHT : HEIGHT;
    return { x: n.x * UNIT + (WIDTH - w) / 2, y: n.y * UNIT + (HEIGHT - h) / 2, w, h, ...sides(n) };
}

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

/** Moves blocks together, as far as the drawing goes. */
function shift(g, ids, dx, dy) {
    const own = g.nodes.filter(n => ids.includes(n.id));
    const by = (d, k) => Math.max(-Math.min(...own.map(n => n[k])), Math.min(MAX - Math.max(...own.map(n => n[k])), d));
    const [x, y] = [by(dx, 'x'), by(dy, 'y')];
    own.forEach(n => { n.x += x; n.y += y; });
    settle(g, ...own);
}

/** Where a side of a block has its pin. */
const pinAt = (r, side) => ({ x: side === 'left' ? r.x : side === 'right' ? r.x + r.w : r.x + r.w / 2,
                              y: side === 'top' ? r.y : side === 'bottom' ? r.y + r.h : r.y + r.h / 2 });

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

/** Course of a wire between two blocks, a short one with few corners: { way: its corners, d: SVG path, from, to: sides }. */
function route(a, b) {
    // lines it can take: past both blocks, or between them
    const lines = (at, size) => [(Math.max(a[at], b[at]) + Math.min(a[at] + a[size], b[at] + b[size])) / 2,
                                 Math.min(a[at], b[at]) - STUB, Math.max(a[at] + a[size], b[at] + b[size]) + STUB];
    const xs = lines('x', 'w'), ys = lines('y', 'h');
    const through = (r, way) => way.filter((q, i) => { const p = way[i - 1] ?? q;
        return Math.max(p.x, q.x) > r.x + 1 && Math.min(p.x, q.x) < r.x + r.w - 1 && Math.max(p.y, q.y) > r.y + 1 && Math.min(p.y, q.y) < r.y + r.h - 1; }).length;
    const length = (way) => way.reduce((sum, q, i) => sum + (i ? Math.abs(q.x - way[i - 1].x) + Math.abs(q.y - way[i - 1].y) : 0), 0);
    let best = { cost: Infinity };
    a.out.forEach((from, i) => b.in.forEach((to, k) => {
        const s = pinAt(a, from), e = pinAt(b, to), u = OUTWARD[from], v = OUTWARD[to];
        const ahead = (e.x - s.x) * u.x + (e.y - s.y) * u.y, facing = u.x === -v.x && u.y === -v.y && ahead > 0;
        const stub = facing ? Math.min(STUB, ahead / 2) : STUB;
        const s1 = { x: s.x + u.x * stub, y: s.y + u.y * stub }, e1 = { x: e.x + v.x * stub, y: e.y + v.y * stub };
        for (const middle of [...[e1.x, s1.x, ...xs].map(x => [{ x, y: s1.y }, { x, y: e1.y }]), ...[e1.y, s1.y, ...ys].map(y => [{ x: s1.x, y }, { x: e1.x, y }])]) {
            const way = corners([s, s1, ...middle, e1, e]);
            if (!way) continue;
            const cost = length(way) + 100 * way.length + 30 * (i + k) + 1000 * (through(a, way) + through(b, way));
            if (cost < best.cost) best = { cost, way, from, to };
        }
    }));
    return { way: best.way, d: rounded(best.way), from: best.from, to: best.to };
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

// ─── Draft ───────────────────────────────────────────────────────────────────

/** The drawing on the page: the graph of the device (base), the edits that are not applied yet, and what came with a file:
 *  { settings: { block ID: { ... } }, notes }. Settings wait for Apply like the drawing, and go with their block. */
function createDraft(steps = 100) {
    let base = null, list = [], now = 0;                // list: { graph, file, key }
    const push = (graph, file, key) => { list = [...list.slice(0, now + 1), { graph, file, key }].slice(-steps); now = list.length - 1; };
    const only = (file, g) => file && { ...file, settings: Object.fromEntries(Object.entries(file.settings).filter(([id]) => g.nodes.some(n => n.id === Number(id)))) };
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
        /** Another drawing, from a file. */
        open(g, file) { push(g, file); },
        /** The device has the drawing and the settings. */
        applied() { list[now] = { graph: draft.graph, file: null }; },
        /** The device reported its graph. true: edits were given up, it is neither the drawing nor what that started from.
         *  keep: they are not, the drawing is on its way to the device. */
        load(g, keep = false) {
            const was = base;
            if (same(g, was)) return false;
            const other = !same(g, draft.graph), lost = !keep && draft.changed && other;
            base = g;
            if (other && !keep) { list = [{ graph: g, file: null }]; now = 0; }
            return lost;
        },
        clear() { base = null; list = []; now = 0; }
    };
    return draft;
}

return { UNIT, WIDTH, HEIGHT, titleOf, labelOf, paths, arrange, factory, warnings, sides, turn, rect, settle, spread, shift, pinAt, route, distance, createDraft };
})();

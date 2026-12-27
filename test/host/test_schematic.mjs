// What the Schematic tab decides without a page (schem-core.js, block-model.js), against the commands of the firmware (cli_device.cpp).
//   node test_schematic.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { CMD, MODULE } from '../../dsp-control-app/js/protocol.js';
import { graphCore } from '../../dsp-control-app/js/graph-core.js';
import { blockModel } from '../../dsp-control-app/js/block-model.js';
import { schemCore } from '../../dsp-control-app/js/schem-core.js';
import { compGraph } from '../../dsp-control-app/js/comp-graph.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  schematic: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + (typeof more === 'string' ? more : JSON.stringify(more))); } };
const throws = (fn) => { try { fn(); } catch (e) { return e.message; } return ''; };
const at = (g, name) => { const n = g.nodes.find(b => graphCore.nameOf(g, b.id) === name); return n && [n.x, n.y]; };
const names = (g, ids) => ids.map(id => graphCore.nameOf(g, id)).join(' ');
const edited = (g, fn) => { const c = graphCore.clone(g); fn(c); return c; };
const shuffled = (g) => edited(g, c => c.nodes.forEach((n, i) => { n.x = (i * 37) % 200; n.y = (i * 53) % 200; }));
const free = (g) => new Set(g.nodes.map(n => `${n.x},${n.y}`)).size === g.nodes.length;

// ── The device: every frame it sends goes through createDevice() ──
const dev = spawn(process.argv[2]);
const device = blockModel.createDevice();
const events = [];
let last = Date.now();
createInterface({ input: dev.stdout }).on('line', (l) => {
    const b = Buffer.from(l.trim(), 'hex');
    const ev = device.onFrame({ cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) });
    if (ev) events.push(ev);
    last = Date.now();
});
const send = (cmd, module, data = []) => dev.stdin.write(Buffer.from([cmd, module, ...data]).toString('hex') + '\n');
const settle = async (n = 1) => { const t = Date.now(); while ((events.length < n || Date.now() - last < 60) && Date.now() - t < 3000) await new Promise(r => setTimeout(r, 10)); return events.splice(0); };
const sendGraph = (g) => graphCore.buildFrames(g).forEach(f => send(f[2], f[3], f.slice(6, -1)));

send(CMD.GET_ALL_STATE, MODULE.SYSTEM);
let ev = await settle();
check(ev.includes('state') && ev.filter(e => e === 'state').length === 1, 'a state dump is reported once, at its end', ev);
const m = () => device.model;
check(m().graph && Object.keys(m().blocks).length === 19 && m().eq[`${MODULE.EQ_DSP_1}:m`].bands.length === 10, 'with everything in it', m().blocks);

const factory = schemCore.factory(true);
check(graphCore.same(factory, m().graph), 'factory() draws the factory graph of the firmware', [factory.nodes, m().graph?.nodes]);
const small = schemCore.factory(false);
check(small.nodes.length === 16 && small.wires.length === 15 && !small.nodes.some(n => n.id >= MODULE.SUB_GAIN && n.id < 0x80), 'factory() without a sub output', small.nodes);

// ── Paths ──
let p = schemCore.paths(factory);
check(names(factory, p.main).startsWith('in menu_gain pre_eq pre_gain comp') && names(factory, p.main).endsWith('drc post_gain out') &&
      names(factory, p.sub).startsWith('in menu_gain pre_eq pre_gain mono sub.dynbass') && p.whole, 'both ways through the graph', p);
check(p.lane[MODULE.DRC] === 'main' && p.lane[MODULE.PRE_GAIN] === 'main' && p.lane[MODULE.SUB_EQ] === 'sub', 'the lane of a block', p.lane);
const open = edited(factory, g => graphCore.cut(g, 'eq1', 'eq2'));
p = schemCore.paths(open);
check(!p.whole && p.lane[MODULE.DRC] === 'main' && p.lane[MODULE.COMPANDER] === undefined, 'a cut wire: what comes before it feeds nothing', p);
const loop = edited(factory, g => graphCore.connect(g, 'eq1', 'comp'));
check(!schemCore.paths(loop).whole, 'a loop ends');

// ── Arrange ──
check(graphCore.same(edited(shuffled(factory), schemCore.arrange), factory), 'arrange: the factory graph gets its factory drawing');
const late = edited(shuffled(factory), g => { graphCore.connect(g, 'eq2', 'mono'); schemCore.arrange(g); });
check(free(late) && at(late, 'eq2')[0] === at(late, 'comp')[0] && at(late, 'mono').join() === [at(late, 'eq2')[0] + 10, at(late, 'eq2')[1] + 4].join(),
      'arrange: a sub that starts further down starts next to its source', [at(late, 'eq2'), at(late, 'mono')]);
const early = edited(shuffled(factory), g => { graphCore.connect(g, 'pre_eq', 'mono'); schemCore.arrange(g); });
check(free(early) && at(early, 'pre_gain').join() === '20,4' && at(early, 'mono').join() === '30,4', 'arrange: sub from Pre EQ, as presets of v20 have it', [at(early, 'pre_gain'), at(early, 'mono')]);
const loose = edited(factory, g => { for (let i = 0; i < 13; i++) graphCore.add(g, 'eq'); schemCore.arrange(g); });
check(free(loose) && loose.nodes.every(n => n.x < 256 && n.y < 256) && at(loose, 'pre_gain').join() === '30,0', 'arrange: loose blocks have a place of their own', loose.nodes);
const long = edited(factory, g => { for (let i = 0; i < 19; i++) graphCore.add(g, 'eq', 'drc'); schemCore.arrange(g); });
check(free(long) && long.nodes.every(n => n.x < 256 && n.y < 256), 'arrange: 40 effects fit', long.nodes);
check(/connect/i.test(throws(() => edited(open, schemCore.arrange))), 'arrange: needs both outputs connected');

// ── A block that is dropped onto another one ──
const dropped = (x, y) => edited(factory, g => { graphCore.add(g, 'eq'); const n = g.nodes.at(-1); Object.assign(n, { x, y }); schemCore.settle(g, n); });
const apart = (g) => { const n = schemCore.rect(g.nodes.at(-1)); return g.nodes.slice(0, -1).map(schemCore.rect).every(r => n.x >= r.x + r.w || r.x >= n.x + n.w || n.y >= r.y + r.h || r.y >= n.y + n.h); };
check(at(dropped(12, 12), 'eq3').join() === '12,12', 'a block stays where there is room', at(dropped(12, 12), 'eq3'));
check([[30, 8], [31, 9], [27, 6], [40, 4], [0, 0]].every(([x, y]) => apart(dropped(x, y)) && at(dropped(x, y), 'eq3')[0] === x), 'dropped onto another block: goes to the next free place below', [[30, 8], [31, 9], [27, 6], [40, 4]].map(q => at(dropped(...q), 'eq3')));

// ── Several blocks that are moved together ──
const shifted = (names, dx, dy) => edited(factory, g => schemCore.shift(g, names.map(n => g.nodes.find(b => graphCore.nameOf(g, b.id) === n).id), dx, dy));
const by = (g, name) => at(g, name).map((v, i) => v - at(factory, name)[i]).join();
let s = shifted(['eq1', 'eq2', 'lreq'], -20, 1);
check(['eq1', 'eq2', 'lreq'].every(n => by(s, n) === '-20,1') && ['dyneq', 'drc', 'sub.eq'].every(n => by(s, n) === '0,0'), 'blocks are moved together, the others stay', ['eq1', 'eq2', 'lreq', 'drc'].map(n => by(s, n)));
s = shifted(['eq1', 'eq2'], 10, 0);
check(by(s, 'eq1') === by(s, 'eq2') && by(s, 'eq1').startsWith('10,') && ['eq1', 'eq2'].every(n => s.nodes.every(b => graphCore.nameOf(s, b.id) === n || (r => { const q = schemCore.rect(b); return r.x >= q.x + q.w || q.x >= r.x + r.w || r.y >= q.y + q.h || q.y >= r.y + r.h; })(schemCore.rect(s.nodes.find(b => graphCore.nameOf(s, b.id) === n))))),
      'moved onto other blocks: all of them go down until there is room', [by(s, 'eq1'), by(s, 'eq2')]);
s = shifted(['in', 'comp', 'exciter'], -7, -9);
check(by(s, 'in') === '0,0' && by(s, 'comp') === '0,0', 'they stop at the edge of the drawing together', [by(s, 'in'), by(s, 'comp')]);
s = shifted(['post_gain', 'out'], 400, 400);
check(by(s, 'post_gain') === by(s, 'out') && s.nodes.every(n => n.x < 256 && n.y < 256) && at(s, 'out')[1] === 255, 'and at the other end', [at(s, 'post_gain'), at(s, 'out')]);

// ── Edits in a drawing whose blocks are not in line ──
{
    const covered = (g) => g.nodes.some((a, i) => g.nodes.some((b, k) => { const [p, q] = [a, b].map(schemCore.rect); return k > i && p.x < q.x + q.w && q.x < p.x + p.w && p.y < q.y + q.h && q.y < p.y + p.h; }));
    let seed = 1, n = 0;
    const rand = (k) => (seed = seed * 48271 % 2147483647) % k, wrong = [];
    for (let i = 0; i < 400; i++) {
        const g = edited(factory, g => { g.nodes.forEach(b => { b.x += rand(4); }); schemCore.spread(g); });
        if (covered(g)) wrong.push('start');
        const names = g.nodes.filter(b => b.id < 0x20 && !graphCore.isFixed(b)).map(b => graphCore.nameOf(g, b.id)), pick = () => names[rand(names.length)];
        for (let k = 0; k < 6; k++) {
            const [a, b] = [pick(), pick()], what = rand(3);
            const next = edited(g, g => { [() => graphCore.add(g, 'eq', a), () => graphCore.move(g, a, a === b ? 'drc' === a ? 'comp' : 'drc' : b), () => graphCore.remove(g, a)][what](); schemCore.spread(g); });
            n++;
            if (covered(next)) wrong.push([what, a, b].join());
        }
    }
    check(n === 2400 && !wrong.length, `put in, moved or taken out: no block covers another one (${n} cases)`, [wrong.length, ...wrong.slice(0, 5)]);
    const still = edited(factory, schemCore.spread);
    check(graphCore.same(still, factory) && graphCore.same(edited(loose, schemCore.spread), loose), 'blocks that cover no other one stay');
    const three = edited(factory, g => { [['comp', 1], ['exciter', 4], ['dynbass', 7]].forEach(([name, y]) => { Object.assign(g.nodes.find(b => graphCore.nameOf(g, b.id) === name), { x: 60, y }); }); graphCore.remove(g, 'exciter'); });
    check(at(three, 'dynbass').join() === '60,4', 'taken out of a tight column: the next one goes to its place and no further', at(three, 'dynbass'));
}
const inTurned = edited(factory, g => { g.nodes.find(b => graphCore.nameOf(g, b.id) === 'eq1').flip = 1; graphCore.add(g, 'eq', 'eq1'); graphCore.move(g, 'comp', 'eq3'); });
check(inTurned.nodes.find(b => graphCore.nameOf(inTurned, b.id) === 'eq3').flip === 1 && !inTurned.nodes.find(b => b.id === MODULE.COMPANDER).flip, 'a new block is turned like the one behind it, one that is moved stays as it is');

// ── Warnings ──
const lowPass = (id) => id === MODULE.SUB_EQ;
const warn = (g, lp = lowPass) => schemCore.warnings(g, lp).join(' | ');
check(warn(factory) === '', 'no warning for the factory graph', warn(factory));
check(/DRC/.test(warn(edited(factory, g => graphCore.move(g, 'drc', 'comp')))), 'warning: DRC is not the last effect');
check(/sub/i.test(warn(edited(factory, g => graphCore.move(g, 'sub.drc', 'sub.dynbass')))), 'warning: the same for the sub');
check(warn(edited(factory, g => graphCore.remove(g, 'drc'))) === '', 'no DRC at all is no mistake');
check(/low-pass/.test(warn(factory, () => false)), 'warning: full range to the sub');
check(!/low-pass/.test(warn(small, () => false)), 'not without a sub output');
check(/mono/i.test(warn(edited(factory, g => graphCore.connect(g, 'sub.eq', 'post_gain')))), 'warning: the main output comes from a Mono');

// ── Titles ──
const all = edited(factory, g => ['gain', 'eq', 'drc', 'lreq', 'isf'].forEach(t => graphCore.add(g, t)));
const titles = all.nodes.map(n => schemCore.titleOf(all, n.id));
check(new Set(titles).size === titles.length && ['MM Gain', 'EQ 1', 'EQ 3', 'DRC', 'DRC 2', 'Sub EQ', 'Gain 1', 'Left/Right EQ 2', 'OUT SUB', 'Mono'].every(t => titles.includes(t)), 'titles', titles);

// ── Which sides are inputs and outputs ──
const sides = (n) => { const r = schemCore.rect({ x: 0, y: 0, kind: 2, ...n }); return `${[...r.in].sort()} > ${[...r.out].sort()}`; };
check(sides({}) === 'left,top > bottom,right', 'a block: in at the left and top, out at the right and bottom', sides({}));
const turned = (...at) => { const n = { x: 0, y: 0, kind: 2 }; at.forEach(q => schemCore.turn(n, q)); return n; };
check(sides(turned('left')) === 'right,top > bottom,left' && sides(turned('right')) === sides(turned('left')), 'a pin that is switched takes the one across with it', sides(turned('left')));
check(sides(turned('top')) === 'bottom,left > right,top' && sides(turned('bottom', 'left')) === 'bottom,right > left,top', 'top and bottom are another pair', [sides(turned('top')), sides(turned('bottom', 'left'))]);
check(sides(turned('left', 'right')) === sides({}), 'twice: as before');
check(sides({ kind: graphCore.KIND.IN }) === ' > bottom,left,right,top' && sides({ kind: graphCore.KIND.OUT }) === 'bottom,left,right,top > ', 'IN and OUT: the same on every side');

// ── Wires in the drawing ──
const box = (x, y, flip) => schemCore.rect({ kind: 2, x, y, flip });
const ends = (a, b) => { const r = schemCore.route(box(...a), box(...b)), n = r.d.match(/-?[\d.]+/g).map(Number); return `${r.from}-${r.to} ${n[0]},${n[1]} ${n.at(-2)},${n.at(-1)}`; };
check(ends([0, 0], [10, 0]) === 'right-left 168,24 200,24', 'wire: next to each other', ends([0, 0], [10, 0]));
check(ends([0, 0], [0, 4]) === 'bottom-top 84,48 84,80', 'wire: below each other', ends([0, 0], [0, 4]));
check(ends([0, 0], [10, 4]) === 'right-top 168,24 284,80', 'wire: round the corner', ends([0, 0], [10, 4]));
check(ends([10, 0], [0, 8]) === 'bottom-top 284,48 84,160', 'wire: down to the left', ends([10, 0], [0, 8]));
check(ends([0, 20], [10, 0]).startsWith('right-left 168,424 200,24'), 'wire: up to the right', ends([0, 20], [10, 0]));
check(ends([10, 0, 1], [0, 0, 1]) === 'left-right 200,24 168,24', 'wire: a row that runs to the left', ends([10, 0, 1], [0, 0, 1]));
check(ends([0, 4, 2], [0, 0, 2]) === 'top-bottom 84,80 84,48', 'wire: a column that runs up', ends([0, 4, 2], [0, 0, 2]));
check(ends([10, 0], [10, 4, 1]) === 'bottom-top 284,48 284,80', 'wire: at the end of a row, down into one that runs back', ends([10, 0], [10, 4, 1]));

// Any two blocks that have some room between them, turned in any way
{
    const wrong = [], port = (kind) => ({ kind }), a0 = { x: 30, y: 20 };
    const out = { left: [-1, 0], right: [1, 0], top: [0, -1], bottom: [0, 1] }, dir = (p, q) => [Math.sign(q.x - p.x), Math.sign(q.y - p.y)].join();
    const inside = (p, q, r) => Math.max(p.x, q.x) > r.x + 1 && Math.min(p.x, q.x) < r.x + r.w - 1 && Math.max(p.y, q.y) > r.y + 1 && Math.min(p.y, q.y) < r.y + r.h - 1;
    let n = 0;
    for (const ka of [0, 1, 2, 3, 'in']) for (const kb of [0, 1, 2, 3, 'out']) for (let dx = -16; dx <= 16; dx++) for (let dy = -7; dy <= 7; dy++) {
        const a = schemCore.rect({ kind: 2, flip: ka, ...(ka === 'in' ? port(graphCore.KIND.IN) : {}), ...a0 });
        const b = schemCore.rect({ kind: 2, flip: kb, ...(kb === 'out' ? port(graphCore.KIND.OUT) : {}), x: a0.x + dx, y: a0.y + dy });
        if (Math.abs(dx) < 9 && Math.abs(dy) < 3) continue;         // one on top of the other
        n++;
        const { way, from, to } = schemCore.route(a, b), s = schemCore.pinAt(a, from), e = schemCore.pinAt(b, to);
        const steps = way.slice(1).map((q, i) => dir(way[i], q));
        const ok = a.out.includes(from) && b.in.includes(to) && way[0].x === s.x && way[0].y === s.y && way.at(-1).x === e.x && way.at(-1).y === e.y &&
                   steps.every((d, i) => /^(0,-?1|-?1,0)$/.test(d) && (!i || d.split(',').some((v, k) => v !== '0' && steps[i - 1].split(',')[k] === '0'))) &&
                   steps[0] === out[from].join() && steps.at(-1) === out[to].map(v => -v || 0).join() &&
                   !way.slice(1).some((q, i) => inside(way[i], q, a) || inside(way[i], q, b));
        if (!ok) wrong.push(`${ka} ${kb} ${dx},${dy}: ${from}-${to} ${way.map(q => `${q.x},${q.y}`).join(' ')}`);
    }
    check(n > 10000 && !wrong.length, `wire: starts at an output, ends at an input, never turns back or runs through its blocks (${n} cases)`, [wrong.length, ...wrong.slice(0, 5)]);
}

const bend = schemCore.route(box(0, 0), box(10, 4)).way;
check([[200, 24], [200, 34], [294, 60], [108, 24]].map(q => schemCore.distance(bend, ...q)).join() === '0,10,10,60', 'wire: distance of a point', bend);

// ── Draft ──
const d = schemCore.createDraft();
check(d.graph === null && !d.changed && !d.canUndo, 'draft: nothing before the device has reported');
check(d.load(m().graph) === false && !d.changed, 'draft: starts as the graph of the device');
d.edit(g => graphCore.add(g, 'eq', 'drc', d.base));
check(d.changed && d.canUndo && at(d.graph, 'eq3') && !at(d.base, 'eq3'), 'draft: an edit does not touch the graph of the device');
d.edit(() => {});
d.undo(); check(!d.changed && !d.canUndo && d.canRedo, 'draft: undo; an edit that changes nothing is no step');
d.redo(); check(d.changed && !d.canRedo, 'draft: redo');
check(/fixed/.test(throws(() => d.edit(g => graphCore.remove(g, 'post_gain')))) && at(d.graph, 'post_gain') && at(d.graph, 'eq3'), 'draft: a refused edit leaves it alone');
check(d.load(m().graph) === false && d.changed, 'draft: survives another report of the same graph');

sendGraph(d.graph); ev = await settle();
check(ev.join() === 'graph,blocks' && graphCore.same(m().graph, d.graph), 'the device takes the draft: new graph, then its blocks', ev);
check(d.load(m().graph) === false && !d.changed && d.canUndo, 'draft: applied, and undo still goes back');
check(m().eq['32:m']?.bands.length === 10 && m().blocks[0x20]?.on === 0, 'the settings of the new block came with it', m().blocks[0x20]);
d.undo(); check(d.changed && !at(d.graph, 'eq3'), 'draft: undo after apply is an edit again');
send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
check(d.load(m().graph) === false && !d.changed, 'draft: the device went the same way');
d.edit(g => graphCore.remove(g, 'comp'));
const other = edited(factory, g => graphCore.remove(g, 'isf1')); sendGraph(other); await settle();
check(d.load(m().graph) === true && !d.changed && !d.canUndo && at(d.graph, 'comp'), 'draft: given up for another graph, and says so');
d.edit(g => graphCore.remove(g, 'comp'));
check(d.load(factory, true) === false && d.changed && d.canUndo && !at(d.graph, 'comp') && graphCore.same(d.base, factory), 'draft: kept while it is on its way to the device, whatever that reports');

// ── A drawing from a file: the settings of its blocks wait with it ──
{
    const d = schemCore.createDraft(), graph = edited(factory, g => { graphCore.add(g, 'eq', 'drc'); });
    const file = { settings: { [MODULE.COMPANDER]: { attack: 1 }, 32: { pregain: 2 } }, notes: ['a'] }, ids = () => Object.keys(d.file?.settings ?? {}).join();
    d.load(factory);
    check(d.file === null, 'file: none');
    d.open(factory, file);
    check(d.changed && d.canUndo && ids() === '2,32' && d.file.notes[0] === 'a', 'file: settings alone are something to apply', [d.changed, ids()]);
    d.undo(); check(!d.changed && d.file === null, 'file: undo');
    d.open(graph, file); d.edit(g => graphCore.move(g, 'eq1', 'comp'));
    check(ids() === '2,32' && d.changed, 'file: an edit keeps the settings');
    d.edit(g => graphCore.remove(g, 'comp')); check(ids() === '32' && d.file.notes[0] === 'a', 'file: those of a block that is taken out are gone', ids());
    d.undo(); check(ids() === '2,32' && file.settings[2].attack === 1, 'file: and back');
    d.undo();
    check(d.load(edited(graph, () => {})) === false && d.changed && ids() === '2,32', 'file: the device has the graph, the settings still wait');
    check(d.load(d.base) === false && ids() === '2,32', 'file: they survive a state dump');
    d.applied(); check(!d.changed && d.file === null && d.canUndo && graphCore.same(d.graph, graph), 'file: applied');
    d.undo(); check(d.changed && d.file === null, 'file: undo after that brings back the drawing');
    d.redo(); d.open(graph, file); check(d.load(factory) === true && d.file === null && !d.changed, 'file: given up for another graph, and says so');
    d.open(factory, { settings: {}, notes: [] }); check(!d.changed, 'file: one without settings is a drawing like any other');
}

// ── A block that is gone is forgotten with the next dump ──
sendGraph(edited(m().graph, g => graphCore.add(g, 'comp', 'drc'))); await settle();
check(m().flat[0x20], 'added compander has values');
send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
send(CMD.GET_ALL_STATE, MODULE.SYSTEM); await settle();
check(!m().flat[0x20] && !m().blocks[0x20] && m().flat[MODULE.COMPANDER], 'after it is removed the next dump forgets them');

// ── The device keeps which way a block is turned ──
const flips = edited(factory, g => { graphCore.add(g, 'eq', 'drc'); g.nodes.forEach((n, i) => { n.flip = i % 4; }); });
sendGraph(flips); await settle();
check(graphCore.same(m().graph, flips) && at(m().graph, 'eq3') && m().graph.nodes.every((n, i) => n.flip === i % 4), 'turned blocks: the device keeps them, names stay', m().graph.nodes);
check(!graphCore.same(factory, edited(factory, g => { g.nodes[3].flip = 1; })), 'turning a block is a change of the graph');
send(CMD.SAVE_PRESET, MODULE.SYSTEM, [3]); send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
check(graphCore.same(m().graph, factory), 'the factory graph has none');
send(CMD.LOAD_PRESET, MODULE.SYSTEM, [3]); await settle();
check(graphCore.same(m().graph, flips), 'turned blocks come back with the preset', m().graph.nodes);
check(edited(flips, schemCore.arrange).nodes.every(n => !n.flip), 'arrange turns them back');
check(throws(() => edited(factory, g => graphCore.add(g, 'eq64'))) !== '' && at(edited(factory, g => graphCore.add(g, 'eq63')), 'eq63'), 'numbers of blocks go up to 63');
send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();

// ── What the user calls the blocks ──
{
    const label = (g, name) => g.nodes.find(b => graphCore.nameOf(g, b.id) === name).label, bytes = (s) => new TextEncoder().encode(s).length;
    const put = (g, name, text) => edited(g, c => graphCore.setLabel(c, name, text));
    let g = put(put(factory, 'sub.eq', 'Loa siêu trầm'), 'mono', 'Trộn');
    check(label(g, 'sub.eq') === 'Loa siêu trầm' && !label(factory, 'sub.eq') && !graphCore.same(g, factory), 'name: a change of the graph');
    check(schemCore.titleOf(g, MODULE.SUB_EQ) === 'Sub EQ' && schemCore.labelOf(g, MODULE.SUB_EQ) === 'Loa siêu trầm (Sub EQ)' && schemCore.labelOf(g, MODULE.DRC) === 'DRC', 'name: next to the title of the block');
    check(graphCore.pack(factory)[0] === 2 && graphCore.pack(g)[0] === 3, 'name: older firmware can read a graph without one');
    sendGraph(g); await settle();
    check(graphCore.same(m().graph, g) && label(m().graph, 'sub.eq') === 'Loa siêu trầm' && label(m().graph, 'mono') === 'Trộn' && !label(m().graph, 'drc'), 'name: the device keeps it', m().graph.nodes);
    send(CMD.SAVE_PRESET, MODULE.SYSTEM, [2]); send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
    check(graphCore.same(m().graph, factory), 'name: the factory graph has none');
    send(CMD.LOAD_PRESET, MODULE.SYSTEM, [2]); await settle(); check(graphCore.same(m().graph, g), 'name: comes back with the preset', m().graph.nodes);
    g = edited(g, c => graphCore.move(c, 'sub.eq', 'sub')); check(label(g, 'sub.eq') === 'Loa siêu trầm', 'name: goes with the block');
    check(graphCore.same(put(put(factory, 'drc', 'a'), 'drc', '  '), factory), 'name: an empty one takes it away');
    check(label(put(factory, 'drc', '  Loa \t\n bass\u0007 '), 'drc') === 'Loa bass', 'name: spaces and control characters', label(put(factory, 'drc', '  Loa \t\n bass\u0007 '), 'drc'));
    check(label(put(factory, 'drc', 'e\u0302\u0301'), 'drc') === '\u1ebf', 'name: letters with marks are one character');
    const long = label(put(factory, 'drc', 'Loa siêu trầm phòng khách tầng hai'), 'drc');
    check(bytes(long) <= 32 && bytes(long) > 28 && 'Loa siêu trầm phòng khách tầng hai'.startsWith(long) && label(put(factory, 'drc', '🔊'.repeat(9)), 'drc') === '🔊'.repeat(8), 'name: at most 32 bytes, whole characters', long);
    check(graphCore.cutLabel('a '.repeat(20)) === 'a '.repeat(16) && graphCore.cutLabel(' a ') === ' a ', 'name: while it is typed only the length counts');
    check(['in', 'out', 'out_sub'].every(n => /keeps its name/.test(throws(() => put(factory, n, 'a')))) && /unknown block/.test(throws(() => put(factory, 'foo', 'a'))), 'name: not for IN and OUT');
    const all = edited(factory, c => { for (const n of c.nodes) if (!/^(in|out|out_sub)$/.test(graphCore.nameOf(c, n.id))) graphCore.setLabel(c, graphCore.nameOf(c, n.id), 'x'.repeat(40)); });
    sendGraph(all); await settle(); check(graphCore.same(m().graph, all) && label(m().graph, 'drc').length === 32, 'name: one for every block');

    const d = schemCore.createDraft(), type = (text, key) => d.edit(g => graphCore.setLabel(g, 'drc', text), key);
    d.load(factory); type('L', 1); type('Lo', 1); type('Loa', 1);
    check(label(d.graph, 'drc') === 'Loa' && d.changed, 'draft: a name while it is typed');
    d.undo(); check(!d.changed && !d.canUndo, 'draft: all of it is one step');
    type('b', 2); type('', 2); check(!d.changed && !d.canUndo && !d.canRedo, 'draft: typed and taken back is no step', [d.changed, d.canUndo]);
    d.edit(g => graphCore.remove(g, 'comp')); type('c', 3); type('', 3); type('d', 3); type('de', 3); d.undo();
    check(!at(d.graph, 'comp') && !label(d.graph, 'drc') && d.canUndo, 'draft: the step before stays one');
    d.redo(); type('def', 4); d.undo(); check(label(d.graph, 'drc') === 'de', 'draft: typed later is another step');
    d.applied(); type('deg', 3); d.undo(); check(label(d.graph, 'drc') === 'de', 'draft: and so is what follows after Apply');
    send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
}

// ── Curve of a Compander: the graph calculates it by itself, the same table is in test_compander.cpp ──
{
    const levels = [-85, -70, -54, -45, -28, -20, -17, -10, 0], off = [
        [[[-60, 0, 0], [-30, 0, 0], [-10, -10, 0]], 0.25, 100, [-75, -30, 0, 0, -1, -5, -6.5, -10, -19.9]],
        [[[-20, 0, 6]], 1, 2, [0, 0, 0, 0, 0, -0.375, -1.5, -5, -10]],
        [[[-12, -6, 20], [-50, 8, 24], [-26, 3, 10]], 0.5, 20, [-27, -12, 2.3889, 5.7248, 3.2211, -0.8571, -2.8296, -8.1742, -17.4]],
        [[[-70, -20, 12], [-55, 0, 24], [-20, 4, 8], [-6, -3, 24]], 0.1, 4, [-96, -31.5, -1.6025, 1.1429, 3.0857, 3.3857, 2.4616, -1.0804, -7.5089]]
    ].map(([points, below, above, gains]) => Math.max(...levels.map((l, i) => Math.abs(compGraph.gain({ points: points.map(([level, gain, width]) => ({ level, gain, width })), below, above }, l) - gains[i]))));
    check(Math.max(...off) < 1e-3, 'compander: the curve of the firmware', off);
    check(['4:1', '1:2', '1:1', '∞:1', '1:10', '20:1', '2.5:1'].join() === [0.25, 2, 1, 0.01, 10, 0.05, 0.4].map(compGraph.ratioText).join() && compGraph.ratioText(-1) === '∞:1', 'compander: ratios as text', [0.25, 2, 1, 0.01, 10, 0.05, 0.4].map(compGraph.ratioText));
}

// ── Load of the cores ──
send(CMD.GET_CORE_LOAD, MODULE.SYSTEM); await settle(1);
check(m().cores?.length === 2 && m().cores[0] === 12.5 && m().cores[1] === null, 'load of the cores, one of them not used', m().cores);
dev.stdin.end();
process.exit(fails ? 1 : 0);

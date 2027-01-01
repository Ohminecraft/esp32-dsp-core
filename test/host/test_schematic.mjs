// What the Schematic tab decides without a page (schem-core.js, block-model.js), against the commands of the firmware (cli_device.cpp).
//   node test_schematic.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { CMD, MODULE } from '../../dsp-control-app/js/protocol.js';
import { graphCore } from '../../dsp-control-app/js/graph-core.js';
import { blockModel } from '../../dsp-control-app/js/block-model.js';
import { schemCore } from '../../dsp-control-app/js/schem-core.js';
import { compGraph } from '../../dsp-control-app/js/comp-graph.js';
import { xoverGraph } from '../../dsp-control-app/js/xover-graph.js';
import { eqBandSections, biquadMagnitudeDb } from '../../dsp-control-app/js/eq-designer.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  schematic: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + (typeof more === 'string' ? more : JSON.stringify(more))); } };
const throws = (fn) => { try { fn(); } catch (e) { return e.message; } return ''; };
const at = (g, name) => { const n = g.nodes.find(b => graphCore.nameOf(g, b.id) === name); return n && [n.x, n.y]; };
const names = (g, ids) => ids.map(id => graphCore.nameOf(g, id)).join(' ');
const edited = (g, fn) => { const c = graphCore.clone(g); fn(c); return c; };
const shuffled = (g) => edited(g, c => c.nodes.forEach((n, i) => { n.x = (i * 37) % 200; n.y = (i * 53) % 200; }));
const byName = (g, name) => g.nodes.find(b => graphCore.nameOf(g, b.id) === name);
const free = (g) => new Set(g.nodes.map(n => `${n.x},${n.y}`)).size === g.nodes.length;

// ── The device: every frame it sends goes through createDevice() ──
const dev = spawn(process.argv[2]);
const device = blockModel.createDevice();
const events = [];
let last = Date.now(), ack = null;                     // ack: the last one
createInterface({ input: dev.stdout }).on('line', (l) => {
    const b = Buffer.from(l.trim(), 'hex');
    const ev = device.onFrame({ cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) });
    if (ev) events.push(ev);
    if (b[0] === CMD.ACK_RESPONSE) ack = b.subarray(2);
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
// comp also goes past the EQs, through one of its own
const parallel = edited(factory, g => { graphCore.add(g, 'mix', 'drc'); graphCore.connect(g, 'comp', 'mix1'); graphCore.add(g, 'eq', 'mix1.in2'); });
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

// ── What Apply has changed ──
{
    const names = (fn, was = factory) => { const g = edited(factory, fn); return schemCore.changed(g, was).map(id => graphCore.nameOf(g, id)).join(); };
    check(names(() => {}) === '' && names(g => graphCore.add(g, 'eq', 'drc')) === 'drc,eq3' && names(g => graphCore.remove(g, 'eq1')) === 'eq2' && names(g => { g.nodes[3].x++; }) === '' && names(() => {}, null).split(',').length === factory.nodes.length,
          'changed: new blocks, and those that get their signal from another one', [names(g => graphCore.add(g, 'eq', 'drc')), names(g => graphCore.remove(g, 'eq1'))]);
}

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
{
    const over = (cores, before) => schemCore.overload(cores, before).join();
    check(over(null) === '' && over([null, 40]) === '' && over([90, 90]) === '' && over([10, 91]) === '1' && over([95, 120]) === '0,1' && over([null, 99]) === '1', 'overload: a core above 90 %');
    check(over([10, 87], [1]) === '1' && over([87, 87], [1]) === '1' && over([10, 85], [1]) === '' && over([10, null], [1]) === '', 'overload: ends at 85 %, so that it does not come and go');
}
const limited = (g, before = 'out') => edited(g, h => graphCore.add(h, 'limiter', before)), drcFirst = edited(factory, g => graphCore.move(g, 'drc', 'comp'));
check(warn(limited(factory)) === '' && warn(limited(drcFirst)) === '', 'a limiter behind Post Gain protects against all that is before it', [warn(limited(factory)), warn(limited(drcFirst))]);
{
    const noDrc = edited(factory, g => graphCore.remove(g, 'drc'));
    check(/Limiter/.test(warn(limited(noDrc, 'comp'))) && warn(limited(noDrc, 'post_gain')) === '' && warn(limited(factory, 'comp')) === '', 'warning: a limiter with effects after it, unless a DRC follows them', warn(limited(noDrc, 'comp')));
}
{
    const raised = (g, ...names) => schemCore.warnings(g, lowPass, undefined, (id) => names.includes(graphCore.nameOf(g, id))).join(' | ');
    const g = limited(factory, 'post_gain');
    check(/Post Gain/.test(raised(g, 'post_gain')) && raised(g) === '' && raised(factory, 'post_gain') === '' && raised(limited(factory), 'post_gain') === '', 'warning: Post Gain raises what a limiter has limited', raised(g, 'post_gain'));
    check(/Sub Gain/.test(raised(limited(factory, 'sub'), 'sub')), 'warning: the same for the sub', raised(limited(factory, 'sub'), 'sub'));
}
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
{
    const M = graphCore.KIND.MIXER, held = (...at) => { const n = { x: 0, y: 0, kind: M }; at.forEach(q => schemCore.turn(n, q)); return `${sides(n)} ${n.flip}`; };
    check(sides({ kind: M }) === 'left,right,top > bottom', 'a mixer: inputs on three sides, one output', sides({ kind: M }));
    check(held('right') === 'bottom,left,top > right 1' && held('top') === 'bottom,left,right > top 2' && held('left') === 'bottom,right,top > left 3' && held('bottom') === held('top') && held('left', 'left') === held('right') && held('left', 'bottom') === 'left,right,top > bottom 0',
          'a mixer: a pin that is held becomes the output, the output goes across', [held('right'), held('top'), held('left'), held('bottom'), held('left', 'left'), held('left', 'bottom')]);
    const g = edited(factory, g => { byName(g, 'eq1').flip = 1; graphCore.add(g, 'mix', 'eq1'); graphCore.connect(g, 'comp', 'mix1'); byName(g, 'mix1').flip = 3; graphCore.add(g, 'eq', 'mix1.in1'); });
    check(!byName(edited(factory, g => { byName(g, 'eq1').flip = 1; graphCore.add(g, 'mix', 'eq1'); }), 'mix1').flip && !byName(g, 'eq3').flip, 'a mixer: is turned in another way than its neighbours');
}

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

// Past the blocks that are between: a wire behind them could not be seen
{
    const crosses = (way, r) => way.slice(1).some((q, i) => { const p = way[i]; return Math.max(p.x, q.x) > r.x + 1 && Math.min(p.x, q.x) < r.x + r.w - 1 && Math.max(p.y, q.y) > r.y + 1 && Math.min(p.y, q.y) < r.y + r.h - 1; });
    const drawn = (g) => { const at = new Map(g.nodes.map(n => [n.id, schemCore.rect(n)])), routes = schemCore.routes(g, at); return g.wires.map(w => ({ w, ...routes.get(w), behind: g.nodes.filter(n => crosses(routes.get(w).way, at.get(n.id))).map(n => graphCore.nameOf(g, n.id)) })); };
    const bypass = edited(factory, g => { graphCore.add(g, 'mix', 'drc'); graphCore.connect(g, 'comp', 'mix1'); graphCore.connect(g, 'exciter', 'mix1'); schemCore.arrange(g); });
    const mix = bypass.nodes.at(-1).id, list = drawn(bypass), own = list.filter(r => r.w.dst === mix).sort((a, b) => a.w.pin - b.w.pin);
    check(list.every(r => !r.behind.length), 'wire: goes round the blocks between its ends', list.filter(r => r.behind.length).map(r => [r.w.src, r.w.dst, r.behind]));
    check(own.length === 3 && own[0].to !== own[1].to, 'wire: the first two inputs of a mixer have a side each', own.map(r => r.to));
    const right = drawn(edited(parallel, schemCore.arrange)).filter(r => r.w.dst === byName(parallel, 'mix1').id).map(r => r.to).join();
    check(right === 'top,right', 'wire: a branch from the right comes in there', right);
    const long = own.slice(1).map(r => r.way.find((p, i) => i && p.x === r.way[i - 1].x && Math.abs(p.y - r.way[i - 1].y) > 200)?.x);
    check(long.every(x => x !== undefined) && Math.abs(long[0] - long[1]) >= 5, 'wire: two that go the same way are next to each other', long);
    check(drawn(factory).every(r => { const [a, b] = [r.w.src, r.w.dst].map(id => schemCore.rect(factory.nodes.find(n => n.id === id))); return schemCore.route(a, b).d === r.d; }), 'wire: nothing in the way: the short one');
    let seed = 5, bad = 0, n = 0; const rand = (k) => (seed = seed * 48271 % 2147483647) % k, t0 = Date.now();
    for (let i = 0; i < 60; i++) {
        const g = edited(bypass, g => { g.nodes.forEach(b => { b.x = 12 * rand(6); b.y = 5 * rand(12); }); schemCore.spread(g); });
        for (const r of drawn(g)) { n++; if (r.behind.length) bad++; }
    }
    check(bad < n * 0.02, `wire: blocks anywhere, hardly one is behind a block (${bad} of ${n})`);
    check((Date.now() - t0) / 60 < 25, `wire: fast enough to follow a block that is dragged (${((Date.now() - t0) / 60).toFixed(1)} ms for all)`);
}

const bend = schemCore.route(box(0, 0), box(10, 4)).way;
check([[200, 24], [200, 34], [294, 60], [108, 24]].map(q => schemCore.distance(bend, ...q)).join() === '0,10,10,60', 'wire: distance of a point', bend);

// ── Mixers ──
const into = (g, name) => graphCore.inputsOf(g, byName(g, name).id).map(w => `${w.pin + 1} ${graphCore.nameOf(g, w.src)} ${w.gain}`).join(', ');
const refusedBy = (g, fn) => throws(() => edited(g, fn));
{
    let g = edited(factory, g => graphCore.add(g, 'mix', 'drc'));
    check(into(g, 'mix1') === '1 lreq -6' && into(g, 'drc') === '1 mix1 0', 'mixer: put into a wire, with half of the level', [into(g, 'mix1'), into(g, 'drc')]);
    check(schemCore.titleOf(g, byName(g, 'mix1').id) === 'Mixer 1' && graphCore.blockNames(edited(g, c => graphCore.add(c, 'mix'))).at(-1) === 'mix2', 'mixer: names', graphCore.blockNames(g));
    check(into(parallel, 'mix1') === '1 lreq -6, 2 eq3 -6' && into(parallel, 'eq3') === '1 comp 0', 'mixer: a second input, and a block in front of it that leaves its level alone', into(parallel, 'mix1'));
    check(graphCore.same(edited(parallel, c => graphCore.connect(c, 'eq3', 'mix1')), parallel), 'mixer: the same wire again changes nothing');
    g = edited(parallel, c => { graphCore.connect(c, 'pre_gain', 'mix1'); graphCore.connect(c, 'exciter', 'mix1'); });
    check(into(g, 'mix1') === '1 lreq -6, 2 eq3 -6, 3 pre_gain -6, 4 exciter -6' && /mix1 has no free input/.test(refusedBy(g, c => graphCore.connect(c, 'isf1', 'mix1'))), 'mixer: four inputs', into(g, 'mix1'));
    g = edited(g, c => { graphCore.inputsOf(c, byName(c, 'mix1').id)[1].gain = 3; graphCore.connect(c, 'isf1', 'mix1.in2'); graphCore.cut(c, 'pre_gain', 'mix1'); });
    check(into(g, 'mix1') === '1 lreq -6, 2 isf1 3, 4 exciter -6', 'mixer: another source for one input, and one cut', into(g, 'mix1'));
    g = edited(g, c => { graphCore.connect(c, 'eq1', 'mix1'); graphCore.cut(c, 'isf1', 'mix1.in2'); });
    check(into(g, 'mix1') === '1 lreq -6, 3 eq1 -6, 4 exciter -6', 'mixer: the free input is used again', into(g, 'mix1'));
    check(/before mix1\.in1/.test(refusedBy(parallel, c => graphCore.add(c, 'eq', 'mix1'))) && /nothing is connected to mix1\.in3/.test(refusedBy(parallel, c => graphCore.add(c, 'eq', 'mix1.in3'))) &&
          ['mix1.in5', 'mix1.in0', 'comp.in1', 'mix2.in1'].every(n => /unknown block/.test(refusedBy(parallel, c => graphCore.connect(c, 'eq1', n))) || n === 'mix2.in1' && /not in the graph/.test(refusedBy(parallel, c => graphCore.connect(c, 'eq1', n)))) &&
          /no wire from comp to mix1/.test(refusedBy(parallel, c => graphCore.cut(c, 'comp', 'mix1'))) && /no wire/.test(refusedBy(parallel, c => graphCore.cut(c, 'eq3', 'mix1.in1'))), 'mixer: wrong inputs are refused',
          [refusedBy(parallel, c => graphCore.add(c, 'eq', 'mix1')), refusedBy(parallel, c => graphCore.connect(c, 'eq1', 'mix1.in5')), refusedBy(parallel, c => graphCore.connect(c, 'eq1', 'mix2.in1'))]);
    check(/several inputs/.test(refusedBy(parallel, c => graphCore.move(c, 'mix1', 'post_gain'))) && into(edited(factory, c => { graphCore.add(c, 'mix', 'drc'); graphCore.move(c, 'mix1', 'comp'); }), 'mix1') === '1 pre_gain -6', 'mixer: only one with one input can go into another wire');
    g = edited(parallel, c => graphCore.remove(c, 'mix1'));
    check(into(g, 'drc') === '1 lreq 0' && into(g, 'eq3') === '1 comp 0' && !g.wires.some(w => w.src === byName(g, 'eq3').id), 'mixer: taken out, its first input goes on', into(g, 'drc'));
    g = edited(parallel, c => graphCore.remove(c, 'eq3')); check(into(g, 'mix1') === '1 lreq -6, 2 comp -6', 'mixer: a block taken out of a branch', into(g, 'mix1'));

    g = edited(parallel, c => { const [a, b] = graphCore.inputsOf(c, byName(c, 'mix1').id); Object.assign(a, { gain: -12.5, invert: 1, early: 1 }); Object.assign(b, { gain: 6, off: 1 }); graphCore.setLabel(c, 'mix1', 'Tổng'); });
    const back = graphCore.unpack(graphCore.pack(g)), w = graphCore.inputsOf(back, byName(back, 'mix1').id);
    check(graphCore.same(back, g) && !graphCore.same(g, parallel) && w[0].invert === 1 && !w[0].off && w[0].gain === -12.5 && w[1].off === 1 && !w[1].invert && w[1].pin === 1 && w[0].early === 1 && !w[1].early, 'mixer: level, polarity, on/off and sync are part of the graph', w);
    sendGraph(g); await settle(); check(graphCore.same(m().graph, g) && byName(m().graph, 'mix1').label === 'Tổng', 'mixer: and the device keeps them', events);
    send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();

    // Where a block in front of the second input goes: beside the main path
    const [mx, my] = at(parallel, 'mix1'), two = edited(parallel, c => { graphCore.add(c, 'gain', 'mix1.in2'); schemCore.spread(c); }), low = edited(factory, c => { graphCore.add(c, 'mix'); byName(c, 'mix1').x = 0; ['eq1', 'eq2'].forEach(n => graphCore.connect(c, n, 'mix1')); graphCore.add(c, 'eq', 'mix1.in2'); });
    check(at(parallel, 'eq3').join() === [mx - 10, my - 4].join() && at(parallel, 'lreq')[1] === my - 4 && at(two, 'gain1').join() === [mx - 10, my].join() && at(two, 'mix1').join() === [mx, my].join() && at(low, 'eq3')[0] === 10,
          'mixer: blocks of the second branch go beside the first, one below the other', [[mx, my], at(parallel, 'eq3'), at(two, 'gain1'), at(low, 'eq3')]);

    // Ways and drawing
    let p = schemCore.paths(parallel);
    check(p.whole && p.lane[byName(parallel, 'eq3').id] === 'main' && p.lane[byName(parallel, 'mix1').id] === 'main' && p.lane[MODULE.SUB_EQ] === 'sub', 'mixer: every branch belongs to the output', p.lane);
    check(!schemCore.paths(edited(parallel, c => graphCore.cut(c, 'comp', 'eq3'))).whole, 'mixer: a branch that is open');
    check(!schemCore.paths(edited(parallel, c => graphCore.connect(c, 'drc', 'eq3'))).whole, 'mixer: a loop through the second input');
    const drawn = edited(shuffled(parallel), schemCore.arrange), y = (n) => at(drawn, n)[1], x = (n) => at(drawn, n)[0];
    check(free(drawn) && x('mix1') === x('comp') && y('mix1') === y('lreq') + 4 && x('eq3') > x('comp') && y('eq3') === y('comp') + 4 && x('sub.eq') !== x('eq3') && at(drawn, 'pre_gain').join() === '30,0',
          'arrange: a branch goes next to the main path, the mixer below both', ['comp', 'eq3', 'lreq', 'mix1', 'sub.eq'].map(n => [n, at(drawn, n)]));
    const longer = edited(shuffled(factory), c => { graphCore.add(c, 'mix', 'exciter'); graphCore.connect(c, 'pre_eq', 'mix1'); for (let i = 0; i < 4; i++) graphCore.add(c, 'eq', 'mix1.in2');
        graphCore.add(c, 'mix', 'mix1.in2'); graphCore.connect(c, 'pre_gain', 'mix2'); graphCore.add(c, 'comp', 'mix2.in2'); graphCore.add(c, 'mix', 'sub.drc'); graphCore.connect(c, 'mono', 'mix3'); schemCore.arrange(c); });
    check(free(longer) && longer.wires.every(w => { const [a, b] = [w.src, w.dst].map(id => longer.nodes.find(n => n.id === id)); return b.y > a.y || b.y === a.y && b.x > a.x; }), 'arrange: branches in branches, every wire goes down or to the right',
          longer.nodes.map(n => [graphCore.nameOf(longer, n.id), n.x, n.y]));

    // Warnings
    const all = (ids) => (id) => ids.includes(id), filters = (g, ...on) => schemCore.warnings(g, lowPass, all(on.map(n => byName(g, n).id))).join(' | ');
    check(warn(parallel) === '', 'warning: none for a branch by itself', warn(parallel));
    check(/Mixer 1/.test(filters(parallel, 'eq3')) && filters(parallel, 'eq3', 'eq1') === '' && filters(parallel, 'pre_eq') === '' && filters(parallel, 'drc') === '', 'warning: a filtered signal is added to one that is not', filters(parallel, 'eq3'));
    check(filters(edited(parallel, c => { graphCore.inputsOf(c, byName(c, 'mix1').id)[1].off = 1; }), 'eq3') === '', 'warning: not for an input that is off');
    check(!/DRC/.test(warn(edited(parallel, c => { graphCore.remove(c, 'drc'); graphCore.add(c, 'drc', 'mix1.in2'); }))), 'warning: DRC in one branch, nothing comes after it');
    check(/DRC/.test(warn(edited(factory, c => { graphCore.add(c, 'mix', 'post_gain'); graphCore.connect(c, 'drc', 'mix1.in2'); graphCore.add(c, 'eq', 'mix1.in2'); }))), 'warning: an effect behind the DRC in one branch');
    const subBoth = edited(factory, c => { graphCore.add(c, 'mix', 'sub.drc'); graphCore.connect(c, 'mono', 'mix1'); });
    check(/low-pass/.test(warn(subBoth)), 'warning: one way to the sub has no low-pass', warn(subBoth));
    const bass = edited(factory, c => { graphCore.add(c, 'mix', 'drc'); graphCore.connect(c, 'mono', 'mix1'); });
    check(!/mono/i.test(warn(bass)), 'warning: not mono if only a part of the signal is', warn(bass));
}

// ── Second input ──
{
    const AUX = graphCore.KIND.IN_AUX, node = (g, name) => byName(g, name), add = (...names) => edited(factory, c => names.forEach(n => graphCore.add(c, ...n)));
    // in and aux through a mixer in front of the volume of the menu
    const both = edited(factory, c => { graphCore.add(c, 'mix', 'menu_gain'); graphCore.add(c, 'aux'); graphCore.connect(c, 'aux', 'mix1'); });
    const one = add(['aux']), a = node(one, 'aux');
    check(a.kind === AUX && a.id >= 0x83 && a.num === 0 && graphCore.blockNames(one).at(-1) === 'aux' && schemCore.titleOf(one, a.id) === 'AUX IN' && !graphCore.isFixed(a) && !graphCore.hasLabel(a) && at(one, 'aux').join() === '0,4', 'aux: a block without a number, below IN', a);
    check(into(both, 'mix1') === '1 in -6, 2 aux -6' && into(both, 'menu_gain') === '1 mix1 0', 'aux: into a mixer', into(both, 'mix1'));
    check(/aux is in the graph already/.test(refusedBy(one, c => graphCore.add(c, 'aux'))) && /unknown block "aux2"/.test(refusedBy(factory, c => graphCore.add(c, 'aux2'))), 'aux: only one', [refusedBy(one, c => graphCore.add(c, 'aux')), refusedBy(factory, c => graphCore.add(c, 'aux2'))]);
    check(/aux has no input/.test(refusedBy(one, c => graphCore.connect(c, 'comp', 'aux'))) && /aux has no input/.test(refusedBy(factory, c => graphCore.add(c, 'aux', 'comp'))) && /aux has no input/.test(refusedBy(one, c => graphCore.move(c, 'aux', 'comp'))) &&
          /aux has no input/.test(refusedBy(one, c => graphCore.add(c, 'eq', 'aux'))) && /aux keeps its name/.test(refusedBy(one, c => graphCore.setLabel(c, 'aux', 'TV'))), 'aux: nothing leads to it', [refusedBy(factory, c => graphCore.add(c, 'aux', 'comp')), refusedBy(one, c => graphCore.add(c, 'eq', 'aux'))]);
    check(!graphCore.addNames(factory).includes('aux') && graphCore.addNames(factory, true).includes('aux') && !graphCore.addNames(one, true).includes('aux'), 'aux: offered if the device has a second input and the graph does not use it');
    let g = edited(both, c => graphCore.remove(c, 'aux')); check(into(g, 'mix1') === '1 in -6' && !node(g, 'aux'), 'aux: taken out');
    check(graphCore.same(graphCore.unpack(graphCore.pack(both)), both), 'aux: transfer format');
    const lines = graphCore.describe(edited(both, c => graphCore.add(c, 'eq', 'mix1.in2')));
    check(lines.includes('mix1.in2: aux > eq3 > mix1') && lines[0].startsWith('main: in > mix1 > [menu_gain] > [pre_eq]') && !lines.some(l => l.includes('(open)')) && graphCore.describe(one).some(l => /^not used: .*aux/.test(l)), 'aux: as text', lines);
    check(sides(a) === sides(node(factory, 'in')), 'aux: it has only outputs', sides(a));

    // The device
    sendGraph(both); await settle(); check(graphCore.same(m().graph, both), 'aux: the device takes it', events);
    const alone = edited(factory, c => { graphCore.add(c, 'aux'); graphCore.connect(c, 'aux', 'menu_gain'); });
    sendGraph(alone); last = Date.now(); await settle(0);
    check(ack[0] === 1 && /fixed block.*mixer/.test(graphCore.errorText(alone, ack)), 'aux: straight into the volume of the menu, without IN: refused, and what is possible there', [...ack]);
    send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();

    // Ways and drawing
    let p = schemCore.paths(both);
    check(p.whole && p.lane[node(both, 'aux').id] === 'main' && names(both, p.main).startsWith('in mix1 menu_gain'), 'aux: a way that begins there is whole', p);
    check(schemCore.paths(edited(both, c => graphCore.connect(c, 'aux', 'mix1.in1'))).whole && schemCore.paths(edited(factory, c => { graphCore.add(c, 'aux'); graphCore.connect(c, 'aux', 'mono'); })).whole, 'aux: also if it is the first input, or feeds only the sub');
    const drawn = (g) => edited(shuffled(g), schemCore.arrange), ok = (g) => free(g) && g.nodes.every(n => n.x < 256 && n.y < 256);
    g = drawn(both);
    check(ok(g) && at(g, 'in').join() === '0,0' && at(g, 'mix1').join() === '10,0' && sides(node(g, 'mix1')).endsWith('> right') && at(g, 'menu_gain').join() === '20,0' && at(g, 'aux').join() === '0,4' && at(g, 'pre_gain').join() === '30,4', 'arrange: aux below in, the mixer in the row', g.nodes.map(n => [graphCore.nameOf(g, n.id), n.x, n.y]));
    g = drawn(edited(both, c => { graphCore.add(c, 'eq', 'mix1.in2'); graphCore.add(c, 'comp', 'mix1.in2'); for (let i = 0; i < 3; i++) graphCore.add(c, 'gain'); }));
    check(ok(g) && [at(g, 'aux'), at(g, 'eq3'), at(g, 'comp2')].join('|') === '0,4|0,8|0,12' && ['gain1', 'gain2', 'gain3'].every(n => at(g, n)[1] > 12), 'arrange: effects between them below aux, loose blocks below those', g.nodes.map(n => [graphCore.nameOf(g, n.id), n.x, n.y]));
    g = drawn(edited(factory, c => { graphCore.add(c, 'aux'); graphCore.connect(c, 'aux', 'mono'); }));
    check(ok(g) && at(g, 'aux')[0] === at(g, 'mono')[0] && at(g, 'aux')[1] < at(g, 'mono')[1] && new Set(['mono', 'sub.dynbass', 'sub.eq', 'sub.dyneq', 'isf2', 'sub.drc', 'sub', 'out_sub'].map(n => at(g, n)[1])).size === 8, 'arrange: a sub from aux is a column of its own', g.nodes.map(n => [graphCore.nameOf(g, n.id), n.x, n.y]));
    g = drawn(edited(factory, c => { graphCore.add(c, 'aux'); graphCore.add(c, 'mix', 'drc'); graphCore.connect(c, 'aux', 'mix1'); }));
    check(ok(g) && at(g, 'aux')[1] === at(g, 'mix1')[1] - 4 && at(g, 'aux')[0] > at(g, 'mix1')[0], 'arrange: a mixer further down has aux beside what comes before it', [at(g, 'aux'), at(g, 'mix1')]);
    g = drawn(edited(both, c => { graphCore.add(c, 'mix', 'sub.eq'); graphCore.connect(c, 'aux', 'mix2'); graphCore.add(c, 'mix', 'mix1.in2'); graphCore.connect(c, 'aux', 'mix3.in2'); graphCore.add(c, 'drc', 'mix3.in2'); }));
    check(ok(g) && g.wires.every(w => { const [s, d] = [w.src, w.dst].map(id => g.nodes.find(n => n.id === id)); return d.y > s.y || d.y === s.y && d.x > s.x || d === node(g, 'mix1'); }), 'arrange: aux into several mixers', g.nodes.map(n => [graphCore.nameOf(g, n.id), n.x, n.y]));

    // Warnings
    const all = (ids) => (id) => ids.includes(id), filters = (g, ...on) => schemCore.warnings(g, lowPass, all(on.map(n => byName(g, n).id))).join(' | ');
    const own = edited(both, c => graphCore.add(c, 'eq', 'mix1.in2'));
    check(warn(own) === '' && filters(own, 'eq3') === '', 'warning: filters for aux alone cancel nothing, it is another signal', filters(own, 'eq3'));
    check(/Mixer 1/.test(filters(edited(own, c => graphCore.connect(c, 'aux', 'mix1')), 'eq3')), 'warning: aux with filters and without them');
    const subAux = edited(factory, c => { graphCore.add(c, 'aux'); graphCore.connect(c, 'aux', 'mono'); });
    check(/low-pass/.test(warn(subAux, () => false)) && warn(subAux) === '', 'warning: full range from aux to the sub', warn(subAux, () => false));
    const muted = edited(both, c => { graphCore.inputsOf(c, node(c, 'mix1').id)[0].off = 1; });
    check(/low-pass/.test(warn(muted, () => false)) && /mono/i.test(warn(edited(muted, c => graphCore.connect(c, 'sub.eq', 'post_gain')))), 'warning: the same while only aux is on', warn(muted, () => false));
}

// ── A crossover: one input, and an output for each band ──
{
    const x = (g, n = 1) => byName(g, `xover${n}`), from = (g, name) => { const w = graphCore.inputsOf(g, byName(g, name).id)[0]; return graphCore.sourceName(g, w); };
    const two = edited(factory, g => { graphCore.add(g, 'xover', 'post_gain'); graphCore.connect(g, 'xover1.low', 'sub'); });
    const three = edited(two, g => { graphCore.add(g, 'mix', 'post_gain'); graphCore.connect(g, 'xover1.mid', 'mix1'); });
    check(from(two, 'post_gain') === 'xover1.high' && from(two, 'sub') === 'xover1.low' && from(edited(factory, g => graphCore.add(g, 'xover', 'sub')), 'sub') === 'xover1.low', 'crossover: put into the main path it gives the highs, into the sub path the lows');
    sendGraph(three); await settle();
    check(ack[0] === 0 && graphCore.same(m().graph, three) && m().graph.canSplit === true && m().graph.wires.map(w => w.out).join('') === three.wires.map(w => w.out ?? 0).join(''), 'crossover: the device runs it, and reports which output a wire comes from', [...ack]);
    check(m().blocks[x(three).id]?.runs && m().blocks[x(three).id].on && m().flat[x(three).id]?.[2] === 80, 'crossover: and its settings', [m().blocks[x(three).id], m().flat[x(three).id]]);
    sendGraph(edited(three, g => { g.wires.find(w => w.src === x(g).id).out = 3; })); last = Date.now(); await settle(0);
    check(/begins or ends/.test(graphCore.errorText(three, ack)), 'crossover: an output that it does not have is refused', [...ack]);
    send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
    const packed = graphCore.pack(factory), before = graphCore.unpack(packed);          // without the flag of the device
    check(before.canSplit === false && !graphCore.addNames(before).includes('xover') && graphCore.addNames(factory).includes('xover') && /update the firmware/.test(throws(() => edited(before, g => graphCore.add(g, 'xover', 'drc')))) && graphCore.clone(before).canSplit === false, 'crossover: not offered for older firmware');
    const old = edited(before, g => { graphCore.add(g, 'delay', 'drc'); byName(g, 'delay1').kind = graphCore.TYPE.OLD_CROSSOVER; });
    check(x(old) && schemCore.titleOf(old, x(old).id) === 'Crossover 1' && from(old, 'drc') === 'xover1' && schemCore.sides(x(old)).out.length === 2, 'crossover: the one of older firmware keeps its name and has one output');
    const gone = edited(three, g => graphCore.remove(g, 'xover1'));
    check(from(gone, 'sub') === 'drc' && graphCore.inputsOf(gone, byName(gone, 'mix1').id).every(w => graphCore.sourceName(gone, w) === 'drc'), 'crossover: taken out, what fed it feeds what its bands fed');
    const row = edited(factory, g => { graphCore.add(g, 'xover', 'post_gain'); graphCore.add(g, 'xover', 'post_gain'); graphCore.connect(g, 'xover1.mid', 'sub'); graphCore.remove(g, 'xover2'); });
    check(from(row, 'post_gain') === 'xover1.high' && from(row, 'sub') === 'xover1.mid', 'crossover: one behind another gives back its output when it is taken out', from(row, 'post_gain'));
    check(schemCore.changed(edited(two, g => graphCore.connect(g, 'xover1.mid', 'sub')), two).join() === String(byName(two, 'sub').id), 'crossover: another output is a change');
    check(graphCore.same(edited(two, g => graphCore.connect(g, 'xover1.low', 'sub')), two) && schemCore.sourceLabel(two, graphCore.inputsOf(two, byName(two, 'sub').id)[0]) === 'Low of Crossover 1' && schemCore.sourceLabel(two, graphCore.inputsOf(two, byName(two, 'drc').id)[0]) === 'Left/Right EQ', 'crossover: what a wire comes from, in words');

    // Its outputs are on one side
    const box = (flip, X = 10, Y = 10) => schemCore.rect({ kind: graphCore.TYPE.CROSSOVER, x: X, y: Y, flip }), pins = (r) => [0, 1, 2].map(out => { const p = schemCore.pinAt(schemCore.outOf(r, out), r.out[0]); return `${p.x - 200},${p.y - 200}`; }).join(' ');
    check(pins(box(0)) === '34,48 84,48 134,48' && pins(box(1)) === '134,48 84,48 34,48' && pins(box(2)) === '168,4 168,24 168,44' && pins(box(3)) === '168,44 168,24 168,4', 'crossover: a pin for each output, in order', [0, 1, 2, 3].map(f => pins(box(f))));
    check([0, 1, 2, 3].every(f => { const r = box(f), p = r.in.map(s => schemCore.pinAt(r, s)); return p.every(q => (q.x - 200) % 10 === 4 || q.x === 200) && p.every(q => (q.y - 200) % 10 === 4 || q.y === r.y); }) && box(0).in.join() === 'top,left' && box(2).in.join() === 'left,top', 'crossover: its input is at two sides, in the middle');
    const turned = (flip, side) => { const n = { kind: graphCore.TYPE.CROSSOVER, flip }; schemCore.turn(n, side); return n.flip; };
    check(turned(0, 'bottom') === 1 && turned(1, 'bottom') === 0 && turned(0, 'top') === 2 && turned(2, 'right') === 3 && turned(3, 'left') === 1, 'crossover: an output that is held turns the order round, an input the whole block');
    let g = edited(shuffled(three), schemCore.arrange);
    check(free(g) && x(g).flip === 1 && byName(g, 'sub').x > x(g).x && byName(g, 'mix1').x === x(g).x, 'crossover: arranged, its outputs are in the order of the blocks behind them', g.nodes.map(n => [graphCore.nameOf(g, n.id), n.x, n.y, n.flip]));

    // Wires of several outputs do not lie on each other
    const pieces = (way) => way.slice(1).map((q, i) => [way[i], q]), lie = ([a, b], [c, d]) => ['x', 'y'].some(k => { const l = k === 'x' ? 'y' : 'x'; return a[k] === b[k] && c[k] === d[k] && a[k] === c[k] && Math.min(Math.max(a[l], b[l]), Math.max(c[l], d[l])) - Math.max(Math.min(a[l], b[l]), Math.min(c[l], d[l])) > 1; });
    const onEach = (g) => { const at = new Map(g.nodes.map(n => [n.id, schemCore.rect(n)])), r = [...schemCore.routes(g, at)].filter(([w]) => w.src === x(g).id).map(([, r]) => r.way); return r.some((a, i) => r.slice(i + 1).some(b => pieces(a).some(p => pieces(b).some(q => lie(p, q))))); };
    const drawn = (flip, ...places) => edited({ nodes: [], wires: [] }, g => { g.nodes.push({ id: 32, kind: graphCore.TYPE.CROSSOVER, x: 60, y: 60, num: 1, flip }); places.forEach(([px, py], i) => { g.nodes.push({ id: 33 + i, kind: graphCore.TYPE.EQ, x: px, y: py, num: 3 + i, flip: 0 }); g.wires.push({ src: 32, out: i, dst: 33 + i, pin: 0 }); }); });
    check(!onEach(g) && !onEach(drawn(0, [70, 64], [80, 64], [90, 64])) && !onEach(drawn(0, [30, 64], [40, 64], [50, 64])) && !onEach(drawn(0, [50, 64], [60, 64], [70, 64])) && !onEach(drawn(1, [70, 64], [60, 64], [50, 64])) && !onEach(drawn(2, [72, 56], [72, 60], [72, 64])), 'crossover: its wires run beside each other');

    // Warnings
    const low = (on, ways) => (id, out) => id === MODULE.SUB_EQ || id === x(three).id && on && out !== 2, say = (g, on = true, ways = 3, lp = low(on), phase = (id) => id === x(g).id && on) => schemCore.warnings(g, lp, phase, () => false, () => ({ on, ways })).join(' | ');
    check(say(three) === '' && say(two) === '' && /No low-pass/.test(say(edited(two, g => graphCore.connect(g, 'xover1.high', 'sub')))), 'warning: the high band goes to the sub', [say(three), say(edited(two, g => graphCore.connect(g, 'xover1.high', 'sub')))]);
    check(/DRC is not the last/.test(schemCore.warnings(two, low(true), () => false, (id) => id === x(two).id).join()), 'warning: a crossover that raises a band behind the DRC');
    check(/Crossover 1 is off: each of its outputs gets the full range/.test(say(two, false)) && /No low-pass/.test(say(two, false)), 'warning: a crossover that is off', say(two, false));
    check(/Crossover 1 has two ways: its output Mid is silent/.test(say(three, true, 2)) && say(two, true, 2) === '', 'warning: the middle band of two ways', say(three, true, 2));
    const eqs = edited(three, g => { graphCore.add(g, 'eq', 'mix1.in1'); }), phase = (...on) => (id) => on.some(name => byName(eqs, name)?.id === id);
    check(!/Mixer/.test(say(eqs, true, 3, undefined, phase('xover1', 'eq3'))), 'warning: filters behind one band cancel nothing, the other band has little of what they change', say(eqs, true, 3, undefined, phase('xover1', 'eq3')));
    const past = edited(three, g => { graphCore.connect(g, 'comp', 'mix1'); });
    check(/Mixer 1 adds/.test(say(past)), 'warning: a band and the music that did not go through the crossover', say(past));
}

// ── Wires that are laid by hand ──
{
    const box = (x, y, flip) => schemCore.rect({ kind: 2, x, y, flip }), text = (r) => r ? r.way.map(q => `${q.x},${q.y}`).join(' ') : r;
    const lay = (a, b, from, to, ...at) => text(schemCore.laid(box(...a), box(...b), { from, to, at }));
    check(lay([0, 0], [20, 0], 'right', 'left', 254, 104, 344) === '168,24 254,24 254,104 344,104 344,24 400,24', 'by hand: goes over the lines it was given', lay([0, 0], [20, 0], 'right', 'left', 254, 104, 344));
    check(lay([0, 0], [10, 8], 'right', 'top') === '168,24 284,24 284,160' && lay([0, 0], [10, 8], 'right', 'left', 184) === '168,24 184,24 184,184 200,184', 'by hand: one corner, two corners');
    check(lay([1, 2], [20, 0], 'right', 'left', 254, 104, 344) === '188,64 254,64 254,104 344,104 344,24 400,24', 'by hand: the ends follow the blocks', lay([1, 2], [20, 0], 'right', 'left', 254, 104, 344));
    check(lay([6, 0], [20, 0], 'right', 'left', 254, 104, 344) === '288,24 294,24 294,104 344,104 344,24 400,24', 'by hand: a block in the way pushes the first corner', lay([6, 0], [20, 0], 'right', 'left', 254, 104, 344));
    check(lay([0, 0], [20, 0], 'right', 'left', 254, 24, 344) === '168,24 400,24' && lay([0, 0], [20, 4], 'right', 'left', 254, 104, 344) === '168,24 254,24 254,104 400,104', 'by hand: a jump of nothing is no corner', [lay([0, 0], [20, 0], 'right', 'left', 254, 24, 344), lay([0, 0], [20, 4], 'right', 'left', 254, 104, 344)]);
    check([lay([0, 0], [10, 8, 1], 'right', 'left', 184), lay([0, 0, 1], [10, 8], 'right', 'left', 184), lay([0, 0], [10, 8], 'right', 'left'), lay([0, 0], [10, 8], 'right', 'top', 1), lay([20, 0], [0, 4], 'right', 'left', 184), lay([20, 0], [0, 0], 'right', 'left', 200, 24, 100), lay([0, 8], [10, 0], 'right', 'top')].every(r => r === null),
          'by hand: turned blocks, or no room: the app looks for a way again', [lay([20, 0], [0, 4], 'right', 'left', 184), lay([20, 0], [0, 0], 'right', 'left', 200, 24, 100)]);

    // Any piece of any wire is pulled anywhere: what comes out is a wire, and one that was laid stays one when it is pulled again
    let seed = 9, n = 0, straight = 0; const rand = (k) => (seed = seed * 48271 % 2147483647) % k, wrong = [];
    const isWire = (r, a, b) => { const s = schemCore.pinAt(a, r.from), e = schemCore.pinAt(b, r.to), w = r.way;
        return w[0].x === s.x && w[0].y === s.y && w.at(-1).x === e.x && w.at(-1).y === e.y && w.slice(1).every((q, i) => (q.x === w[i].x) !== (q.y === w[i].y) && (!i || (q.x === w[i].x) !== (w[i].x === w[i - 1].x))); };
    for (let i = 0; i < 4000; i++) {
        const a = box(20 + rand(20), 20 + rand(20), rand(4)), b = box(50 + rand(20) * (rand(2) ? 1 : -2), 20 + rand(30), rand(4));
        if (a.x < b.x + b.w + 40 && b.x < a.x + a.w + 40 && a.y < b.y + b.h + 40 && b.y < a.y + a.h + 40) continue;
        let r = schemCore.route(a, b);
        for (let k = 0; k < 5; k++) {
            const piece = rand(r.way.length - 1), c = schemCore.pull(r, piece, rand(1600)), next = c && schemCore.laid(a, b, c);
            if (!c) { straight++; continue; }
            n++;
            if (!next || !isWire(next, a, b) || c.at.some(v => v % 10 !== 4 && v % 10 !== -6)) { wrong.push([a.x, a.y, b.x, b.y, text(r), piece, c, text(next)]); break; }
            r = next;
        }
    }
    check(n > 10000 && wrong.length < n * 0.05 && wrong.every(w => w.at(-1) === null), `by hand: any piece can be pulled anywhere (${n} times, ${wrong.length} without room)`, wrong.slice(0, 3));
    const down = schemCore.route(box(0, 0), box(0, 4)), near = schemCore.pull(down, 0, 200);
    check(text(schemCore.laid(box(0, 0), box(0, 4), near)) === '84,48 84,54 204,54 204,74 84,74 84,80' && schemCore.pull(down, 0, 86) === undefined, 'by hand: also between two blocks that are close, and back to straight', text(schemCore.laid(box(0, 0), box(0, 4), near)));
    const bend = schemCore.route(box(0, 0), box(10, 8));
    check(schemCore.pieceAt(bend.way, 250, 30).piece === 0 && schemCore.pieceAt(bend.way, 250, 30).flat && schemCore.pieceAt(bend.way, 290, 100).piece === 1 && !schemCore.pieceAt(bend.way, 290, 100).flat, 'by hand: which piece is taken', bend.way);

    // Corner by corner
    const tap = (a, side, b, ...points) => { let w = [schemCore.pinAt(a, side)]; for (const [x, y] of points) w = w && schemCore.onward(w, side, { x, y }); const c = w && schemCore.finish(w, side, b); return c ? text(schemCore.laid(a, b, c)) : c; };
    check(tap(box(0, 0), 'right', box(20, 10), [300, 100]) === '168,24 304,24 304,104 484,104 484,200', 'corner by corner: one', tap(box(0, 0), 'right', box(20, 10), [300, 100]));
    check(tap(box(0, 0), 'right', box(20, 10), [300, 20], [340, 120]) === '168,24 304,24 304,124 344,124 344,224 400,224' && tap(box(0, 0), 'right', box(20, 10), [200, 60], [340, 300]) === '168,24 204,24 204,64 344,64 344,304 384,304 384,224 400,224',
          'corner by corner: turns where it was tapped', [tap(box(0, 0), 'right', box(20, 10), [300, 20], [340, 120]), tap(box(0, 0), 'right', box(20, 10), [200, 60], [340, 300])]);
    check(tap(box(10, 0), 'right', box(0, 10), [80, 100]) === '368,24 384,24 384,104 84,104 84,200', 'corner by corner: a point behind the pin', tap(box(10, 0), 'right', box(0, 10), [80, 100]));

    // In the graph
    const key = (g, name) => graphCore.inputsOf(g, byName(g, name).id)[0], c = { from: 'bottom', to: 'top', at: [364, 700, 424] }, by = (g, name) => key(g, name).course?.at.join();
    let g = edited(factory, g => graphCore.lay(g, key(g, 'eq2'), c));
    check(!graphCore.same(g, factory) && graphCore.pack(g)[0] === 4 && graphCore.pack(factory)[0] === 2 && graphCore.same(graphCore.unpack(graphCore.pack(g)), g), 'by hand: part of the graph', graphCore.pack(g).slice(-12));
    sendGraph(g); await settle();
    check(graphCore.same(m().graph, g) && m().graph.canLay && by(m().graph, 'eq2') === '364,700,424', 'by hand: the device keeps it', key(m().graph, 'eq2'));
    send(CMD.SAVE_PRESET, MODULE.SYSTEM, [4]); send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
    check(graphCore.same(m().graph, factory), 'by hand: the factory graph has none');
    send(CMD.LOAD_PRESET, MODULE.SYSTEM, [4]); await settle(); check(graphCore.same(m().graph, g), 'by hand: comes back with the preset');
    send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
    const change = (fn) => { const next = edited(g, fn); schemCore.follow(next, g); return next; }, ids = (...names) => names.map(n => byName(g, n).id);
    check(by(change(c => schemCore.shift(c, ids('eq1', 'eq2'), 0, 40)), 'eq2') === '1164,700,1224' && by(change(c => schemCore.shift(c, ids('eq1', 'eq2'), 20, 40)), 'eq2') === '1164,1100,1224', 'by hand: goes with its blocks', by(change(c => schemCore.shift(c, ids('eq1', 'eq2'), 20, 40)), 'eq2'));
    check(by(change(c => schemCore.shift(c, ids('eq2'), 20, 0)), 'eq2') === '364,700,424', 'by hand: stays if only one of them moves');
    check([c => graphCore.add(c, 'eq', 'eq2'), c => graphCore.connect(c, 'comp', 'eq2'), c => graphCore.remove(c, 'eq1'), c => graphCore.remove(c, 'eq2'), schemCore.arrange].every(fn => !edited(g, fn).wires.some(w => w.course)), 'by hand: gone when the wire leads somewhere else, or with Arrange');
    check(edited(g, c => graphCore.add(c, 'eq', 'drc')).wires.some(w => w.course) && g.wires.filter(w => w.course).length === 1, 'by hand: other edits leave it');
    check(/too many corners/.test(throws(() => edited(g, h => graphCore.lay(h, key(h, 'eq2'), { ...c, at: Array(13).fill(4) })))) && /cannot keep more/.test(throws(() => edited(g, h => h.wires.forEach(w => graphCore.lay(h, w, { ...c, at: Array(11).fill(4) }))))), 'by hand: as much as the device can keep');
    const full = edited(factory, h => h.wires.forEach(w => graphCore.lay(h, w, { ...c, at: [-16, 5204, 14, 4, 4, 4, 4, 4, 4] })));
    sendGraph(full); await settle(); check(graphCore.same(m().graph, full), 'by hand: every wire');
    send(CMD.SET_GRAPH, MODULE.SYSTEM); await settle();
}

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

// ── Settings of the inputs of a mixer: at once for those that the device has, like the settings of a block ──
{
    const d = schemCore.createDraft(), base = graphCore.clone(parallel), mix = byName(base, 'mix1').id, gain = (g, pin = 0) => graphCore.inputsOf(g, mix)[pin].gain;
    d.load(base); d.edit(g => graphCore.add(g, 'comp', 'drc')); d.edit(g => graphCore.connect(g, 'exciter', 'mix1'));
    check(d.input(mix, 0, { gain: -3 }) === true && gain(base) === -3 && gain(d.graph) === -3, 'input: the device has it: the change is one of the device');
    d.undo(); d.undo(); check(gain(d.graph) === -3 && !d.changed, 'input: no step of Undo', [gain(d.graph), d.changed]);
    d.redo(); d.redo();
    check(d.input(mix, 2, { gain: -3 }) === false && gain(d.graph, 2) === -6, 'input: a new one waits for Apply');
    d.edit(g => { graphCore.inputsOf(g, mix)[1].gain = 0; }); check(d.input(mix, 1, { off: 1 }) === false, 'input: one that was changed in the drawing too');
    const now = edited(base, g => { Object.assign(graphCore.inputsOf(g, mix)[0], { gain: 2, invert: 1 }); });
    check(d.load(now) === false && gain(d.graph) === 2 && gain(d.graph, 1) === 0 && at(d.graph, 'comp2') && d.changed && graphCore.same(d.base, now), 'input: set by the CLI, the drawing stays with it', [gain(d.graph), d.changed]);
    const early = edited(now, g => { graphCore.inputsOf(g, mix)[0].early = 1; });
    check(d.load(early) === false && graphCore.inputsOf(d.graph, mix)[0].early === 1 && graphCore.same(d.base, early) && d.input(mix, 0, { early: 0 }) === true, 'input: whether it waits for the others, too');
    d.edit(g => { graphCore.inputsOf(g, mix)[0].early = 1; }); check(d.input(mix, 0, { gain: 1 }) === false, 'input: changed in the drawing, too'); d.undo();
    d.undo(); d.undo(); d.undo(); check(!d.changed && gain(d.graph) === 2, 'input: also in the steps before');
}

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
    ].map(([points, below, above, gains]) => Math.max(...[[-96, 36], [-10, 2]].flatMap(limits => levels.map((l, i) =>
        Math.abs(compGraph.gain({ points: points.map(([level, gain, width]) => ({ level, gain, width })), below, above, limits }, l) - Math.max(limits[0], Math.min(limits[1], gains[i])))))));
    check(Math.max(...off) < 1e-3, 'compander: the curve of the firmware', off);
    check(['4:1', '1:2', '1:1', '∞:1', '1:10', '20:1', '2.5:1'].join() === [0.25, 2, 1, 0.01, 10, 0.05, 0.4].map(compGraph.ratioText).join() && compGraph.ratioText(-1) === '∞:1', 'compander: ratios as text', [0.25, 2, 1, 0.01, 10, 0.05, 0.4].map(compGraph.ratioText));
}

// ── Curves of a Crossover: the graph calculates them by itself, the numbers are what the firmware did with tones ──
{
    const at = [50, 200, 500, 2000, 3000, 9000], floor = (x) => Math.max(-60, x);
    const off = [
        [{ ways: 3, link: false, freq: [200, 260, 2400, 3100], type: [3, 1, 7, 4], gain: [-3, 2, 4.5], invert: [0, 1, 0] },
            [[-3.017, -6.01, -19.029, -43.025, -50.099, -60], [-55.294, -9.742, 1.267, -0.032, -2.953, -31.205], [-60, -60, -43.131, -7.271, 1.038, 4.494], [-3.037, -7.244, 2.013, 0.79, 2.087, 4.378]]],
        [{ ways: 3, link: true, freq: [250, 250, 3000, 3000], type: [1, 1, 1, 1], gain: [0, 0, 0], invert: [0, 0, 0] },
            [[-0.014, -2.982, -24.611, -60, -60, -60], [-55.932, -10.735, -0.533, -1.558, -6.021, -39.179], [-60, -60, -60, -15.707, -6.021, -0.096], [0, 0, 0, 0, 0, 0]]],
        [{ ways: 3, link: true, freq: [120, 120, 2000, 2000], type: [2, 2, 0, 0], gain: [0, 1, 0], invert: [0, 0, 1] },
            [[-0.008, -35.641, -60, -60, -60, -60], [-59.847, 0.769, 0.475, -5.021, -9.259, -26.013], [-60, -40.255, -24.631, -6.021, -3.184, -0.396], [0.001, 0.975, 0.944, 0.514, 0.319, 0.047]]],
        [{ ways: 3, link: true, freq: [400, 400, 900, 900], type: [5, 5, 2, 2], gain: [0, 0, -6], invert: [0, 0, 0] },
            [[0, -0.017, -8.427, -55.965, -60, -60], [-60, -24.101, -0.752, -55.58, -60, -60], [-60, -60, -47.609, -6.014, -6.001, -6], [0.002, 0.51, 2.281, -5.958, -5.994, -6]]],
        [{ ways: 2, link: true, freq: [500, 500, 3000, 3000], type: [6, 6, 1, 1], gain: [0, 0, 0], invert: [0, 0, 1] },
            [[-0.027, -0.448, -3.01, -20.383, -27.199, -46.563], [-60, -60, -60, -60, -60, -60], [-35.893, -12.964, -3.01, -0.17, -0.075, -0.008], [0.111, 1.325, 2.681, 0.623, 0.296, 0.033]]],
        [{ ways: 2, link: false, freq: [80, 110, 3000, 3000], type: [0, 7, 1, 1], gain: [6, 0, 0], invert: [0, 0, 0] },
            [[3.136, -11.207, -26.056, -49.956, -57.023, -60], [-60, -60, -60, -60, -60, -60], [-15.893, -0.857, -0.135, -0.008, -0.004, 0], [3.595, -3.588, -0.58, -0.036, -0.016, -0.002]]]
    ].map(([set, want]) => { const { bands, sum } = xoverGraph.response({ ...set, q: [0.70711, 0.5412, 1.30656] }, at); return Math.max(...[...bands, sum].flatMap((got, b) => got.map((db, i) => Math.abs(floor(db) - want[b][i])))); });
    check(Math.max(...off) < 0.03, 'crossover: the curves of the firmware, for every filter', off);
}

// ── Curves of an EQ, the same way: what the firmware did with tones at 96 kHz ──
{
    const at = [50, 200, 500, 2000, 3000, 9000], off = [
        [{ type: 0, freq: 1000, slope: 0, q: 2, ripple: 2, gain: 6 }, [0.004, 0.069, 0.634, 0.632, 0.217, 0.019]],
        [{ type: 3, freq: 300, slope: 0, q: 0.7071, ripple: 0.7071, gain: 0 }, [-0.003, -0.783, -9.405, -32.983, -40.056, -59.597]],
        [{ type: 7, freq: 500, slope: 0, q: 1, ripple: 1, gain: 0 }, [-0.043, -0.644, -3.010, -12.315, -15.708, -25.374]],
        [{ type: 8, freq: 500, slope: 0, q: 1, ripple: 1, gain: 0 }, [-20.044, -8.604, -3.010, -0.263, -0.118, -0.013]],
        [{ type: 9, freq: 400, slope: 1, q: 1, ripple: 1, gain: 0 }, [0, -0.017, -8.428, -55.966, -60, -60]],
        [{ type: 10, freq: 300, slope: 3, q: 1, ripple: 1, gain: 0 }, [-60, -28.183, -0.001, 0, 0, 0]],
        [{ type: 11, freq: 1000, slope: 2, q: 1, ripple: 1, gain: 0 }, [-0.007, -0.115, -0.728, -14.206, -30.832, -60]],
        [{ type: 12, freq: 150, slope: 0, q: 1, ripple: 1, gain: 0 }, [-15.747, -1.667, -0.247, -0.015, -0.007, -0.001]],
        [{ type: 13, freq: 2500, slope: 3, q: 1, ripple: 1, gain: 0 }, [0.024, 0.341, 0.995, 0.934, -32.724, -60]],
        [{ type: 14, freq: 250, slope: 1, q: 0.5, ripple: 0.5, gain: 0 }, [-60, -14.020, 0.249, 0.133, 0.062, 0.007]],
        [{ type: 13, freq: 9000, slope: 0, q: 3, ripple: 3, gain: 0 }, [0, 0.006, 0.034, 0.551, 1.227, -3.010]],
        [{ type: 11, freq: 6000, slope: 3, q: 1, ripple: 1, gain: 0 }, [0, -0.003, -0.020, -0.319, -0.722, -7.341]],
        [{ type: 14, freq: 12000, slope: 2, q: 2, ripple: 2, gain: 0 }, [-60, -60, -60, -60, -60, -34.641]],
        [{ type: 12, freq: 2000, slope: 2, q: 1, ripple: 1, gain: 0 }, [-60, -60, -44.743, -3.010, -1.300, -0.135]],
        [{ type: 15, freq: 500, slope: 0, q: 1, ripple: 1, gain: 0 }, [0, 0, 0, 0, 0, 0]]
    ].map(([band, want]) => { const s = eqBandSections(band, 96000); return Math.max(...at.map((hz, i) => Math.abs(Math.max(-60, s.reduce((db, c) => db + biquadMagnitudeDb(c, hz, 96000), 0)) - want[i]))); });
    check(Math.max(...off) < 0.02, 'EQ: the curves of the firmware, for every type and slope', off);
}

// ── Load of the cores ──
send(CMD.GET_CORE_LOAD, MODULE.SYSTEM); await settle(1);
check(m().cores?.length === 2 && m().cores[0] === 12.5 && m().cores[1] === null, 'load of the cores, one of them not used', m().cores);
dev.stdin.end();
process.exit(fails ? 1 : 0);

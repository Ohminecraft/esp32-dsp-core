// The drawing as a file (block-settings.js, schem-file.js) and its way to the device (graph-transfer.js), against the commands of the
// firmware (cli_device.cpp).
//   node test_schem_file.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { CMD, MODULE, PARAM_FILTER_FORM, PARAM_HIDDEN, buildFrame, buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds, buildSetIsfPreset, buildSetIsfConfig,
         buildSetIsfBandParams, buildEnableModule, buildDisableModule, buildGetAllState, buildLoadPreset, leToFloat } from '../../dsp-control-app/js/protocol.js';
import { graphCore } from '../../dsp-control-app/js/graph-core.js';
import { blockModel } from '../../dsp-control-app/js/block-model.js';
import { eqTypes } from '../../dsp-control-app/js/eq-types.js';
import { schemCore } from '../../dsp-control-app/js/schem-core.js';
import { cliTables } from '../../dsp-control-app/js/cli-core.js';
import { blockSettings } from '../../dsp-control-app/js/block-settings.js';
import { schemFile } from '../../dsp-control-app/js/schem-file.js';
import { graphTransfer } from '../../dsp-control-app/js/graph-transfer.js';
import { compare } from '../../dsp-control-app/js/compare.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  file: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + (typeof more === 'string' ? more : JSON.stringify(more)).slice(0, 1500)); } };
const throws = (fn) => { try { fn(); } catch (e) { return e.message; } return ''; };
const { TYPE, nameOf } = graphCore;
const edited = (g, fn) => { const c = graphCore.clone(g); fn(c); return c; };
const isSetting = (f) => ![CMD.COMPARE, CMD.GET_ALL_STATE, CMD.SET_GRAPH].includes(f[2]);
const pause = (ms) => new Promise(r => setTimeout(r, ms));

// ── The device ──
// c.up(frame), c.down(frame): false = it is lost on the way. c.late: ms until an answer is there. c.pace: ms from one to the next
function connect() {
    const dev = spawn(process.argv[2]);
    const c = { device: blockModel.createDevice(), sent: [], overrides: {}, dump: null, up: () => true, down: () => true, late: 0, pace: 0, close: () => dev.stdin.end() };
    let raw = [], done = null, last = 0;
    const receive = (b) => {
        const frame = { cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) };
        if (!c.down(frame)) return;
        if (b[0] === CMD.REPORT_ISF_CONFIG && b[1] === MODULE.ISF_1) raw = [];          // a dump starts with it
        raw.push(b);
        const event = c.device.onFrame(frame);
        if (event === 'state') { c.dump = raw; raw = []; done?.(); }
        c.transfer.onFrame(frame, event);
    };
    createInterface({ input: dev.stdout }).on('line', (l) => { 
        const b = Buffer.from(l.trim(), 'hex'), wait = c.late || (last = Math.max(Date.now(), last + c.pace)) - Date.now();
        if (c.late || c.pace) setTimeout(() => receive(b), wait); else receive(b);
    });
    c.send = (f) => { c.sent.push(f); if (c.up(f)) dev.stdin.write(Buffer.from([f[2], f[3], ...f.slice(6, -1)]).toString('hex') + '\n'); };
    c.wait = (replyMs, ackMs) => { c.transfer = graphTransfer.create({ send: async (f) => c.send(f), device: c.device, overrides: c.overrides }, { replyMs, ackMs }); };
    c.wait(400, 150);
    // what a transfer sends, and how it ends: '' or the reason
    c.apply = async (graph, settings) => { c.sent.length = 0; try { await c.transfer.apply(graph, settings); return ''; } catch (e) { c.block = e.block; return e.message; } };
    c.request = (f = buildGetAllState()) => new Promise(r => { done = r; c.send(f); });          // until the end of a state dump
    c.graph = () => c.device.model.graph;
    c.id = (name) => c.graph().nodes.find(n => nameOf(c.graph(), n.id) === name)?.id;
    c.use = async (edit) => { const g = graphCore.clone(c.graph()); edit(g); graphCore.buildFrames(g).forEach(c.send); await c.request(); };
    c.write = async () => { await c.request(); return schemFile.write(c.graph(), blockSettings.ofGraph(c.device.model, c.graph())); };
    return c;
}
/** Every value of the last state dump; without the ones that are measured. */
const values = (c) => c.dump.filter(b => ![CMD.SYS_REPORT, CMD.LOG_DATA, CMD.REPORT_ISF, CMD.COMPARE_REPORT].includes(b[0])).map(b => {
    b = Buffer.from(b);
    if (b[0] === CMD.REPORT_BLOCKS) for (let o = 4; o + 5 <= b.length; o += 5) b.fill(0, o + 2 + 1, o + 5);
    return b.toString('hex');
}).join('\n');

let seed = 7;
const rand = () => (seed = seed * 48271 % 2147483647) / 2147483647;
const real = (a, b) => a + (b - a) * rand(), whole = (a, b) => Math.floor(real(a, b + 1)), coin = () => whole(0, 1);
const band = (steep) => {             // as it goes over the wire
    const type = whole(0, eqTypes.NAMES.length - 1), ripple = eqTypes.has(type, 'ripple');
    return [coin(), type | (steep && eqTypes.has(type, 'slope') ? whole(0, 3) << 5 : 0), whole(20, 20000), whole(-24 * 256, 24 * 256), whole(103, ripple ? 3072 : 20480)];
};
/** Other values for everything a block has, as the panels send them: numbers that the device has to round as well. */
function scramble(n) {
    const id = n.id, p = (param, v) => buildSetParam(id, param, v), ten = Array.from({ length: 10 }, (_, i) => i);
    const plain = (params = cliTables.TYPE_GROUPS[n.kind].params) => Object.values(params).flatMap(s => typeof s.kind !== 'string' ? plain(s) : [p(s.id, s.kind === 'flag' ? coin() : s.kind === 'pick' ? whole(0, s.names.length - 1) : real(s.min, s.max) * (s.scale ?? 1))]);       // a type that is not in this list
    const frames = n.kind >= graphCore.KIND.IN ? [] : ({
        [TYPE.VOLUME]: () => [p(0, real(-90, 20)), p(2, coin()), ...(id === MODULE.PRE_GAIN || id === MODULE.POST_GAIN ? [] : [p(1, coin())]), ...(id >= 0x20 ? [p(3, coin())] : [])],
        [TYPE.EQ]: () => { const g = real(-20, 20); return ten.slice(0, id === MODULE.PRE_EQ ? 3 : 10).map(b => buildSetEqBand(id, b, g, ...band(true))); },
        [TYPE.LEFTRIGHT_EQ]: () => [0, 0x80].flatMap(side => { const g = real(-20, 20); return ten.map(b => buildSetEqBand(id, b | side, g, ...band(true))); }),
        [TYPE.DYNAMIC_EQ]: () => [buildSetDynEqThresholds(real(-60, -40), real(-39, -20), real(-19, 0), whole(1, 2000), whole(1, 2000), real(0, 10), id),
                                  ...[false, true].flatMap(high => { const g = real(-20, 20); return ten.map(b => buildSetDynEqBand(high, b, g, ...band(), id)); })],
        [TYPE.COMPANDER]: () => [p(0, real(-60, 0)), p(1, whole(10, 1000)), p(2, whole(100, 1000)), p(3, real(0.01, 5000)), p(4, real(0.01, 5000)), p(5, real(0.01, 7.99)), p(6, real(0, 10)),
                                 p(0x10, coin()), p(0x11, real(0.01, 5000)), p(0x12, coin() * real(0, 5000)), p(0x13, coin() * real(0, 5000)), p(0x14, real(-24, 24)),
                                 ...[0, 1, 2, 3, 4].flatMap(k => [[0, coin()], [1, real(-90, 0)], [2, real(-60, 24)], [3, real(0, 24)]].slice(k ? 0 : 2).map(([i, v]) => p(0x20 + 4 * k + i, v)))],
        [TYPE.EXCITER]: () => [p(0, whole(300, 10000)), p(1, whole(0, 100)), p(2, whole(0, 100))],
        [TYPE.DYNAMIC_BASS]: () => [p(0, whole(30, 300)), p(1, real(0, 24)), p(2, coin()), p(3, real(-60, 0)), p(4, real(-60, 0)), p(5, real(-60, 0)), p(6, whole(1, 2000)), p(7, whole(1, 2000)), p(8, real(0, 10))],
        [TYPE.ISF]: () => {
            const count = whole(1, 10);
            return [...ten.slice(0, count).flatMap(i => [buildSetIsfPreset(id, i, { thresholdDb: real(-96, 0), pregainDb: real(-20, 20) }),
                        ...ten.map(b => { const [enabled, type, freq, gain, q] = band(); return buildSetIsfBandParams(id, i, b, { bands: { [b]: { enabled, freq, gain: gain / 256, ...eqTypes.read(type, q / 1024) } } }); })]),
                    buildSetIsfConfig(id, count, whole(10, 30000), whole(10, 30000), null, real(0, 10))];
        },
        [TYPE.DRC]: () => [p(0, 2), p(1, whole(0, 3)), p(2, whole(20, 20000)), p(3, whole(20, 20000)), p(4, real(0.1, 10)), p(5, real(0.1, 10)),
                           ...[0, 1, 2, 3].flatMap(b => [real(-90, 0), whole(100, 10000), whole(1, 2000), whole(1, 2000), real(-72, 18), real(0, 10)].map((v, i) => p(0x20 + 8 * b + i, v))), p(0, whole(0, 2))]
    }[n.kind] ?? plain)();
    const always = [MODULE.PRE_GAIN, MODULE.PRE_EQ, MODULE.POST_GAIN].includes(id);         // on
    if (n.kind < graphCore.KIND.IN && n.kind !== TYPE.VOLUME && n.kind !== TYPE.COMPANDER) frames.splice(whole(0, frames.length), 0, p(PARAM_FILTER_FORM, coin()));
    if (coin()) frames.push(...Object.values(cliTables.TYPE_GROUPS[n.kind]?.adv ?? {}).map(s => p(s.id, real(s.min, s.max))));
    return id === MODULE.MMPARAMGAIN ? [] : always ? frames : [...frames, coin() ? buildEnableModule(id) : buildDisableModule(id)];
}
const ALL = graphCore.addNames(schemCore.factory(true)).filter(name => name !== 'mono');     // every type

const c = connect();
{
    const text = await c.write(), r = schemFile.read(text, c.graph());
    check(!r.notes.length, 'a device that has not loaded a preset yet: its bands without a frequency are not in the file', r.notes);
}
await c.request(buildLoadPreset(0));                    // an empty slot: factory values

// ── What is in the file ──
let text = await c.write(), f = JSON.parse(text);
check(f.format === 'esp32-dsp-core schematic' && f.version === 2 && Object.keys(f).join() === 'format,version,blocks,wires', 'says what it is', Object.keys(f));
check(Object.keys(f.blocks).join() === graphCore.blockNames(c.graph()).join() && f.wires.length === 22 && f.wires[0].from === 'in' && f.wires[0].to === 'menu_gain',
      'blocks and wires by the names of the CLI, in their order', [Object.keys(f.blocks), f.wires]);
check(JSON.stringify(f.blocks.in) === '{"x":0,"y":0}' && f.blocks.comp.x === 30 && f.blocks.comp.y === 4, 'places; a block without settings has nothing else', [f.blocks.in, f.blocks.comp]);
check(JSON.stringify(f.blocks.comp.settings) === '{"enable":false,"threshold":-20,"ratio_below":1,"ratio_above":4,"attack":10,"release":200,"pregain":1,"lookahead":0,"detector":"peak","average":100,"gain_attack":0,"gain_release":0,"makeup":0}', 'plain parameters, in real units, and no point of the curve that was never touched', f.blocks.comp.settings);
check(JSON.stringify(f.blocks.eq1.settings) === '{"enable":false,"filter":"biquad","pregain":0}', 'bands that were never touched are left out', f.blocks.eq1.settings);
check(JSON.stringify(f.blocks['sub.eq'].settings.b2) === '{"enabled":true,"type":"lp","freq":80,"gain":0,"q":1.306}' && text.includes('"b2": { "enabled": true, "type": "lp", "freq": 80, "gain": 0, "q": 1.306 }'),
      'a band stands on one line, with a number no longer than needed', f.blocks['sub.eq'].settings);
check(!('settings' in f.blocks.menu_gain) && !('enable' in f.blocks.pre_eq.settings) && !('mute' in f.blocks.pre_gain.settings) && !('mute' in f.blocks.post_gain.settings) && 'mute' in f.blocks.sub.settings,
      'not in it: what a preset does not keep either', [f.blocks.menu_gain, f.blocks.pre_gain, f.blocks.sub]);
check(Object.keys(f.blocks.isf1.settings).join() === 'enable,filter,rms,slew,lookahead,p1,p2,p3,p4,p5' && !JSON.stringify(f.blocks.isf1).includes('override'), 'ISF: the presets that are used, no override', f.blocks.isf1.settings);
check(Object.keys(f.blocks.drc.settings).join() === 'enable,filter,mode,xover,fc1,fc2,q_lp,q_hp,full,band1,band2,band3', 'DRC: the bands of all modes', f.blocks.drc.settings);
check(Object.keys(f.blocks.dyneq.settings).slice(-2).join() === 'low,high' && Object.keys(f.blocks.lreq.settings).join() === 'enable,filter,left,right', 'blocks with two EQs', [f.blocks.dyneq, f.blocks.lreq]);
check(Object.entries(f.blocks).filter(([, b]) => b.settings && !('filter' in b.settings)).map(([name]) => name).join() === 'pre_gain,comp,post_gain,sub', 'the form of the filters, where there are some',
      Object.entries(f.blocks).filter(([, b]) => b.settings && !('filter' in b.settings)).map(([name]) => name));

// ── Hidden parameters: only of a block where one is not the factory value ──
{
    const id = MODULE.DYNAMIC_BASS, set = (i, v) => c.send(buildSetParam(id, PARAM_HIDDEN + i, v)), read = (text) => schemFile.read(text, c.graph()).settings[id].adv;
    set(5, 55.5); const text = await c.write(), adv = JSON.parse(text).blocks.dynbass.settings.adv;
    check(adv?.rms === 55.5 && adv.punch === 35 && Object.keys(adv).length === 9 && !('adv' in JSON.parse(text).blocks.dyneq.settings) && read(text).rms === 55.5, 'hidden parameters', adv);
    const without = (keep) => { const f = JSON.parse(text); if (keep) f.blocks.dynbass.settings.adv = keep; else delete f.blocks.dynbass.settings.adv; return JSON.stringify(f); };
    check(read(without()).rms === 20 && read(without({ punch: 50 })).rms === 20 && read(without({ punch: 50 })).punch === 50, 'hidden parameters that are not in a file have their factory values', read(without()));
    const wide = schemFile.read(without({ rms: 9999, foo: 1 }), c.graph()); check(wide.settings[id].adv.rms === 500 && wide.notes.length === 2 && wide.notes.every(n => n.startsWith('dynbass.adv')), 'hidden parameters: limited, unknown ones left out', wide.notes);
    const file = schemFile.read(without(), c.graph()); check(await c.apply(file.graph, file.settings) === '' && c.device.model.flat[id][PARAM_HIDDEN + 5] === 20, 'and with such a file they go back to them on the device', c.device.model.flat[id]);
    await c.request(buildLoadPreset(0));
}

// ── Names ──
{
    await c.use(g => graphCore.setLabel(g, 'sub.eq', 'Loa siêu trầm "2"'));
    const text = await c.write(), r = schemFile.read(text, schemCore.factory(true));
    check(JSON.parse(text).blocks['sub.eq'].name === 'Loa siêu trầm "2"' && !('name' in JSON.parse(text).blocks.drc), 'what the user calls a block', JSON.parse(text).blocks['sub.eq'].name);
    check(graphCore.same(r.graph, c.graph()) && !r.notes.length, 'and back', r.notes);
    const named = (name) => { const f = JSON.parse(text); f.blocks['sub.eq'].name = name; return schemFile.read(JSON.stringify(f), c.graph()); };
    check(/sub\.eq\.name: a text expected/.test(throws(() => named(3))) && /text expected/.test(throws(() => named(null))), 'refused: a name that is no text');
    const cut = named('x'.repeat(40)); check(cut.notes.join() === `sub.eq.name: too long, "${'x'.repeat(32)}" is used` && !named('').notes.length && graphCore.same(named('').graph, schemCore.factory(true)), 'a name that is too long is cut, and that is said', cut.notes);
    const port = JSON.parse(text); port.blocks.in.name = 'a'; check(schemFile.read(JSON.stringify(port), c.graph()).notes.join() === 'in: it keeps its name, "a" was left out', 'IN has none');
    await c.request(buildLoadPreset(0));
}

// ── Mixers: their settings are those of the wires ──
{
    await c.use(g => { graphCore.add(g, 'mix', 'drc'); graphCore.connect(g, 'comp', 'mix1'); graphCore.connect(g, 'pre_gain', 'mix1'); Object.assign(graphCore.inputsOf(g, g.nodes.at(-1).id)[1], { gain: -4.25, invert: 1, off: 1, early: 1 }); graphCore.cut(g, 'lreq', 'mix1'); });
    const text = await c.write(), f = JSON.parse(text), base = c.graph(), r = schemFile.read(text, schemCore.factory(true));
    check(text.includes('{ "from": "comp", "to": "mix1", "input": 2, "enabled": false, "gain": -4.25, "invert": true, "sync": false }') && text.includes('{ "from": "pre_gain", "to": "mix1", "input": 3, "enabled": true, "gain": -6, "invert": false, "sync": true }') && !('settings' in f.blocks.mix1),
          'a wire to a mixer has its input, level, polarity, whether it is on and waits for the others', f.wires.filter(w => w.to === 'mix1'));
    check(graphCore.same(r.graph, base) && !r.notes.length && schemFile.write(r.graph, blockSettings.ofGraph(c.device.model, r.graph)) === text, 'mixer: and back', r.notes);
    const read = (...wires) => schemFile.read(JSON.stringify({ ...f, wires: [...f.wires.filter(w => w.to !== 'mix1'), ...wires.map(w => ({ to: 'mix1', ...w }))] }), base);
    const list = (r) => graphCore.inputsOf(r.graph, r.graph.nodes.find(n => nameOf(r.graph, n.id) === 'mix1').id).map(w => [w.pin, nameOf(r.graph, w.src), w.gain, w.invert, w.off, w.early].join(' ')).join();
    check(list(read({ from: 'comp' }, { from: 'eq1', input: 1 }, { from: 'eq2' })) === '0 eq1 -6 0 0 0,1 comp -6 0 0 0,2 eq2 -6 0 0 0', 'mixer: what is missing is the usual', list(read({ from: 'comp' }, { from: 'eq1', input: 1 }, { from: 'eq2' })));
    const far = read({ from: 'comp', gain: 99, colour: 'red' }); check(list(far) === '0 comp 24 0 0 0' && far.notes.length === 2 && far.notes.some(n => /gain: 99 is not possible, 24 is used/.test(n)), 'mixer: a level outside the range is limited', far.notes);
    const bad = [[/mix1: two wires on input 2/, { from: 'comp', input: 2 }, { from: 'eq1', input: 2 }], [/mix1: more than 4 wires/, ...['comp', 'eq1', 'eq2', 'drc', 'lreq'].map(from => ({ from }))], [/input: one of 1 to 4 expected/, { from: 'comp', input: 5 }],
        [/input: one of 1 to 4/, { from: 'comp', input: '1' }], [/gain: a number expected/, { from: 'comp', gain: '3' }], [/invert: true or false expected/, { from: 'comp', invert: 1 }], [/sync: true or false expected/, { from: 'comp', sync: 'off' }]].map(([want, ...wires]) => [want, throws(() => read(...wires))]).filter(([want, got]) => !want.test(got));
    check(!bad.length, 'mixer: refused, and where', bad);

    // To the device: levels alone are a change of the graph
    await c.request(buildLoadPreset(0)); const file = schemFile.read(text, c.graph());
    check(await c.apply(file.graph, file.settings) === '' && await c.write() === text, 'mixer: a file goes to the device with it', c.graph().wires);
    const other = edited(file.graph, g => { graphCore.inputsOf(g, g.nodes.find(n => nameOf(g, n.id) === 'mix1').id)[0].gain = 1; });
    check(await c.apply(other, file.settings) === '' && graphCore.same(c.graph(), other) && !c.device.model.flat[MODULE.POST_GAIN][1], 'mixer: only a level is different');
    await c.request(buildLoadPreset(0));
}

// ── Wires that are laid by hand ──
{
    await c.use(g => { graphCore.lay(g, g.wires[3], { from: 'right', to: 'left', at: [354, 104, -16] }); graphCore.lay(g, g.wires[5], { from: 'bottom', to: 'left', at: [] }); });
    const text = await c.write(), f = JSON.parse(text), base = c.graph(), r = schemFile.read(text, base), courses = (r) => r.graph.wires.map(w => w.course).filter(Boolean).length;
    check(text.includes('"course": "right 354 104 -16 left" }') && text.includes('"course": "bottom left" }') && graphCore.same(r.graph, base) && courses(r) === 2 && !r.notes.length, 'laid wires: there and back', f.wires.filter(w => w.course));
    const with3 = (course) => schemFile.read(JSON.stringify({ ...f, wires: f.wires.map((w, i) => i === 3 ? { ...w, course } : w) }), base);
    check(['right left 3', 'right 1.5 left', 'up 4 left', 7, null, 'right 4  left', `right${' 4'.repeat(13)} left`].every(v => { const r = with3(v); return courses(r) === 1 && r.notes.length === 1 && /wire 4\.course/.test(r.notes[0]); }), 'laid wires: what cannot be used is left out', with3('up 4 left').notes);
    const old = schemFile.read(text, { ...base, canLay: false }); check(courses(old) === 0 && old.notes.length === 1, 'laid wires: a device that does not keep them', old.notes);
    await c.request(buildLoadPreset(0)); check(courses({ graph: c.graph() }) === 0 && await c.apply(r.graph, r.settings) === '' && await c.write() === text, 'laid wires: a file goes to the device with them');
    await c.request(buildLoadPreset(0));
}

// ── Which blocks change the phase, for a mixer ──
{
    const g = schemCore.factory(true), of = (name, s) => blockSettings.shiftsPhase(g.nodes.find(n => nameOf(g, n.id) === name), s), on = { enabled: 1 };
    check(of('eq1', { enable: 1, b2: on }) && of('lreq', { enable: 1, left: {}, right: { b1: on } }) && of('drc', { enable: 1, mode: 1 }) && of('isf1', { enable: 1 }) && of('dyneq', { enable: 1 }) && of('dynbass', { enable: 1 }) && blockSettings.shiftsPhase({ id: 0x20, kind: TYPE.BASS_ENHANCER }, { enable: 1 }), 'phase: blocks with filters that are on');
    check(![of('eq1', { enable: 0, b2: on }), of('eq1', { enable: 1, b2: { enabled: 0 } }), of('eq1', undefined), of('drc', { enable: 1, mode: 0 }), of('comp', { enable: 1 }), of('exciter', { enable: 1 }), of('pre_gain', { gain: 3 })].some(Boolean), 'phase: not the others');
}

// ── Does a block keep the highs from the sub? ──
{
    const lp = { enabled: 1, type: 3, freq: 80, gain: 0, q: 0.707 }, other = { ...lp, type: 4 }, off = { ...lp, enabled: 0 };
    const yes = [...[9, 11, 13].map(type => ({ enable: 1, b1: { ...lp, type, slope: 1 } })), { enable: 1, pregain: 0, b1: other, b2: lp }, { enable: 1, b1: { ...lp, type: 7 } }, { pregain: 0, b1: lp }, { enable: 1, left: { b1: lp }, right: { b4: lp } }];
    const no = [...[10, 12, 14, 15].map(type => ({ enable: 1, b1: { ...lp, type, slope: 1 } })), undefined, {}, { enable: 0, b1: lp }, { enable: 1, pregain: 0, b1: other, b2: off }, { enable: 1, left: { b1: lp }, right: { b1: other } }, { enable: 1, gain: 3 }, { enable: 1, p1: { threshold: -30, b1: lp } }];
    yes.push({ enable: 1, type: 0, slope: 1, freq: 80 }); no.push({ enable: 1, type: 1, slope: 0, freq: 80 }, { enable: 0, type: 0, slope: 0, freq: 80 });       // a crossover of older firmware
    const low = blockSettings.hasLowPass, cross = { enable: 1, ways: 3, link: 1 };
    check(low(cross, 0) && low(cross, 1) && !low(cross, 2) && low(cross) && ![0, 1, 2].some(out => low({ ...cross, enable: 0 }, out)), 'a crossover: its low and middle band, not the high one');
    check(yes.every(s => low(s)) && !no.some(s => low(s)), 'a low-pass: the block is on, the band is on, on both sides', [yes.map(s => low(s)), no.map(s => low(s))]);
}

// ── There and back: every parameter of every type of block, with any value ──
{
    const wrong = [], notes = [];
    for (let round = 0; round < 12; round++) {
        await c.request(buildLoadPreset(0));
        await c.use(g => ALL.forEach(t => graphCore.add(g, t, 'drc')));
        c.graph().nodes.flatMap(scramble).forEach(c.send);
        const before = await c.write(), state = values(c);

        await c.request(buildLoadPreset(0));
        const file = schemFile.read(before, c.graph());
        notes.push(...file.notes);
        graphCore.buildFrames(file.graph).forEach(c.send);
        await c.request();
        for (const n of file.graph.nodes) if (file.settings[n.id]) blockSettings.changes(n, blockSettings.of(c.device.model, n), file.settings[n.id]).frames.forEach(c.send);
        const after = await c.write();
        if (after !== before) wrong.push(`round ${round}: ${after.split('\n').filter((l, i) => l !== before.split('\n')[i]).slice(0, 3).join(' / ')}`);
        else if (values(c) !== state) wrong.push(`round ${round}: ${values(c).split('\n').filter((l, i) => l !== state.split('\n')[i]).slice(0, 3).join(' / ')}`);
    }
    check(!wrong.length, 'written, everything set back, read again: every value the device reports is the same (12 rounds)', wrong);
    check(!notes.length, 'nothing had to be limited or left out', notes);
}

// ── Every parameter alone makes a difference ──
{
    await c.request(buildLoadPreset(0));
    await c.use(g => ALL.forEach(t => graphCore.add(g, t, 'drc')));
    const missed = [], { treeOf, isParameter, of, changes, kept } = blockSettings;
    let tried = 0;
    const each = (n, now, tree, path) => Object.entries(tree).forEach(([k, spec]) => {
        const at = (s) => path.reduce((o, p) => o[p], s), v = at(now)[k];
        if (v === undefined) return;                    // a preset of an ISF that is not used
        if (!isParameter(spec)) { each(n, now, spec, [...path, k]); return; }
        if (k === 'slope' || k === 'ripple') at(now).type = eqTypes.NAMES.indexOf('lp_cheb');        // only some filters have them
        const quarter = Math.max((spec.max - spec.min) / 4, spec.kind === 'int' ? 1 : 0), file = structuredClone(now);
        at(file)[k] = spec.kind === 'flag' ? 1 - v : spec.kind === 'pick' ? (v + 1) % spec.names.length : kept(spec, v > spec.min + 2 * quarter ? v - quarter : v + quarter);
        const r = changes(n, now, file);
        tried++;
        if (r.count !== 1 || !r.frames.length) missed.push(`${nameOf(c.graph(), n.id)}.${[...path, k].join('.')} ${v} > ${at(file)[k]}: ${r.count}`);
    });
    // With link, the edges of a crossover are not parameters of their own
    for (const n of c.graph().nodes) if (treeOf(n)) each(n, { ...of(c.device.model, n), ...(graphCore.isSplit(n) ? { link: 0 } : {}) }, treeOf(n), []);
    check(!missed.length && tried > 1000, `every parameter of every block is compared and sent (${tried})`, missed.slice(0, 20));
}

// ── Files that cannot be used, or not all of it ──
await c.request(buildLoadPreset(0));
text = await c.write();
{
    const base = c.graph(), name = (r, id) => nameOf(r.graph, id);
    const change = (fn) => { const f = JSON.parse(text); fn(f); return JSON.stringify(f); };
    const why = (fn, on = base) => throws(() => schemFile.read(typeof fn === 'string' ? fn : change(fn), on));
    const read = (fn, on = base) => schemFile.read(change(fn), on);
    const all = (cases) => cases.map(([want, fn, on]) => [want, why(fn, on)]).filter(([want, got]) => !want.test(got) || /undefined|\[object|not a function|Cannot|null/.test(got));
    const small = schemCore.factory(false);

    let bad = all([[/no schematic/, ''], [/no schematic/, 'hello'], [/no schematic/, '[]'], [/no schematic/, 'null'], [/no schematic/, '3'], [/no schematic/, '{}'], [/no schematic/, text.slice(0, -20)],
        [/no schematic/, f => { f.format = 'other'; }], [/later version/, f => { f.version = 3; }], [/version/, f => { delete f.version; }], [/version/, f => { f.version = '1'; }],
        [/too large/, ' '.repeat(2 ** 20) + text]]);
    check(!bad.length, 'refused: another file, a damaged one, one of a later version', bad);

    bad = all([[/"blocks" is missing/, f => { delete f.blocks; }], [/blocks: \{ \.\.\. \} expected/, f => { f.blocks = 3; }], [/blocks/, f => { f.blocks = null; }], [/blocks/, f => { f.blocks = []; }],
        [/wires: \[ \.\.\. \] expected/, f => { f.wires = {}; }], [/"wires" is missing/, f => { delete f.wires; }], [/wire 1: \{ \.\.\. \} expected/, f => { f.wires = [3]; }], [/wire 2: "to" is missing/, f => { delete f.wires[1].to; }],
        [/comp: \{ \.\.\. \} expected/, f => { f.blocks.comp = null; }], [/comp: \{ \.\.\. \} expected/, f => { f.blocks.comp.settings = 'x'; }], [/comp\.x: a number expected/, f => { f.blocks.comp.x = '3'; }],
        [/comp\.x: a number expected/, f => { f.blocks.comp.x = []; }]]);
    check(!bad.length, 'refused: parts that are missing or something else, and which', bad);

    bad = all([[/unknown block "foo"/, f => { f.blocks.foo = {}; }], ...['constructor', '__proto__', 'toString', 'eq0', 'eq64', 'comp1', 'EQ1', ''].map(n => [/unknown block/, f => { Object.defineProperty(f.blocks, n, { value: {}, enumerable: true }); }]),
        [/sub\.isf is there twice/, f => { f.blocks['sub.isf'] = {}; }], [/too many blocks/, f => { for (let i = 3; i < 60; i++) f.blocks[`eq${i}`] = {}; }],
        [/pre_eq is missing/, f => { delete f.blocks.pre_eq; }], [/in is missing/, f => { delete f.blocks.in; }], [/without a sub output/, f => { delete f.blocks.out_sub; }],
        [/needs a sub output/, () => {}, small]]);
    check(!bad.length, 'refused: blocks that do not exist, are there twice or have to be there; made for a device with another sub output', bad);

    bad = all([[/no block "foo"/, f => { f.wires[3].to = 'foo'; }], [/no block 5/, f => { f.wires[3].to = 5; }], [/no block "constructor"/, f => { f.wires[3].from = 'constructor'; }],
        [/comp: two wires on one input/, f => { f.wires.push({ from: 'eq1', to: 'comp' }); }], [/from out to comp is not possible/, f => { f.wires[3] = { from: 'out', to: 'comp' }; }],
        [/from comp to in is not possible/, f => { f.wires[3] = { from: 'comp', to: 'in' }; }], [/from comp to comp is not possible/, f => { f.wires[3] = { from: 'comp', to: 'comp' }; }]]);
    check(!bad.length, 'refused: wires that cannot be drawn', bad);

    const set = (block, ...path) => (v) => (f) => { let s = f.blocks[block].settings; path.slice(0, -1).forEach(k => { s = s[k] ??= {}; }); s[path.at(-1)] = v; };
    bad = all([[/comp\.threshold: a number expected/, set('comp', 'threshold')('-20')], [/comp\.threshold: a number expected/, text.replace('"threshold": -20', '"threshold": 1e999')], [/comp\.threshold: a number expected/, set('comp', 'threshold')(null)],
        [/comp\.enable: true or false expected/, set('comp', 'enable')(1)], [/drc\.mode: one of full, 2band, 3band expected/, set('drc', 'mode')('4band')], [/drc\.mode: one of/, set('drc', 'mode')(0)],
        [/eq1\.b3\.type: one of pk, ls/, set('eq1', 'b3', 'type')('constructor')], [/lreq\.right\.b1\.freq: a number expected/, set('lreq', 'right', 'b1', 'freq')(true)], [/drc\.band2: \{ \.\.\. \} expected/, set('drc', 'band2')(7)],
        [/isf1\.p3 is missing/, f => { delete f.blocks.isf1.settings.p3; }], [/isf1\.p1\.b2\.q: a number/, set('isf1', 'p1', 'b2', 'q')('1')], [/dyneq: low_thr, normal_thr and high_thr/, set('dyneq', 'low_thr')(-10)]]);
    check(!bad.length, 'refused: values of another kind, and where', bad);

    let r = read(f => { set('comp', 'threshold')(-200)(f); set('comp', 'attack')(12.6)(f); set('exciter', 'cutoff')(300.6)(f); set('eq1', 'b11')({})(f); set('comp', 'knee')(3)(f); f.blocks.comp.colour = 'red'; f.blocks.in.settings = {}; f.author = 'me'; f.wires[0].gain = 2; f.blocks.eq1.x = 999; f.blocks.eq1.y = -3.4; });
    const s = (name) => r.settings[base.nodes.find(n => nameOf(base, n.id) === name).id], node = (name) => r.graph.nodes.find(n => name === nameOf(r.graph, n.id));
    check(s('comp').threshold === -90 && Math.abs(s('comp').attack - 12.6) < 1e-6 && s('exciter').cutoff === 301 && node('eq1').x === 255 && node('eq1').y === 0, 'numbers outside the range are limited', [s('comp'), node('eq1')]);
    check(r.notes.length === 7 && ['file: unknown "author"', 'comp: unknown "colour"', 'comp: unknown "knee"', 'eq1: unknown "b11"', 'comp.threshold: -200 is not possible, -90 is used', 'in: it has no settings', 'wire 1: unknown "gain"'].every(t => r.notes.some(n => n.startsWith(t))),
          'and that is said, like everything that is left out', r.notes);

    r = read(f => { f.blocks.eq1.settings = { b2: { enabled: true, freq: 50 } }; f.blocks.isf1.settings = { p1: { b1: { enabled: true } }, p2: {} }; f.blocks.comp.settings = { attack: 7, k3: { enabled: true, level: -50 } }; delete f.blocks.exciter.settings; });
    check(Object.keys(s('comp')).join() === 'attack,k1,k2,k3,k4,k5,adv' && s('comp').attack === 7 && s('exciter') === undefined && !('pregain' in s('eq1')) && !('rms' in s('isf1')), 'parameters that are not in the file are not made up', [s('comp'), s('eq1')]);
    check(Object.keys(s('eq1')).length === 10 && JSON.stringify([s('eq1').b1, s('eq1').b2]) === '[{"enabled":0,"type":0,"freq":1000,"gain":0,"q":0.70703125,"slope":0,"ripple":0.5},{"enabled":1,"type":0,"freq":50,"gain":0,"q":0.70703125,"slope":0,"ripple":0.5}]', 'a band that is not in the file is an untouched one', s('eq1'));
    check(JSON.stringify([s('comp').k1, s('comp').k2, s('comp').k3]) === '[{"gain":0,"width":0},{"enabled":0,"level":-40,"gain":0,"width":0},{"enabled":1,"level":-50,"gain":0,"width":0}]', 'nor a point of the curve of a Compander', s('comp'));
    check(Object.keys(s('isf1')).join() === 'p1,p2,adv' && s('isf1').p2.threshold === -96 && s('isf1').p1.b1.enabled === 1 && Object.keys(s('isf1').p2).length === 12, 'an ISF has the presets of the file', s('isf1'));

    // Names and IDs
    const added = edited(base, g => { ['eq', 'drc', 'mono', 'eq'].forEach(t => graphCore.add(g, t)); });
    const ids = (r) => Object.fromEntries(r.graph.nodes.filter(n => n.id >= 0x20 && n.id < 0x80 || n.kind === graphCore.KIND.MONO).map(n => [name(r, n.id), n.id]));
    const withSettings = JSON.stringify({ ...JSON.parse(text), blocks: { ...JSON.parse(text).blocks, eq4: { settings: {} }, eq3: { settings: {} }, drc2: {}, mono2: {} } });
    r = schemFile.read(withSettings, base);
    check(JSON.stringify(ids(r)) === '{"mono":131,"eq4":32,"eq3":33,"drc2":34,"mono2":132}', 'added blocks get IDs that are free, in the order of the file', ids(r));
    r = schemFile.read(withSettings, added);
    check(ids(r).eq3 === added.nodes.find(n => nameOf(added, n.id) === 'eq3').id && ids(r).eq4 === added.nodes.find(n => nameOf(added, n.id) === 'eq4').id && ids(r).mono2 === added.nodes.find(n => nameOf(added, n.id) === 'mono2').id,
          'a block that the device has with this name is that one', [ids(r), added.nodes]);
    check(!added.nodes.some(n => n.id === ids(r).drc2), 'one without settings is new: the device must not take it for the old one', ids(r));
    r = schemFile.read(withSettings, edited(base, g => { graphCore.add(g, 'comp'); graphCore.add(g, 'gain'); }));
    check(ids(r).eq4 > 0x21 && ids(r).eq3 > 0x21 && ids(r).drc2 > 0x21, 'no ID of a block of another type', ids(r));
    const odd = { ...JSON.parse(text).blocks, eq_x20: {}, eq3_x25: {}, eq2_x21: {}, eq4: {}, eq: {}, 'sub.isf': JSON.parse(text).blocks.isf2 };
    delete odd.isf2;
    r = schemFile.read(JSON.stringify({ ...JSON.parse(text), blocks: odd, wires: [] }), base);
    check(Object.keys(ids(r)).join() === 'mono,eq3,eq5,eq6,eq4,eq7' && r.graph.nodes.some(n => n.id === MODULE.ISF_2), 'blocks whose number was missing or taken get one; other names of the CLI', ids(r));
    check(r.graph.wires.length === 0 && r.graph.nodes.every((a, i) => r.graph.nodes.every((b, k) => i === k || a.x !== b.x || a.y !== b.y)), 'blocks without a place do not cover each other');

    r = schemFile.read(text, base);
    check(graphCore.same(r.graph, base) && !r.notes.length && schemFile.write(r.graph, r.settings) === text, 'read and written again: the same file, and the graph of the device');

    // Files from before the sub output had two channels: the sub was mono without a Mono block, too
    const old = (edit) => read(f => { f.version = 1; edit(f); });
    const stereo = (f) => { delete f.blocks.mono; f.wires = f.wires.filter(w => w.from !== 'mono').map(w => (w.to === 'mono' ? { from: w.from, to: 'sub.dynbass' } : w)); };
    r = old(() => {});
    check(graphCore.same(r.graph, base) && !r.notes.length, 'version 1: read as it is');
    r = old(stereo);
    check(/sub: pre_gain > mono > sub.dynbass/.test(graphCore.describe(r.graph).join()) && r.notes.length === 1 && /^mono: added/.test(r.notes[0]), 'version 1: a sub path without a Mono block gets one, and that is said', [graphCore.describe(r.graph), r.notes]);
    r = read(stereo);
    check(/sub: pre_gain > sub.dynbass/.test(graphCore.describe(r.graph).join()) && !r.notes.length, 'now it is stereo and stays as it is', [graphCore.describe(r.graph), r.notes]);

    // Bands with a slope: a field that a filter does not have is not in the file
    {
        const bands = (f) => { f.blocks.eq1.settings = { b1: { enabled: true, type: 'hp_cheb', freq: 30, ripple: 1, slope: '36' }, b2: { enabled: true, type: 'lp_bw', freq: 90, slope: '24' }, b3: { enabled: true, type: 'ap', freq: 200 }, b4: { enabled: true, type: 'pk', freq: 60, gain: 2, q: 3, slope: '24' } }; };
        r = read(bands);
        const out = JSON.parse(schemFile.write(r.graph, r.settings)).blocks.eq1.settings;
        check(!r.notes.length && JSON.stringify(out) === '{"b1":{"enabled":true,"type":"hp_cheb","freq":30,"gain":0,"slope":"36","ripple":1},"b2":{"enabled":true,"type":"lp_bw","freq":90,"gain":0,"q":0.707,"slope":"24"},"b3":{"enabled":true,"type":"ap","freq":200,"gain":0,"q":0.707},"b4":{"enabled":true,"type":"pk","freq":60,"gain":2,"q":3}}', 'slope: in the file where there is one', out);
        const sent = blockSettings.changes(r.graph.nodes.find(n => nameOf(r.graph, n.id) === 'eq1'), blockSettings.of(c.device.model, base.nodes.find(n => nameOf(base, n.id) === 'eq1')), s('eq1')).frames.filter(f => f[2] === CMD.SET_EQ_BAND).map(f => [f[10], f[12] & 31, f[12] >> 5]);
        check(sent.join(' ') === '0,14,2 1,9,1 2,15,0 3,0,0', 'slope: it is sent with the type, and only if the type has one', sent);
        const old = { ...base, canSlope: false }, isf = (f) => { f.blocks.isf1.settings.p1.b2 = { enabled: true, type: 'ap' }; };
        check(/^eq1: this firmware has no Butterworth/.test(why(bands, old)) && /^isf1: this firmware has no/.test(why(isf, old)) && why(isf) === '' && why(f => { f.blocks.eq1.settings = { b1: { type: 'lp1' } }; }, old) === '', 'slope: older firmware cannot have them', [why(bands, old), why(isf, old), why(isf)]);
        const flat = read(f => { f.blocks.isf1.settings.p1.b2 = { enabled: true, type: 'lp_bw', slope: '24' }; });
        check(flat.notes.join() === 'isf1.p1.b2: unknown "slope" left out', 'slope: not in an ISF', flat.notes);
    }

    const into = (f, before, name, block = {}) => { f.blocks[name] = block; const i = f.wires.findIndex(w => w.to === before); f.wires.splice(i, 1, { from: f.wires[i].from, to: name }, { from: name, to: before }); };
    // A crossover, and files from when it was one side of it
    {
        const g = edited(base, g => { graphCore.add(g, 'xover', 'post_gain'); graphCore.connect(g, 'xover1.low', 'sub'); graphCore.add(g, 'mix', 'post_gain'); graphCore.connect(g, 'xover1.mid', 'mix1'); });
        const t = schemFile.write(g, {}), x = (f) => JSON.stringify((w => { f(w); return w; })(JSON.parse(t))), why = (f, on = base) => throws(() => schemFile.read(x(f), on));
        r = schemFile.read(t, base);
        check(/"from": "xover1\.low", "to": "sub" /.test(t) && /"from": "xover1\.mid", "to": "mix1", "input": 2/.test(t) && !r.notes.length && graphCore.describe(r.graph).join() === graphCore.describe(g).join(), 'crossover: wires say which output', [t.split('\n').filter(l => /from/.test(l)), r.notes]);
        const before = { ...base, canSplit: false }, wire = (to) => (f) => f.wires.find(w => w.to === to);
        const no = [why(f => { wire('sub')(f).from = 'xover1.foo'; }), why(f => { wire('sub')(f).from = 'comp.low'; }), why(f => { f.blocks.xover1.settings = { ways: 2 }; wire('sub')(f).from = 'xover1'; }), why(f => { f.blocks.xover1.settings = { ways: 2 }; }, before)];
        check(/no block "xover1\.foo"/.test(no[0]) && /no block "comp\.low"/.test(no[1]) && /xover1 has several outputs, xover1\.low/.test(no[2]) && /^xover1: this firmware has no crossover with several/.test(no[3]), 'crossover: what cannot be read is refused', no);

        const sides = (f) => { into(f, 'sub.eq', 'xover1', { settings: { enable: true, filter: 'svf', type: 'lp', slope: 'lr8', freq: 90 } }); into(f, 'post_gain', 'xover2', { settings: { enable: false, type: 'hp', slope: 'lr4', freq: 110 } }); };
        r = read(sides);
        const said = graphCore.describe(r.graph).join(), is = (name) => r.settings[r.graph.nodes.find(n => nameOf(r.graph, n.id) === name).id], a = is('xover1'), b = is('xover2');
        check(/drc > xover2\.high > \[post_gain\]/.test(said) && /> xover1\.low > sub\.eq/.test(said) && r.graph.nodes.filter(n => n.kind === TYPE.CROSSOVER).length === 2 && r.notes.length === 2 && /^xover1: was one side/.test(r.notes[0]), 'crossover of an older file: it becomes the output that it was', [said, r.notes]);
        check([a.enable, a.filter, a.ways, a.link, a.f1, a.type1, a.low.gain, a.high.invert].join() === '1,1,2,1,90,2,0,0' && [b.enable, b.f1, b.type1, b.filter].join() === '0,110,1,', 'and keeps its frequency, slope, filter form and switch', [a, b]);
        r = schemFile.read(change(sides), before);
        check(r.graph.nodes.filter(n => n.kind === TYPE.OLD_CROSSOVER).length === 2 && !r.notes.length && is('xover2').type === 1 && schemFile.write(r.graph, r.settings).includes('"slope": "lr8"'), 'on older firmware it stays what it was', r.notes);
        bad = all([[/xover1\.type: one of lp, hp/, f => { sides(f); f.blocks.xover1.settings.type = 'x'; }], [/xover1\.slope: one of lr4, lr8/, f => { sides(f); f.blocks.xover1.settings.slope = 3; }], [/xover1\.f1: a number expected/, f => { sides(f); f.blocks.xover1.settings.freq = 'x'; }]]);
        check(!bad.length, 'crossover of an older file: mistakes are refused', bad);
    }

    // Files from when there was a Virtual Bass: what fed it feeds what it fed
    const three = (f) => { into(f, 'dyneq', 'vbass', { x: 1, y: 2, settings: { enable: true, xover: 90, fund_cut: 0 } }); into(f, 'dyneq', 'vbass2', { name: 'warm' }); into(f, 'sub.eq', 'sub.vbass'); };
    r = read(three);
    check(graphCore.same(r.graph, base) && Object.keys(r.settings).join() === Object.keys(read(() => {}).settings).join(), 'Virtual Bass: left out, and the gap is closed', graphCore.describe(r.graph));
    check(r.notes.join() === ['vbass', 'vbass2', 'sub.vbass'].map(n => `${n}: left out, there is no Virtual Bass any more`).join(), 'and that is said', r.notes);
    r = old(f => { stereo(f); into(f, 'sub.dynbass', 'sub.vbass'); });
    check(/sub: pre_gain > mono > sub.dynbass/.test(graphCore.describe(r.graph).join()) && r.notes.length === 2, 'Virtual Bass: first in a sub path of version 1 without a Mono block', [graphCore.describe(r.graph), r.notes]);
    r = read(f => { f.blocks.vbass = {}; f.blocks.vbass3 = {}; f.blocks.vbass_x31 = {}; f.wires = f.wires.filter(w => w.to !== 'eq1' && w.to !== 'eq2');
                    f.wires.push({ from: 'vbass', to: 'eq1' }, { from: 'vbass3', to: 'vbass_x31' }, { from: 'vbass_x31', to: 'vbass3' }, { from: 'vbass3', to: 'eq2' }); });
    check(r.graph.nodes.length === base.nodes.length && r.graph.wires.length === base.wires.length - 2 && r.notes.length === 3, 'Virtual Bass: with nothing in front of it, or in a loop: an open input', [graphCore.describe(r.graph), r.notes]);
    bad = all([[/no block "foo"/, f => { into(f, 'eq1', 'vbass'); f.wires.find(w => w.to === 'vbass').from = 'foo'; }], [/unknown block "vbasses"/, f => { f.blocks.vbasses = {}; }]]);
    check(!bad.length, 'Virtual Bass: other mistakes are still refused', bad);

    // The second input
    {
        const idOf = (g) => g.nodes.find(n => n.kind === graphCore.KIND.IN_AUX)?.id;
        const g = edited(base, g => { graphCore.add(g, 'mix', 'menu_gain'); graphCore.add(g, 'aux'); graphCore.connect(g, 'aux', 'mix1'); graphCore.add(g, 'eq', 'mix1.in2'); }), t = schemFile.write(g, {});
        r = schemFile.read(t, base);
        check(/"aux": \{ "x": 0, "y": 4 \}/.test(t) && /"from": "aux", "to": "eq3"/.test(t) && !r.notes.length && graphCore.describe(r.graph).join() === graphCore.describe(g).join() && graphCore.same(schemFile.read(t, base).graph, r.graph) && idOf(schemFile.read(t, g).graph) === idOf(g), 'AUX IN is a block like others', [t.slice(0, 600), r.notes, graphCore.describe(r.graph)]);
        const aux = (edit) => throws(() => schemFile.read(JSON.stringify((f => { edit(f); return f; })(JSON.parse(t))), base));
        check(/a wire from comp to aux is not possible/.test(aux(f => f.wires.push({ from: 'comp', to: 'aux' }))) && /unknown block "aux2"/.test(aux(f => { f.blocks.aux2 = {}; })), 'AUX IN: nothing leads to it, and there is one', [aux(f => f.wires.push({ from: 'comp', to: 'aux' })), aux(f => { f.blocks.aux2 = {}; })]);
    }

    r = read(f => { f.blocks.eq1.flip = 2; });
    check(node('eq1').flip === 2 && /"flip": 2/.test(schemFile.write(r.graph, r.settings)) && !/flip/.test(text), 'which way a block is turned is in it');
}

// ── To the device ──
{
    const mutes = (f) => f[2] === CMD.SET_PARAM && [MODULE.POST_GAIN, MODULE.SUB_GAIN].includes(f[3]) && f[6] === 1 ? leToFloat(f, 7) : undefined;
    const isSet = (f) => ![CMD.GET_ALL_STATE, CMD.SET_GRAPH].includes(f[2]) && mutes(f) === undefined, count = (cmd) => c.sent.filter(f => f[2] === cmd).length;
    const muteNow = () => [MODULE.POST_GAIN, MODULE.SUB_GAIN].map(id => c.device.model.flat[id][1]).join();
    const reset = () => c.request(buildLoadPreset(0));
    /** A drawing with one more block of every type and other values everywhere, as a file, and its state on the device. */
    const make = async () => {
        await reset();
        await c.use(g => ALL.forEach(t => graphCore.add(g, t, 'drc')));
        c.graph().nodes.flatMap(scramble).forEach(c.send);
        const text = await c.write();
        return { text, state: values(c), file: (on = c.graph()) => schemFile.read(text, on) };
    };
    const arrived = async (made) => await c.write() === made.text && values(c) === made.state;

    await reset();
    const graph = edited(c.graph(), g => { graphCore.add(g, 'eq', 'drc'); });
    let r = await c.apply(graph);
    check(r === '' && c.sent.every(f => f[2] === CMD.SET_GRAPH) && c.sent.length === graphCore.buildFrames(graph).length && (await c.request(), graphCore.same(c.graph(), graph)), 'a graph without settings: nothing else is sent', [r, c.sent.length]);
    r = await c.apply(edited(graph, g => { graphCore.cut(g, 'eq1', 'eq2'); }));
    check(/^EQ 2: nothing is connected/.test(r) && c.block === MODULE.EQ_DSP_2, 'refused: says why, and which block it is', [r, c.block]);

    // everything
    let made, bad = [], t0 = Date.now(), n = 0;
    for (let i = 0; i < 4; i++) {
        made = await make();
        await reset();
        const { graph, settings } = made.file();
        r = await c.apply(graph, settings);
        const sent = c.sent.slice(), first = sent.findIndex(f => mutes(f) === 1), on = sent.map(mutes);
        const muted = [MODULE.POST_GAIN, MODULE.SUB_GAIN].every(id => { const [a, b] = [sent.findIndex(f => f[3] === id && mutes(f) === 1), sent.findLastIndex(f => f[3] === id && mutes(f) === 0)]; return a >= 0 && sent.every((f, k) => !isSet(f) && f[2] !== CMD.SET_GRAPH || k > a && (b < 0 || k < b)); });
        const user = muteNow();
        if (r || !muted || !await arrived(made) || user !== muteNow()) bad.push([r, muted, user, sent.length]);
    }
    check(!bad.length, `a file on a device with factory settings: all of it arrives (${c.sent.length} frames, ${c.sent.reduce((n, f) => n + f.length, 0)} bytes)`, bad);
    const { graph: g1, settings: s1 } = made.file();
    r = await c.apply(g1, s1);
    check(r === '' && c.sent.length === 1 && c.sent[0][2] === CMD.GET_ALL_STATE, 'the device has it already: it is only asked', c.sent.length);

    const one = { ...s1, [MODULE.COMPANDER]: { ...s1[MODULE.COMPANDER], attack: 77 } };
    r = await c.apply(g1, one);
    check(r === '' && c.sent.filter(isSet).length === 1 && count(CMD.SET_GRAPH) === 0 && (await c.request(), c.device.model.flat[MODULE.COMPANDER][3] === 77), 'one other value: one frame', c.sent.filter(isSet));

    // the mute of the outputs
    await reset();
    c.send(buildSetParam(MODULE.POST_GAIN, 1, 1)); await c.request();
    r = await c.apply(...Object.values(schemFile.read(made.text.replace(/("sub": \{[^}]*?"mute": )(true|false)/, '$1true'), c.graph())));
    check(r === '' && muteNow() === '1,1' && (await c.request(), muteNow() === '1,1'), 'a mute of Post Gain stays, the one of Sub Gain is that of the file', [r, muteNow()]);
    const sub = { [MODULE.SUB_GAIN]: { mute: 0 } };
    r = await c.apply(c.graph(), sub);
    check(r === '' && c.sent.length === 2 && muteNow() === '1,0' && (await c.request(), muteNow() === '1,0'), 'only the mute of Sub Gain is another one', [r, c.sent.length, muteNow()]);
    c.send(buildSetParam(MODULE.POST_GAIN, 1, 0)); await c.request();

    // a slow line, and one that loses something
    await reset();
    const open = [], bytes = () => open.reduce((n, f) => n + f.length, 0);
    let most = 0;
    c.late = 15;
    c.up = (f) => { if (f[3] < 0x80) { open.push(f); most = Math.max(most, bytes()); } return true; };
    c.down = (f) => { if (f.cmd === CMD.ACK_RESPONSE && f.moduleId < 0x80) open.shift(); return true; };
    r = await c.apply(g1, s1);
    check(r === '' && most <= 200 && most > 150 && !open.length, `never more on its way than the device can take (${most} bytes)`, [r, most, open.length]);
    c.late = 0; c.down = c.up = () => true;
    check(await arrived(made), 'a slow line: all of it arrives');

    const lost = { up: (f) => isSet(f) && rand() < 0.15, down: (f) => f.cmd === CMD.ACK_RESPONSE && f.moduleId < 0x80 && rand() < 0.15 };
    for (const [what, way] of [['frames', 'up'], ['answers', 'down']]) {
        const failed = [];
        c.wait(400, 40); t0 = Date.now();
        for (let i = 0; i < 8; i++) {
            await reset(); c[way] = (f) => !lost[way](f);
            r = await c.apply(g1, s1);
            c.up = c.down = () => true;
            if (r || !await arrived(made)) failed.push(r);
        }
        check(!failed.length, `${what} get lost: all of it arrives (8 times, ${Date.now() - t0} ms)`, failed);
    }
    // the worst one: without its new mode the DRC writes the bands over those of the other mode
    await reset(); n = 0; c.up = (f) => !(f[2] === CMD.SET_PARAM && f[3] === MODULE.DRC && f[6] === 0 && !n++);
    const drc = blockSettings.of(c.device.model, c.graph().nodes.find(b => b.id === MODULE.DRC)), other = { ...drc, mode: 2 };
    ['band1', 'band2', 'band3'].forEach((k, i) => { other[k] = { ...drc[k], threshold: -31 - i }; });
    r = await c.apply(c.graph(), { [MODULE.DRC]: other });
    c.up = () => true;
    await c.request(); const has = blockSettings.of(c.device.model, { id: MODULE.DRC, kind: TYPE.DRC });
    check(r === '' && n === 2 && JSON.stringify(has) === JSON.stringify(other), 'the mode of the DRC gets lost', [r, n, has]);

    await reset(); c.wait(400, 3000); n = 0; c.down = (f) => f.cmd !== CMD.ACK_RESPONSE || f.moduleId >= 0x80 || ++n !== 50; t0 = Date.now();
    r = await c.apply(g1, s1);
    c.down = () => true;
    check(r === '' && n > 50 && Date.now() - t0 < 2500, `one answer gets lost: the next one is enough (${Date.now() - t0} ms)`, r);
    c.wait(400, 150); c.pace = 2; t0 = Date.now();
    r = await c.transfer.read().then(() => '', (e) => e.message);
    check(r === '' && Date.now() - t0 > 500, `a state that takes longer than the time for an answer (${Date.now() - t0} ms)`, r);
    c.pace = 0;

    // it ends too early
    await reset();
    n = 0; c.up = (f) => { if (isSet(f) && ++n === 40) setTimeout(() => c.transfer.cancel('The connection was lost')); return true; };
    r = await c.apply(g1, s1);
    c.up = () => true;
    check(r === 'The connection was lost' && c.sent.filter(isSet).length < 80, 'cancelled in the middle', [r, c.sent.filter(isSet).length]);
    await c.request(); check(muteNow() === '1,1', 'the outputs are still muted', muteNow());
    await pause(50); await c.request();
    check(muteNow() === '0,0', 'with the next state of the device they are as they were', muteNow());
    r = await c.apply(g1, s1);
    check(r === '' && await arrived(made), 'and the rest arrives when it is tried again', r);

    await reset();
    c.up = (f) => !(f[2] === CMD.SET_PARAM && f[3] === MODULE.EXCITER);
    r = await c.apply(g1, s1);
    c.up = () => true;
    check(/not take all settings/.test(r) && /exciter/i.test(r) && !/comp/i.test(r) && c.block === MODULE.EXCITER, 'a block does not take something: says which', [r, c.block]);
    await c.request(); check(muteNow() === '0,0', 'and the outputs are as they were', muteNow());

    await reset();
    n = 0; c.up = (f) => { if (isSet(f) && ++n === 40) c.send(buildLoadPreset(1)); return true; };
    r = await c.apply(g1, s1);
    c.up = () => true;
    check(/graph on the device has changed/.test(r), 'another preset is loaded meanwhile', r);
    await c.request(); check(muteNow() === '0,0', 'and the outputs are as they were', muteNow());

    await reset();
    r = await c.apply(edited(g1, g => { graphCore.connect(g, 'eq1', 'comp'); }), s1);
    check(/loop/.test(r) && !c.sent.some(isSet) && (await c.request(), muteNow() === '0,0' && c.device.model.flat[MODULE.COMPANDER][3] === 10), 'the graph is refused: no setting is sent', [r, c.sent.length]);

    c.overrides[MODULE.ISF_1] = -33;
    r = await c.apply(g1, s1);
    const config = c.sent.filter(f => f[2] === CMD.SET_ISF_CONFIG && f[3] === MODULE.ISF_1);
    check(r === '' && config.length === 1 && leToFloat(config[0], 6 + 9) === -33 && c.sent.filter(f => f[2] === CMD.SET_ISF_CONFIG && f[3] === MODULE.ISF_2).every(f => leToFloat(f, 6 + 9) === -9999), 'the override of an ISF stays', config);
    delete c.overrides[MODULE.ISF_1];

    c.up = () => false; t0 = Date.now();
    r = await c.apply(g1, s1);
    c.up = () => true;
    check(r === 'No answer from the device' && Date.now() - t0 < 1500, `no answer: gives up (${Date.now() - t0} ms)`, r);
}

// ── Two settings side by side (compare.js) ──
{
    const fresh = async () => { c.up = c.down = () => true; await c.request(buildLoadPreset(0)); c.sent.length = 0; };
    const reason = (job) => job.then(() => '', (e) => e.message);
    const state = async () => { await c.request(); return values(c); };
    const change = async () => { for (const n of c.graph().nodes) scramble(n).forEach(c.send); return state(); };
    const marks = () => c.sent.filter(f => f[2] === CMD.COMPARE).map(f => [...f.slice(6, -1)].join(':')).join(' ');
    c.wait(400, 150);

    await fresh();
    const ab = compare.create({ device: c.device, transfer: c.transfer });
    check(!ab.on && ab.beat() === null && c.device.model.compare?.slot === 0, 'compare: the device can do it, and does not', c.device.model.compare);
    let r = await reason(ab.start());
    check(!r && ab.on && ab.slot === 0 && marks() === '1:2' && c.sent.length === 1 && c.device.model.compare.slot === 1, 'compare: begins with A, which is what runs', [r, marks(), c.device.model.compare]);
    const before = await state(), changed = await change();
    check(before !== changed, 'compare: A is edited');
    c.sent.length = 0; r = await reason(ab.pick(1));
    const order = c.sent.map(f => f[2]), sets = c.sent.filter(f => ![CMD.COMPARE, CMD.GET_ALL_STATE].includes(f[2]));
    check(!r && ab.slot === 1 && await state() === before, 'compare: B is what A was at the beginning', r);
    check(marks() === '2:3 2:2' && order[0] === CMD.COMPARE && order.indexOf(CMD.COMPARE, 1) === sets.length + 1 && sets.length > 50, 'compare: silent from before the first setting until after the last one, before anything is read', [marks(), order.length, sets.length]);
    check(!c.sent.some(f => f[2] === CMD.SET_PARAM && f[3] === MODULE.POST_GAIN && f[6] === 1), 'compare: nothing is muted');
    c.sent.length = 0; r = await reason(ab.pick(0)); check(!r && ab.slot === 0 && await state() === changed, 'compare: A with its edits again', r);
    c.sent.length = 0; r = await reason(ab.pick(0)); check(!r && !c.sent.length, 'compare: A while A runs: nothing is sent', c.sent.length);

    // the other one gets a graph of its own
    await reason(ab.pick(1));
    await c.use(g => { graphCore.add(g, 'limiter', 'out'); graphCore.add(g, 'eq', 'drc'); });
    const mine = await change(), drawing = graphCore.clone(c.graph());
    c.sent.length = 0; r = await reason(ab.pick(0)); check(!r && await state() === changed && !graphCore.same(c.graph(), drawing), 'compare: another graph', r);
    check(order.length && c.sent[0][2] === CMD.COMPARE && c.sent.findIndex(f => f[2] === CMD.SET_GRAPH) > 0, 'compare: silent before the graph changes', marks());
    r = await reason(ab.pick(1)); check(!r && await state() === mine && graphCore.same(c.graph(), drawing), 'compare: and back, its added blocks with their settings', r);

    // copy
    ab.copy(); c.sent.length = 0; r = await reason(ab.pick(0));
    check(!r && marks() === '1:2' && c.sent.length === 1 && await state() === mine, 'compare: A is made the same as B: no silence, its loudness is measured anew', [r, marks()]);
    c.sent.length = 0; await reason(ab.pick(1)); check(marks() === '2:0', 'compare: only once', marks());

    // a line that loses something
    await reason(ab.pick(0)); const a = await change(); let n = 0; const failed = [];
    for (let i = 0; i < 6; i++) { c.up = (f) => !(isSetting(f) && rand() < 0.15); r = await reason(ab.pick(1 - ab.slot)); c.up = () => true; if (r || await state() !== (ab.slot ? mine : a)) failed.push([i, r]); }
    check(!failed.length, 'compare: frames get lost: all of it arrives', failed);
    c.up = (f) => !(f[2] === CMD.SET_PARAM && f[3] === MODULE.EXCITER);
    if (ab.slot) await reason(ab.pick(0)); c.up = () => true; await reason(ab.pick(0)); await reason(ab.pick(1));
    c.up = (f) => !(f[2] === CMD.SET_PARAM && f[3] === MODULE.EXCITER); c.sent.length = 0; r = await reason(ab.pick(0)); c.up = () => true;
    check(/not take all settings/.test(r) && ab.on && ab.slot === null && marks().endsWith(':0'), 'compare: a block does not take something: neither of the two runs, but it is heard', [r, ab.slot, marks()]);
    r = await reason(ab.pick(1)); check(!r && await state() === mine, 'compare: B is still there', r);
    r = await reason(ab.pick(0)); check(!r && await state() === a, 'compare: and A, not what half of it was', r);

    // its loudness
    const report = (slot, known, x, y, t) => c.device.onFrame({ cmd: CMD.COMPARE_REPORT, moduleId: MODULE.SYSTEM, data: Uint8Array.from([slot, known, 0, 0, ...[x, y, t].flatMap(v => [...new Uint8Array(new Float32Array([v]).buffer)])]) });
    report(1, 1, 3, 0, 0); check(ab.trims() === null, 'compare: only one is known: no numbers');
    report(1, 3, 3, -1.5, -4.5); check(ab.trims().join() === '-4.5,0', 'compare: what each of them is lowered by', ab.trims());
    report(2, 3, 40, 3, 0); check(ab.trims().join() === '-24,0', 'compare: at most 24 dB', ab.trims());
    const beat = () => { const f = ab.beat(); return f && [f[2], ...f.slice(6, -1)].join(); };
    check(beat() === `${CMD.COMPARE}`, 'compare: a sign of life', beat());
    report(0, 0, 0, 0, 0); check(beat() === `${CMD.COMPARE},1,0`, 'compare: the device has given up: begins again with what runs', beat());

    c.sent.length = 0; r = await reason(ab.stop()); check(!r && !ab.on && marks() === '0:0' && ab.beat() === null && await state() === a, 'compare: ended: what runs stays', [r, marks()]);
    await reason(ab.start()); ab.lost(); check(!ab.on && ab.beat() === null, 'compare: the connection is lost');
    c.up = () => false; r = await reason(ab.start()); c.up = () => true; check(r === 'No answer from the device' && !ab.on, 'compare: no answer', r);
}

// ── Drawings from before the sub output had two channels ──
{
    // as an older app sends it: no flag in the header
    const send = (g) => {
        const b = graphCore.pack(g); b[3] = 0;
        let crc = 0xFFFF;
        b.forEach((v, i) => { if (i !== 6 && i !== 7) { crc ^= v << 8; for (let k = 0; k < 8; k++) crc = (crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1) & 0xFFFF; } });
        b[6] = crc & 0xFF; b[7] = crc >> 8;
        const count = Math.ceil(b.length / 60);
        for (let i = 0; i < count; i++) c.send(buildFrame(CMD.SET_GRAPH, MODULE.SYSTEM, [i, count, ...b.slice(60 * i, 60 * i + 60)]));
        return c.request();
    };
    const names = (g) => graphCore.describe(g).join(' | '), wrong = [];
    const start = schemCore.factory(true);
    const cases = [
        ['with a Mono', () => {}], ['without one', g => graphCore.remove(g, 'mono')], ['from another block', g => { graphCore.remove(g, 'mono'); graphCore.connect(g, 'eq2', 'sub.eq'); }],
        ['turned', g => { graphCore.remove(g, 'mono'); g.nodes.find(n => nameOf(g, n.id) === 'sub.dynbass').flip = 3; }],
        ['a loose Mono', g => { graphCore.connect(g, 'eq1', 'sub.eq'); }], ['right before Sub Gain', g => { graphCore.connect(g, 'pre_gain', 'sub'); }],
        ['Mono further down', g => { graphCore.remove(g, 'mono'); graphCore.add(g, 'mono', 'sub.drc'); }], ['Mono in the main path', g => { graphCore.remove(g, 'mono'); graphCore.add(g, 'mono', 'comp'); graphCore.connect(g, 'mono', 'sub.eq'); }]
    ];
    for (const [name, edit] of cases) {
        const g = edited(start, edit), app = graphCore.clone(g);
        graphCore.addSubMono(app);
        await send(g);
        if (!graphCore.same(c.graph(), app)) wrong.push([name, names(c.graph()), names(app)]);
        graphCore.buildFrames(g).forEach(c.send); await c.request();
        if (!graphCore.same(c.graph(), g)) wrong.push([name, 'with the flag', names(c.graph())]);
    }
    check(!wrong.length, 'mono sub: the device and the app put the Mono block at the same place, and only into old drawings', wrong);
}

c.close();
await pause(20);
process.exit(fails ? 1 : 0);

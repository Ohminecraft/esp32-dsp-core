// The CLI of the app (cli-core.js, graph-core.js) against the commands of the firmware (cli_device.cpp).
//   node test_cli_graph.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { createCli } from '../../dsp-control-app/js/cli-core.js';
import { CMD, MODULE } from '../../dsp-control-app/js/protocol.js';
import { graphCore } from '../../dsp-control-app/js/graph-core.js';

let fails = 0;
const check = (ok, name, out) => { console.log(`${ok ? 'PASS' : 'FAIL'}  CLI: ${name}`); if (!ok) { fails++; console.log(out.map(l => '      ' + l).join('\n')); } };

let hook = null;                // collects what is printed instead of `out`, also after the command has ended
// `slow`: the answers come in portions of 10 frames, one every few ms
function connect({ filter = () => true, timeoutMs = 2000, slow = false, args = [], sound, chooseSound = async () => 'a file', lose = () => false, port = null, restarts } = {}) {
    const dev = spawn(process.argv[2], args);
    const out = [];
    const hex = (b) => Buffer.from(b).toString('hex');
    const write = (cmd, module, data = []) => dev.stdin.write(hex([cmd, module, ...data]) + '\n');
    const cli = createCli({
        print: (t) => (hook ?? out).push(t), connected: () => true, transport: () => 'serial', clear() {}, log() {}, profile() {},
        requestSync: () => write(CMD.GET_ALL_STATE, MODULE.SYSTEM),
        chooseSound, readSound: sound, restarts, savePreset: (i) => write(CMD.SAVE_PRESET, MODULE.SYSTEM, [i]), loadPreset: (i) => write(CMD.LOAD_PRESET, MODULE.SYSTEM, [i]),
        send: async (f) => {
            if (port) return port.send(Array.from(f), (b) => write(b[2], b[3], b.slice(6, -1)));
            const b = Array.from(f);
            if (lose(b)) return;
            if (b[2] === CMD.SET_GRAPH) write(CMD.SET_PARAM, MODULE.PRE_GAIN, [0, 0, 0, 0, 0]);     // a slider at the same moment
            write(b[2], b[3], b.slice(6, -1));
        }
    }, { timeoutMs });
    const line = [];
    if (slow) setInterval(() => line.splice(0, 10).forEach(f => cli.onFrame(f)), 5).unref();
    createInterface({ input: dev.stdout }).on('line', (l) => {
        const b = Buffer.from(l.trim(), 'hex');
        const frame = { cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) };
        if (!filter(frame)) return;
        if (slow) line.push(frame); else cli.onFrame(frame);
    });
    const run = async (...lines) => { out.length = 0; for (const l of lines) await cli.exec(l); return out.slice(); };
    return { run, write, cli, close: () => dev.stdin.end() };
}
const has = (out, ...parts) => parts.every(p => out.some(l => l.includes(p)));

const { run, write, cli, close } = connect();
const MAIN = 'main: in > [menu_gain] > [pre_eq] > pre_gain > comp > exciter > dynbass > dyneq > isf1 > eq1 > eq2 > lreq > drc > [post_gain] > out';
const SUB = 'sub: pre_gain > mono > sub.dynbass > sub.eq > sub.dyneq > isf2 > sub.drc > [sub] > out_sub';
let o = await run('graph');
check(has(o, MAIN, SUB) && !has(o, 'draft'), 'graph shows the factory graph', o);
o = await run('graph connect eq1 mono');
check(has(o, 'sub: eq1 > mono > sub.dynbass', 'draft'), 'connect: another sub source, as a draft', o);
o = await run('graph revert'); check(has(o, MAIN, SUB) && !has(o, 'draft'), 'the draft changes nothing on the device', o);
o = await run('graph connect eq1 mono', 'graph apply'); o = await run('graph'); check(has(o, 'sub: eq1 > mono') && !has(o, 'draft'), 'apply', o);
o = await run('graph remove exciter', 'graph remove isf1', 'graph apply'); check(has(o, 'comp > dynbass > dyneq > eq1', 'not used: exciter, isf1', 'ok'), 'remove closes the gap', o);
o = await run('get exciter', 'get comp'); check(has(o, 'Exciter') && o.filter(l => l.includes('not in the effect graph')).length === 1, 'get: marks a block that is not in the graph', o);
o = await run('graph add exciter before drc', 'graph apply', 'graph'); check(has(o, 'lreq > exciter > drc', 'not used: isf1', 'ok'), 'add in front of a block', o);

o = await run('graph cut lreq exciter', 'graph apply'); check(has(o, 'main: (open) > exciter', 'exciter: nothing is connected to its input'), 'open input: refused by name', o);
o = await run('graph revert'); check(has(o, 'lreq > exciter > drc') && !has(o, 'draft:'), 'revert', o);
o = await run('graph connect lreq comp', 'graph apply', 'graph revert'); check(has(o, 'refused the graph', ': loop'), 'loop refused', o);
o = await run('graph connect eq2 sub.eq', 'graph apply', 'graph'); check(has(o, 'ok', 'sub: eq2 > sub.eq > sub.dyneq', 'not used: isf1, sub.dynbass, mono'), 'sub straight from a stereo block', o);
o = await run('graph add mono before sub.eq', 'graph apply', 'graph'); check(has(o, 'ok', 'sub: eq2 > mono2 > sub.eq'), 'and with a mono block again', o);
o = await run('graph remove mono2', 'graph apply', 'graph'); check(has(o, 'ok', 'sub: eq2 > sub.eq') && !has(o, 'draft:', 'nothing'), 'taken out: the device leaves the drawing as it is', o);
o = await run('graph remove pre_eq'); check(has(o, 'pre_eq is fixed'), 'fixed block stays', o);
o = await run('graph add eq1'); check(has(o, 'eq1 is in the graph already') && !has(o, 'draft'), 'no second copy of a block', o);
o = await run('graph connect foo drc', 'graph connect out drc', 'graph connect eq1 in', 'graph cut eq1 comp', 'graph bla');
check(o.length >= 5 && !has(o, 'draft') && !has(o, 'internal error'), 'wrong lines are refused', o);

o = await run('graph remove dynbass'); write(CMD.SET_GRAPH, MODULE.SYSTEM); o = await run('graph');
check(has(o, MAIN, SUB, 'draft was dropped'), 'graph changed elsewhere (preset): the draft is dropped', o);
o = await run('graph move drc before comp', 'graph apply', 'graph'); check(has(o, 'pre_gain > drc > comp', 'ok'), 'move', o);
o = await run('graph remove drc', 'graph apply', 'graph factory'); check(has(o, MAIN, SUB, 'ok'), 'factory', o);
o = await run('graph remove eq2', 'graph remove eq2', 'graph add eq2 before lreq', 'graph apply', 'graph apply'); check(has(o, MAIN, 'nothing to apply'), 'out and back in', o);
o = await run('chain'); check(has(o, 'unknown command "chain"'), 'no chain command', o);
check(cli.complete('graph a').join() === 'add,apply' && cli.complete('graph remove sub.e').join() === 'sub.eq', 'completion', [cli.complete('graph a').join(), cli.complete('graph remove sub.e').join()]);

// ── Added blocks ──
o = await run('graph add eq before drc'); check(has(o, 'eq3', 'lreq > eq3 > drc', 'draft'), 'a new EQ gets the next number', o);
o = await run('get eq3'); check(has(o, 'unknown group "eq3"'), 'it exists on the device after apply only', o);
o = await run('graph apply', 'get'); check(has(o, 'ok', 'lreq > eq3 > drc') && o.some(l => l.startsWith('groups:') && l.includes(' eq3')), 'apply: the new block is in the list of groups', o);
o = await run('set eq3.b1 type=hp freq=40 q=0.7 on', 'enable eq3', 'get eq3');
check(has(o, 'ok  eq3.b1.type = hp', 'ok  eq3.b1.freq = 40 Hz', 'ok  eq3.enable = on', 'Parametric EQ 3', 'ENABLED', 'eq3.b1  on   hp  40 Hz'), 'set, enable, get', o);
o = await run('graph'); check(has(o, 'cpu: ') && o.some(l => l.startsWith('cpu: ') && / eq3 [\d.]+/.test(l)), 'graph shows what the blocks need', o);
o = await run('graph move eq3 before comp', 'graph apply', 'get eq3'); check(has(o, 'pre_gain > eq3 > comp', 'ENABLED', 'eq3.b1  on   hp  40 Hz'), 'move: the block keeps its settings', o);
o = await run('graph remove eq3', 'graph add eq before comp', 'graph apply', 'get eq3'); check(has(o, 'pre_gain > eq3 > comp', 'disabled', 'all 10 bands off'), 'removed and a new one added: factory values', o);
o = await run('graph remove eq2', 'graph add eq before comp', 'graph add eq before comp', 'graph add drc9 before sub', 'graph apply');
check(has(o, 'eq3 > eq2 > eq4 > comp', 'sub.drc > drc9 > [sub]', 'ok'), 'an unused built-in block first; a number of your own', o);
o = await run('graph add drc9', 'graph add eq0', 'graph add foo', 'graph add constructor', 'graph add vbass', 'graph add gain7 behind drc', 'graph move eq3 comp', 'graph move in before drc', 'graph move eq3 before eq3');
check(o.length >= 9 && has(o, 'unknown block "constructor"', 'unknown block "vbass"') && !has(o, 'draft') && !has(o, 'internal error'), 'wrong lines are refused', o);

// Preset with added blocks
o = await run('set drc9 mode=2band fc1=300', 'set drc9.high.threshold -21', 'save 2', 'graph factory', 'get drc9'); check(has(o, 'preset 2 saved', 'unknown group "drc9"'), 'saved with added blocks', o);
o = await run('load 2', 'graph', 'get drc9'); check(has(o, 'preset 2 loaded', 'eq3 > eq2 > eq4 > comp', 'sub.drc > drc9', 'drc9.mode = 2band', 'drc9.fc1 = 300 Hz') && o.some(l => l.startsWith('drc9.high') && l.includes('threshold=-21')), 'loaded: blocks and values are back', o);
o = await run('graph remove eq4', 'graph remove eq3', 'graph apply', 'get'); check(has(o, 'pre_gain > eq2 > comp') && !o.some(l => l.startsWith('groups:') && /eq[34]/.test(l)), 'removed blocks are gone from the groups', o);

// Every parameter that the help shows, on every type of block: the value read back is the one that was set
const value = (spec) => {
    if (spec === 'on|off') return 'on';
    if (spec.includes('|') && !spec.startsWith('auto')) return spec.split('|').includes('3band') ? '3band' : spec.split(/[| ]/)[1];
    const [, a, b] = spec.match(/(-?[\d.]+)\.\.(-?[\d.]+)/);
    return String(Math.round((Number(a) + Number(b)) / 2));
};
const paths = (l) => {
    const m = l.match(/^(\S+(?:, \S+)*) {3}(\S.*)$/);
    return !m || m[2].startsWith('(') ? [] : m[1].split(', ').map(p => [p.replace(/<(full\|)?low\|mid\|high>/, 'mid').replace(/p1\.\.p10/, 'p1').replace(/b(\d)\.\.b\d+/, 'b2').replace(/k2\.\.k5/, 'k5').replace(/in1\.\.in4/, 'in2'), value(m[2])]);
};
async function everyParameter(name, title) {
    const all = (await run(`help ${name}`)).flatMap(paths);
    const bad = [];
    for (const [path, v] of all) {
        if (/\.(slope|ripple)$/.test(path)) await run(`set ${path.replace(/\.\w+$/, '.type')} lp_cheb`);        // only some filters have them
        let r = await run(`set ${path} ${v}`);
        if (has(r, 'warning: ')) r = await run('yes');              // a constant of the algorithm
        if (!r.some(l => l.startsWith(`ok  ${path} = `))) bad.push(`${path} ${v}: ${r.join(' / ')}`);
    }
    check(all.length >= 2 && !bad.length, `${title}: ${all.length} parameters`, bad);
}
await run('graph factory');
const TYPES = { gain: 'gain1', eq: 'eq3', comp: 'comp2', exciter: 'exciter2', dynbass: 'dynbass2', dyneq: 'dyneq2', isf: 'isf3', lreq: 'lreq2', drc: 'drc2', bassenh: 'bassenh1', dcblock: 'dcblock1', limiter: 'limiter1', delay: 'delay1', xover: 'xover1', loudness: 'loudness1', leveler: 'leveler1', width: 'width1' };
o = await run(...Object.keys(TYPES).map(t => `graph add ${t} before drc`), 'graph apply');
check(has(o, 'ok', 'lreq > ' + Object.values(TYPES).join(' > ').replace('xover1', 'xover1.high') + ' > drc'), 'one of every type', o);
for (const [t, name] of Object.entries(TYPES)) await everyParameter(name, `new ${t}`);
for (const name of ['pre_gain', 'pre_eq', 'comp', 'exciter', 'dynbass', 'dyneq', 'isf1', 'eq2', 'lreq', 'eq_left', 'eq_right', 'drc', 'post_gain',
                    'sub', 'sub.dynbass', 'sub.eq', 'sub.dyneq', 'sub.isf', 'sub.drc']) await everyParameter(name, name);
o = await run('set gain1 mono=off invert=on', 'get gain1'); check(has(o, 'gain1.mono = off', 'gain1.invert = on'), 'mono and invert are two parameters', o);
o = await run('set lreq2.right.b3 gain=-4', 'get lreq2'); check(has(o, 'ok  lreq2.right.b3.gain = -4 dB', 'lreq2.right.b3  on ') && !o.some(l => l.startsWith('lreq2.left.b3')), 'left and right are apart', o);

// Filters with a slope: only some have one, or a ripple, and that in place of the Q
o = await run('set eq3.b1 slope=24 freq=80 type=lp_bw on', 'set eq3.b2 ripple=1.5 type=hp_cheb slope=48 freq=30', 'set eq3.b3 type=ap freq=90 q=0.5', 'set eq3.b4 type=lp_bessel', 'get eq3');
check(has(o, 'ok  eq3.b1.type = lp_bw', 'ok  eq3.b1.slope = 24', 'eq3.b1  on   lp_bw  80 Hz  24 dB/oct', 'eq3.b2  on   hp_cheb  30 Hz  48 dB/oct  ripple 1.5 dB', 'eq3.b3  on   ap  90 Hz  q 0.5', 'eq3.b4  on   lp_bessel  1000 Hz  12 dB/oct'), 'slope: in one line with the type, in any order', o);
o = await run('set eq3.b1 type=lp_cheb', 'set eq3.b2 type=lp', 'get eq3.b1', 'get eq3.b2');
check(has(o, 'lp_cheb  80 Hz  24 dB/oct  ripple 0.5 dB') && o.some(l => /eq3\.b2  on   lp  30 Hz  0 dB  q 0\.707/.test(l)), 'slope: another type keeps the slope if it has one, the ripple is no Q', o);
o = await run('set eq3.b2 slope=24', 'set eq3.b1 q=2', 'set eq3.b4 ripple=1', 'set eq3.b1 slope=18', 'set eq3.b1 ripple=4', 'set eq3.b5 type=pk slope=24', 'set dyneq2.low.b1 type=lp_bw slope=24', 'set isf3.p1.b1 type=lp_bw slope=24', 'get eq3.b1', 'get eq3.b5');
check(has(o, 'eq3.b2.slope: lp has no slope, these have one: lp_bw hp_bw', 'eq3.b1.q: lp_cheb has no q', 'eq3.b4.ripple: lp_bessel has no ripple, these have one: lp_cheb hp_cheb', 'eq3.b1.slope: expected 12, 24, 36, 48', 'eq3.b1.ripple: 4 is outside 0.1..3 dB', 'eq3.b5.slope: pk has no slope',
              'dyneq2.low.b1.slope: a band in here always has 12 dB/oct', 'isf3.p1.b1.slope: a band in here', 'lp_cheb  80 Hz  24 dB/oct  ripple 0.5 dB', 'eq3.b5  off  pk') && !o.some(l => l.startsWith('ok')), 'slope: what a filter does not have is refused', o);
o = await run('set dyneq2.high.b2 type=hp_bw freq=60', 'set isf3.p1.b2 type=lp_cheb ripple=2 freq=1000', 'set lreq2.left.b1 type=hp_bessel slope=36 freq=25', 'save 3', 'graph factory', 'load 3', 'get dyneq2', 'get isf3', 'get lreq2', 'get eq3');
check(has(o, 'dyneq2.high.b2  on   hp_bw  60 Hz  12 dB/oct', 'isf3.p1.b2  on   lp_cheb  1000 Hz  12 dB/oct  ripple 2 dB', 'lreq2.left.b1  on   hp_bessel  25 Hz  36 dB/oct', 'eq3.b1  on   lp_cheb  80 Hz  24 dB/oct  ripple 0.5 dB'), 'slope: in the other blocks with an EQ, and back with the preset', o);

// Biquad or state-variable filters
o = await run('set eq2.filter=biquad drc.filter=svf eq_left.filter=biquad eq_right.filter=svf', 'get eq2.filter', 'get drc', 'get lreq.filter');
check(has(o, 'ok  eq2.filter = biquad', 'eq2.filter = biquad', 'drc.filter = svf', 'drc.mode = ', 'lreq.filter = svf'), 'filter: set and shown, the last word counts for the two sides of a block', o);
o = await run('set comp.filter svf', 'set pre_gain.filter svf', 'get comp.filter', 'set eq2.filter df1', 'get comp', 'help comp', 'help sub');
check(has(o, 'unknown parameter comp.filter', 'unknown parameter pre_gain.filter', 'expected biquad, svf, got "df1"') && !o.some(l => /filter = /.test(l)), 'filter: only where there are some', o);
check(cli.complete('get eq2.f').join() === 'eq2.filter' && !cli.complete('get comp.f').length, 'filter: completion', [cli.complete('get eq2.f').join()]);

// The curve of the Compander
o = await run('disable comp', 'set comp threshold=-20 detector=peak', 'set comp.k2 off', 'set comp.k3 off', 'set comp.k2 level=-60 gain=-12 width=4', 'get comp', 'get comp.k1', 'get comp.k2.gain', 'get comp.k1.level');
check(has(o, 'comp.k2 was off: turned on', 'ok  comp.k2.level = -60 dB', 'ok  comp.k2.width = 4 dB', 'comp.k2  level=-60 gain=-12 width=4', 'comp.k3  off', 'comp.detector = peak', 'comp.k2.gain = -12 dB', 'comp.k1.level = -20 dB')
      && o.filter(l => /^comp\.k1  gain=\S+ width=\S+$/.test(l)).length === 2, 'compander: points of the curve', o);
o = await run('set comp.k1 level=-24.5 gain=3', 'set comp.k2 off', 'set comp.k3 level=-10 off', 'get comp.k3', 'get comp.threshold');
check(has(o, 'ok  comp.k1.level = -24.5 dB', 'ok  comp.k2.enabled = off', 'comp.k3  off', 'comp.threshold = -24.5 dB') && !has(o, 'turned on'), 'compander: the level of the first point is the threshold', o);
o = await run('set comp.k6 on', 'set comp.k2 5', 'set comp.k1 on', 'set comp.k2.freq 3', 'get comp.k0', 'set comp.k2.level.x 3', 'set exciter.k2 on', 'get comp.constructor', 'set comp.attack 0.005');
check(o.length === 9 && o.every(l => /unknown parameter|is outside 0\.01/.test(l)), 'compander: wrong lines are refused', o);
check(cli.complete('get comp.k2.').join() === 'comp.k2.enabled,comp.k2.level,comp.k2.gain,comp.k2.width' && cli.complete('set comp.k').includes('comp.k5'), 'compander: completion', cli.complete('get comp.k2.'));

// Hidden parameters
{
    const ADV = { comp2: [4, 1], drc2: [1, 1], exciter2: [2, 0], dynbass2: [8, 1], dyneq2: [1, 0], isf3: [1, 0], bassenh1: [8, 5], loudness1: [2, 9], xover1: [0, 3], leveler1: [6, 0], width1: [0, 4] }, wrong = [];     // usual ones, and constants of the algorithm
    await run('graph factory'); await run(...Object.keys(ADV).map(name => `graph add ${name} before drc`), 'graph apply');            // new blocks
    for (const [name, [usual, constant]] of Object.entries(ADV)) {
        const n = usual + constant, END = '( .+)? {3}\\(factory (.+)\\)( {3}constant)?$';
        const list = (await run(`help ${name}`)).map(l => l.match(new RegExp('^(\\S+\\.adv\\.\\S+) {3}(-?[\\d.]+)\\.\\.(-?[\\d.]+)' + END)) ?? l.match(new RegExp('^(\\S+\\.adv\\.\\S+) {3}(\\w+)\\|(\\w+)' + END))).filter(Boolean);
        if (list.filter(l => l[6]).length !== constant) wrong.push(`${name}: constants`);
        o = await run(`get ${name}.adv`);
        if (list.length !== n || o.length !== n || !list.every(([, path, , , , usual]) => o.includes(`${path} = ${usual}`))) wrong.push(name, ...o);
        for (const [, path, min, max] of list) for (const v of [min, max]) { o = await run(`set ${path} ${v}`); if (has(o, 'warning: ')) o = await run('yes'); if (o.length !== 1 || !o[0].startsWith(`ok  ${path} = ${v}`)) wrong.push(...o); }
        o = await run(`set ${name}.adv factory`, `get ${name}`); if (o.filter(l => l.startsWith(`ok  ${name}.adv.`)).length !== n || o.filter(l => l.includes('.adv.')).length !== n) wrong.push(...o);
    }
    check(!wrong.length, 'hidden: every one has the range and the factory value that the device has, and goes back to it', wrong);
}
o = await run('set bassenh1.adv gate=-100 ceiling=-6', 'set dyneq2.adv.rms 100', 'set sub.dynbass.adv.punch 50', 'get bassenh1', 'get bassenh1.adv.gate', 'get dyneq2');
check(has(o, 'ok  bassenh1.adv.gate = -100 dBFS', 'ok  dyneq2.adv.rms = 100 ms', 'ok  sub.dynbass.adv.punch = 50 %', 'dyneq2.adv.rms = 100 ms   (factory 20 ms)') && o.includes('bassenh1.adv.gate = -100 dBFS   (factory -90 dBFS)')
      && o.filter(l => l.startsWith('bassenh1.adv.')).length === 3, 'hidden: set and shown; with the block only those that are not the factory value', o);
o = await run('set bassenh1.adv.gate factory', 'set bassenh1.adv.ceiling=factory', 'set dyneq2.adv factory', 'set sub.dynbass.adv factory', 'get bassenh1.adv.gate'); check(has(o, 'ok  bassenh1.adv.gate = -90 dBFS', 'ok  bassenh1.adv.ceiling = 0 dBFS', 'ok  dyneq2.adv.rms = 20 ms') && o.at(-1) === 'bassenh1.adv.gate = -90 dBFS', 'hidden: one alone goes back, too', o);
o = await run('set dynbass.adv.foo 1', 'set dynbass.adv 5', 'set eq2.adv factory', 'set drc.adv.rms 3', 'get lreq.adv.rms', 'get isf1.adv.rms', 'get eq2.adv', 'set comp.adv.max_cut 97', 'get dynbass.adv.constructor', 'set dynbass.adv.rms.x 3', 'get dynbass.adv.rms.x', 'set dynbass.adv.rms 0', 'set dynbass.rms 3', 'set mix1.adv factory', 'set comp.threshold factory', 'set dynbass.adv on');
check(o.length === 16 && o.every(l => /unknown (parameter|group)|is outside|is not a number|^eq2\.adv: band must be|^lreq\.adv\.rms: use lreq\.left/.test(l)), 'hidden: wrong lines are refused', o);
o = await run('help bassenh1', 'help eq2', 'help'); check(has(o, 'bassenh1.adv.gate   -120..-40 dBFS   (factory -90 dBFS)', 'set bassenh1.adv') && !has(o, 'eq2.adv'), 'hidden: help', o);
check(cli.complete('set bassenh1.adv.g').join() === 'bassenh1.adv.gate,bassenh1.adv.guard_release' && cli.complete('get dyneq.adv').join() === 'dyneq.adv,dyneq.adv.rms', 'hidden: completion', [cli.complete('set bassenh1.adv.g').join(), cli.complete('get dyneq.adv').join()]);
o = await run('set dynbass.adv rms=55 slope=0.5', 'save 4', 'graph factory', 'set dynbass.adv factory', 'load 4', 'get dynbass'); check(has(o, 'dynbass.adv.rms = 55 ms   (factory', 'dynbass.adv.slope = 0.5   (factory 1)'), 'hidden: come back with the preset', o);

o = await run('set drc.adv.measure exact', 'set comp.adv.measure exact', 'set drc.adv.measure 2', 'get drc.adv', 'get comp'); check(has(o, 'ok  drc.adv.measure = exact', 'ok  comp.adv.measure = exact', 'drc.adv.measure = exact   (factory classic)', 'comp.adv.measure = exact   (factory classic)') && o.some(l => /drc\.adv\.measure: /.test(l)), 'the exact level measurement is set by name', o);
o = await run('set drc.adv factory', 'set comp.adv factory', 'get drc'); check(!has(o, 'exact'), 'and goes back to the classic one', o);

// Constants of the algorithms: first a warning, and nothing is sent until somebody has said yes to it
{
    const c = connect(), knee = 'bassenh1.adv.knee';
    await c.run('graph add bassenh before drc', 'graph apply');
    o = await c.run(`set ${knee} 500`); check(o.length === 2 && o[0].startsWith(`warning: ${knee} is a constant of the algorithm (now 1930, factory 1930): `) && /\byes\b/.test(o[1]), 'constant: a warning comes first', o);
    o = await c.run(`get ${knee}`, 'yes', `get ${knee}`); check(o[0] === `${knee} = 1930` && /nothing/.test(o[1]) && o[2] === `${knee} = 1930`, 'constant: any other line drops it, and nothing was changed', o);
    o = await c.run('set bassenh1.adv knee=500 gate=-80 floor=0.2', 'yes', 'yes'); check(o.filter(l => l.startsWith('warning: ')).length === 2 && has(o, `ok  ${knee} = 500`, 'ok  bassenh1.adv.gate = -80 dBFS', 'ok  bassenh1.adv.floor = 0.2') && /nothing/.test(o.at(-1)), 'constant: yes sends the whole line, once', o);
    o = await c.run(`set ${knee} 600`); check(o.join() === `ok  ${knee} = 600`, 'constant: warned once for each', o);
    o = await c.run('set bassenh1.adv.raise_time 5'); check(o[0]?.startsWith('warning: bassenh1.adv.raise_time ') && !has(o, 'ok  '), 'constant: another one has its own warning', o);
    o = await c.run('set bassenh1.adv factory', 'set bassenh1.adv.change 10', 'set bassenh1.adv.gate -95'); check(!has(o, 'warning') && o.filter(l => l.startsWith('ok  ')).length === 15, 'constant: no warning on the way back, nor for the other hidden parameters', o);
    o = await c.run('set bassenh1.adv.change 5000', 'set bassenh1.adv.change x', 'set bassenh1.adv change=5 foo=1', 'yes'); check(o.length === 4 && !has(o, 'warning') && has(o, 'is outside', 'is not a number', 'unknown parameter'), 'constant: a wrong value is refused before the warning', o);
    o = await c.run('set xover.adv.lr24_q 1', 'graph add xover before drc', 'graph apply', 'set xover1.adv.lr24_q 1', 'YES', 'get xover1'); check(has(o, 'warning: xover1.adv.lr24_q', 'ok  xover1.adv.lr24_q = 1', 'xover1.adv.lr24_q = 1   (factory 0.707)'), 'constant: Q of a crossover', o);
    o = await c.run('help'); check(has(o, 'yes  '), 'constant: help', o);
    c.close();
    const old = connect({ filter: (f) => !(f.cmd === CMD.SET_PARAM && f.data[0] >= 0x58) });     // firmware 2.0
    o = await old.run('get dynbass.adv', 'set dynbass.adv factory'); check(o.length === 16 && has(o, 'dynbass.adv.rms = 20 ms', 'ok  dynbass.adv.ceiling'), 'constant: older firmware goes on with those that it has', o);
    o = await old.run('get dynbass.adv.zone_gap', 'set dynbass.adv.zone_gap 2'); check(o.length === 2 && o.every(l => l.startsWith('this firmware has no dynbass.adv.zone_gap')), 'constant: older firmware has none', o);
    old.close();
}

// A crossover: an output for each band
await run('graph factory');
o = await run('graph add xover before post_gain'); check(has(o, 'drc > xover1.high > [post_gain]'), 'crossover: in front of the main output it gives the highs', o);
o = await run('graph connect xover1.low sub', 'graph apply', 'graph'); check(has(o, 'sub: xover1.low > [sub]', 'ok  graph in use', 'drc > xover1.high > [post_gain]'), 'crossover: the low band goes to the sub', o);
o = await run('graph connect xover1 sub', 'graph connect xover1.foo sub', 'graph connect comp.low sub', 'graph connect xover2.low sub', 'graph cut xover1.mid sub'); check(o.length === 5 && /^xover1 has several outputs: xover1\.low, xover1\.mid, xover1\.high$/.test(o[0]) && /unknown block "xover1\.foo"/.test(o[1]) && /unknown block "comp\.low"/.test(o[2]) && /xover2 is not in the graph/.test(o[3]) && /no wire from xover1\.mid/.test(o[4]), 'crossover: wrong lines are refused, and say what it has', o);
o = await run('graph add mix before post_gain', 'graph connect xover1.mid mix1', 'graph connect xover1.high mix1', 'graph connect xover1.low mix1'); check(has(o, 'mix1.in2: xover1.mid > mix1', 'mix1.in3: xover1.low > mix1') && !has(o, 'mix1.in4'), 'crossover: into a mixer, each output once', o);
o = await run('graph cut xover1 mix1', 'graph revert'); check(has(o, 'mix1: (open)') || has(o, '(open) > mix1') || !has(o, 'there is no wire'), 'crossover: cut without the name of an output takes any of its wires', o);
o = await run('get xover1'); check(has(o, 'ENABLED', 'xover1.ways = 2', 'xover1.link = on', 'xover1.f1 = 80 Hz', 'xover1.type1 = lr24', 'xover1.low  gain=0 invert=off'), 'crossover: how a new one is set', o);
o = await run('set xover1 f1=100 type1=lr48', 'get xover1.f1_hi', 'get xover1.type1_hi', 'set xover1.low gain=-3 invert=on', 'get xover1.low', 'set xover1.low on', 'set xover1.filter svf'); check(has(o, 'xover1.f1_hi = 100 Hz', 'xover1.type1_hi = lr48', 'ok  xover1.low.gain = -3 dB', 'ok  xover1.low.invert = on', 'xover1.low  gain=-3 invert=on', 'unknown parameter xover1.low', 'ok  xover1.filter = svf'), 'crossover: with link both edges of a point are one, and the bands have a gain', o);
o = await run('set xover1 ways=3 link=off f1=200 f1_hi=300 f2=2500 type2=bessel24', 'get xover1'); check(has(o, 'xover1.ways = 3', 'xover1.f1 = 200 Hz', 'xover1.f1_hi = 300 Hz', 'xover1.f2 = 2500 Hz', 'xover1.type2 = bessel24', 'xover1.f2_hi = 3000 Hz') && !has(o, '!!'), 'crossover: without link every edge has its own', o);
check(cli.complete('graph connect xover1.').join() === 'xover1.low,xover1.mid,xover1.high' && cli.complete('get xover1.low.').join() === 'xover1.low.gain,xover1.low.invert', 'crossover: completion', [cli.complete('graph connect xover1.').join(), cli.complete('get xover1.low.').join()]);
o = await run('help xover1', 'help graph'); check(has(o, 'xover1.type1   lr12|lr24|lr48|bw12|bw18|bw24|bessel12|bessel24', 'xover1.<low|mid|high>.gain   -24..24 dB', 'graph connect <crossover>.<low|mid|high>'), 'crossover: help', o);
o = await run('graph remove xover1', 'graph apply'); check(has(o, 'drc > [post_gain]', 'sub: drc > [sub]'), 'crossover: taken out, what fed it goes to where its bands went', o);

// Names
await run('graph factory');
o = await run('graph name sub.eq "Loa siêu  trầm"', 'graph name drc Chống vỡ Loa'); check(has(o, 'names: sub.eq = Loa siêu trầm', 'names: drc = Chống vỡ Loa, sub.eq = Loa siêu trầm', 'draft'), 'name: shown with the graph', o);
o = await run('graph apply', 'graph', 'get sub.eq', 'get sub.eq.pregain'); check(has(o, 'ok  graph in use', 'names: drc = Chống vỡ Loa', '# Sub EQ "Loa siêu trầm"') && !has(o, 'draft'), 'name: on the device', o);
o = await run('graph name drc', 'graph apply'); check(o.some(l => l === 'names: sub.eq = Loa siêu trầm') && !has(o, 'drc ='), 'name: without a text it is gone', o);
o = await run('graph name', 'graph name foo a', 'graph name in a'); check(has(o, 'usage: graph', 'unknown block "foo"', 'in keeps its name') && !has(o, 'draft', 'internal'), 'name: wrong lines are refused', o);
check(cli.complete('graph n').join() === 'name' && cli.complete('graph name sub.e').join() === 'sub.eq' && !cli.complete('graph name sub.eq d').length, 'name: completion', [cli.complete('graph n').join()]);

// Mixers
await run('graph factory');
o = await run('graph add mix before drc', 'graph connect comp mix1', 'graph add eq before mix1.in2');
check(has(o, 'main: in > [menu_gain] > [pre_eq] > pre_gain > comp > exciter > dynbass > dyneq > isf1 > eq1 > eq2 > lreq > mix1 > drc > [post_gain] > out', 'mix1.in2: comp > eq3 > mix1', 'levels: mix1.in1 -6 dB, mix1.in2 -6 dB', 'draft'), 'mixer: a parallel branch', o);
o = await run('get mix1'); check(has(o, 'unknown group "mix1"'), 'mixer: on the device after apply only', o);
o = await run('graph apply', 'get', 'get mix1'); check(has(o, 'ok', '# Mixer 1', 'mix1.in1  gain=-6 dB  invert=off  sync=on  from lreq', 'mix1.in2  gain=-6 dB  invert=off  sync=on  from eq3') && o.some(l => l.startsWith('groups:') && / mix1( |$)/.test(l)), 'mixer: applied', o);
o = await run('set mix1.in2 gain=-3.5 invert=on', 'set mix1.in1 off', 'get mix1', 'get mix1.in2.gain', 'graph');
check(has(o, 'ok  mix1.in2.gain = -3.5 dB', 'ok  mix1.in2.invert = on', 'ok  mix1.in1.enabled = off', 'mix1.in1  off', 'mix1.in2.gain = -3.5 dB', 'levels: mix1.in1 off, mix1.in2 -3.5 dB inverted') && !has(o, 'draft'), 'mixer: inputs are set at once', o);
o = await run('set mix1.in2 sync=off', 'get mix1.in2', 'graph', 'set mix1.in2.sync on', 'graph'); check(has(o, 'ok  mix1.in2.sync = off', 'mix1.in2  gain=-3.5 dB  invert=on  sync=off  from eq3', 'mix1.in2 -3.5 dB inverted without sync', 'ok  mix1.in2.sync = on') && !o.at(-1).includes('sync') && !has(o, 'draft'), 'mixer: an input that does not wait for the others', o);
o = await run('graph add comp before drc', 'set mix1.in1 on', 'graph'); check(has(o, 'mix1 > comp2 > drc', 'levels: mix1.in1 -6 dB, mix1.in2 -3.5 dB inverted', 'draft:') && !has(o, 'dropped'), 'mixer: a draft stays when an input is set', o);
o = await run('graph revert', 'set mix1.in3 gain=0', 'set mix1.in2 gain=30', 'set mix1.gain 3', 'set mix1.in2.freq 3', 'enable mix1', 'set mix1 on', 'get mix1.in4', 'get mix1.in7', 'set mix1.in1.gain.x 1', 'set mix1.filter svf');
check(o.length >= 10 && has(o, 'nothing is connected to mix1.in3', 'outside -60..24 dB', 'unknown parameter mix1.gain', 'unknown parameter mix1.in2.freq') && !o.some(l => l.startsWith('ok') || l.includes('internal')), 'mixer: wrong lines are refused', o);
await everyParameter('mix1', 'mixer');
o = await run('graph cut lreq mix1.in1', 'graph connect isf1 mix1.in1', 'graph remove mix1', 'graph apply'); check(has(o, 'isf1 > drc', 'ok', 'not used: eq1, eq2, lreq, eq3'), 'mixer: removed, its first input goes on', o);
await run('graph factory'); await run('graph add mix before drc', 'graph connect comp mix1', 'graph apply', 'get');
check(cli.complete('set mix1.in2.').join() === 'mix1.in2.enabled,mix1.in2.gain,mix1.in2.invert,mix1.in2.sync' && cli.complete('graph add eq before mix1').join() === 'mix1,mix1.in1,mix1.in2' && cli.complete('graph add mi').join() === 'mix', 'mixer: completion', [cli.complete('set mix1.in2.').join(), cli.complete('graph add eq before mix1').join()]);
o = await run('set mix1.in2 gain=-9 invert=on sync=off', 'save 3', 'graph factory', 'load 3', 'get mix1'); check(has(o, 'mix1.in2  gain=-9 dB  invert=on  sync=off  from comp'), 'mixer: comes back with the preset', o);

// More than the device can hold
await run('graph factory');
o = await run(...Array(19).fill('graph add isf before drc'), 'graph apply', 'graph factory');
check(!has(o, 'refused'), 'many blocks that keep their tables in the PSRAM', o);
const small = connect({ args: ['small'] });
o = await small.run(...Array(19).fill('graph add isf before drc'), 'graph apply', 'graph revert');
check(o.some(l => /refused the graph: isf\d+: not enough memory/.test(l)), 'no memory: refused, with the block', o);
small.close();

// ── AT commands ──
const pause = (ms) => new Promise(r => setTimeout(r, ms));
let seen = [];
const print = async (line, ms) => { seen = []; hook = seen; await run(line); await pause(ms ?? 60); hook = null; return seen; };
o = await print('atcmd AT+NAME=My  Speaker 1');
check(o.join('|') === 'AT: got AT+NAME=My  Speaker 1|AT: OK', 'atcmd: sent as it was typed, every line that comes back is shown', o);
o = await print('ATCMD   AT+NAME=Loa phòng khách');
check(o.join('|') === 'AT: got AT+NAME=Loa phòng khách|AT: OK', 'atcmd: letters of more than one byte', o);
const longAt = 'AT+LONG=' + 'x1234567'.repeat(20);
o = await print(`atcmd ${longAt}`); check(o[0] === `AT: got ${longAt}`, 'atcmd: longer than a frame', o);
o = await print('atcmd AT+CTRL'); check(o.join('|') === 'AT: a\\x01z', 'atcmd: control characters can be seen', o);
o = await print('atcmd AT+PROMPT', 300); check(o.join('|') === 'AT: ready>', 'atcmd: a reply without the end of a line', o);
o = await print('atcmd AT+SILENT'); check(o.length === 1 && /no answer/.test(o[0]) && !o[0].startsWith('AT:'), 'atcmd: no answer from the module is said', o);
o = await print('atcmd'); check(o.length === 1 && /usage: atcmd/.test(o[0]), 'atcmd: needs a command', o);
seen = []; hook = seen;
cli.onFrame({ cmd: CMD.BT_AT_RX, moduleId: MODULE.SYSTEM, data: Uint8Array.from([0, ...Buffer.from('+CONN\r')]) });
cli.onFrame({ cmd: CMD.BT_AT_RX, moduleId: MODULE.SYSTEM, data: Uint8Array.from([0, ...Buffer.from('\n')]) });
await pause(10); hook = null; check(seen.join('|') === 'AT: +CONN', 'what the module sends by itself is shown too', seen);
o = await run('help'); check(has(o, 'atcmd <AT command>'), 'help lists atcmd', o);
o = await run('help atcmd'); check(o.length && o.every(l => l.startsWith('atcmd')), 'help atcmd', o);
check(cli.complete('at').join() === 'atcmd' && !cli.complete('atcmd e').length, 'completion of atcmd', [cli.complete('at').join(), cli.complete('atcmd e').join()]);
close();
const noAt = connect({ filter: (f) => { if (f.cmd === CMD.REPORT_BT_AT) f.data = Uint8Array.of(0); return f.cmd !== CMD.BT_AT_RX; } });
o = await noAt.run('atcmd AT'); check(o.length === 1 && has(o, 'USING_AT_COMMAND_FOR_BT'), 'atcmd: firmware without the passthrough', o);
noAt.close();

// Names when another program numbered the blocks badly: no number, one of a built-in block, one twice
{
    const eq = (id, num) => ({ id, kind: graphCore.TYPE.EQ, x: 0, y: 0, num });
    const names = graphCore.blockNames({ nodes: [eq(MODULE.EQ_DSP_1, 0), eq(0x20, 0), eq(0x21, 2), eq(0x22, 3), eq(0x23, 4), eq(0x24, 4)], wires: [] });
    check(names.join() === 'eq1,eq_x20,eq2_x21,eq3,eq4_x23,eq4_x24', 'every block has a name of its own', names);
}

const slow = connect({ timeoutMs: 150, slow: true });
const t0 = Date.now();
o = await slow.run('get eq1'); check(has(o, 'Parametric EQ 1') && Date.now() - t0 > 200, `a state dump that takes longer than the timeout (${Date.now() - t0} ms)`, o);
slow.close();

// The Schematic tab asks for the list of blocks all the time: that is no sign of an answer
const dead = connect({ timeoutMs: 200, filter: (f) => f.cmd === CMD.REPORT_BLOCKS });
const polls = setInterval(() => dead.write(CMD.GET_BLOCKS, MODULE.SYSTEM), 30);
const t1 = Date.now();
o = await Promise.race([dead.run('get eq1'), new Promise(r => setTimeout(() => r(['still waiting']), 1500))]);
check(has(o, 'no answer') && Date.now() - t1 < 1000, `gives up although lists of blocks come in (${Date.now() - t1} ms)`, o);
clearInterval(polls);
dead.close();

const noSvf = connect({ filter: (f) => !(f.cmd === CMD.SET_PARAM && f.data[0] === 0x40) });
o = await noSvf.run('get eq1', 'set eq1.filter svf'); check(has(o, 'Parametric EQ 1', 'this firmware has no eq1.filter') && !o.some(l => /filter = /.test(l)), 'filter: older firmware has none', o);
noSvf.close();

const receiver = graphCore.createReceiver;
graphCore.createReceiver = () => { const r = receiver(); return { push: (d) => { const g = r.push(d); if (g) g.canSlope = false; return g; } }; };
const noSlope = connect();
o = await noSlope.run('set eq1.b1 type=lp_bw slope=24', 'set isf1.p1.b1 type=ap', 'set eq1.b1 type=lp1', 'get eq1');
check(has(o, 'eq1.b1.type: this firmware has no lp_bw (update the firmware)', 'isf1.p1.b1.type: this firmware has no ap', 'ok  eq1.b1.type = lp1', 'eq1.b1  on   lp1'), 'slope: older firmware has none of the new filters', o);
noSlope.close();
graphCore.createReceiver = receiver;

const noAdv = connect({ filter: (f) => !(f.cmd === CMD.SET_PARAM && f.data[0] >= 0x50) });
o = await noAdv.run('get dynbass', 'get dynbass.adv', 'get dynbass.adv.rms', 'set dynbass.adv.rms 30', 'set dynbass.adv factory');
check(has(o, 'dynbass.cutoff = ') && o.filter(l => l.includes('adv')).length === 4 && o.slice(-4).every(l => l.startsWith('this firmware has no dynbass.adv')), 'hidden: older firmware has none', o);
noAdv.close();

const batt = connect({ args: ['battery'] });
o = await batt.run('sys'); check(has(o, 'sys.batt_cells = 5', 'sys.batt_mah = 3000 mAh', 'sys.batt_shunt = 100 mOhm'), 'battery monitor: settings are shown', o);
o = await batt.run('set sys.batt_cells 3', 'set sys batt_mah=2600 batt_shunt=10', 'sys');
check(has(o, 'ok  sys.batt_cells = 3', 'ok  sys.batt_mah = 2600 mAh', 'ok  sys.batt_shunt = 10 mOhm') && !has(o, 'refused'), 'battery monitor: set and read back', o);
o = await batt.run('set sys.batt_cells 7', 'get sys.batt_cells'); check(has(o, 'sys.batt_cells = 3') && !has(o, 'ok  '), 'battery monitor: 7 cells are refused', o);
o = await batt.run('set sys.batt_limit_v 3.75', 'set sys.batt_limit_v 4.3', 'sys'); check(has(o, 'ok  sys.batt_limit_v = 3.75 V', 'sys.batt_limit_v = 3.75 V', 'sys.batt_limit = 0 %') && o.some(l => /4\.3 is outside/.test(l)), 'battery monitor: where the limiters begin to spare it', o);
batt.close();
const noBatt = connect({ args: ['system'] });
o = await noBatt.run('sys'); check(has(o, 'sys.last_reset = brownout', 'sys.last_off = power button', 'sys.first_clock = 1800 ms after the start'), 'why it started, what switched it off, first clock', o);
check(has(o, 'sys.power_on_ms = 1000 ms', 'sys.power_off_ms = 5000 ms', 'sys.auto_off_min = 30 min'), 'power button and automatic off are shown', o);
check(has(o, 'sys.aux_level = not used (graph add aux)'), 'second input: closed while the graph does not use it', o);
noBatt.write(CMD.SYS_SET, MODULE.SYSTEM, [6, 0, 0, 0x80, 0x3f]); noBatt.write(CMD.SYS_SET, MODULE.SYSTEM, [0x85, 0, 0, 0, 0x40]);
o = await noBatt.run('sys'); check(has(o, 'sys.wifi = on   (did not start: not enough memory)'), 'WiFi: switched on, but there was no room for it', o);
check(noBatt.cli.complete('graph add au').join() === 'aux' && !cli.complete('graph add au').length, 'second input: completion, if the device has one', [noBatt.cli.complete('graph add au').join(), cli.complete('graph add au').join()]);
o = await noBatt.run('graph add aux', 'graph add mix before menu_gain', 'graph connect aux mix1', 'graph apply', 'graph');
check(has(o, 'added: aux', 'ok  graph in use', 'main: in > mix1 > [menu_gain]', 'mix1.in2: aux > mix1', 'mix1.in2 -6 dB') && !has(o, 'refused'), 'second input: mixed with the first one', o);
o = await noBatt.run('set mix1.in1 off', 'set mix1.in2 gain=0', 'get mix1', 'sys'); check(has(o, 'mix1.in1  off', 'gain=0 dB', 'sys.aux_level = -23.5 dBFS'), 'second input: only this one, and its level', o);
o = await noBatt.run('graph add aux', 'graph connect comp aux', 'help graph'); check(has(o, 'aux is in the graph already', 'aux has no input') && !o.some(l => /blocks to add:.* aux/.test(l)), 'second input: only one, nothing leads to it', o);
o = await noBatt.run('save 4', 'graph factory', 'graph'); check(has(o, 'main: in > [menu_gain]') && !has(o, 'aux > mix1'), 'second input: out of the graph', o);
o = await noBatt.run('load 4', 'graph', 'get mix1'); check(has(o, 'mix1.in2: aux > mix1', 'mix1.in1  off', 'gain=0 dB'), 'second input: part of a preset', o);
o = await noBatt.run('graph factory', 'help graph'); check(o.some(l => /blocks to add:.* aux/.test(l)), 'second input: offered again', o);
o = await noBatt.run('sys', 'set sys.source aux', 'set sys source=both', 'get sys.source'); check(has(o, 'sys.source = bt', 'ok  sys.source = aux', 'sys.source = aux') && o.filter(l => l.startsWith('ok  ')).length === 1, 'source: shown and set, only what there is', o);
o = await noBatt.run('sys'); check(has(o, 'sys.enc_turn = volume', 'sys.enc_push_turn = sub', 'sys.enc_click1 = tone', 'sys.enc_click2 = source', 'sys.enc_click3 = preset', 'sys.enc_hold = mute', 'sys.enc_long = none', 'sys.at1 = AT+PLAY', 'sys.tone_db = -45 dB', 'sys.bt_vol_up = AT+VUP', 'sys.bt_vol_down = AT+VDN'), 'encoder: what each gesture does', o);
o = await noBatt.run('set sys enc_click1=at2 enc_turn=bass', 'set sys.at2 AT+NEXT 1', 'get sys.enc_click1 sys.enc_turn sys.at2'); check(has(o, 'ok  sys.enc_click1 = at2', 'ok  sys.enc_turn = bass', 'ok  sys.at2 = AT+NEXT 1') && o.includes('sys.enc_click1 = at2'), 'encoder: other actions, another AT command', o);
o = await noBatt.run('set sys enc_turn=bt_volume enc_push_turn=volume_both', 'set sys.bt_vol_up AT+VOL=+1', 'get sys.bt_vol_up'); check(has(o, 'ok  sys.enc_turn = bt_volume', 'ok  sys.enc_push_turn = volume_both') && o.includes('sys.bt_vol_up = AT+VOL=+1'), 'encoder: volume of the Bluetooth module', o);
o = await noBatt.run('set sys.enc_long wifi', 'set sys.enc_turn mute', 'get sys.enc_long'); check(!has(o, 'ok  ') && has(o, 'sys.enc_long = none', 'refused'), 'encoder: what this device cannot do is refused', o);
o = await noBatt.run('sys'); check(has(o, ...['bass', 'mid', 'treble'].flatMap(n => [`sys.${n}_min = -16 dB`, `sys.${n}_max = 16 dB`]), 'sys.step_volume = 2 dB', 'sys.step_tone = 1 dB', 'sys.step_sub = 1 dB'), 'knob: range of each tone and the steps', o);
o = await noBatt.run('set sys bass_min=-6 bass_max=9 step_volume=0.5', 'set sys.bass_min 3', 'set sys.mid_max -1', 'set sys.step_tone 0', 'set sys.step_sub 7', 'get sys.bass_min sys.step_volume', 'help sys');
check(has(o, 'ok  sys.bass_min = -6 dB', 'ok  sys.bass_max = 9 dB', 'ok  sys.step_volume = 0.5 dB', 'sys.treble_min') && o.filter(l => l.startsWith('ok  ')).length === 3 && o.includes('sys.step_volume = 0.5 dB'), 'knob: set, only what is possible', o);
o = await noBatt.run('sys defaults', 'get sys.enc_click1 sys.at2', 'help sys'); check(has(o, 'sys.enc_click1 = tone', 'sys.at2 = AT+DISB', 'sys.enc_hold', 'sys.tone_db') && !has(o, 'bt_aux'), 'encoder: sys defaults, help', o);
o = await noBatt.run('set sys power_on_ms=0 power_off_ms=3000', 'set sys.auto_off_min 0');
check(has(o, 'ok  sys.power_on_ms = 0 ms', 'ok  sys.power_off_ms = 3000 ms', 'ok  sys.auto_off_min = 0 min'), 'power button and automatic off are set', o);
o = await noBatt.run('set sys.power_off_ms 500', 'set sys.auto_off_min 1441'); check(!has(o, 'ok  '), 'power: values outside the range are refused', o);
o = await noBatt.run('set sys.batt_cells 3'); check(has(o, 'no battery monitor') && !has(o, 'ok  '), 'no battery monitor: said so', o);
noBatt.close();

// ── A line for another tab: what it prints goes there ──
const tab = connect({ args: ['system'] }), told = [];
o = await tab.run();
await Promise.all([tab.cli.exec('set sys.mute_source level', (t, c) => told.push(`${c}|${t}`)), tab.cli.exec('get sys.mute_source'), tab.cli.exec('bla', (t, c) => told.push(`${c}|${t}`)), tab.cli.exec('get sys.source')]);
o = await tab.run('get sys.source_db');
check(told.length === 2 && told[0] === 'cli-ok|ok  sys.mute_source = level' && told[1].startsWith('cli-err|unknown command') && o.length === 1 && o[0] === 'sys.source_db = -45 dB', 'a line of another tab: its output and its error go there, not that of the lines around it', [...told, ...o]);
tab.close();

// ── Sounds for switching on and off ──
const pcm = (n, seed) => Int16Array.from({ length: n }, (_, i) => Math.round(9000 * Math.sin(i * seed) + 300 * Math.sin(i * i)));
let chosen = { name: 'hello.wav', channels: 2, pcm: pcm(2 * 36000, 0.01), cut: false }, lost = 0, pieces = 0;
let seconds = 0;
const snd = connect({ args: ['system'], chooseSound: async () => chosen && 'a file', sound: async (f, s) => { seconds = s; if (chosen instanceof Error) throw chosen; return chosen; }, lose: (b) => b[2] === CMD.SOUND_DATA && ++pieces % 701 === 0 && ++lost > 0 });
o = await snd.run('sound'); check(has(o, 'startup: none', 'shutdown: none', 'connect: none', 'disconnect: none', 'source_bt: none', 'source_aux: none', 'pairing: none'), 'sound: none at first', o);
o = await snd.run('sound startup load', 'sound'); check(has(o, 'hello.wav', 'ok  startup: 0.75 s, stereo', 'startup: 0.75 s, stereo, -45 dB', 'shutdown: none') && lost >= 3, `sound: sent and stored, ${lost} lost pieces are sent again`, o);
chosen = { name: 'bye.mp3', channels: 1, pcm: pcm(24000, 0.02), cut: true };
o = await snd.run('sound shutdown load'); check(has(o, 'only the first 5 s', 'ok  shutdown: 0.5 s, mono'), 'sound: the other one', o);
o = await snd.run('sound shutdown play', 'sound startup play'); check(o.filter(l => l.includes('playing')).length === 2, 'sound: play', o);
o = await snd.run('set sys.startup_db -20', 'set sys shutdown_db=3', 'sound'); check(has(o, 'ok  sys.startup_db = -20 dB', 'startup: 0.75 s, stereo, -20 dB', 'shutdown: 0.5 s, mono, -45 dB'), 'sound: level', o);
o = await snd.run('test'); check(has(o, 'no test signal', 'test stop'), 'test: none at first', o);
o = await snd.run('test sine', 'test'); check(has(o, 'playing: sine 1000 Hz, -20 dB, out=both, at=input, 30 s left') && o.filter(l => l.startsWith('sine 1000 Hz')).length === 1, 'test: a sine through the effects', o);
o = await snd.run('test sine out=sub', 'test'); check(has(o, 'playing: sine 50 Hz, -40 dB, out=sub, at=output, 30 s left', 'has to be on') || has(o, 'the sub output has to be on'), 'test: straight to the sub', o);
o = await snd.run('enable sub', 'test sine out=sub', 'test sine freq=1.5k level=-30 out=left at=output sec=5', 'test pink', 'test sweep from=100 to=5k sec=2.5 out=right', 'test');
check(has(o, 'playing: sine 50 Hz, -40 dB, out=sub, at=output, 30 s left', 'playing: sine 1500 Hz, -30 dB, out=left, at=output, 5 s left', 'playing: pink, -20 dB, out=both, at=input, 60 s left', 'playing: sweep 100 to 5000 Hz, -20 dB, out=right, at=input, 2.5 s left') && o.filter(l => l.startsWith('sweep')).length === 1, 'test: all signals and outputs', o);
o = await snd.run('test stop', 'test'); check(has(o, 'the test signal is off', 'no test signal'), 'test: stop', o);
o = await snd.run('test bla', 'test pink freq=100', 'test sine from=100', 'test sine freq=5', 'test sine out=sub at=input', 'test pink level=-6', 'test sine level=3', 'test stop now', 'test');
check(o.filter(l => l.includes('usage: test')).length === 4 && has(o, 'freq: 5 is outside', 'only with at=output', 'up to -12 dB', 'level: 3 is outside', 'no test signal') && !has(o, 'playing'), 'test: what is wrong is refused', o);
check(snd.cli.complete('test s').join() === 'sine,sweep,stop' && snd.cli.complete('test sweep f').join() === 'from=' && snd.cli.complete('test sine out=').join() === 'out=both,out=left,out=right,out=sub', 'test: completion', [snd.cli.complete('test s').join(), snd.cli.complete('test sweep f').join()]);
chosen = null; o = await snd.run('sound startup load', 'sound'); check(has(o, 'nothing was chosen', 'startup: 0.75 s'), 'sound: no file chosen', o);
chosen = new Error('no sound'); o = await snd.run('sound startup load'); check(has(o, 'no sound') && !has(o, 'internal'), 'sound: a file that is none', o);
o = await snd.run('sound startup remove', 'sound', 'sound startup play'); check(has(o, 'ok  startup: none', 'startup: none', 'there is no startup sound', 'shutdown: 0.5 s'), 'sound: remove', o);
o = await snd.run('sound bla', 'sound startup bla'); check(o.length === 2 && o.every(l => l.startsWith('usage: sound')), 'sound: wrong words', o);
check(snd.cli.complete('sound s').join() === 'startup,shutdown,source_bt,source_aux' && snd.cli.complete('sound c').join() === 'connect' && snd.cli.complete('sound startup l').join() === 'load', 'sound: completion', [snd.cli.complete('sound s').join()]);

// ── Sounds for a Bluetooth device, and how the module is asked for it ──
chosen = { name: 'ding.wav', channels: 1, pcm: pcm(12000, 0.03), cut: true };
o = await snd.run('sound connect load', 'sound disconnect load', 'sound'); check(seconds === 5 && has(o, 'only the first 5 s', 'ok  connect: 0.25 s, mono', 'ok  disconnect: 0.25 s', 'connect: 0.25 s, mono, -45 dB'), 'Bluetooth sounds: sent and stored', o);
o = await snd.run('set sys.connect_db -4', 'set sys disconnect_db=-5', 'sound'); check(has(o, 'ok  sys.connect_db = -4 dB', 'connect: 0.25 s, mono, -4 dB', 'disconnect: 0.25 s, mono, -5 dB'), 'Bluetooth sounds: level', o);
o = await snd.run('sound source_aux load', 'set sys.source_db -6', 'sound source_aux play', 'sound source_bt play', 'sound'); check(has(o, 'ok  source_aux: 0.25 s, mono', 'ok  sys.source_db = -6 dB', 'playing the source_aux sound', 'there is no source_bt sound', 'source_aux: 0.25 s, mono, -6 dB', 'source_bt: none'), 'sounds for the source: sent, stored, level', o);
o = await snd.run('sound pairing load', 'set sys.pairing_db -3', 'set sys.pairing_s 0', 'set sys.pairing_s 301', 'sound pairing play', 'sound', 'get sys.pairing_s'); check(has(o, 'ok  pairing: 0.25 s, mono', 'ok  sys.pairing_db = -3 dB', 'ok  sys.pairing_s = 0 s', 'playing the pairing sound', 'pairing: 0.25 s, mono, -3 dB') && !has(o, 'pairing_s = 301') && o.includes('sys.pairing_s = 0 s'), 'sound for pairing: sent, stored, level, time', o);
o = await snd.run('sound pairing remove', 'help'); check(has(o, 'ok  pairing: none', 'sys.pairing_s') && snd.cli.complete('sound p').join() === 'pairing', 'sound for pairing: removed, help', o);
o = await snd.run('sound source_aux remove', 'set sys.source_db 1', 'help sys'); check(has(o, 'ok  source_aux: none', 'sys.source_db') && !has(o, 'ok  sys.source_db = 1'), 'sounds for the source: removed', o);
o = await snd.run('sys'); check(has(o, 'sys.bt_query = AT+GRBN', 'sys.bt_connected = +REMOTE_NAME', 'sys.bt_device = '), 'Bluetooth: command, text and state are shown', o);
o = await snd.run('set sys.bt_query AT+Stat=? 1', 'get sys.bt_query'); check(has(o, 'ok  sys.bt_query = AT+Stat=? 1') && o.includes('sys.bt_query = AT+Stat=? 1'), 'Bluetooth: a command with capitals, = and a space', o);
o = await snd.run('set sys bt_connected=+STAT:3', 'sys bt_query AT+X', 'get sys'); check(has(o, 'ok  sys.bt_connected = +STAT:3', 'ok  sys.bt_query = AT+X') && o.includes('sys.bt_query = AT+X'), 'Bluetooth: the other ways to write it', o);
o = await snd.run(`set sys.bt_query ${'a'.repeat(49)}`, 'set sys.bt_query', 'set sys.bt_device 1', 'get sys.bt_query'); check(!has(o, 'ok  ') && has(o, '48', 'sys.bt_query = AT+X'), 'Bluetooth: too long, nothing or read only: refused', o);
o = await snd.run('sys defaults', 'get sys.bt_query sys.bt_connected'); check(has(o, 'sys.bt_query = AT+GRBN', 'sys.bt_connected = +REMOTE_NAME'), 'Bluetooth: sys defaults', o);
check(snd.cli.complete('set sys.bt_').join() === 'sys.bt_query,sys.bt_connected,sys.bt_vol_up,sys.bt_vol_down', 'Bluetooth: completion', [snd.cli.complete('set sys.bt_').join()]);
o = await snd.run('help sys', 'help'); check(has(o, 'sys.bt_query', 'sys.connect_db', 'connect|disconnect'), 'Bluetooth: help', o);
snd.close();
const two = connect({ args: ['system'], filter: (f) => f.cmd !== CMD.SYS_TEXT_REPORT && !(f.cmd === CMD.SOUND_REPORT && f.data[0] === 0 && f.data[1] > 1) && !(f.cmd === CMD.SYS_REPORT && (f.data[0] === 16 || f.data[0] === 17 || f.data[0] === 28 || f.data[0] === 29 || f.data[0] === 0x89)) });
o = await two.run('sound', 'sys', 'sound pairing load', 'set sys.pairing_s 3', 'sound connect load', 'set sys.connect_db -3', 'set sys.bt_query AT', 'get sys.bt_query');
check(has(o, 'startup: none', 'mute_source') && !has(o, 'connect: none') && !o.some(l => l.startsWith('sys.bt_')) && !has(o, 'ok  ') && o.filter(l => l.includes('update the firmware')).length === 6, 'Bluetooth: firmware without it', o);
two.close();
const table = connect({ args: ['system'], filter: (f) => !(f.cmd === CMD.SOUND_REPORT && f.data[0] === 0 && (f.data[1] === 4 || f.data[1] === 5)) && !(f.cmd === CMD.SYS_REPORT && f.data[0] === 27) });
o = await table.run('sound', 'sound source_bt load', 'set sys.source_db -3'); check(has(o, 'disconnect: none', 'pairing: none') && !has(o, 'source_bt: none') && !has(o, 'ok  ') && o.filter(l => l.includes('second input')).length === 2, 'sounds for the source: a device without a second input', o);
table.close();

// The USB port of the ESP32-S3: what does not fit into its buffer is gone, and the control task takes one frame after another
function usbPort(size) {
    const queue = [], p = { lost: 0, most: 0, stop: () => clearInterval(timer) };
    let forward = null, frame = [];
    const timer = setInterval(() => {
        for (let k = 0; k < 8 && queue.length; k++) {
            while (queue.length) {
                frame.push(queue.shift());
                if (frame[0] !== 0xAA || (frame.length === 2 && frame[1] !== 0x55)) { frame = []; continue; }
                if (frame.length < 6 || frame.length < 7 + frame[4]) continue;
                const whole = frame; frame = [];
                if (whole.slice(2, -1).reduce((c, x) => c ^ x, 0) === whole[whole.length - 1]) { forward(whole); break; }
            }
        }
    }, 1);
    p.send = async (bytes, write) => { forward = write; for (const b of bytes) if (queue.length < size) queue.push(b); else p.lost++; p.most = Math.max(p.most, queue.length); };
    return p;
}
chosen = { name: 'usb.wav', channels: 2, pcm: pcm(2 * 24000, 0.01), cut: false };
for (const size of [4096, 256]) {
    const port = usbPort(size), dev = connect({ args: ['system'], sound: async () => chosen, port }), from = Date.now();
    o = await Promise.race([dev.run('sound startup load'), new Promise(r => setTimeout(() => r(['still sending']), 8000))]);
    check(size === 256 ? has(o, 'loses parts of the sound') : has(o, '10 %', '90 %', 'ok  startup: 0.5 s, stereo') && !port.lost, `sound: through a USB port with a buffer of ${size} bytes (${Date.now() - from} ms, ${port.lost} lost, ${port.most} at most)`, o);
    port.stop(); dev.close();
}
// Safari on the iPhone opens the window for a file only in the click itself, else nothing happens and nobody is told
let asked = 0;
const phone = connect({ args: ['system'], sound: async () => chosen, chooseSound: () => { asked++; return new Promise(() => {}); } });
await phone.run('sound');
phone.cli.exec('sound startup load');
check(asked === 1, 'sound: the file is asked for at once, not after an answer of the device', [`${asked}`]);
o = await Promise.race([phone.run('get sys.source_db'), new Promise(r => setTimeout(() => r(['waits']), 3000))]);
check(o.length === 1 && o[0] === 'sys.source_db = -45 dB', 'sound: while no file is chosen, other commands go on', o);
o = []; await phone.cli.exec('sound startup load', (t) => o.push(t), 'a file of another tab');
check(asked === 1 && has(o, 'ok  startup: 0.5 s'), 'sound: a file that another tab has asked for', o);
phone.close();
const bare = connect({ chooseSound: async () => { asked++; return null; } }); o = await bare.run('sound', 'sound startup load'); bare.close(); check(asked === 1, 'sound: no file is asked for if the device has no room for sounds', o); check(has(o, 'cannot store sounds'), 'sound: a device without room for them', o);

// The record of a crash
const crashed = connect({ args: ['crash'] });
o = await crashed.run('crash');
check(has(o, 'crash.task = ControlTask', 'crash.reason = write to a bad address (0x00000010)', 'crash.firmware = a1b2c3d4e', 'crash.at = 0x42012345 0x42000000', '0x4200000f') && !has(o, 'not the firmware'), 'crash: which task, why and where', o);
o = await crashed.run('crash forget', 'crash'); check(has(o, 'forgotten', 'no crash recorded'), 'crash forget', o);
crashed.close();
let restarted = 0;
const again = connect({ args: ['system'], restarts: () => restarted++ });
o = await again.run('reboot'); again.close(); check(has(o, 'rebooting') && restarted === 1, 'reboot: the app is told, so that it reads the settings again', o);
const sound = connect(); o = await sound.run('crash', 'crash now'); sound.close(); check(has(o, 'no crash recorded', 'usage: crash'), 'crash: nothing recorded', o);

const old = connect({ filter: (f) => f.cmd !== CMD.REPORT_GRAPH });
o = await old.run('graph', 'get eq1'); check(has(o, 'no effect graph', 'Parametric EQ 1'), 'older firmware: graph refused, the rest works', o);
old.close();
process.exit(fails ? 1 : 0);

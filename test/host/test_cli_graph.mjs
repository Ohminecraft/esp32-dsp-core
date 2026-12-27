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
function connect({ filter = () => true, timeoutMs = 2000, slow = false } = {}) {
    const dev = spawn(process.argv[2]);
    const out = [];
    const hex = (b) => Buffer.from(b).toString('hex');
    const write = (cmd, module, data = []) => dev.stdin.write(hex([cmd, module, ...data]) + '\n');
    const cli = createCli({
        print: (t) => (hook ?? out).push(t), connected: () => true, transport: () => 'serial', clear() {}, log() {}, profile() {},
        requestSync: () => write(CMD.GET_ALL_STATE, MODULE.SYSTEM),
        savePreset: (i) => write(CMD.SAVE_PRESET, MODULE.SYSTEM, [i]), loadPreset: (i) => write(CMD.LOAD_PRESET, MODULE.SYSTEM, [i]),
        send: async (f) => {
            const b = Array.from(f);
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
const MAIN = 'main: in > [menu_gain] > [pre_eq] > pre_gain > comp > exciter > dynbass > vbass > dyneq > isf1 > eq1 > eq2 > lreq > drc > [post_gain] > out';
const SUB = 'sub: pre_gain > mono > sub.dynbass > sub.vbass > sub.eq > sub.dyneq > isf2 > sub.drc > [sub] > out_sub';
let o = await run('graph');
check(has(o, MAIN, SUB) && !has(o, 'draft'), 'graph shows the factory graph', o);
o = await run('graph connect eq1 mono');
check(has(o, 'sub: eq1 > mono > sub.dynbass', 'draft'), 'connect: another sub source, as a draft', o);
o = await run('graph revert'); check(has(o, MAIN, SUB) && !has(o, 'draft'), 'the draft changes nothing on the device', o);
o = await run('graph connect eq1 mono', 'graph apply'); o = await run('graph'); check(has(o, 'sub: eq1 > mono') && !has(o, 'draft'), 'apply', o);
o = await run('graph remove exciter', 'graph remove isf1', 'graph apply'); check(has(o, 'comp > dynbass > vbass > dyneq > eq1', 'not used: exciter, isf1', 'ok'), 'remove closes the gap', o);
o = await run('get exciter', 'get comp'); check(has(o, 'Exciter') && o.filter(l => l.includes('not in the effect graph')).length === 1, 'get: marks a block that is not in the graph', o);
o = await run('graph add exciter before drc', 'graph apply', 'graph'); check(has(o, 'lreq > exciter > drc', 'not used: isf1', 'ok'), 'add in front of a block', o);

o = await run('graph cut lreq exciter', 'graph apply'); check(has(o, 'main: (open) > exciter', 'exciter: nothing is connected to its input'), 'open input: refused by name', o);
o = await run('graph revert'); check(has(o, 'lreq > exciter > drc') && !has(o, 'draft:'), 'revert', o);
o = await run('graph connect lreq comp', 'graph apply', 'graph revert'); check(has(o, 'refused the graph', ': loop'), 'loop refused', o);
o = await run('graph connect eq2 sub.eq', 'graph apply', 'graph'); check(has(o, 'ok', 'sub: eq2 > sub.eq > sub.dyneq', 'not used: isf1, sub.dynbass, sub.vbass, mono'), 'sub straight from a stereo block', o);
o = await run('graph remove pre_eq'); check(has(o, 'pre_eq is fixed'), 'fixed block stays', o);
o = await run('graph add eq1'); check(has(o, 'eq1 is in the graph already') && !has(o, 'draft'), 'no second copy of a block', o);
o = await run('graph connect foo drc', 'graph connect out drc', 'graph connect eq1 in', 'graph cut eq1 comp', 'graph bla');
check(o.length >= 5 && !has(o, 'draft') && !has(o, 'internal error'), 'wrong lines are refused', o);

o = await run('graph remove vbass'); write(CMD.SET_GRAPH, MODULE.SYSTEM); o = await run('graph');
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
o = await run('graph add drc9', 'graph add eq0', 'graph add foo', 'graph add constructor', 'graph add gain7 behind drc', 'graph move eq3 comp', 'graph move in before drc', 'graph move eq3 before eq3');
check(o.length >= 8 && has(o, 'unknown block "constructor"') && !has(o, 'draft') && !has(o, 'internal error'), 'wrong lines are refused', o);

// Preset with added blocks
o = await run('set drc9 mode=2band fc1=300', 'set drc9.high.threshold -21', 'save 2', 'graph factory', 'get drc9'); check(has(o, 'preset 2 saved', 'unknown group "drc9"'), 'saved with added blocks', o);
o = await run('load 2', 'graph', 'get drc9'); check(has(o, 'preset 2 loaded', 'eq3 > eq2 > eq4 > comp', 'sub.drc > drc9', 'drc9.mode = 2band', 'drc9.fc1 = 300 Hz') && o.some(l => l.startsWith('drc9.high') && l.includes('threshold=-21')), 'loaded: blocks and values are back', o);
o = await run('graph remove eq4', 'graph remove eq3', 'graph apply', 'get'); check(has(o, 'pre_gain > eq2 > comp') && !o.some(l => l.startsWith('groups:') && /eq[34]/.test(l)), 'removed blocks are gone from the groups', o);

// Every parameter that the help shows, on every type of block: the value read back is the one that was set
const value = (spec) => {
    if (spec === 'on|off') return 'on';
    if (spec.includes('|') && !spec.startsWith('auto')) return spec.split('|').includes('3band') ? '3band' : spec.split('|')[1];
    const [, a, b] = spec.match(/(-?[\d.]+)\.\.(-?[\d.]+)/);
    return String(Math.round((Number(a) + Number(b)) / 2));
};
const paths = (l) => {
    const m = l.match(/^(\S+(?:, \S+)*) {3}(\S.*)$/);
    return !m || m[2].startsWith('(') ? [] : m[1].split(', ').map(p => [p.replace(/<full\|low\|mid\|high>/, 'mid').replace(/p1\.\.p10/, 'p1').replace(/b(\d)\.\.b\d+/, 'b2'), value(m[2])]);
};
async function everyParameter(name, title) {
    const all = (await run(`help ${name}`)).flatMap(paths);
    const bad = [];
    for (const [path, v] of all) {
        const r = await run(`set ${path} ${v}`);
        if (!r.some(l => l.startsWith(`ok  ${path} = `))) bad.push(`${path} ${v}: ${r.join(' / ')}`);
    }
    check(all.length >= 2 && !bad.length, `${title}: ${all.length} parameters`, bad);
}
await run('graph factory');
const TYPES = { gain: 'gain1', eq: 'eq3', comp: 'comp2', exciter: 'exciter2', dynbass: 'dynbass2', vbass: 'vbass2', dyneq: 'dyneq2', isf: 'isf3', lreq: 'lreq2', drc: 'drc2' };
o = await run(...Object.keys(TYPES).map(t => `graph add ${t} before drc`), 'graph apply');
check(has(o, 'ok', 'lreq > ' + Object.values(TYPES).join(' > ') + ' > drc'), 'one of every type', o);
for (const [t, name] of Object.entries(TYPES)) await everyParameter(name, `new ${t}`);
for (const name of ['pre_gain', 'pre_eq', 'comp', 'exciter', 'dynbass', 'vbass', 'dyneq', 'isf1', 'eq2', 'lreq', 'eq_left', 'eq_right', 'drc', 'post_gain',
                    'sub', 'sub.dynbass', 'sub.vbass', 'sub.eq', 'sub.dyneq', 'sub.isf', 'sub.drc']) await everyParameter(name, name);
o = await run('set gain1 mono=off invert=on', 'get gain1'); check(has(o, 'gain1.mono = off', 'gain1.invert = on'), 'mono and invert are two parameters', o);
o = await run('set lreq2.right.b3 gain=-4', 'get lreq2'); check(has(o, 'ok  lreq2.right.b3.gain = -4 dB', 'lreq2.right.b3  on ') && !o.some(l => l.startsWith('lreq2.left.b3')), 'left and right are apart', o);

// More than the device can hold
await run('graph factory');
o = await run(...Array(19).fill('graph add isf before drc'), 'graph apply', 'graph revert');
check(o.some(l => /refused the graph: isf\d+: not enough memory/.test(l)), 'no memory: refused, with the block', o);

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

const old = connect({ filter: (f) => f.cmd !== CMD.REPORT_GRAPH });
o = await old.run('graph', 'get eq1'); check(has(o, 'no effect graph', 'Parametric EQ 1'), 'older firmware: graph refused, the rest works', o);
old.close();
process.exit(fails ? 1 : 0);

// The CLI of the app (cli-core.js, graph-core.js) against the graph code of the firmware (cli_device.cpp).
//   node test_cli_graph.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { createCli } from '../../dsp-control-app/js/cli-core.js';
import { CMD, MODULE } from '../../dsp-control-app/js/protocol.js';

let fails = 0;
const check = (ok, name, out) => { console.log(`${ok ? 'PASS' : 'FAIL'}  CLI: ${name}`); if (!ok) { fails++; console.log(out.map(l => '      ' + l).join('\n')); } };

function connect(filter = () => true) {
    const dev = spawn(process.argv[2]);
    const out = [];
    const hex = (b) => Buffer.from(b).toString('hex');
    const write = (cmd, module, data = []) => dev.stdin.write(hex([cmd, module, ...data]) + '\n');
    const cli = createCli({
        print: (t) => out.push(t), connected: () => true, transport: () => 'serial', clear() {}, log() {}, profile() {},
        requestSync: () => write(CMD.GET_ALL_STATE, MODULE.SYSTEM),
        send: async (f) => { const b = Array.from(f); write(b[2], b[3], b.slice(6, -1)); }
    }, { timeoutMs: 2000 });
    createInterface({ input: dev.stdout }).on('line', (l) => {
        const b = Buffer.from(l.trim(), 'hex');
        const frame = { cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) };
        if (filter(frame)) cli.onFrame(frame);
    });
    const run = async (...lines) => { out.length = 0; for (const l of lines) await cli.exec(l); return out.slice(); };
    return { run, write, cli, close: () => dev.stdin.end() };
}
const has = (out, ...parts) => parts.every(p => out.some(l => l.includes(p)));

const { run, write, cli, close } = connect();
const MAIN = 'main: in > [menu_gain] > [pre_eq] > pre_gain > comp > exciter > dynbass > vbass > dyneq > isf1 > eq1 > eq2 > lreq > drc > [post_gain] > out';
const SUB = 'sub: pre_eq > mono > sub.dynbass > sub.vbass > sub.eq > sub.dyneq > isf2 > sub.drc > [sub] > out_sub';
let o = await run('graph');
check(has(o, MAIN, SUB) && !has(o, 'draft'), 'graph shows the factory graph', o);
o = await run('graph connect eq1 mono');
check(has(o, 'sub: eq1 > mono > sub.dynbass', 'draft'), 'connect: another sub source, as a draft', o);
o = await run('chain'); check(has(o, 'main chain: [menu_gain] > [pre_eq] > [pre_gain] > comp'), 'the draft changes nothing on the device', o);
o = await run('graph apply', 'graph'); check(has(o, 'ok', 'sub: eq1 > mono') && !has(o, 'draft'), 'apply', o);
o = await run('chain'); check(has(o, 'graph') && !has(o, 'main chain:'), 'chain: says that the graph is not two chains', o);
o = await run('graph remove exciter', 'graph remove isf1', 'graph apply'); check(has(o, 'comp > dynbass > vbass > dyneq > eq1', 'not used: exciter, isf1', 'ok'), 'remove closes the gap', o);
o = await run('get exciter', 'get comp'); check(has(o, 'Exciter') && o.filter(l => l.includes('not in the effect graph')).length === 1, 'get: marks a block that is not in the graph', o);
o = await run('graph add exciter before drc', 'graph apply', 'graph'); check(has(o, 'lreq > exciter > drc', 'not used: isf1', 'ok'), 'add in front of a block', o);

o = await run('graph cut lreq exciter', 'graph apply'); check(has(o, 'main: (open) > exciter', 'exciter: nothing is connected to its input'), 'open input: refused by name', o);
o = await run('graph revert'); check(has(o, 'lreq > exciter > drc') && !has(o, 'draft:'), 'revert', o);
o = await run('graph connect lreq comp', 'graph apply', 'graph revert'); check(has(o, 'refused the graph', ': loop'), 'loop refused', o);
o = await run('graph connect eq2 sub.eq', 'graph apply', 'graph revert'); check(has(o, 'mono'), 'sub without the mono block: refused', o);
o = await run('graph remove pre_eq'); check(has(o, 'pre_eq is fixed'), 'fixed block stays', o);
o = await run('graph add comp'); check(has(o, 'comp is in the graph already'), 'no second copy of a block', o);
o = await run('graph connect foo drc', 'graph connect out drc', 'graph connect eq1 in', 'graph cut eq1 comp', 'graph bla');
check(o.length >= 5 && !has(o, 'draft') && !has(o, 'internal error'), 'wrong lines are refused', o);

o = await run('graph remove vbass'); write(CMD.SET_GRAPH, MODULE.SYSTEM); o = await run('graph');
check(has(o, MAIN, SUB, 'draft was dropped'), 'graph changed elsewhere (preset): the draft is dropped', o);
o = await run('chain move drc 1', 'graph'); check(has(o, 'pre_gain > drc > comp'), 'chain still works on two plain chains', o);
o = await run('graph remove drc', 'graph apply', 'graph factory'); check(has(o, MAIN, SUB, 'ok'), 'factory', o);
o = await run('graph remove eq2', 'graph remove eq2', 'graph add eq2 before lreq', 'graph apply', 'graph apply', 'chain'); check(has(o, 'eq1 > eq2 > lreq', 'main chain:', 'nothing to apply'), 'out and back in: two plain chains again', o);
check(cli.complete('graph a').join() === 'add,apply' && cli.complete('graph remove sub.e').join() === 'sub.eq', 'completion', [cli.complete('graph a').join(), cli.complete('graph remove sub.e').join()]);
close();

const old = connect((f) => f.cmd !== CMD.REPORT_GRAPH);
o = await old.run('graph', 'chain'); check(has(o, 'no effect graph', 'main chain:'), 'older firmware: graph refused, chain works', o);
old.close();
process.exit(fails ? 1 : 0);

// All presets and settings in one file and back (backup.js), against the commands of the firmware (cli_device.cpp).
//   node test_backup.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { readFileSync } from 'node:fs';
import { CMD, MODULE, buildGetAllState, buildLoadPreset, buildSavePreset, buildSetParam } from '../../dsp-control-app/js/protocol.js';
import { blockModel } from '../../dsp-control-app/js/block-model.js';
import { graphTransfer } from '../../dsp-control-app/js/graph-transfer.js';
import { createCli, cliTables } from '../../dsp-control-app/js/cli-core.js';
import { backup } from '../../dsp-control-app/js/backup.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  backup: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + (typeof more === 'string' ? more : JSON.stringify(more)).slice(0, 900)); } };
const { SYS, SYS_PARAMS } = cliTables;

function connect() {
    const dev = spawn(process.argv[2], ['battery']), c = { device: blockModel.createDevice(), online: true, loads: 0, loud: [], close: () => dev.stdin.end() };
    const said = [];
    let states = 0;
    c.send = async (f) => {
        if (!c.online) return;
        if (f[2] === CMD.LOAD_PRESET) c.loads++;
        dev.stdin.write(Buffer.from([f[2], f[3], ...f.slice(6, -1)]).toString('hex') + '\n');
        c.sent?.(f);
    };
    c.t = graphTransfer.create({ send: c.send, device: c.device, overrides: {} }, { replyMs: 600, ackMs: 300 });
    const cli = createCli({ send: c.send, print: (x) => said.push(x), connected: () => true, transport: () => 'serial', requestSync: () => c.send(buildGetAllState()), restarts() {}, log() {}, profile() {}, clear() {},
                            loadPreset: (i) => c.send(buildLoadPreset(i)), savePreset: (i) => c.send(buildSavePreset(i)) }, { timeoutMs: 1500 });
    createInterface({ input: dev.stdout }).on('line', (l) => {
        if (!c.online) return;
        const b = Buffer.from(l.trim(), 'hex'), frame = { cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) };
        cli.onFrame(frame);
        const event = c.device.onFrame(frame);
        if (event === 'state') { states++; c.loud.push(c.device.model.flat[MODULE.POST_GAIN]?.[1] === 0); }
        c.t.onFrame(frame, event);
    });
    c.cli = async (...lines) => { for (const l of lines) { said.length = 0; await cli.exec(l); const bad = said.find(x => /unknown|refused|error|cannot/i.test(x)); if (bad) check(false, `the line "${l}"`, bad); } };
    c.read = async () => { await c.t.read(); return JSON.stringify([c.device.model.flat, c.device.model.eq, c.device.model.graph, c.device.model.drcB, c.device.model.isf, c.device.model.preset]); };
    c.set = (name, v) => cliTables && c.cli(`set sys.${name} ${v}`);
    return c;
}

// ── A device with presets of its own ──
const a = connect();
await a.cli('set comp.threshold -33', 'enable comp', 'graph add limiter before out', 'graph name limiter1 Loud', 'graph apply', 'set limiter1.ceiling -2', 'save 1',
            'load 2', 'set eq1.b1 type=hp freq=41 on', 'set eq1.adv factory', 'save 2',
            'load 3', 'graph add mix before menu_gain', 'graph add aux', 'graph connect aux mix1', 'graph apply', 'set mix1.in2 gain=-3 invert=on', 'save 3', 'load 2', 'set eq1.b1.freq 77');
await a.cli('set sys mute_source=level mute_db=-61.5 mute_ms=4500 startup_db=-30 step_volume=0.7 batt_cells=3', 'set sys.at1 AT+Hello x=1', 'set pre_gain.gain -4.5');
const was = await a.read(), steps = [];
a.loud.length = 0;
const text = await backup.save(a.t, a.device, { where: 'COM3', progress: (p) => steps.push(p) }), file = JSON.parse(text);
check(Object.keys(file.presets).join() === '1,2,3,4,5' && steps.length === 5, 'all five presets are in it', steps);
check(file.presets[1].blocks.limiter1.settings.ceiling === -2 && file.presets[1].blocks.limiter1.name === 'Loud' && file.presets[1].blocks.comp.settings.threshold === -33 && file.presets[2].blocks.eq1.settings.b1.freq === 41
      && file.presets[3].wires.find(w => w.from === 'aux').gain === -3 && !file.presets[4].blocks.limiter1, 'each with its own graph and settings', file.presets[1].blocks);
check(file.preset === 2 && file.current.blocks.eq1.settings.b1.freq === 77 && file.current.blocks.pre_gain.settings.gain === -4.5, 'what runs and is not saved, too', [file.preset, file.current?.blocks.eq1]);
check(file.settings.mute_source === 'level' && file.settings.mute_db === -61.5 && file.settings.step_volume === 0.7 && file.settings.at1 === 'AT+Hello x=1' && file.settings.guard === !!a.device.model.sys[SYS.GUARD], 'the settings, with the names of the CLI', file.settings);
const version = readFileSync(new URL('../../include/config.h', import.meta.url), 'utf8').match(/FIRMWARE_VERSION "(.+?)"/)[1];
check(file.firmware.startsWith(version + ',') && Date.parse(file.made) > 0, 'and what it was made with', [file.firmware, file.made]);
check(await a.read() === was, 'afterwards the device is as it was, with what was not saved');
check(!a.loud.slice(1, -2).some(Boolean), 'the output was muted while the presets were loaded', a.loud);
await a.cli('load 2');
check((await a.t.read(), a.device.model.eq[`${MODULE.EQ_DSP_1}:m`].bands[0].freq) === 41, 'the preset itself was not touched');
await backup.save(a.t, a.device).then(t2 => check(JSON.parse(t2).current === undefined, 'nothing unsaved: it is not in the file'));

// ── To an empty device ──
const b = connect();
await b.t.read();
const notes = await backup.restore(b.t, b.device, text);
check(!notes.length, 'restored without a remark', notes);
const again = JSON.parse(await backup.save(b.t, b.device));
const same = (x, y) => JSON.stringify({ ...x, made: 0 }) === JSON.stringify({ ...y, made: 0 });
check(same(file, again), 'a backup of that device is the same file', Object.keys(file).filter(k => JSON.stringify(file[k]) !== JSON.stringify(again[k])).map(k => [k, file[k], again[k]]).slice(0, 1));
await b.t.read();
check([MODULE.PRE_GAIN, MODULE.POST_GAIN, MODULE.SUB_GAIN].every(id => b.device.model.flat[id][1] === 0), 'nothing stays muted', b.device.model.flat);
await b.t.send([buildSetParam(MODULE.POST_GAIN, 1, 1)]);
await backup.save(b.t, b.device); await b.t.read();
check(b.device.model.flat[MODULE.POST_GAIN][1] === 1 && b.device.model.flat[MODULE.PRE_GAIN][1] === 0, 'what the user muted stays muted');
await b.t.send([buildSetParam(MODULE.POST_GAIN, 1, 0)]);

// ── Files that do not fit ──
const says = async (t) => { try { return (await backup.restore(b.t, b.device, typeof t === 'string' ? t : JSON.stringify(t))).join('; ') || 'ok'; } catch (e) { return `refused: ${e.message}`; } };
check(await says('{') === 'refused: this is no backup' && /later version/.test(await says({ ...file, version: 2 })) && /Schematic tab/.test(await says(file.presets[1])) && /damaged/.test(await says({ ...file, presets: [] })), 'another file is refused');
const small = (over) => ({ ...file, presets: {}, current: undefined, settings: {}, ...over });
let r = await says(small({ settings: { mute_ms: 1e9, mute_source: 'sometimes', at1: 5, colour: 'red', mute_db: '-3' } }));
check(/mute_source: one of off/.test(r) && /at1: a text expected/.test(r) && /colour: this device does not have it/.test(r) && /mute_db: a number expected/.test(r) && b.device.model.sys[SYS.MUTE_MS] === SYS_PARAMS.mute_ms.max, 'settings that make no sense are left out and named, numbers are limited', r);
const broken = structuredClone(file); broken.presets[1].wires[0].to = 'nowhere';
r = await says({ ...small(), presets: { 1: broken.presets[1], 4: file.presets[1] } });
check(/^Preset 1 was not restored\. .*nowhere/.test(r) && !/Preset 4/.test(r), 'one preset that cannot be read does not stop the others', r);
await b.cli('load 4');
check((await b.t.read(), b.device.model.graph.nodes.some(n => n.label === 'Loud')), 'they are there');

// ── The connection is lost on the way ──
await a.cli('load 2', 'set eq1.b1.freq 99');
const before = await a.read();
a.loads = 0;
a.sent = (f) => { if (f[2] === CMD.LOAD_PRESET && f[6] === 3) a.online = false; };
const lost = await backup.save(a.t, a.device, { where: 'COM3' }).then(() => 'saved', (e) => e.message);
check(lost !== 'saved' && backup.unfinished('COM3') && !backup.unfinished('COM4'), 'the connection is lost: no file, and it knows that something is left to do', lost);
a.sent = null; a.online = true;
await backup.resume(a.t, a.device);
check(await a.read() === before && !backup.unfinished('COM3'), 'connected again: the device gets back what ran');
a.close(); b.close();
console.log(fails ? `${fails} FAILED` : 'ALL PASS');
process.exit(fails ? 1 : 0);

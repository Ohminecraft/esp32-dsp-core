// What the System tab decides without a page (sys-core.js), against the commands of the firmware (cli_device.cpp).
//   node test_system_tab.mjs <cli_device.exe>
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { CMD, MODULE, floatToLE } from '../../dsp-control-app/js/protocol.js';
import { blockModel } from '../../dsp-control-app/js/block-model.js';
import { cliTables } from '../../dsp-control-app/js/cli-core.js';
import { sysCore } from '../../dsp-control-app/js/sys-core.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  system tab: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + (typeof more === 'string' ? more : JSON.stringify(more))); } };
const { SYS, SYS_PARAMS, SYS_TEXTS } = cliTables;

/** A device and what it reported. */
async function connect(...args) {
    const dev = spawn(process.argv[2], args), device = blockModel.createDevice();
    let last = Date.now(), states = 0;
    createInterface({ input: dev.stdout }).on('line', (l) => {
        const b = Buffer.from(l.trim(), 'hex');
        if (device.onFrame({ cmd: b[0], moduleId: b[1], data: Uint8Array.from(b.subarray(2)) }) === 'state') states++;
        last = Date.now();
    });
    const send = (cmd, data = []) => dev.stdin.write(Buffer.from([cmd, MODULE.SYSTEM, ...data]).toString('hex') + '\n');
    const settle = async (n) => { const t = Date.now(); last = t; while ((states < n || Date.now() - last < 60) && Date.now() - t < 3000) await new Promise(r => setTimeout(r, 10)); };
    send(CMD.GET_ALL_STATE); await settle(1);
    return { device, send, settle: () => settle(0), close: () => dev.stdin.end() };
}
const rowsOf = (model) => sysCore.layout(model).flatMap(g => g.rows);
const titles = (model) => sysCore.layout(model).map(g => g.title).join();
const row = (model, name) => rowsOf(model).find(r => r.name === name);
const names = (model) => rowsOf(model).flatMap(r => r.kind === 'ends' ? [r.low.name, r.high.name] : r.kind === 'sound' ? r.volume?.name ?? [] : r.name);

// ── A device with everything that the host tests have ──
const all = await connect('battery'), m = () => all.device.model;
check(m().sys[SYS.MUTE_SOURCE] !== undefined && m().sounds?.length === 7 && m().sysText[SYS_TEXTS.at1] === 'AT+PLAY', 'settings, texts and sounds are in the model', [m().sys, m().sounds, m().sysText]);
const reported = [...Object.keys(SYS_PARAMS).filter(k => m().sys[SYS_PARAMS[k].key] !== undefined), ...Object.keys(SYS_TEXTS).filter(k => m().sysText[SYS_TEXTS[k]] !== undefined)];
const shown = names(m()), missing = reported.filter(k => !shown.includes(k) && !(k === 'wifi' && !m().sys[SYS.WIFI_AVAIL]));       // reported without WiFi too
check(reported.length > 40 && !missing.length, `every one of the ${reported.length} settings that the device reports has a place`, missing);
check(new Set(shown.filter(k => k !== 'source_db')).size === shown.filter(k => k !== 'source_db').length, 'and only one', shown);

// ── Only what the device has ──
const plain = structuredClone({ ...m(), graphRx: undefined });
const without = (...keys) => ({ ...plain, sys: Object.fromEntries(Object.entries(plain.sys).filter(([k]) => !keys.includes(Number(k)))) });
check(sysCore.layout({ ...plain, sys: {}, sysText: {}, sounds: undefined }).length === 0, 'nothing reported: nothing shown', titles({ ...plain, sys: {} }));
check(titles(plain).includes('Battery') && !titles(without(SYS.BATT_CELLS, SYS.BATT_MAH, SYS.BATT_SHUNT, SYS.BATT_LIMIT_V, SYS.BATT_LIMIT)).includes('Battery'), 'no battery monitor', titles(plain));
check(titles(plain).includes('Power button') && !titles(without(SYS.POWER_ON_MS, SYS.POWER_OFF_MS, SYS.AUTO_OFF_MIN)).includes('Power button'), 'no power latch');
const noSounds = { ...plain, sounds: undefined };
check(titles(plain).includes('Sounds') && !titles(noSounds).includes('Sounds'), 'no room for sounds');
const deaf = { ...without(SYS.AUX_LEVEL, SYS.SOURCE), sounds: plain.sounds.filter((_, i) => i < 4 || i === 6) };
check(row(plain, 'source') && row(plain, 'aux_level') && !row(deaf, 'source') && !row(deaf, 'aux_level'), 'no second input');
const oldSounds = structuredClone(plain); delete oldSounds.sounds[4]; delete oldSounds.sounds[5];
check(rowsOf(plain).filter(r => r.kind === 'sound').length === 7 && rowsOf(oldSounds).filter(r => r.kind === 'sound').length === 5, 'sounds: only the slots that the device names', rowsOf(oldSounds).filter(r => r.kind === 'sound'));
const older = { ...without(...Array.from({ length: 30 }, (_, i) => i + 9), SYS.RESET_REASON, SYS.LAST_OFF, SYS.FIRST_CLOCK, SYS.BT_DEVICE, SYS.AUX_LEVEL), sysText: {}, sounds: undefined, test: undefined };
check(titles(older) === 'Input,Mute,Battery,Device' && !rowsOf(older).some(r => r.name === 'last_reset'), 'firmware of an older version', [titles(older), names(older)]);

// ── What can be chosen ──
const choices = (r) => r.options.filter(o => !o.hidden).map(o => o.value).join();
const wifi = (v) => ({ ...plain, sys: { ...plain.sys, [SYS.WIFI_AVAIL]: v } });
check(choices(row(plain, 'source')) === '0,1' && row(plain, 'source').options.length === 3, 'source: Bluetooth and AUX; both is only shown', row(plain, 'source'));
check(choices(row(wifi(0), 'enc_click1')) === '0,1,2,3,4,6,7,8' && choices(row(wifi(1), 'enc_click1')) === '0,1,2,3,4,5,6,7,8', 'encoder: WiFi only with WiFi', row(wifi(0), 'enc_click1'));
check(!choices(row(deaf, 'enc_hold')).split(',').includes('2'), 'encoder: source only with a second input');
const noAt = { ...plain, sysText: {} };
check(choices(row(noAt, 'enc_hold')) === '0,1,2,3,4' && !choices(row(noAt, 'enc_turn')).split(',').some(v => v > 5) && !row(noAt, 'at1'), 'encoder: AT commands only with the module', row(noAt, 'enc_turn'));
const pots = without(SYS.TONE_DB);
check(choices(row(pots, 'enc_turn')).split(',').every(v => v < 2 || v > 4) && !choices(row(pots, 'enc_click1')).split(',').includes('1'), 'encoder: no tone with potentiometers', row(pots, 'enc_turn'));
check(!choices(row({ ...plain, subMask: null }, 'enc_turn')).split(',').includes('5'), 'encoder: sub only with a sub output');
const kept = { ...noAt, sys: { ...plain.sys, [SYS.ENC_HOLD]: 7 } };
check(row(kept, 'enc_hold').options.some(o => o.value === 7 && o.hidden), 'a value that is set but not offered can be shown', row(kept, 'enc_hold'));
const master = { ...plain, sys: { ...plain.sys, [SYS.MASTER]: 1 } };
check(choices(row(plain, 'mute_source')) === '0,1,2' && choices(row(master, 'mute_source')) === '0,2', 'mute: no clock to wait for in master mode', row(master, 'mute_source'));
check(!row({ ...plain, sys: { ...plain.sys, [SYS.DUAL_AVAIL]: 0 } }, 'dualcore') && row(plain, 'dualcore'), 'one core: no switch for the second');
check(!row(wifi(0), 'wifi') && row(wifi(1), 'wifi'), 'no WiFi in the firmware: no switch');
check(!row(wifi(1), 'wifi_problem') && row(wifi(2), 'wifi') && sysCore.text(wifi(2), row(wifi(2), 'wifi_problem')) === 'not enough memory', 'WiFi is on but did not start: says why', row(wifi(2), 'wifi_problem'));

// ── Test signal ──
check(m().test?.kind === 0 && row(plain, 'test').outs.length === 4 && row({ ...plain, subMask: null }, 'test').outs.length === 3 && !row({ ...plain, test: undefined }, 'test'), 'test signal: only with firmware that has it, sub only with a sub output', row(plain, 'test'));
{
    const f = sysCore.testForm(), num = sysCore.testNumber;
    check(sysCore.testLine(f) === 'test sine freq=1000 level=-20 out=both at=input', 'test signal: through the effects at first', sysCore.testLine(f));
    check(sysCore.testLine({ ...f, out: 'sub' }) === 'test sine freq=1000 level=-40 out=sub at=output' && sysCore.testLine({ ...f, at: 'output' }).includes('level=-40'), 'test signal: straight to the output it is quieter', sysCore.testLine({ ...f, out: 'sub' }));
    check(sysCore.testLine({ ...f, kind: 'pink', input: -3 }) === 'test pink level=-12 out=both at=input' && sysCore.testLine({ ...f, kind: 'sweep', out: 'left' }) === 'test sweep from=20 to=20000 level=-20 out=left at=input', 'test signal: pink noise, sweep');
    check(num(f, 'freq', '5').freq === 10 && num(f, 'to', '1e6').to === 22000 && num(f, 'freq', '441,3').freq === 441.3 && num(f, 'freq', 'x') === f, 'test signal: numbers within the range');
    check(num(f, 'level', '-33').input === -33 && num({ ...f, out: 'sub' }, 'level', '-50').output === -50 && num({ ...f, kind: 'pink' }, 'level', '0').input === -12, 'test signal: a level for each place');
}

// ── Values: what is shown, what is sent ──
const quiet = row(plain, 'mute_ms');
check(sysCore.shown(quiet, 3000) === 3 && sysCore.taken(quiet, '2,5') === 2500 && sysCore.taken(quiet, '0') === 100 && sysCore.taken(quiet, '9999') === 600000, 'times in seconds, limited to what the device takes');
check(sysCore.taken(quiet, '') === undefined && sysCore.taken(quiet, 'abc') === undefined, 'no number: nothing is sent');
const step = row(plain, 'step_volume');
check(sysCore.taken(step, '0.54') === 0.5 && sysCore.taken(step, '0') === 0.1 && step.unit === 'dB', 'steps of 0.1 dB', step);
check(sysCore.taken(row(plain, 'batt_mah'), '2600.4') === 2600, 'whole numbers');
check(sysCore.note(row(plain, 'auto_off_min'), 0) === 'never' && !sysCore.note(row(plain, 'auto_off_min'), 5) && sysCore.note(row(plain, 'pairing_s'), 0) === 'once' && sysCore.note(row(plain, 'tone_db'), -60) === 'off', 'a value with a meaning of its own is named');
// what the tab can send, the device takes: the ends of every range, every choice
const wrong = [];
for (const r of rowsOf(m())) {
    const both = (n) => [[n.name, n.min], [n.name, n.max]];
    const tries = r.min !== undefined ? both(r) : r.kind === 'ends' ? [...both(r.low), ...both(r.high)] : r.kind === 'sound' ? both(r.volume)
                : r.kind === 'choice' ? r.options.filter(o => !o.hidden).map(o => [r.name, o.value]) : [];
    for (const [name, v] of tries) {
        const key = SYS_PARAMS[name].key;
        all.send(CMD.SYS_SET, [key, ...floatToLE(v)]); await all.settle();
        if (Math.fround(v) !== m().sys[key]) wrong.push([name, v, m().sys[key]]);
    }
}
check(!wrong.length, 'the ends of every range and every choice are taken by the device', wrong);

// ── What the device says about itself ──
const text = (over, name) => { const x = { ...plain, sys: { ...plain.sys, ...over } }; return sysCore.text(x, row(x, name)); };
check(text({}, 'last_reset') === 'brownout' && text({}, 'last_off') === 'power button' && text({ [SYS.FIRST_CLOCK]: 1800 }, 'first_clock') === '1.8 s after the start' && text({ [SYS.FIRST_CLOCK]: -1 }, 'first_clock') === 'none yet', 'last start, last off, first clock', [text({}, 'last_reset'), text({}, 'last_off'), text({}, 'first_clock')]);
check(sysCore.level(plain, 'input_level').db === plain.sys[SYS.LEVEL] && sysCore.level({ ...plain, sys: { ...plain.sys, [SYS.LEVEL]: -140 } }, 'input_level').text === 'silent', 'input level', sysCore.level(plain, 'input_level'));
check(sysCore.level(plain, 'aux_level').text === 'not used', 'AUX level while the graph has no AUX IN', sysCore.level(plain, 'aux_level'));
check(sysCore.soundText(undefined) === '' && sysCore.soundText({ channels: 2, frames: 36000 }) === '0.75 s' && sysCore.soundText({ channels: 1, frames: 0 }) === '', 'length of a sound');
const crash = (elf) => ({ ...plain, crash: `task=Display\nreason=assert failed: x\ncause=0 00000000\nat=42000000 42000001\nelf=a1b2c3d4e ${elf}\n` });
check(!row(plain, 'crash') && sysCore.text(crash(1), row(crash(1), 'crash')) === 'Display: assert failed: x' && sysCore.text(crash(0), row(crash(0), 'crash')).endsWith('other firmware'), 'last crash, only if there is one', sysCore.text(crash(1), { name: 'crash' }));
const said = (firmware) => ({ ...plain, firmware });
check(plain.firmware && row(plain, 'firmware') && !row(said(null), 'firmware') && sysCore.text(said({ version: '2.0', build: 68, variant: 'esp32s3_full' }), row(plain, 'firmware')) === '2.0, build 68, esp32s3_full', 'its firmware, if it says what it is', plain.firmware);
check(row(plain, 'backup')?.kind === 'backup' && row(plain, 'restore')?.kind === 'restore', 'a backup can be saved and loaded');
all.close();

console.log(fails ? `${fails} FAILED` : 'ALL PASS');
process.exit(fails ? 1 : 0);

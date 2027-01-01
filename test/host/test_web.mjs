// The password (access.js) and the firmware over WiFi (wifi-update.js) of the app against the code of the device (test_web.cpp).
//   node test_web.mjs <web.exe>
import { spawn } from 'node:child_process';
import { createHash, createHmac, pbkdf2Sync, randomBytes } from 'node:crypto';
import { createInterface } from 'node:readline';
import { CMD, MODULE, FrameParser, buildFrame } from '../../dsp-control-app/js/protocol.js';
import { accessCore, AccessClient } from '../../dsp-control-app/js/access.js';
import { updateCore, WifiUpdate } from '../../dsp-control-app/js/wifi-update.js';
import { blockModel } from '../../dsp-control-app/js/block-model.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  web app: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + JSON.stringify(more)); } };
const { hex } = accessCore;

// ── The sums, against those of node ──
{
    const sizes = [0, 1, 55, 56, 63, 64, 65, 119, 120, 128, 1000, 70000];
    check(sizes.every(n => { const b = randomBytes(n); return hex(accessCore.sha256(b)) === createHash('sha256').update(b).digest('hex'); }), 'SHA-256');
    check([8, 32, 64, 100].every(n => { const k = randomBytes(n), b = randomBytes(77); return hex(accessCore.hmac(k)(b)) === createHmac('sha256', k).update(b).digest('hex'); }), 'HMAC');
    const salt = randomBytes(8), t = Date.now(), key = hex(accessCore.keyOf('mật khẩu 1', salt));
    check(key === pbkdf2Sync('mật khẩu 1'.normalize('NFC'), salt, 20000, 32, 'sha256').toString('hex'), `PBKDF2, ${Date.now() - t} ms`);
    check(hex(accessCore.keyOf('ế'.normalize('NFD') + 'abc', salt)) === hex(accessCore.keyOf('ế'.normalize('NFC') + 'abc', salt)), 'an accent counts the same from every keyboard');
}

// ── The device ──
function startDevice() {
    const dev = spawn(process.argv[2], ['serve']), apps = new Map();
    let waiting = [], flash = '';
    createInterface({ input: dev.stdout }).on('line', (l) => {
        if (l === '.') { waiting.shift()?.(); return; }
        const [what, a, b] = l.split(' ');
        if (what === 'flash') flash = { action: Number(a), sha: b };
        else if (what === 'to') apps.get(a)?.(Buffer.from(b, 'hex'));
    });
    const say = (line) => new Promise(r => { waiting.push(r); dev.stdin.write(line + '\n'); });
    return { say, apps, flash: async () => { await say('flash'); return flash; }, close: () => dev.stdin.end() };
}
function memory() { const m = new Map(); return { getItem: (k) => m.get(k) ?? null, setItem: (k, v) => m.set(k, v), text: () => [...m.values()].join() }; }

let numbers = 0;
/** An app as app.js puts it together. */
async function open(device, storage = memory()) {
    const id = String(++numbers), parser = new FrameParser(), me = { id, asks: [], opened: 0, cmds: [], model: blockModel.empty(), storage };
    me.send = (frame) => device.say(`send ${id} ${Buffer.from(frame).toString('hex')}`);
    me.access = new AccessClient({ send: me.send, keys: accessCore.keys(storage), ask: (a) => me.asks.push(a), opened: () => { me.opened++; me.askAll(); }, later: (then, ms) => device.say(`ms ${ms}`).then(then) });
    me.update = new WifiUpdate({ send: me.send });
    me.askAll = () => { me.send(buildFrame(CMD.GET_ALL_STATE, MODULE.SYSTEM)); return me.send(buildFrame(CMD.WIFI_GET_STATUS, MODULE.SYSTEM)); };
    parser.onFrame((f) => { me.cmds.push(f.cmd); me.access.onFrame(f); if (me.access.locked) return; blockModel.update(me.model, f); me.update.onFrame(f); });
    device.apps.set(id, (b) => parser.feed(b));
    await device.say(`join ${id}`);
    me.askAll();
    await me.rest();
    return me;
}
const rest = (device) => async () => { for (let i = 0; i < 6; i++) await device.say('ms 2'); };

{
    const device = startDevice(), ready = rest(device), join = async (storage) => { const p = open(device, storage); return p; };
    Object.defineProperty(Object.prototype, 'rest', { value: ready, configurable: true });
    const a = await join(), b = await join();
    check(a.model.access === 0 && a.model.update?.room === 0x350000 && !a.access.locked, 'no password: nobody is asked', a.model);
    await a.send(a.access.change('bí mật 1')); await ready();
    check(!a.access.locked && a.model.access === 2 && !a.asks.length, 'who sets one goes on');
    check(b.access.locked && b.asks.length === 1 && !b.asks[0].wrong, 'the other one is asked, once', b.asks);
    const frames = b.cmds.length;
    await a.askAll(); await ready();
    check(b.cmds.length === frames, 'and hears nothing any more');
    b.access.login('bí mật 2'); await ready();
    check(b.asks.length === 2 && b.asks[1].wrong && b.asks[1].wait === 2, 'a wrong one', b.asks);
    b.access.login('bí mật 1'); await ready();
    check(b.access.locked && b.asks.length === 3 && !b.asks[2].wrong && b.asks[2].wait > 0, 'too early: says how long', b.asks);
    await device.say('ms 2000');
    b.access.login('bí mật 1'); await ready();
    check(!b.access.locked && b.opened === 1 && b.model.access === 2, 'the right one: everything is there', b.model);
    check(!/bí|mật/.test(b.storage.text()) && b.storage.text().length > 64, 'the password itself is not stored');
    const again = await join(b.storage);
    check(!again.access.locked && again.opened === 1 && !again.asks.length, 'next time it is remembered', again.asks);
    const c = await join();
    c.access.login('no no'); await ready();
    const waiting = await join(b.storage);
    await ready();
    check(!waiting.access.locked && !waiting.asks.length, 'also while somebody else tries wrong ones', waiting.asks);
    await a.send(a.access.change('ein neues')); await ready();
    check(b.access.locked && b.asks.at(-1).wrong === false && !a.access.locked, 'a new password: the others are asked again', b.asks);
    await a.send(a.access.change(null)); await ready();
    check(!b.access.locked && b.model.access === 0 && a.model.access === 0, 'none any more: nobody waits');
    device.close();
}

// ── Firmware ──
function firmware(size, { chip = 9, format = 1, can = 3, variant = 'esp32s3_encoder', build = 80 } = {}) {
    const b = randomBytes(size);
    b[0] = 0xE9; b.writeUInt16LE(chip, 12);
    b.fill(0, 0x120, 0x120 + 68);
    b.write('DSPCORE', 0x120); b.writeUInt16LE(68, 0x128); b.writeUInt16LE(format, 0x12A); b.writeUInt32LE(build, 0x12C); b.write('2.2', 0x130); b.write(variant, 0x140); b.writeUInt32LE(can, 0x160);
    createHash('sha256').update(b.subarray(0, size - 32)).digest().copy(b, size - 32);
    return new Uint8Array(b);
}
const DEVICE = { firmware: { dataFormat: 1, variant: 'esp32s3_full' }, update: { room: 0x350000 } };
{
    const update = firmware(50000), install = new Uint8Array(0x10000 + 50000).fill(0xFF);
    install[0] = 0xE9; install.set(update, 0x10000);
    const u = updateCore.read(update), i = updateCore.read(install);
    check(u.chip === 'ESP32-S3' && u.info.variant === 'esp32s3_encoder' && u.info.version === '2.2' && u.info.build === 80 && hex(accessCore.sha256(i.data)) === hex(accessCore.sha256(update)), 'both kinds of files', u.info);
    let why = ''; try { updateCore.read(new Uint8Array(9000)); } catch (e) { why = e.message; }
    check(/no firmware/.test(why), 'another file', why);
    const no = (o, device = DEVICE) => updateCore.refused(updateCore.read(firmware(50000, o)), device);
    check(!no({}) && /for the ESP32,/.test(no({ chip: 0 })) && /over USB/.test(no({ can: 1 })) && /another way/.test(no({ format: 2 })) && /USB first/.test(no({}, { ...DEVICE, update: { room: 0 } })) && /too large/.test(no({}, { ...DEVICE, update: { room: 100 } })),
        'what cannot be installed that way', [no({}), no({ chip: 0 }), no({ can: 1 }), no({ format: 2 })]);

    const sha = createHash('sha256').update(update).digest('hex'), index = { versions: [{ tag: 'v2.2-pre+80', version: '2.2', build: 80, pre: true, date: '2027-01-02', files: { esp32s3_full: { name: 'a.bin', size: 50000, sha256: sha }, esp32_full: { name: 'b.bin', size: 50000, sha256: sha.replace(/^./, 'x') } } }] };
    const get = async (url) => ({ ok: /^https:\/\/ohminecraft\.github\.io\//.test(url), status: 404, json: async () => index, arrayBuffer: async () => update.buffer });
    const list = await updateCore.list(get);
    check(list[0].variants.join() === 'esp32s3_full,esp32_full' && (await updateCore.download(list[0], 'esp32s3_full', get)).length === 50000, 'the versions on the page of the project', list);
    check(await updateCore.download(list[0], 'esp32_full', get).then(() => false, e => /damaged/.test(e.message)), 'a damaged download');
}
{
    const device = startDevice(), ready = rest(device);
    Object.defineProperty(Object.prototype, 'rest', { value: ready, configurable: true });
    const a = await open(device), file = firmware(200000), parts = [];
    const pace = setInterval(() => device.say('ms 2'), 2);
    await a.update.send(file, (p) => parts.push(p));
    clearInterval(pace); await ready();
    const got = await device.flash();
    check(got.sha === createHash('sha256').update(file).digest('hex') && got.action === 1 && parts.at(-1) === 1 && parts.length > 40 && parts.every((p, i) => !i || p >= parts[i - 1]), 'the device has every byte and restarts', [got, parts.length]);
    device.close();
}
{
    const device = startDevice(), ready = rest(device);
    Object.defineProperty(Object.prototype, 'rest', { value: ready, configurable: true });
    const a = await open(device), pace = setInterval(() => device.say('ms 2'), 2), why = async (data, more) => { const p = a.update.send(data, more).then(() => '', e => e.message); return p; };
    const bad = firmware(60000); bad[50000] ^= 1;
    check(/damaged/.test(await why(bad)), 'damaged on the way: says so');
    check(/another chip/.test(await why(firmware(60000, { chip: 0 }))), 'for another chip: says so');
    check(await why(firmware(400000), (p) => { if (p > 0.3) a.update.stop(); }) === 'Cancelled' && !a.update.active, 'cancelled');
    await ready();
    check((await device.flash()).action === 0 && /lost/.test(await why(firmware(400000), (p) => { if (p > 0.3) a.update.stop('The connection was lost'); })), 'the connection is lost');
    await ready();
    check(await why(firmware(60000)) === '', 'and the next try works');
    clearInterval(pace);
    device.close();
}
process.exit(fails ? 1 : 0);

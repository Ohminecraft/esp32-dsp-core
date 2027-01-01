// Firmware updates of the app in Electron (dsp-control-app/firmware): what an install file holds, what a device would lose, the releases on
// GitHub, the port, and the whole way with a simulated flash. No chip and no network.
//   node test_firmware.mjs
import { createRequire } from 'node:module';
import { createHash } from 'node:crypto';
import { EventEmitter } from 'node:events';
import { readFileSync } from 'node:fs';
import { firmwareCore } from '../../dsp-control-app/js/firmware-core.js';
const require = createRequire(import.meta.url), at = '../../dsp-control-app/firmware/';
const image = require(at + 'image.js'), releases = require(at + 'releases.js'), { WebPort } = require(at + 'port.js'), { create } = require(at + 'index.js'), { quiet } = require(at + 'quiet.js');

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  firmware: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + JSON.stringify(more)); } };
const error = async (job) => { try { await job(); return ''; } catch (e) { return e.message; } };
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b), wait = (ms) => new Promise(r => setTimeout(r, ms));

// ─── Install files ───────────────────────────────────────────────────────────

const K = 1024, S3 = { id: 9, boot: 0, flash: 4 }, CLASSIC = { id: 0, boot: 0x1000, flash: 2 };         // flash: 2 = 4 MB, 4 = 16 MB
const TABLE = [['nvs', 1, 2, 0x9000, 0x5000], ['otadata', 1, 0, 0xE000, 0x2000], ['app0', 0, 16, 0x10000, 1024 * K], ['nvs2', 1, 2, 0x110000, 64 * K], ['sounds', 1, 64, 0x120000, 64 * K]];
function table(list) {
    const b = Buffer.alloc(0x1000, 0xFF);
    list.forEach(([name, type, sub, offset, size], i) => { const o = i * 32; b.fill(0, o, o + 32); b.writeUInt16LE(0x50AA, o); b[o + 2] = type; b[o + 3] = sub; b.writeUInt32LE(offset, o + 4); b.writeUInt32LE(size, o + 8); b.write(name, o + 12); });
    return b;
}
/** The file as scripts/merge_firmware.py makes it. info null: firmware that does not say what it is; frees: it takes the hold off its pins */
function file({ chip = S3, parts = TABLE, info = {}, size = 20000 } = {}) {
    const b = Buffer.alloc(0x10000 + size, 0xFF), head = (o) => { b.fill(0x11, o, o + 24); b[o] = 0xE9; b[o + 3] = chip.flash << 4; b.writeUInt16LE(chip.id, o + 12); };
    head(chip.boot); b.fill(0x22, chip.boot + 24, chip.boot + 5000);
    table(parts).copy(b, 0x8000);
    b.fill(0x33, 0xE000, 0xE020);
    b.fill(info?.fill ?? 0x44, 0x10000); head(0x10000);
    if (info) {
        const o = 0x10120, { dataFormat = 1, build = 68, version = '2.0', variant = 'esp32s3_full', frees } = info;
        b.fill(0, o, o + 64); b.write('DSPCORE', o); b.writeUInt16LE(64, o + 8); b.writeUInt16LE(dataFormat, o + 10); b.writeUInt32LE(build, o + 12); b.write(version, o + 16); b.write(variant, o + 32);
        if (frees !== undefined) { b.writeUInt16LE(68, o + 8); b.writeUInt32LE(frees ? 1 : 0, o + 64); }
    }
    return b;
}
{
    const p = image.readInstall(file());
    check(p.chip === 'ESP32-S3' && p.flash === 16 << 20 && same(p.info, { dataFormat: 1, build: 68, version: '2.0', variant: 'esp32s3_full', freesPins: false }), 'a file for the S3', [p.chip, p.flash, p.info]);
    check(p.parts.map(x => `${x.name} ${x.address.toString(16)} ${x.data.length}`).join() === 'bootloader 0 8192,partition table 8000 4096,boot data e000 8192,firmware 10000 20000', 'its parts, without the empty space between them', p.parts.map(x => [x.name, x.address, x.data.length]));
    check(!p.parts.some(x => x.address < 0xE000 && x.address + x.data.length > 0x9000), 'and never the stored settings');
    const c = image.readInstall(file({ chip: CLASSIC, info: { variant: 'esp32_full' } }));
    check(c.chip === 'ESP32' && c.parts[0].address === 0x1000 && c.flash === 4 << 20, 'a file for the ESP32: its bootloader is at another place', [c.chip, c.parts[0].address]);
    check(image.readInstall(file({ info: { frees: true } })).info.freesPins && !image.readInstall(file({ info: { frees: false } })).info.freesPins, 'firmware that takes the hold off its pins says so');
    const older = image.readInstall(file({ info: null })); check(older.info === null && older.parts.length === 4, 'firmware that does not say what it is');
    const wrong = file(); wrong[0x10000 + 12] = 0;
    const bad = [Buffer.alloc(100), Buffer.alloc(0x20000, 0xFF), file().subarray(0x10000), wrong, file({ size: 1024 * K + 1 })];
    check(bad.every(b => { try { image.readInstall(b); return false; } catch (e) { return /not an install file|does not fit/.test(e.message); } }), 'rubbish, an update file, parts for two chips, firmware that is too large');
}
{
    // Two places for firmware: otadata says which one runs. Entries as the chip has them; the checksum is that of boot_app0.bin of the Arduino core
    const two = image.parseTable(table([...TABLE, ['app1', 0, 17, 0x200000, 1024 * K]])), entry = (n, state = 0xFFFFFFFF, crc) => {
        const b = Buffer.alloc(32, 0xFF); b.writeUInt32LE(n, 0); b.writeUInt32LE(state, 24); b.writeUInt32LE(crc ?? { 1: 0x4743989A, 2: 0x55F63774, 3: 0xED4A5011 }[n], 28); return b;
    };
    const none = Buffer.alloc(32, 0xFF), runs = (...e) => image.runningApp(two, e)?.name;
    check([runs(none, none), runs(entry(1), none), runs(entry(1), entry(2)), runs(entry(3), entry(2))].join() === 'app0,app0,app1,app0', 'which of two firmwares runs', [runs(none, none), runs(entry(1), none), runs(entry(1), entry(2)), runs(entry(3), entry(2))]);
    check(runs(entry(1), entry(2, 3)) === 'app0' && runs(entry(1), entry(2, 4)) === 'app0' && runs(entry(1), entry(2, 2, 5)) === 'app0' && runs(entry(1), entry(2, 2)) === 'app1', 'one that was given up, or a damaged entry, does not count');
    check(image.runningApp(image.parseTable(table(TABLE)), [none, none]).name === 'app0' && image.runningApp(null) === undefined, 'one place, or an empty chip');
}


// ─── What gets lost ──────────────────────────────────────────────────────────
{
    const pack = image.readInstall(file()), parts = (list) => image.parseTable(table(list)), dev = (more) => ({ chip: 'ESP32-S3', flash: 16 << 20, table: parts(TABLE), info: { dataFormat: 1 }, ...more });
    const p = (d, i = pack) => { const r = image.plan(i, d); return [r.kind, r.why ?? '', r.upgrade, r.fresh, r.refused ?? '']; };
    check(same(p(dev()), ['dsp', '', [], ['presets', 'settings', 'sounds'], '']), 'the same layout: an upgrade loses nothing', p(dev()));
    check(same(p(dev({ info: null })), ['dsp', '', [], ['presets', 'settings', 'sounds'], '']), 'nor from firmware that does not say what it is');
    check(same(p(dev({ info: { dataFormat: 2 } })).slice(0, 3), ['dsp', 'format', null]), 'another way to store data: only after erasing', p(dev({ info: { dataFormat: 2 } })));
    const moved = TABLE.map(x => x[0] === 'nvs2' ? ['nvs2', 1, 2, 0x118000, 32 * K] : x);
    check(same(p(dev({ table: parts(moved) })).slice(0, 3), ['dsp', 'partitions', null]), 'presets at another place: only after erasing');
    const sounds = TABLE.map(x => x[0] === 'sounds' ? ['sounds', 1, 64, 0x130000, 32 * K] : x);
    check(same(p(dev({ table: parts(sounds) })).slice(0, 3), ['dsp', '', ['sounds']]), 'sounds at another place: only they get lost', p(dev({ table: parts(sounds) })));
    check(same(p(dev({ table: parts(TABLE.slice(0, 4)) })).slice(0, 4), ['dsp', '', [], ['presets', 'settings']]), 'a device without sounds has none to lose');
    check(same(p(dev({ table: null, info: null })).slice(0, 4), ['empty', 'empty', null, []]), 'an empty chip has nothing to lose');
    check(same(p(dev({ table: parts([['nvs', 1, 2, 0x9000, 0x5000], ['factory', 0, 0, 0x10000, 1024 * K]]), info: null })).slice(0, 4), ['other', 'other', null, ['firmware']]), 'other firmware: it gets lost');
    check(/This is an ESP32, the firmware is for the ESP32-S3/.test(p(dev({ chip: 'ESP32' }))[4]) && /4 MB, the firmware needs 16 MB/.test(p(dev({ flash: 4 << 20 }))[4]), 'another chip, or too little flash: refused', p(dev({ chip: 'ESP32' })));
}

// ─── Releases ────────────────────────────────────────────────────────────────

const bytes = file(), sha = (b) => createHash('sha256').update(b).digest('hex');
const asset = (name, b = bytes, more) => ({ name, state: 'uploaded', size: b.length, digest: `sha256:${sha(b)}`, browser_download_url: `https://github.com/x/${name}`, ...more });
const rel = (tag_name, name, day, assets, more) => ({ tag_name, name, prerelease: /-pre/.test(tag_name), draft: false, published_at: `2026-12-${day}T10:00:00Z`, html_url: `https://github.com/x/releases/${tag_name}`, assets, ...more });
const both = ['esp32s3_full_install.bin', 'esp32_full_install.bin', 'esp32s3_full_update.bin', 'dsp_control_app_setup.exe', 'notes.txt'].map(n => asset(n));
const ANSWER = [rel('v2.0', 'Release v2.0 (build 70)', 31, both), rel('v2.0-pre+69', 'x', 30, both), rel('v2.1-pre+71', 'x', 31, both, { draft: true }), rel('v1.5', 'Release v1.5', 10, [asset('firmware.bin')]), rel('v2.0-pre+66', 'x', 28, both, { html_url: 'file:///c:/x' }), rel('nightly', 'x', 31, both)];
{
    const l = releases.parse(ANSWER), tags = (x) => x.map(r => r.tag).join();
    check(tags(l) === 'v2.0,v2.0-pre+69,v2.0-pre+66' && l[0].build === 70 && l[1].build === 69 && Object.keys(l[0].files).join() === 'esp32s3_full,esp32_full', 'those with install files, the newest first', l);
    check(l[0].page === 'https://github.com/x/releases/v2.0' && l[2].page === null, 'its page is only opened on GitHub');
    check(tags(releases.channel(l, 'release')) === 'v2.0' && tags(releases.channel(l, 'pre')) === tags(l), 'channels');
    const u = (name, i, list = l) => releases.update(list, name, i)?.tag ?? '', on = (version, build, variant = 'esp32s3_full') => ({ version, build, variant });
    check(u('release', on('2.0', 69)) === 'v2.0' && u('release', on('2.0', 70)) === '' && u('release', on('2.0', 71)) === '' && u('pre', on('2.0', 66), l.slice(1)) === 'v2.0-pre+69', 'newer than what runs');
    check(u('release', on('2.0', 0)) === '' && u('release', on('1.9', 0)) === 'v2.0' && u('release', on('2.0.1', 0)) === '', 'an own build has no number: only its version counts');
    check(u('release', null) === 'v2.0', 'firmware that does not say what it is is older');
    check(u('release', on('1.9', 1, 'esp32_pots')) === '' && u('release', on('1.9', 1, 'esp32dev')) === 'v2.0', 'a variant that is not made any more gets no note, an own one does');
}
function web(answers) {
    const w = { asked: [], fetch: async (url, { signal }) => {
        w.asked.push(url);
        const a = answers(url);
        if (a instanceof Error) throw a;
        if (a.hangs) await new Promise((_, no) => signal.addEventListener('abort', () => no(new Error('aborted'))));
        const body = a.body && new ReadableStream({ async start(c) {
            signal.addEventListener('abort', () => { try { c.error(new Error('aborted')); } catch { /* it has ended */ } });
            for (let i = 0; i < a.body.length; i += 9000) { c.enqueue(new Uint8Array(a.body.subarray(i, i + 9000))); await wait(1); if (a.stops && i > 9000) return; }
            try { c.close(); } catch { /* aborted */ }
        } });
        return { status: a.status ?? 200, ok: (a.status ?? 200) < 300, json: async () => a.json, body };
    } };
    return w;
}
const github = (more = () => null) => web((url) => more(url) ?? (/\/latest$/.test(url) ? { json: ANSWER[0] } : /per_page/.test(url) ? { json: ANSWER.slice(1) } : { body: bytes }));
{
    const w = github(), g = releases.create(w.fetch), l = await g.load();
    check(l.length === 3 && l[0].tag === 'v2.0', 'the newest finished one is there although it is not among the newest 20', l.map(r => r.tag));
    await g.load(); check(w.asked.length === 2, 'asked once an hour'); await g.load(true); check(w.asked.length === 4, 'or when the user wants it');
    check(w.asked.every(u => /^https:\/\/api\.github\.com\/repos\/[^?]*\/releases(\?per_page=20|\/latest)$/.test(u)), 'nothing about the device or the user is sent', w.asked);
    let n = 0; const got = await g.download(l[0].files.esp32s3_full, (d, t) => { n = d / t; });
    check(got.equals(bytes) && n === 1, 'a file'); const before = w.asked.length; await g.download(l[0].files.esp32s3_full); check(w.asked.length === before, 'the same once more: it is still there');
    const f = l[0].files.esp32s3_full, say = (answer, o, signal) => error(() => releases.create(web(() => answer).fetch, { answerMs: 60, stallMs: 60, ...o }).download(f, undefined, signal)), other = Buffer.from(bytes); other[500] ^= 1;
    const said = [await say({ body: other }), await say({ body: bytes.subarray(0, 20000) }), await say({ body: Buffer.concat([bytes, bytes]) }), await say({ body: bytes, stops: true }), await say({ hangs: true }), await say(new Error('x')), await say({ status: 500 })];
    check(/damaged/.test(said[0]) && /damaged/.test(said[1]) && /damaged/.test(said[2]) && /was lost/.test(said[3]) && /cannot be reached/.test(said[4]) && /cannot be reached/.test(said[5]) && /error 500/.test(said[6]), 'another byte, too short, too long, stops, no answer, no network, an error', said);
    const stop = new AbortController(); setTimeout(() => stop.abort(), 20); check(await say({ hangs: true }, { answerMs: 5000 }, stop.signal) === 'Cancelled', 'cancelled');
    const no = (status) => error(() => releases.create(web((u) => /latest/.test(u) ? { status: 404 } : { status, json: [] }).fetch).load());
    check(/in an hour/.test(await no(403)) && await no(200) === '', 'too many questions; no finished release is no error');
}

// ─── The port ────────────────────────────────────────────────────────────────

class FakePort extends EventEmitter {
    static all = []; static ids = { path: 'COM7', vendorId: '303a', productId: '1001' };
    static list = async () => [FakePort.ids];
    constructor(o) { super(); Object.assign(this, { o, isOpen: false, said: [], lines: [] }); FakePort.all.push(this); }
    open(cb) { if (FakePort.refuses) return cb(new Error(FakePort.refuses)); this.isOpen = true; cb(null); }
    write(b, cb) { this.said.push(...b); if (FakePort.stuck) return; cb(null); FakePort.device?.(this, [...b]); }
    set(l, cb) { this.lines.push(`${+l.dtr}${+l.rts}`); cb(null); }
    update({ baudRate }, cb) { this.baud = baudRate; cb(null); }
    close(cb) { this.isOpen = false; this.emit('close'); cb?.(null); }
}
{
    const w = new WebPort(FakePort, 'COM7', FakePort.ids);
    await w.open({ baudRate: 115200 });
    const p = FakePort.all.at(-1), reader = w.readable.getReader(), writer = w.writable.getWriter();
    p.emit('data', Buffer.from([1, 2])); const { value } = await reader.read(); await writer.write(new Uint8Array([3, 4]));
    check(w.getInfo().usbVendorId === 0x303A && w.getInfo().usbProductId === 0x1001 && [...value].join() === '1,2' && p.said.join() === '3,4', 'the port reads and writes');
    await w.setSignals({ requestToSend: true }); await w.setSignals({ dataTerminalReady: false }); await w.setBaudRate(460800);
    check(p.lines.join() === '11,01' && p.baud === 460800 && p.isOpen, 'one line leaves the other as it is, another speed leaves it open', p.lines);
    p.isOpen = false; p.emit('close'); check(/unplugged/.test(await error(() => reader.read())) && w.readable === null, 'unplugged');
    FakePort.refuses = 'Opening COM7: Access denied'; check(/in use by another program/.test(await error(() => new WebPort(FakePort, 'COM7').open({ baudRate: 1 }))), 'in use'); FakePort.refuses = '';
}

// ─── Silence before the chip restarts ────────────────────────────────────────

const frame = (cmd, module, data) => { const b = [cmd, module, data.length, 0, ...data]; return Buffer.from([0xAA, 0x55, ...b, b.reduce((x, y) => x ^ y, 0)]); };
const ASK = [...frame(0x6E, 0xF0, [])], ready = (...pins) => frame(0x6F, 0xF0, pins);
{
    const header = readFileSync(new URL('../../src/control/sys_cmd.h', import.meta.url), 'utf8');
    check(/CMD_INSTALL +0x6E/.test(header) && /CMD_INSTALL_READY +0x6F/.test(header), 'the commands are those of the firmware');
    const ask = async (device, ms = 60) => { FakePort.device = device; const t = Date.now(), r = await quiet(FakePort, 'COM7', FakePort.ids, ms); FakePort.device = null; return [r, Date.now() - t, FakePort.all.at(-1)]; };
    const [pins, , port] = await ask((p) => { const b = Buffer.concat([Buffer.from([0xAA, 1, 2, 0x55]), frame(0x42, 1, [0xAA, 0x55, 0x6F]), ready(8, 5, 15)]); p.emit('data', b.subarray(0, 14)); setTimeout(() => p.emit('data', b.subarray(14)), 5); }, 2000);
    check(same(pins, [8, 5, 15]) && same(port.said, ASK) && !port.isOpen, 'asked, answered in two pieces between other things, port closed again', [pins, port.said]);
    const [none, ms] = await ask(null); check(none === null && ms >= 50 && ms < 500, 'no answer: it does not wait for long', [none, ms]);
    const broken = ready(8, 5, 15); broken[7] ^= 1; check((await ask((p) => p.emit('data', broken)))[0] === null, 'a damaged answer is none');
    check((await ask((p) => p.emit('data', frame(0xFF, 0xF0, [1]))))[0] === null, 'nor is an error of older firmware');
    FakePort.stuck = true; check((await ask(null))[0] === null, 'a device that reads nothing'); FakePort.stuck = false;
    FakePort.refuses = 'x'; check((await ask(null))[0] === null, 'a port that does not open: the bootloader says so'); FakePort.refuses = '';
}

// ─── The whole way ───────────────────────────────────────────────────────────

/** A chip with a flash. The bootloader of the chip and esptool-js are played: that part was tried on emulated chips. */
function chip({ name = 'ESP32-S3', flash = Buffer.alloc(2 << 20, 0xFF), size = '16MB' } = {}) {
    const c = { flash, log: [], resets: 0, revisions: 0 };
    class ESPLoader {
        constructor() { this.chip = null; }
        async detectChip() { this.chip = { CHIP_NAME: name, getChipRevision: async () => { c.revisions++; } }; }
        async main() { c.log.push(FakePort.all.some(p => p.isOpen) ? 'port still open' : 'boot'); if (c.dead) throw new Error('Failed to connect'); await this.detectChip(); await this.chip.getChipRevision?.(this); }
        async detectFlashSize() { return size; }
        async readFlash(o, n) { return new Uint8Array(c.flash.subarray(o, o + n)); }
        async flashMd5sum(o, n) { return createHash('md5').update(c.flash.subarray(o, o + n)).digest('hex'); }
        async eraseFlash() { c.log.push('erase'); c.flash.fill(0xFF); }
        async writeFlash({ fileArray: [{ data, address }], reportProgress, flashSize }) {
            if (c.breaks) throw new Error('timeout');
            c.log.push(`write ${address.toString(16)}`); Buffer.from(data).copy(c.flash, address); reportProgress(0, data.length / 2, data.length); reportProgress(0, data.length, data.length); c.kept = flashSize;
        }
        async writeReg(a, v, mask) { c.log.push(`reg ${a.toString(16)}=${v} ${(mask >>> 0).toString(16)}`); }
        async after(m) { if (m === 'hard_reset') c.resets++; }
    }
    class Transport { async disconnect() { c.closed = (c.closed ?? 0) + 1; } }
    c.load = async () => ({ ESPLoader, Transport });
    return c;
}
/** A flash with this firmware on it, and something in each partition for data. */
function flashed(o) {
    const f = Buffer.alloc(2 << 20, 0xFF);
    file(o).copy(f);
    for (const [name, , , offset] of (o?.parts ?? TABLE)) if (['nvs', 'nvs2', 'sounds'].includes(name)) f.fill(0x55, offset, offset + 100);
    return f;
}
function setup(c, more) {
    const s = { steps: [], released: 0, web: github(more) };
    s.fw = create({ fetch: s.web.fetch, serial: () => FakePort, load: c.load, release: async () => { s.released++; }, progress: (p) => s.steps.push(p), quietMs: 20 });
    s.names = () => [...new Set(s.steps.map(p => p.step))].join();
    s.install = (o) => s.fw.install({ port: 'COM7', tag: 'v2.0', variant: 'esp32s3_full', ...o });
    return s;
}
const holds = (f, b = bytes) => image.readInstall(b).parts.every(p => f.subarray(p.address, p.address + p.data.length).equals(p.data)), data = (f) => [0x9000, 0x110000, 0x120000].map(o => f[o] === 0x55).join();
{
    const c = chip({ flash: flashed({ info: { build: 60, fill: 0x77 } }) }), s = setup(c), l = await s.fw.list('pre', { version: '2.0', build: 60, variant: 'esp32s3_full' });
    check(l.update === 'v2.0' && l.list[0].variants.join() === 'esp32s3_full,esp32_full' && !JSON.stringify(l).includes('http://') && !('files' in l.list[0]), 'the list for the page', l);
    const looked = await s.fw.look('COM7');
    check(looked.chip === 'ESP32-S3' && looked.info.build === 60 && looked.kind === 'dsp' && s.released === 1 && c.resets === 1 && !c.log.some(x => /write|erase/.test(x)), 'a look at the device changes nothing and starts it again', [looked, c.log]);
    check(c.revisions === 0, 'an S3 is not asked for its revision: esptool-js would read an address that only the ESP32 has');
    s.steps.length = 0;
    const r = await s.install({ erase: false });
    check(r.written.join() === 'firmware' && holds(c.flash) && data(c.flash) === 'true,true,true' && c.kept === 'keep', 'an upgrade writes the firmware only', [r, c.log]);
    check(s.names() === 'download,connect,compare,write,restart' && s.steps.filter(p => p.step === 'write').at(-1).done === 20000, 'it says what it does', s.names());
    c.log.length = 0; check(!(await s.install({ erase: false })).written.length && !c.log.some(x => /write|erase/.test(x)), 'the same version again writes nothing', c.log);
}
{
    // It runs from the second place since an update over WiFi: both sectors of otadata have to be those of the file, or the old one goes on
    const c = chip({ flash: flashed({ info: { build: 60 } }) }), s = setup(c); c.flash.fill(0xFF, 0xF000, 0xF020); c.flash.writeUInt32LE(2, 0xF000); c.flash.writeUInt32LE(0x55F63774, 0xF01C);
    await s.install({ erase: false });
    check(c.flash.subarray(0xF000, 0x10000).every(v => v === 0xFF) && holds(c.flash), 'an upgrade over USB after one over WiFi runs, too', c.log);
}
{
    const c = chip({ flash: flashed({ info: { build: 60 } }) }), s = setup(c), before = Buffer.from(c.flash);
    const asks = await s.install({ erase: true });
    check(asks.plan?.fresh.join() === 'presets,settings,sounds' && c.flash.equals(before) && c.resets === 1, 'a fresh install first says what gets lost and changes nothing', asks);
    check((await s.install({ erase: true, accepted: ['presets', 'settings'] })).plan && c.flash.equals(before), 'also if the user does not know of all of it');
    const r = await s.install({ erase: true, accepted: ['presets', 'settings', 'sounds'] });
    check(r.written.length === 4 && holds(c.flash) && data(c.flash) === 'false,false,false' && c.log.some(x => x === 'erase'), 'then everything is erased and written', [r, c.log]);
}
{
    const c = chip({ flash: flashed({ info: { dataFormat: 9 } }) }), s = setup(c), before = Buffer.from(c.flash), r = await s.install({ erase: false });
    check(r.plan?.why === 'format' && r.plan.upgrade === null && c.flash.equals(before), 'an upgrade that is only possible after erasing says so and changes nothing', r);
}
{
    const c = chip(), s = setup(c), r = await s.install({ erase: true });
    check(r.written.length === 4 && holds(c.flash), 'an empty chip needs no question', r);
    const e = await error(() => s.install({ variant: 'esp32_pots' })); check(/not there any more/.test(e), 'a variant that does not exist', e);
    const other = setup(chip({ name: 'ESP32', size: '4MB' })); check(/This is an ESP32/.test(await error(() => other.install({ erase: true }))), 'firmware for another chip');
    FakePort.ids = { path: 'COM8' }; check(/COM7 is gone/.test(await error(() => s.install({ erase: true }))), 'the device was unplugged'); FakePort.ids = { path: 'COM7', vendorId: '303a', productId: '1001' };
}
{
    const c = chip(); c.dead = true; const s = setup(c), e = await s.fw.look('COM7').then(() => null, (x) => x);
    check(e?.bootButton && /COM7 does not answer/.test(e.message) && !s.fw.busy(), 'a chip that does not answer: with its BOOT button it may', e?.message);
    c.dead = false; c.breaks = true; check(await error(() => s.install({ erase: true })) === 'timeout' && c.resets === 1 && !s.fw.busy() && !s.fw.writing(), 'it breaks off: the port is free again');
    c.breaks = false; check((await s.install({ erase: true })).written.length === 4 && holds(c.flash), 'and it can be done once more');
}
{
    // Pins that the old firmware left held: the new one takes the hold off, or the app does it for one that does not know of it
    const frees = file({ info: { frees: true } }), run = async (o, b, pins = [8, 5, 15], dies) => {
        const c = chip({ flash: flashed({ info: { build: 60, fill: 0x77 } }), ...o }), s = setup(c, b && ((u) => /\.bin$/.test(u) ? { body: b } : /latest|per_page/.test(u) ? { json: /latest/.test(u) ? rel('v2.0', 'Release v2.0 (build 70)', 31, [asset('esp32s3_full_install.bin', b), asset('esp32_full_install.bin', b)]) : [] } : null));
        FakePort.device = (p, m) => { if (same(m, ASK)) { c.log.push('quiet'); p.emit('data', ready(...pins)); } };
        if (dies) { c.breaks = true; await error(() => s.install({ erase: false })); c.breaks = false; FakePort.device = null; c.log.length = 0; }
        const r = await (o?.look ? s.fw.look('COM7') : s.install({ erase: false, variant: o?.name === 'ESP32' ? 'esp32_full' : 'esp32s3_full' }));
        FakePort.device = null;
        return { log: c.log, regs: c.log.filter(x => /^reg 600080d/.test(x)), r };
    };
    const a = await run({}, frees); check(a.log[0] === 'quiet' && a.log[1] === 'boot' && a.r.written.join() === 'firmware' && !a.regs.length, 'silent before the chip restarts, and the new firmware takes the hold off', a.log);
    const b = await run({}); check(b.regs.join() === 'reg 600080d8=0 8120' && b.log.indexOf(b.regs[0]) > b.log.findIndex(x => /write/.test(x)), 'older firmware would stay silent for ever: the app takes it off', b.log);
    check((await run({}, undefined, [21, 38, 48])).regs.join() === 'reg 600080d8=0 200000,reg 600080dc=0 8020000', 'pins from 22 on have another register');
    const l = await run({ look: true }); check(l.log[0] === 'quiet' && !l.regs.length, 'a look: the same firmware starts again', l.log);
    check((await run({}, undefined, undefined, true)).regs.join() === 'reg 600080d8=0 8120', 'also if it is written only at the second try, when nobody answers');
    const e = await run({ name: 'ESP32', size: '4MB', flash: flashed({ chip: CLASSIC, info: { build: 60, fill: 0x77 } }) }, file({ chip: CLASSIC })); check(e.log[0] === 'quiet' && !e.log.some(x => /^reg/.test(x)), 'the classic ESP32 loses every hold with its reset', e.log);
}
{
    const c = chip({ flash: flashed() }), s = setup(c, (u) => /\.bin$/.test(u) ? { hangs: true } : null), before = Buffer.from(c.flash), job = error(() => s.install({ erase: false }));
    await wait(30);
    check(s.fw.busy() && !s.fw.writing() && /being installed/.test(await error(() => s.fw.look('COM7'))), 'one thing at a time');
    s.fw.cancel(); check(await job === 'Cancelled' && c.flash.equals(before) && !s.released, 'cancelled while it loads: the device was not touched', s.released);
}

// ─── What the screen says ────────────────────────────────────────────────────
{
    const f = firmwareCore, r = { variants: ['esp32_full', 'esp32s3_serial', 'esp32s3_full'] };
    check(f.text({ version: '2.0', build: 68, variant: 'esp32s3_full' }) === '2.0, build 68, esp32s3_full' && f.text({ version: '2.0', build: 0, variant: '' }) === '2.0, own build', 'names of versions');
    check(same(f.variants(r).map(g => [g.chip, g.list.map(v => v.variant).join()]), [['ESP32-S3', 'esp32s3_full,esp32s3_serial'], ['ESP32', 'esp32_full']]) && f.variants(r, 'ESP32').length === 1, 'variants by chip', f.variants(r));
    check(f.variantFor(r, { variant: 'esp32s3_serial' }) === 'esp32s3_serial' && f.variantFor(r, { variant: 'esp32s3' }) === undefined && f.variantFor(r, null) === undefined && f.chipOf({ variant: 'esp32s3' }) === 'ESP32-S3' && f.chipOf({ variant: 'esp32_pots' }) === 'ESP32', 'that of the device is offered, else the user chooses');
    check(f.lost(['presets', 'settings', 'sounds', 'firmware']).every(Boolean), 'everything that can get lost has a name');
}
console.log(fails ? `${fails} FAIL` : 'ALL PASS');
process.exit(fails ? 1 : 0);

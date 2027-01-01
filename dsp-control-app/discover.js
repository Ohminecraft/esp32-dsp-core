/**
 * @file discover.js
 * @brief Finds the devices in the network: the main process can do what a page cannot, ask with mDNS and try addresses quickly.
 *
 * First those that are quick to find: the name of the device (mDNS), the addresses it had before, and the access point of a device.
 * Only if none of them answers, or if `all` is wanted, every address of the networks this computer is in. What answers counts as a
 * device once it has sent a frame of its protocol over WebSocket, so a printer with a web page is none.
 */
const os = require('os'), net = require('net'), dgram = require('dgram');
const WebSocket = require('ws');

const NAMES = ['esp32-dsp', 'esp32-dsp-2', 'esp32-dsp-3'];                              // the second device of a network gets a number
const ACCESS_POINT = '192.168.4.1';
const WIFI_STATUS = 0x13, FIRMWARE_GET = 0x6C, FIRMWARE_REPORT = 0x6D, ACCESS_REPORT = 0x76, SYSTEM = 0xF0;       // see js/protocol.js
const USUAL = { port: 80, mdns: { address: '224.0.0.251', port: 5353 }, askMs: [0, 250, 800], quickMs: 1600, tryMs: 700, helloMs: 1500, atOnce: 64, interfaces: () => os.networkInterfaces() };

const toNumber = (ip) => ip.split('.').reduce((n, b) => n * 256 + Number(b), 0);
const toText = (n) => [24, 16, 8, 0].map(s => Math.floor(n / 2 ** s) % 256).join('.');

/** The own addresses in networks where a device can be: [{ address, first, last }]. Of a large network only the 254 around the own one */
function networks(interfaces) {
    return Object.values(interfaces).flat().filter(i => i && (i.family === 'IPv4' || i.family === 4) && !i.internal && !i.address.startsWith('169.254.')).map(i => {
        const own = toNumber(i.address), size = Math.min(256, 2 ** 32 - toNumber(i.netmask)), base = Math.floor(own / size) * size;
        return { address: i.address, own, first: base + 1, last: base + size - 2 };
    }).filter(n => n.last > n.first);
}

// ─── mDNS ────────────────────────────────────────────────────────────────────

function question(names) {
    const list = names.map(n => Buffer.concat([...[n, 'local'].map(l => Buffer.from([l.length, ...Buffer.from(l)])), Buffer.from([0, 0, 1, 0x80, 1])]));       // A, IN, answer to me alone
    return Buffer.concat([Buffer.from([0, 0, 0, 0, 0, list.length, 0, 0, 0, 0, 0, 0]), ...list]);
}

/** The addresses that an answer gives for one of the names. */
function answers(b, names) {
    const out = [];
    let o = 12;
    const name = () => {
        const parts = [];
        let at = o, end = 0;
        for (let hops = 0; hops < 20 && at < b.length; hops++) {
            const n = b[at];
            if (n >= 0xC0) { end ||= at + 2; at = (n & 0x3F) << 8 | b[at + 1]; continue; }
            if (!n) { end ||= at + 1; break; }
            parts.push(b.toString('latin1', at + 1, at + 1 + n));
            at += n + 1;
        }
        o = end || b.length;
        return parts.join('.').toLowerCase();
    };
    if (b.length < 12 || !(b[2] & 0x80)) return out;
    for (let n = b.readUInt16BE(4); n > 0 && o < b.length; n--) { name(); o += 4; }
    for (let n = b.readUInt16BE(6) + b.readUInt16BE(8) + b.readUInt16BE(10); n > 0 && o + 10 < b.length; n--) {
        const who = name();
        if (o + 10 > b.length) break;
        const type = b.readUInt16BE(o), size = b.readUInt16BE(o + 8);
        o += 10;
        if (type === 1 && size === 4 && o + 4 <= b.length && names.some(x => who === `${x}.local`)) out.push([...b.subarray(o, o + 4)].join('.'));
        o += size;
    }
    return out;
}

function askNames(own, o, found, signal) {
    for (const { address } of own) {
        const s = dgram.createSocket('udp4'), timers = [];
        const close = () => { timers.forEach(clearTimeout); try { s.close(); } catch (e) { /* it is */ } };
        s.on('error', close);                           // this network does not let us: the others may
        s.on('message', (b) => { try { answers(b, NAMES).forEach(found); } catch (e) { /* not an answer */ } });
        s.bind({ address, port: 0 }, () => {
            try { s.setMulticastInterface(address); } catch (e) { /* the system chooses */ }
            timers.push(...o.askMs.map(ms => setTimeout(() => s.send(question(NAMES), o.mdns.port, o.mdns.address, () => {}), ms)));
        });
        signal.addEventListener('abort', close, { once: true });
    }
}

// ─── Is it a device? ─────────────────────────────────────────────────────────

const frame = (cmd) => Buffer.from([0xAA, 0x55, cmd, SYSTEM, 0, 0, cmd ^ SYSTEM]);

/** The frames in a message: [{ cmd, data }]. */
function frames(b) {
    const list = [];
    for (let o = 0; o + 7 <= b.length && b[o] === 0xAA && b[o + 1] === 0x55;) {
        const n = b[o + 4] | b[o + 5] << 8, end = o + 6 + n;
        if (end >= b.length || b.subarray(o + 2, end).reduce((x, v) => x ^ v, 0) !== b[end]) break;
        list.push({ cmd: b[o + 2], data: b.subarray(o + 6, end) });
        o = end + 1;
    }
    return list;
}

/** { ip, version, build, variant, network, locked } of the device there, null = there is none. Older firmware has no version; locked: it has a password */
function hello(ip, o, signal) {
    return new Promise((resolve) => {
        const ws = new WebSocket(`ws://${ip}:${o.port}/ws`, { handshakeTimeout: o.helloMs });
        let device = null, timer = null;
        const done = () => { clearTimeout(timer); signal.removeEventListener('abort', done); ws.removeAllListeners(); ws.on('error', () => {}); ws.terminate(); resolve(device); };
        signal.addEventListener('abort', done);
        ws.on('open', () => { timer = setTimeout(done, o.helloMs); ws.send(frame(WIFI_STATUS)); ws.send(frame(FIRMWARE_GET)); });
        ws.on('message', (b) => {
            for (const f of frames(Buffer.from(b))) {
                device ??= { ip };
                if (f.cmd === WIFI_STATUS && f.data.length > 6) device.network = f.data[0] === 1 ? f.data.toString('utf8', 7, 7 + f.data[6]) : '';
                if (f.cmd === ACCESS_REPORT && f.data[0] === 1) device.locked = true;       // it says nothing else before a login
                if (f.cmd === FIRMWARE_REPORT && f.data.length > 7) {
                    const [version, variant] = f.data.toString('latin1', 6).split('\0');
                    Object.assign(device, { version, variant, build: f.data.readUInt32LE(2) });
                }
            }
            if (!device) return;
            clearTimeout(timer);
            timer = setTimeout(done, device.version && device.network !== undefined ? 0 : 300);     // the other answer comes at once, or not at all
        });
        ws.on('error', done);
        ws.on('close', done);
    });
}

/** Does anything take a connection there? */
const listens = (ip, o, signal) => new Promise((resolve) => {
    const s = net.connect({ host: ip, port: o.port });
    const done = (yes) => { clearTimeout(t); signal.removeEventListener('abort', stop); s.destroy(); resolve(yes); }, stop = () => done(false);
    const t = setTimeout(stop, o.tryMs);
    signal.addEventListener('abort', stop);
    s.on('connect', () => done(true));
    s.on('error', stop);
});

/**
 * Ends when everything was tried, or with the signal. Returns the devices, in the order in which they were found.
 * @param quick         only what is found quickly, whether that is something or not
 * @param known         addresses that a device had before
 * @param all           try every address, also if one was found quickly
 * @param found(d)      each device at once, see hello()
 * @param trying(net)   now the addresses of this network, as '192.168.1.x'
 */
async function find({ known = [], all = false, quick: only = false, found = () => {}, trying = () => {} } = {}, signal = new AbortController().signal, options = {}) {
    const o = { ...USUAL, ...options }, own = networks(o.interfaces()), devices = [], seen = new Map();
    const look = (ip) => {
        if (!seen.has(ip)) seen.set(ip, hello(ip, o, signal).then(d => { if (d && !signal.aborted) { devices.push(d); found(d); } }));
        return seen.get(ip);
    };
    const quick = new AbortController(), stop = () => quick.abort();
    signal.addEventListener('abort', stop);
    askNames(own, o, look, quick.signal);
    for (const ip of known) if (net.isIPv4(ip)) look(ip);
    if (own.some(n => toNumber(ACCESS_POINT) >= n.first && toNumber(ACCESS_POINT) <= n.last)) look(ACCESS_POINT);
    await new Promise(resolve => { const t = setTimeout(resolve, o.quickMs); quick.signal.addEventListener('abort', () => { clearTimeout(t); resolve(); }); });
    await Promise.all(seen.values());
    if (!only && (all || !devices.length)) {
        for (const n of own) {
            if (signal.aborted) break;
            trying(toText(n.first).replace(/\d+$/, 'x'));
            const list = [];
            for (let i = n.first; i <= n.last; i++) if (i !== n.own && !seen.has(toText(i))) list.push(toText(i));
            const walk = async () => { while (list.length && !signal.aborted) { const ip = list.shift(); if (await listens(ip, o, signal)) await look(ip); } };
            await Promise.all(Array.from({ length: o.atOnce }, walk));
        }
        await Promise.all(seen.values());
    }
    stop();
    signal.removeEventListener('abort', stop);
    return devices;
}

module.exports = { find, networks, question, answers };

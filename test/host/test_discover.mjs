// The app in Electron looks for devices in the network (discover.js): simulated devices on addresses of this computer (127.0.0.x).
//   node test_discover.mjs
import { createRequire } from 'node:module';
import dgram from 'node:dgram';
import http from 'node:http';
const require = createRequire(import.meta.url);
const { find, networks, question, answers } = require('../../dsp-control-app/discover.js');
const { WebSocketServer } = require('../../dsp-control-app/node_modules/ws');

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  find devices: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + JSON.stringify(more)); } };
const text = (s) => [...Buffer.from(s)];
const frame = (cmd, data) => { const b = [cmd, 0xF0, data.length & 255, data.length >> 8, ...data]; return Buffer.from([0xAA, 0x55, ...b, b.reduce((x, v) => x ^ v, 0)]); };
const PORT = 20000 + process.pid % 20000;

/** A device: old = firmware that does not know what it is. */
async function device(ip, { old = false, build = 68, network = 'Home', password = false } = {}) {
    const server = new WebSocketServer({ port: PORT, host: ip, path: '/ws' }), d = { asked: 0, stop: () => { server.clients.forEach(c => c.terminate()); server.close(); } };
    await new Promise(r => server.on('listening', r));
    server.on('connection', (c) => c.on('message', (m) => {
        d.asked++;
        if (password) { c.send(frame(0x76, [1, 0, ...Array(24).fill(7)])); return; }
        if (m[2] === 0x13) c.send(frame(0x13, [network ? 1 : 2, ...ip.split('.').map(Number), 200, network.length || 7, ...text(network || 'ESP-DSP')]));
        else if (m[2] === 0x6C) c.send(old ? frame(0xFF, [1]) : frame(0x6D, [1, 0, build, 0, 0, 0, ...text('2.0\0esp32s3_full')]));
    }));
    return d;
}
/** Answers questions for a name like the mDNS of the firmware. */
async function mdns(name, ip) {
    const s = dgram.createSocket('udp4'), m = { asked: 0, address: '127.0.0.1', port: 0, stop: () => s.close() };
    s.on('message', (q, from) => {
        m.asked++;
        const label = [name.length, ...text(name), 5, ...text('local'), 0], a = [0, 0, 0x84, 0, 0, 0, 0, 2, 0, 0, 0, 0,
            ...[7, ...text('printer'), 5, ...text('local'), 0], 0, 1, 0, 1, 0, 0, 0, 120, 0, 4, 127, 0, 0, 14,          // somebody else, in the same answer
            ...label, 0, 1, 0x80, 1, 0, 0, 0, 120, 0, 4, ...ip.split('.').map(Number)];
        s.send(Buffer.from(a), from.port, from.address);
    });
    await new Promise(r => s.bind(0, '127.0.0.1', r));
    m.port = s.address().port;
    return m;
}
const nobody = { address: '127.0.0.1', port: 9 };
const lan = () => ({ eth: [{ family: 'IPv4', address: '127.0.0.1', netmask: '255.255.255.240', internal: false }] });
const o = (mdns = nobody) => ({ port: PORT, mdns, interfaces: lan, quickMs: 400, tryMs: 300, helloMs: 600, askMs: [0, 50] });
const search = async (what, mdns, signal) => { const t = Date.now(), got = [], nets = [], all = await find({ ...what, found: d => got.push(d.ip), trying: n => nets.push(n) }, signal, o(mdns)); return { all, got, nets, ms: Date.now() - t, ips: all.map(d => d.ip).sort().join() }; };

const own = networks({ a: [{ family: 'IPv4', address: '192.168.1.77', netmask: '255.255.255.0' }, { family: 'IPv6', address: 'fe80::1', netmask: 'ffff::' }], b: [{ family: 'IPv4', address: '10.1.2.3', netmask: '255.0.0.0' }],
                       c: [{ family: 'IPv4', address: '169.254.3.4', netmask: '255.255.0.0' }], d: [{ family: 'IPv4', address: '127.0.0.1', netmask: '255.0.0.0', internal: true }], e: [{ family: 'IPv4', address: '10.0.0.1', netmask: '255.255.255.255' }] });
check(own.length === 2 && own[0].last - own[0].first === 253 && own[1].last - own[1].first === 253, 'networks: 254 addresses each, also of a large one; not itself, not without an address', own);
const q = question(['esp32-dsp']);
check(q.readUInt16BE(4) === 1 && !answers(q, ['esp32-dsp']).length && !answers(Buffer.from([1, 2, 3]), ['x']).length && !answers(Buffer.alloc(60, 0xFF), ['x']).length, 'mDNS: a question or rubbish is no answer');

const one = await device('127.0.0.5'), name = await mdns('esp32-dsp', '127.0.0.5');
let r = await search({}, name);
check(r.ips === '127.0.0.5' && r.all[0].version === '2.0' && r.all[0].build === 68 && r.all[0].variant === 'esp32s3_full' && r.all[0].network === 'Home', 'by its name: with version, build, variant and network', r);
check(!r.nets.length && r.ms < 1500, 'then no other address is tried', r);
r = await search({ known: ['127.0.0.5', 'esp32-dsp.local', '127.0.0.9'] });
check(r.ips === '127.0.0.5' && !r.nets.length, 'by an address that it had before', r);
const two = await device('127.0.0.9', { old: true, network: '' });
r = await search({});
check(r.ips === '127.0.0.5,127.0.0.9' && r.nets.join() === '127.0.0.x' && r.got.length === 2, 'by trying every address, both devices', r);
check(r.all.find(d => d.ip.endsWith('.9')).version === undefined && r.all.find(d => d.ip.endsWith('.9')).network === '', 'one with older firmware, at its own access point', r.all);
r = await search({ all: true }, name);
check(r.ips === '127.0.0.5,127.0.0.9' && one.asked > 0, 'all: a second device beside the one that was found quickly', r);

const closed = await device('127.0.0.7', { password: true });
r = await search({ known: ['127.0.0.7'] });
check(r.ips === '127.0.0.7' && r.all[0].locked === true && r.all[0].version === undefined, 'one with a password: it is there, and says no more', r);
closed.stop();

const web = http.createServer((_, a) => a.end('printer'));
await new Promise(r2 => web.listen(PORT, '127.0.0.3', r2));
const other = new WebSocketServer({ port: PORT, host: '127.0.0.4', path: '/ws' });
other.on('connection', (c) => c.send('hello'));
two.stop(); one.stop();
r = await search({}, name);
check(!r.all.length, 'a page or a WebSocket of something else is no device', r);
check(r.ms < 4000, 'nothing there: it ends soon', r.ms);
const late = await device('127.0.0.6'), stop = new AbortController();
r = await search({ quick: true });
check(!r.all.length && !r.nets.length && r.ms < 1500, 'quick: not every address, also if nothing was found', r);
setTimeout(() => stop.abort(), 100);
r = await search({}, nobody, stop.signal);
check(!r.all.length && r.ms < 300, 'the user stops it', r);
late.stop(); web.close(); other.close(); name.stop();
console.log(fails ? `${fails} FAILED` : 'ALL PASS');
process.exit(fails ? 1 : 0);

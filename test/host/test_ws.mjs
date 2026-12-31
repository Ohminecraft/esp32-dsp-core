// The WebSocket connection of the app in Electron (ws-transport.js) with devices that go away.
//   node test_ws.mjs
import { createRequire } from 'node:module';
const require = createRequire(import.meta.url);
const WsTransport = require('../../dsp-control-app/ws-transport.js');
const { WebSocketServer } = require('../../dsp-control-app/node_modules/ws');

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  WebSocket: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + JSON.stringify(more)); } };
const wait = (ms) => new Promise(r => setTimeout(r, ms));

async function device() {
    const server = new WebSocketServer({ port: 0, host: '127.0.0.1' });
    await new Promise(r => server.on('listening', r));
    const d = { url: `ws://127.0.0.1:${server.address().port}`, got: [], client: null };
    server.on('connection', (c) => { d.client = c; c.on('message', (m) => d.got.push(...m)); });
    d.stop = () => { d.client?.terminate(); server.close(); };
    return d;
}
function app() {
    const t = new WsTransport(), a = { t, lost: 0, got: [] };
    t.onDisconnected(() => a.lost++);
    t.onData((b) => a.got.push(...b));
    a.send = (...b) => t.send(b).then(() => 'sent', (e) => e.message);
    return a;
}

// The device restarts or loses its power: it does not answer the close. The app gives that connection up 30 s later (here at once),
// when it has long been connected again.
for (const [name, leave] of [['disconnect, connect again', (t) => t.disconnect()], ['connect to another address', () => {}]]) {
    const old = await device(), now = await device(), a = app();
    await a.t.connect(old.url);
    old.client._socket.pause();
    await leave(a.t);
    await a.t.connect(now.url);
    old.client.send(Buffer.from([1, 2]));       // was still on its way
    await wait(50);
    check(!a.got.length, `${name}: nothing of the old connection arrives`, a.got);
    old.client.terminate();
    await wait(50);
    check(a.lost === 0, `${name}: the end of the old connection is not taken for the end of the new one`, a.lost);
    const sent = await a.send(7);
    now.client.send(Buffer.from([9]));
    await wait(50);
    check(sent === 'sent' && now.got.join() === '7' && a.got.at(-1) === 9, `${name}: the new connection works`, [sent, now.got, a.got]);
    old.stop(); now.stop();
}
{
    const d = await device(), a = app();
    await a.t.connect(d.url);
    d.client.terminate();
    await wait(50);
    const sent = await a.send(1);
    check(a.lost === 1 && sent === 'WebSocket not connected', 'a lost connection is reported once', [a.lost, sent]);
    d.stop();
    const refused = await a.t.connect(d.url).then(() => '', (e) => e.code ?? e.message);
    check(refused === 'ECONNREFUSED', 'no device: connect fails', refused);
    const next = await device();
    await a.t.connect(next.url);
    check(await a.send(3) === 'sent', 'and works again when there is one');
    next.stop();
}
{
    // An address where something takes the connection and says nothing: a device that hangs
    const net = require('node:net'), mute = net.createServer(() => {}), a = app();
    await new Promise(r => mute.listen(0, '127.0.0.1', r));
    a.t.connectMs = 200;
    const from = Date.now(), said = await a.t.connect(`ws://127.0.0.1:${mute.address().port}/ws`).then(() => 'open', (e) => e.message);
    await wait(50);
    check(said !== 'open' && Date.now() - from < 1000, 'an address that says nothing is given up', [said, Date.now() - from]);
    check(a.lost === 0, 'and what was never connected is not reported as lost', a.lost);
    mute.close();
}
process.exit(fails ? 1 : 0);

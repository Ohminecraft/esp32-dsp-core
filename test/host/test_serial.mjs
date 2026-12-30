// The serial port of the app in Electron (serial.js) with a device that stopped reading, and what tells that a device went silent.
//   node test_serial.mjs
import { createRequire } from 'node:module';
import { EventEmitter } from 'node:events';
import { LinkWatch } from '../../dsp-control-app/js/link-watch.js';
const require = createRequire(import.meta.url);
const { SerialPortManager } = require('../../dsp-control-app/js/serial.js');

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  Serial: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + JSON.stringify(more)); } };
const within = (p, ms) => Promise.race([p.then((v) => ['ok', v], (e) => ['refused', String(e?.message ?? e)]), new Promise(r => setTimeout(() => r(['still waiting']), ms))]);

// As Windows does it: a write ends when the device has taken it, drain() and close() wait for that as well
class Port extends EventEmitter {
    waiting = [];
    static opens = true; static reads = true; static closes = true; static drained = 0; static written = [];
    constructor(o) { super(); this.path = o.path; this.isOpen = false; }
    open(cb) { this.later = () => { this.isOpen = true; cb(); }; if (Port.opens) setImmediate(this.later); }
    write(b, cb) { if (Port.reads) { Port.written.push(...b); setImmediate(cb); } else this.waiting.push(cb); }
    drain(cb) { Port.drained++; if (Port.reads) setImmediate(cb); }
    close(cb) { if (!Port.closes) return; this.isOpen = false; setImmediate(() => { this.waiting.splice(0).forEach(w => w(new Error('Writing to COM port (GetOverlappedResult): Operation aborted'))); cb?.(); this.emit('close'); }); }
}
const manager = () => { const m = new SerialPortManager(); m._SerialPort = Port; m.openMs = 60; m.sendMs = 60; m.closeMs = 60; return m; };

{
    const m = manager();
    await m.connect('COM4');
    check((await within(m.send(Buffer.from([1, 2])), 500))[0] === 'ok' && Port.written.join() === '1,2', 'a device that reads gets the bytes');
    Port.reads = false;
    const r = await within(m.send(Buffer.from([3])), 500);
    check(r[0] === 'refused' && /does not read/.test(r[1]), 'a device that does not read: send ends with an error instead of waiting for ever', r);
    check(Port.drained === 0, 'never drain(): it blocks one of the few threads of the app for as long as the device does not read', Port.drained);
    Port.closes = false;
    check((await within(m.disconnect(), 500))[0] === 'ok', 'disconnect ends although the port does not close');
    Port.closes = Port.reads = true;
    check((await within(m.connect('COM4'), 500))[0] === 'ok' && (await within(m.send(Buffer.from([4])), 500))[0] === 'ok', 'and the app can connect again');
}
{   // the app closes the port while the device still has not taken something
    const m = manager(); m.sendMs = 400;
    await m.connect('COM4');
    Port.reads = false;
    const sent = m.send(Buffer.from([6]));
    await m.disconnect();
    const r = await within(sent, 200);
    check(r[0] === 'ok' && r[1] === false, 'what was still waiting when the app closed the port is no error', r);
    Port.reads = true;
}
{   // the old port closes late: that must not end the new connection
    const m = manager(); let lost = 0; const got = [];
    m.onDisconnect(() => lost++); m.onData((b) => got.push(...b));
    await m.connect('COM4'); const old = m._port;
    Port.closes = false; await m.disconnect(); Port.closes = true;
    await m.connect('COM4');
    old.emit('data', Buffer.from([9])); old.emit('close');
    check(lost === 0 && !got.length, 'a port given up does not speak for the new one', [lost, got]);
    m._port.emit('data', Buffer.from([5])); m._port.emit('close');
    check(lost === 1 && got.join() === '5', 'the new one does', [lost, got]);
}
{   // Windows does not come back from opening
    const m = manager(); let lost = 0;
    m.onDisconnect(() => lost++);
    Port.opens = false;
    const p = m.connect('COM4'), late = await new Promise(r => setTimeout(() => r(m._port), 5));
    const r = await within(p, 500);
    check(r[0] === 'refused' && /does not open/.test(r[1]) && !m.isConnected(), 'a port that does not open: connect ends with an error instead of waiting for ever', r);
    Port.opens = true;
    late.later(); await new Promise(r => setTimeout(r, 20));
    check(!late.isOpen && !lost, 'if it opens after all, it is closed again', [late.isOpen, lost]);
    check((await within(m.connect('COM4'), 500))[0] === 'ok' && m.isConnected(), 'and the app can connect');
}
{
    const w = new LinkWatch();
    w.start(1000);
    check(w.check(1000 + w.QUIET_MS - 1) === '', 'no word for a short time is nothing');
    check(w.check(1000 + w.QUIET_MS) === 'quiet' && w.check(1100 + w.QUIET_MS) === '', 'silence is reported once');
    check(w.heard(1200 + w.QUIET_MS) === true && w.heard(1300 + w.QUIET_MS) === false, 'and that it is over, once: the device may have restarted');
    const t = 1300 + w.QUIET_MS;
    w.check(t + w.QUIET_MS);
    check(w.check(t + w.LOST_MS) === 'lost' && w.check(t + w.LOST_MS + 5000) === '', 'a long silence is the end, once');
    check(w.check(t + 9e6) === '' && w.heard(t + 9e6) === false, 'nothing without a connection');
    w.start(0); w.restarts(5000);
    check(w.heard(5400) === false, 'told to restart: what the device says before it goes down counts as before');
    check(w.heard(7500) === true && w.heard(7600) === false, 'its first word after the restart counts, once: the settings may be others');
    w.restarts(8000); w.check(7600 + w.QUIET_MS);
    check(w.heard(14000) === true && w.heard(14100) === false, 'a slow restart as well');
    w.restarts(15000); w.stop(); w.start(20000);
    check(w.heard(20100) === false, 'a new connection has nothing to do with it');
    w.stop(); w.restarts(21000);
    check(w.heard(30000) === false, 'nor has a restart without a connection');
    w.start(0); w.check(w.QUIET_MS); w.stop();
    check(w.check(1e6) === '', 'nothing after disconnecting');
}
console.log(fails ? `${fails} FAILED` : 'all passed');
process.exit(fails ? 1 : 0);

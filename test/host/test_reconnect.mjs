// A WiFi connection that was lost: which addresses the app tries, and when it stops (js/reconnect.js). The clock is simulated.
//   node test_reconnect.mjs
import { Reconnect } from '../../dsp-control-app/js/reconnect.js';

let fails = 0;
const check = (ok, name, more) => { console.log(`${ok ? 'PASS' : 'FAIL'}  Reconnect: ${name}`); if (!ok) { fails++; if (more !== undefined) console.log('      ' + JSON.stringify(more)); } };

/** at(t): the address of the device at a time, null = it is off. others: devices that are always there */
function net(at, { find = true, others = [], openMs = 100, findMs = 1600 } = {}) {
    const n = { t: 0, tried: [], open: null, closed: 0 };
    const here = () => [at(n.t), ...others].filter(Boolean);
    n.io = {
        now: () => n.t, wait: async (ms) => { n.t += ms; n.waits?.(); },
        open: async (a) => { n.tried.push(a); n.t += here().includes(a) ? openMs : 4000; n.opening?.(); if (!here().includes(a)) throw new Error('no answer'); n.open = a; },
        close: () => { n.open = null; n.closed++; },
        ...(find && { find: async () => { n.t += findMs; return here(); } })
    };
    n.r = new Reconnect(n.io);
    return n;
}

{
    const n = net((t) => t < 3000 ? null : '10.0.0.5'), got = await n.r.start(['10.0.0.5']);
    check(got === '10.0.0.5' && n.open === got && n.t < 9000 && !n.r.active, 'a device that restarts is connected again', [got, n.t]);
}
{
    const n = net((t) => t < 5000 ? null : '10.0.0.9'), got = await n.r.start(['10.0.0.5']);
    check(got === '10.0.0.9', 'also if its router gave it another address', [got, n.tried]);
}
{
    const n = net(() => '10.0.0.9', { find: false }), got = await n.r.start(['10.0.0.5', '10.0.0.9', '10.0.0.5']);
    check(got === '10.0.0.9' && n.tried.join() === '10.0.0.5,10.0.0.9', 'without a search all given addresses are tried, each once', n.tried);
}
{
    const n = net(() => null), got = await n.r.start(['10.0.0.5'], { ms: 60000 });
    check(got === null && n.t >= 60000 && n.t < 70000 && !n.r.active, 'no device: it ends after the time', [got, n.t]);
}
{
    const n = net(() => null, { others: ['10.0.0.7'] }), got = await n.r.start(['10.0.0.5'], { others: ['10.0.0.7'], ms: 20000 });
    check(got === null && !n.tried.includes('10.0.0.7'), 'another device that was there before is not taken for it', [got, n.tried]);
}
{
    const n = net(() => null, { others: ['10.0.0.7', '10.0.0.8'] }), got = await n.r.start(['10.0.0.5'], { ms: 20000 });
    check(got === null, 'one of several unknown ones neither', [got, n.tried]);
}
{
    const n = net((t) => t < 9000 ? null : '10.0.0.5', { others: ['10.0.0.7'] }), got = await n.r.start(['10.0.0.5'], { search: false });
    check(got === '10.0.0.5' && !n.tried.includes('10.0.0.7'), 'with search off only the given addresses count', [got, n.tried]);
}
{
    const n = net(() => null);
    let waits = 0;
    n.waits = () => { if (++waits === 2) n.r.stop(); };
    const got = await n.r.start(['10.0.0.5']);
    check(got === null && waits === 2 && !n.r.active, 'stop() ends it', [got, waits]);
}
{
    const n = net(() => '10.0.0.5');
    n.opening = () => n.r.stop();
    const got = await n.r.start(['10.0.0.5']);
    check(got === null && n.closed === 1 && n.open === null, 'stopped while it connects: the connection is closed again', [got, n.closed]);
}
{
    const n = net((t) => t < 6000 ? null : '10.0.0.5'), first = n.r.start(['10.0.0.1']), second = n.r.start(['10.0.0.5']);
    check(await first === null && await second === '10.0.0.5', 'a new start replaces the one before');
}
{
    const n = net(() => null, { openMs: 1 }), quick = [];
    n.io.open = async () => { quick.push(n.t); n.t += 1; throw new Error('refused'); };
    delete n.io.find;
    await n.r.start(['10.0.0.5'], { ms: 20000 });
    check(quick.length <= 11, 'an address that refuses at once is asked every 2 s', quick);
}
console.log(fails ? `${fails} FAIL` : 'ALL PASS');
process.exit(fails ? 1 : 0);

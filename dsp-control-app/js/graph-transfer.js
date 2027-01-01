/**
 * @file graph-transfer.js
 * @brief Brings a drawing to the device: its graph, and settings of its blocks if they come from a file. No DOM.
 *
 * The graph goes in frames of which each waits for its answer: a refused one ends the transfer. Settings go by comparison: the state of
 * the device is read, what differs is sent, and so on until nothing does. So a frame that gets lost is sent again, and settings that
 * the device has are not sent at all. Meanwhile both outputs are muted: half of the settings can be far too loud, or a sub without
 * its low-pass.
 *
 * swap() is for two settings side by side (compare.js). It is quicker: what differs is known without reading, and instead of the mute the device
 * is silent only while the settings are on their way.
 */

import { CMD, MODULE, buildFrame, buildGetAllState, buildLoadPreset, buildSavePreset, buildSetParam } from './protocol.js';
import { graphCore } from './graph-core.js';
import { schemCore } from './schem-core.js';
import { blockSettings } from './block-settings.js';
import { cliTables } from './cli-core.js';

export const graphTransfer = (() => {
const WINDOW = 200;                                     // bytes that are on their way without an answer: the serial port of the device has room for 256
const OUTPUTS = [MODULE.POST_GAIN, MODULE.SUB_GAIN], MUTE = 1;      // blocks, and their parameter
const HUSH = 1, NEW = 2, HUSH_MS = 30;                  // flags of CMD.COMPARE; the time until the device is silent
const TRIES = 5;                                        // so often in vain, then it gives up
const NO_ANSWER = 'No answer from the device', CHANGED = 'The graph on the device has changed';

const failure = (text, block) => Object.assign(new Error(text), { block });

/**
 * @param io.send(frame)     to the device, may return a promise
 * @param io.device          blockModel.createDevice(). It gets every frame before onFrame() does
 * @param io.overrides       { block ID: dB } of the ISFs: the device wants it with other settings and does not report it
 */
function create(io, { replyMs = 3000, ackMs = 1000 } = {}) {
    let queue = Promise.resolve(), running = false, stopped = null;
    let inbox = [], wake = null, sign = 0;              // answers that nobody has looked at yet; time of the last one
    let muted = null;                                   // while the outputs are muted: { block ID: its mute before }

    /** Every frame of the device. event: what device.onFrame() has returned for it */
    function onFrame(frame, event) {
        if (event === 'state' && !running && muted) run(async () => { if (muted) await setMutes(muted); }).catch(() => {});        // a transfer has ended too early
        if (!running) return;
        const ack = frame.cmd === CMD.ACK_RESPONSE;
        if (ack || cliTables.DUMP_FRAMES.has(frame.cmd)) sign = Date.now();
        if (ack) inbox.push({ from: frame.moduleId, data: Array.from(frame.data) });
        if (event === 'state') inbox.push({ state: true });
        wake?.();
    }

    /** One after another. */
    function run(job) {
        const result = queue.then(async () => {
            running = true;
            stopped = null;
            inbox = [];
            try { return await job(); } finally { running = false; }
        });
        queue = result.catch(() => {});
        return result;
    }

    /** Ends what is running, with this reason. */
    function cancel(text) {
        if (!running) return;
        stopped = failure(text);
        wake?.();
    }

    /** The next answer that fits. undefined: for `ms` there was no sign of one. */
    async function take(fits, ms) {
        const from = Date.now();
        for (;;) {
            if (stopped) throw stopped;
            while (inbox.length) { const a = inbox.shift(); if (fits(a)) return a; }
            const left = Math.max(from, sign) + ms - Date.now();
            if (left <= 0) return undefined;
            await new Promise(r => { const t = setTimeout(r, left); wake = () => { clearTimeout(t); r(); }; });
        }
    }

    /** The whole state of the device, into its model. */
    async function readState() {
        await io.send(buildGetAllState());
        if (!await take(a => a.state, replyMs)) throw failure(NO_ANSWER);
    }

    async function sendGraph(graph) {
        for (const f of graphCore.buildFrames(graph)) {
            await io.send(f);
            const a = await take(m => m.from === MODULE.SYSTEM, replyMs);
            if (!a) throw failure(NO_ANSWER);
            if (a.data[0] !== 0) throw failure(graphCore.errorText(graph, a.data, schemCore.labelOf), a.data[2]);
        }
    }

    /** As fast as the device takes them. Returns the answers. */
    async function sendAll(frames) {
        let open = [];                                  // sent, without an answer
        const answers = [], size = () => open.reduce((sum, f) => sum + f.length, 0);
        const answer = async () => {
            const a = await take(m => m.from !== undefined, ackMs);
            if (!a) open = [];                          // lost
            else {
                answers.push(a);
                open.splice(0, open.findIndex(f => f[3] === a.from) + 1);          // they come in the order of the frames
            }
        };
        for (const f of frames) {
            while (open.length && size() + f.length > WINDOW) await answer();
            open.push(f);
            await io.send(f);
        }
        while (open.length) await answer();
        return answers;
    }

    const model = () => io.device.model;
    const muteOf = (id) => model().flat[id]?.[MUTE];

    /** want: { block ID: mute }, for an output that the device has. */
    async function setMutes(want) {
        for (let i = 0; i < TRIES; i++) {
            const ids = OUTPUTS.filter(id => want[id] !== undefined && muteOf(id) !== undefined && muteOf(id) !== want[id]);
            if (!ids.length) { if (want === muted) muted = null; return; }
            for (const a of await sendAll(ids.map(id => buildSetParam(id, MUTE, want[id])))) if (ids.includes(a.from) && a.data[0] === 0) model().flat[a.from][MUTE] = want[a.from];
        }
        throw failure(NO_ANSWER);
    }

    function mute() {
        muted ??= Object.fromEntries(OUTPUTS.map(id => [id, muteOf(id)]));
        return setMutes(Object.fromEntries(OUTPUTS.map(id => [id, 1])));
    }

    /** The blocks whose settings are not those of the file yet: [{ n, count, frames }]. */
    function missing(graph, settings, withMute = false) {
        return graph.nodes.filter(n => settings[n.id]).map(n => {
            const now = blockSettings.of(model(), n);
            const file = n.id === MODULE.SUB_GAIN && !withMute ? { ...settings[n.id], mute: now.mute } : settings[n.id];        // its mute comes at the end
            return { n, ...blockSettings.changes(n, now, file, io.overrides[n.id]) };
        }).filter(b => b.count);
    }

    const count = (list) => list.reduce((sum, b) => sum + b.count, 0);
    const notTaken = (graph, rest) => failure(`The device does not take all settings of ${rest.map(b => schemCore.labelOf(graph, b.n.id)).join(', ')}`, rest[0].n.id);

    async function sendFile(graph, settings) {
        for (let sent = false, least = Infinity, vain = 0; ;) {
            await readState();
            if (!graphCore.same(graph, model().graph)) {
                if (sent) throw failure(CHANGED);
                await mute();
                await sendGraph(graph);
            } else {
                const rest = missing(graph, settings);
                if (!rest.length) return;
                if (count(rest) < least) { least = count(rest); vain = 0; }
                else if (++vain === TRIES) throw notTaken(graph, rest);
                await mute();
                await sendAll(rest.flatMap(b => b.frames));
            }
            sent = true;
        }
    }

    /**
     * settings: { block ID: see block-settings.js } of the blocks that do not keep theirs; none at all: only the graph is sent.
     * Rejects with an Error with a readable text, `block` is the ID of the one it is about.
     */
    const apply = (graph, settings) => run(async () => {
        if (!settings) return sendGraph(graph);
        try { await sendFile(graph, settings); }
        catch (e) {
            if (muted && !stopped) await setMutes(muted).catch(() => {});
            throw e;
        }
        const own = settings[MODULE.SUB_GAIN]?.mute;
        muted = { ...Object.fromEntries(OUTPUTS.map(id => [id, muteOf(id)])), ...muted, ...(own === undefined ? {} : { [MODULE.SUB_GAIN]: own }) };
        return setMutes(muted);
    });

    /** slot 1 or 2: which of the two these are, 0: no comparison any more. */
    async function tell(slot, flags) {
        await io.send(buildFrame(CMD.COMPARE, MODULE.SYSTEM, [slot, flags]));
        const a = await take(m => m.from === MODULE.SYSTEM, replyMs);
        if (a?.data[0] !== 0) throw failure(a ? 'The device refused it' : NO_ANSWER);
    }

    async function sendOther(slot, graph, settings, flags) {
        for (let sent = false, least = Infinity, vain = 0; ;) {
            const other = !graphCore.same(graph, model().graph);
            if (other && sent) throw failure(CHANGED);
            let rest = other ? [] : missing(graph, settings, true);
            if (!other && !rest.length) return sent ? undefined : tell(slot, flags);
            if (other || count(rest) < least) { least = other ? least : count(rest); vain = 0; }
            else if (++vain === TRIES) throw notTaken(graph, rest);
            await tell(slot, flags | HUSH);
            await new Promise(r => setTimeout(r, HUSH_MS));
            if (other) {
                await sendGraph(graph);
                await readState();                      // new blocks have factory values
                rest = missing(graph, settings, true);
                await tell(slot, flags | HUSH);         // it ends by itself
            }
            await sendAll(rest.flatMap(b => b.frames));
            await tell(slot, flags);
            sent = true;
            await readState();
        }
    }

    /** One of two settings becomes what runs. slot: 1 or 2, settings: those of every block. fresh: they are others than the device had heard of there. */
    const swap = (slot, graph, settings, fresh) => run(async () => {
        try { await sendOther(slot, graph, settings, fresh ? NEW : 0); }
        catch (e) {
            if (!stopped) await tell(slot, 0).catch(() => {});
            throw e;
        }
    });

    /** A preset of the device becomes what runs, and its state the model. */
    const load = (slot) => run(async () => {
        await io.send(buildLoadPreset(slot));
        const a = await take(m => m.state ? model().preset === slot : m.from === MODULE.SYSTEM && m.data[0] !== 0, replyMs);
        if (!a?.state) throw failure(a ? `Preset ${slot + 1} cannot be loaded` : NO_ANSWER);
    });
    const save = (slot) => run(async () => {
        await io.send(buildSavePreset(slot));
        const a = await take(m => m.from === MODULE.SYSTEM, replyMs);
        if (a?.data[0] !== 0) throw failure(a ? `Preset ${slot + 1} cannot be saved` : NO_ANSWER);
    });

    return { onFrame, cancel, apply, swap, tell: (slot, fresh) => run(() => tell(slot, fresh ? NEW : 0)), load, save, send: (frames) => run(() => sendAll(frames)), read: () => run(readState) };
}

return { create };
})();

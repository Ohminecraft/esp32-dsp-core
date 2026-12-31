/**
 * @file backup.js
 * @brief All presets and system settings of a device as one text file, and back. No DOM.
 *
 *   { "format": "esp32-dsp-core backup", "version": 1, "made": "2026-12-31T10:00:00.000Z", "firmware": "2.0, build 67, esp32s3_full",
 *     "preset": 2, "presets": { "1": { a schematic, see schem-file.js }, ... }, "current": { ... }, "settings": { "mute_source": "level", ... } }
 *
 * "preset" is the one that runs, "current" what runs if it is not saved in it. "settings" have the names and values of `sys` in the CLI.
 * The device only tells what runs, so each preset is loaded once. Meanwhile it is muted, and afterwards everything is as before; if the
 * connection is lost on the way, resume() does that later.
 * Not in the file: sounds, the volume of the menu, the names and passwords of WiFi networks.
 */

import { CMD, MODULE, buildFrame, buildSetParam, floatToLE } from './protocol.js';
import { blockSettings } from './block-settings.js';
import { schemFile } from './schem-file.js';
import { cliTables } from './cli-core.js';
import { firmwareCore } from './firmware-core.js';

export const backup = (() => {
const { SYS, SYS_PARAMS, SYS_TEXTS, SYS_TEXT_MAX } = cliTables;
const FORMAT = 'esp32-dsp-core backup', VERSION = 1, PRESETS = 5, MAX_SIZE = 8 << 20;
const GAINS = [MODULE.PRE_GAIN, MODULE.POST_GAIN], MUTE = 1;            // blocks whose mute no preset touches, and their parameter. The sub is usually taken between them

const fail = (text) => { throw new Error(text); };
const schematicOf = (graph, settings) => JSON.parse(schemFile.write(graph, settings));
const mutesOf = (model) => Object.fromEntries(GAINS.map(id => [id, model.flat[id]?.[MUTE]]));

// ─── Settings ────────────────────────────────────────────────────────────────

/** The shortest number that is the same for the device. */
const short = (v) => { for (let digits = 0; digits < 8; digits++) if (Math.fround(Number(v.toFixed(digits))) === Math.fround(v)) return Number(v.toFixed(digits)); return v; };
const hasWifi = (model) => !!model.sys[SYS.WIFI_AVAIL];

function settingsOf(model) {
    const out = {};
    for (const [name, spec] of Object.entries(SYS_PARAMS)) {
        const v = model.sys[spec.key];
        if (v === undefined || name === 'wifi' && !hasWifi(model)) continue;
        out[name] = spec.kind === 'flag' ? !!v : spec.kind === 'pick' ? spec.names[v] : short(v);
    }
    for (const [name, key] of Object.entries(SYS_TEXTS)) if (model.sysText[key]) out[name] = model.sysText[key];
    return out;
}

/** What the device gets for a setting of the file. */
function valueOf(spec, v) {
    if (spec.kind === 'flag') return typeof v === 'boolean' ? Number(v) : fail('true or false expected');
    if (spec.kind === 'pick') return spec.names.includes(v) ? spec.names.indexOf(v) : fail(`one of ${spec.names.join(', ')} expected`);
    return Number.isFinite(v) ? Math.max(spec.min, Math.min(spec.max, v)) : fail('a number expected');
}

// ─── The device ──────────────────────────────────────────────────────────────

async function mute(t, device, want = Object.fromEntries(GAINS.map(id => [id, 1]))) {
    const now = mutesOf(device.model), ids = GAINS.filter(id => now[id] !== undefined && want[id] !== undefined && now[id] !== want[id]);
    await t.send(ids.map(id => buildSetParam(id, MUTE, want[id])));
    ids.forEach(id => { device.model.flat[id][MUTE] = want[id]; });
}

let left = null;                // { before, where }: what a device still lacks because the connection was lost

/** As it was: the preset, what was changed in it, and the mutes. */
async function putBack(t, device, before) {
    await t.load(before.preset);
    await t.apply(before.graph, before.settings);
    await mute(t, device, before.mutes);
}

/** Does job() with the device muted, and puts it back afterwards, whatever happens. */
async function meanwhile(t, device, where, job) {
    await t.read();
    const { graph, preset } = device.model;
    if (!graph || preset === null) fail('This firmware is too old for a backup');
    const before = { graph, preset, settings: blockSettings.ofGraph(device.model, graph), mutes: mutesOf(device.model) };
    left = { before, where };
    try { await mute(t, device); return await job(before); }
    finally { await putBack(t, device, before).then(() => { left = null; }, () => {}); }
}

/**
 * @param t, device         transfer and model, see schematic.task()
 * @param o.where           the port or address of the device: resume() is only for the same one
 * @param o.progress(text)
 * Returns the content of the file.
 */
const save = (t, device, { where = '', progress = () => {} } = {}) => meanwhile(t, device, where, async (before) => {
    const model = device.model, file = { format: FORMAT, version: VERSION, made: new Date().toISOString(), firmware: model.firmware ? firmwareCore.text(model.firmware) : 'unknown', preset: before.preset + 1, presets: {} };
    const settings = settingsOf(model);
    for (let slot = 0; slot < PRESETS; slot++) {
        progress(`Reading preset ${slot + 1} of ${PRESETS}`);
        await t.load(slot);
        await mute(t, device);          // a block that was not in the graph before comes back with its factory values
        file.presets[slot + 1] = schematicOf(device.model.graph, blockSettings.ofGraph(device.model, device.model.graph));
    }
    const current = schematicOf(before.graph, before.settings);
    if (JSON.stringify(current) !== JSON.stringify(file.presets[file.preset])) file.current = current;
    return `${JSON.stringify({ ...file, settings }, null, 1)}\n`;
});

/** The content of a file. An Error with a readable text: it cannot be used. */
function parse(text) {
    let f = null;
    if (text.length > MAX_SIZE) fail('this is no backup, it is too large');
    try { f = JSON.parse(text); } catch { /* not JSON */ }
    if (f?.format !== FORMAT) fail(f?.format === 'esp32-dsp-core schematic' ? 'this is a schematic. Import in the Schematic tab opens it' : 'this is no backup');
    if (f.version !== VERSION) fail('it was made by a later version of the app');
    const plain = (v) => v && typeof v === 'object' && !Array.isArray(v);
    if (!plain(f.presets) || !plain(f.settings ?? {})) fail('it is damaged');
    return f;
}

/** Everything in a file to the device. o.keepWifi: this connection needs it. Returns [what could not be restored, or was changed]. */
async function restore(t, device, text, { connected = () => true, progress = () => {}, keepWifi = false } = {}) {
    const f = parse(text), notes = [], slots = Object.keys(f.presets).map(Number).filter(n => n >= 1 && n <= PRESETS);
    await t.read();
    if (!device.model.graph) fail('This firmware is too old for a backup');
    const mutes = mutesOf(device.model), active = slots.includes(f.preset) ? f.preset : (device.model.preset ?? 0) + 1;
    const lay = async (schematic, name) => {
        try {
            const r = schemFile.read(JSON.stringify(schematic), device.model.graph);
            await t.apply(r.graph, r.settings);
            notes.push(...r.notes.map(n => `${name}: ${n}`));
            return true;
        } catch (e) {
            if (!connected()) throw e;
            notes.push(`${name} was not restored. ${e.message}`);
            return false;
        }
    };
    try {
        await mute(t, device);
        for (const n of slots) {
            progress(`Restoring preset ${n} of ${PRESETS}`);
            if (await lay(f.presets[n], `Preset ${n}`)) await t.save(n - 1);
        }
        await t.load(active - 1);
        if (f.current) await lay(f.current, 'What was not saved');
        progress('Restoring the settings');
        await putSettings(t, device, f.settings ?? {}, notes, keepWifi);
    } finally { if (connected()) await mute(t, device, mutes).catch(() => {}); }
    return notes;
}

async function putSettings(t, device, settings, notes, keepWifi) {
    const { sys, sysText } = device.model, want = [], frames = [];
    for (const [name, v] of Object.entries(settings).sort(([a], [b]) => (a === 'wifi') - (b === 'wifi'))) {            // WiFi last: it can take the memory of others
        const spec = SYS_PARAMS[name], key = spec?.key ?? SYS_TEXTS[name], bytes = spec ? null : [...new TextEncoder().encode(v)];
        if (key === undefined || (spec ? sys[key] : sysText[key]) === undefined || name === 'wifi' && !hasWifi(device.model)) { notes.push(`${name}: this device does not have it`); continue; }
        if (name === 'wifi' && !v && keepWifi) { notes.push('wifi: left on, this connection needs it'); continue; }
        try {
            const value = spec ? valueOf(spec, v) : typeof v === 'string' && bytes.length && bytes.length <= SYS_TEXT_MAX ? v : fail('a text expected');
            if (spec ? Math.fround(value) === sys[key] : value === sysText[key]) continue;
            want.push({ name, key, value, text: !spec });
            frames.push(spec ? buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [key, ...floatToLE(value)]) : buildFrame(CMD.SYS_TEXT_SET, MODULE.SYSTEM, [key, ...bytes]));
        } catch (e) { notes.push(`${name}: ${e.message}`); }
    }
    await t.send(frames);
    await t.read();
    for (const w of want) if (w.text ? device.model.sysText[w.key] !== w.value : device.model.sys[w.key] !== Math.fround(w.value)) notes.push(`${w.name}: the device did not take it`);
}

/** Is there something to put back on the device at this port? Another one is not concerned. */
const unfinished = (where) => left?.where === where;
async function resume(t, device) {
    const { before } = left;
    left = null;
    await putBack(t, device, before);
}

return { save, restore, parse, unfinished, resume, FORMAT };
})();

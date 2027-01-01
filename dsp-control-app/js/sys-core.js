/**
 * @file sys-core.js
 * @brief What the System tab shows for what a device reports, without a page: its groups and rows, the words for the values, and what
 *        is sent for what was typed. The tab itself is system-tab.js, the settings and their ranges are those of the CLI (cli-core.js).
 *
 * layout(model) returns [{ title, rows }]. A row has a kind, a name (sys.<name> in the CLI) and a label, and by its kind:
 *   number   min, max as the device has them; per: how much of it is 1 of what is shown; step, unit as shown; special: [value, word]
 *   slider   the same, on the scale of the levels
 *   ends     low, high: two numbers
 *   choice   options [{ value, label, hidden }]; a hidden one is only shown while it is set
 *   switch, text, level, info
 *   sound    slot, sound = its name in the CLI, volume = the number for its level
 *   test     outs = [[word of the CLI, label]]: where a test signal can come out
 *   backup, restore      of all presets and settings, see backup.js
 *   password for apps that come over WiFi, see access.js
 *   action   line of the CLI, again = what the button says when it asks again, done = said afterwards
 */

import { cliTables } from './cli-core.js';
import { graphCore } from './graph-core.js';
import { firmwareCore } from './firmware-core.js';

export const sysCore = (() => {
const { SYS, SYS_PARAMS, SYS_TEXTS, SOUNDS, soundLevel, TEST_PARAMS, TEST_PINK_MAX, RESET_REASONS, OFF_REASONS, crashOf } = cliTables;
const TURNS = ['Nothing', 'Volume', 'Bass', 'Mid', 'Treble', 'Sub level', 'Bluetooth volume', 'Both volumes'];                             // ENC_TURNS
const ACTIONS = ['Nothing', 'Volume, bass, mid, treble', 'Change source', 'Next preset', 'Mute', 'WiFi on or off', 'AT command 1', 'AT command 2', 'AT command 3'];      // ENC_ACTIONS
const GESTURES = [['enc_turn', 'Turn'], ['enc_push_turn', 'Press and turn'], ['enc_click1', 'One click'], ['enc_click2', 'Two clicks'], ['enc_click3', 'Three clicks'],
                  ['enc_hold', 'Hold for 1 s'], ['enc_long', 'Hold for 5 s']];
const COMMANDS = [['at1', 'AT command 1'], ['at2', 'AT command 2'], ['at3', 'AT command 3'], ['bt_vol_up', 'Bluetooth volume up'], ['bt_vol_down', 'Bluetooth volume down']];
const SOUND_NAMES = ['Switching on', 'Switching off', 'Device connected', 'Device disconnected', 'Source Bluetooth', 'Source AUX', 'Waiting for a device'];       // SOUNDS
const BT_STATES = ['not asked without a sound', 'none', 'connected', 'the module does not answer'];
const SILENT = -139;                                // the device says -140 for digital silence
const SCALE = [-96, 0];                             // of the levels, and of the threshold below them

const keyOf = (name) => SYS_PARAMS[name].key;

function layout(model) {
    const s = model.sys, has = (name) => s[keyOf(name)] !== undefined, hasText = (name) => model.sysText[SYS_TEXTS[name]] !== undefined;
    if (!has('mute_source')) return [];
    const number = (name, label, unit, o = {}) => has(name) && { kind: 'number', name, label, unit, min: SYS_PARAMS[name].min, max: SYS_PARAMS[name].max, per: 1, step: 1, ...o };
    const seconds = (name, label, o) => number(name, label, 's', { per: 1000, step: 0.1, ...o });
    const flag = (name, label) => has(name) && { kind: 'switch', name, label };
    const info = (name, label) => s[INFO[name].key] !== undefined && { kind: 'info', name, label };
    const level = (name, label) => s[LEVELS[name]] !== undefined && { kind: 'level', name, label };
    const text = (name, label) => hasText(name) && { kind: 'text', name, label };
    const choice = (name, label, names, can = () => true) => has(name) &&
        { kind: 'choice', name, label, options: names.map((n, value) => ({ value, label: n, hidden: !can(value) })).filter(o => !o.hidden || o.value === s[keyOf(name)]) };
    const ends = (name, label) => has(`${name}_min`) && { kind: 'ends', name, label, low: number(`${name}_min`, `${label}, lowest`, 'dB'), high: number(`${name}_max`, `${label}, highest`, 'dB') };

    const master = !!s[SYS.MASTER], aux = has('source'), at = hasText('at1'), tone = has('tone_db'), sub = model.subMask !== null;
    const canTurn = (v) => v < 2 || (v < 5 ? tone : v === 5 ? sub : at), canAct = (v) => [true, tone, aux, true, true, !!s[SYS.WIFI_AVAIL]][v] ?? at;
    const sound = (st, slot) => ({ kind: 'sound', name: `sound_${SOUNDS[slot]}`, sound: SOUNDS[slot], slot, label: SOUND_NAMES[slot], volume: number(soundLevel(slot), `${SOUND_NAMES[slot]}, level`, 'dB') || undefined });

    const groups = [
        ['Input', [
            aux && { ...choice('source', 'Source', ['Bluetooth', 'AUX', 'Both']), options: ['Bluetooth', 'AUX', 'Both'].map((n, value) => ({ value, label: n, hidden: value === 2 })) },       // both: set in the CLI
            level('input_level', aux ? 'Bluetooth' : 'Level'), level('aux_level', 'AUX'),
            has('mute_db') && { ...number('mute_db', 'Quiet below', 'dBFS'), kind: 'slider' }]],
        ['Mute', [
            choice('mute_source', 'When', master ? ['Never', 'When quiet', 'When quiet'] : ['Never', 'Without a clock', 'Without a clock or when quiet'], (v) => !master || v !== 1),
            seconds('mute_ms', 'Quiet for'), seconds('rate_mute_ms', 'After a new sample rate'), info('muted', 'Output')]],
        ['Power button', [
            seconds('power_on_ms', 'Hold to switch on', { special: [0, 'at once'] }), seconds('power_off_ms', 'Hold to switch off'),
            number('auto_off_min', 'Off after silence of', 'min', { special: [0, 'never'] })]],
        ['Battery', [number('batt_cells', 'Cells in series', ''), number('batt_mah', 'Capacity', 'mAh', { step: 50 }), number('batt_shunt', 'Shunt', 'mΩ'),
                     number('batt_limit_v', 'Limiters lower below', 'V per cell', { step: 0.01, special: [3.6, 'never'] }), info('batt_limit', 'Limiters lowered')]],
        ['Sounds', [...[0, 1, 2, 3, 6, 4, 5].filter(slot => model.sounds?.[slot]).map(slot => sound(model.sounds[slot], slot)),
                    model.sounds?.[6] && number('pairing_s', 'Waiting again after', 's', { special: [0, 'once'] })]],
        ['Bluetooth', [info('bt_device', 'Device'), text('bt_query', 'Question to the module'), text('bt_connected', 'Answer of a device')]],
        ['Encoder', [
            ...GESTURES.map(([name, label], i) => i < 2 ? choice(name, label, TURNS, canTurn) : choice(name, label, ACTIONS, canAct)),
            number('step_volume', 'Step of the volume', 'dB', { step: 0.1 }), number('step_tone', 'Step of the tone', 'dB', { step: 0.1 }), number('step_sub', 'Step of the sub', 'dB', { step: 0.1 }),
            number('tone_db', 'Level of its tones', 'dB', { special: [-60, 'off'] }), ...COMMANDS.map(([name, label]) => text(name, label))]],
        ['Tone controls', [ends('bass', 'Bass'), ends('mid', 'Mid'), ends('treble', 'Treble')]],
        ['Test signal', [model.test && { kind: 'test', name: 'test', label: 'Signal', outs: [['both', 'Left and right'], ['left', 'Left'], ['right', 'Right'], ...(sub ? [['sub', 'Sub']] : [])] }]],
        ['Device', [
            s[SYS.WIFI_AVAIL] ? flag('wifi', 'WiFi') : false, s[SYS.WIFI_AVAIL] === 2 && info('wifi_problem', 'WiFi did not start'), model.access !== undefined && { kind: 'password', name: 'password', label: 'Password over WiFi' }, s[SYS.DUAL_AVAIL] ? flag('dualcore', 'Both cores') : false, flag('guard', 'Output guard'),
            model.firmware && { kind: 'info', name: 'firmware', label: 'Firmware' }, info('master_mode', 'I2S clock from'), info('mute_pin', 'Mute pin'), info('last_reset', 'Last start'), crashOf(model) && { kind: 'info', name: 'crash', label: 'Last crash' }, info('last_off', 'Switched off by'), info('first_clock', 'First clock'),
            { kind: 'backup', name: 'backup', label: 'Save backup' }, { kind: 'restore', name: 'restore', label: 'Load backup' },
            { kind: 'action', name: 'reboot', label: 'Restart', again: 'Click again to restart', line: 'reboot', done: 'The device restarts' },
            { kind: 'action', name: 'defaults', label: 'Reset settings', again: 'Click again to reset', line: 'sys defaults', done: 'These settings are back to their defaults' }]]
    ];
    return groups.map(([title, rows]) => ({ title, rows: rows.filter(Boolean) })).filter(g => g.rows.length);
}

// ── What the device says about itself ──

const LEVELS = { input_level: SYS.LEVEL, aux_level: SYS.AUX_LEVEL };
const INFO = {
    muted:       { key: SYS.MUTED, text: (v) => v ? 'muted' : 'on' },
    bt_device:   { key: SYS.BT_DEVICE, text: (v) => BT_STATES[v] ?? String(v) },
    master_mode: { key: SYS.MASTER, text: (v) => v ? 'this device' : 'the source' },
    wifi_problem: { key: SYS.WIFI_AVAIL, text: () => 'not enough memory' },
    mute_pin:    { key: SYS.PIN, text: (v) => v < 0 ? 'none' : `GPIO ${v}` },
    last_reset:  { key: SYS.RESET_REASON, text: (v) => RESET_REASONS[v] ?? String(v) },
    last_off:    { key: SYS.LAST_OFF, text: (v) => OFF_REASONS[v] ?? String(v) },
    batt_limit:  { key: SYS.BATT_LIMIT, text: (v) => `${v} %` },
    first_clock: { key: SYS.FIRST_CLOCK, text: (v) => v < 0 ? 'none yet' : `${(v / 1000).toFixed(1)} s after the start` }
};
const crashText = (c) => c ? `${c.task}: ${c.reason}${c.same ? '' : ', other firmware'}` : 'none';
const text = (model, row) => row.name === 'crash' ? crashText(crashOf(model)) : row.name === 'firmware' ? firmwareCore.text(model.firmware) : INFO[row.name].text(model.sys[INFO[row.name].key]);

/** { db, text, part = how far on the scale, 0..1 } */
function level(model, name) {
    const db = model.sys[LEVELS[name]];
    if (name === 'aux_level' && model.graph && !model.graph.nodes.some(n => n.kind === graphCore.KIND.IN_AUX)) return { db: -140, text: 'not used', part: 0 };
    return { db, text: db <= SILENT ? 'silent' : `${db.toFixed(1)} dBFS`, part: Math.max(0, Math.min(1, (db - SCALE[0]) / (SCALE[1] - SCALE[0]))) };
}

const soundText = (sound) => sound?.frames ? `${Number((sound.frames / 48000).toFixed(2))} s` : '';

// ── Test signal ──

/** What the page starts with. input, output: the level at each place, since behind the effects there is no volume. */
const testForm = () => ({ kind: 'sine', out: 'both', at: 'input', freq: 1000, from: 20, to: 20000, input: -20, output: -40 });
const testPlace = (form) => form.out === 'sub' ? 'output' : form.at;
/** The highest level that this signal may have. */
const testMax = (form) => form.kind === 'pink' ? TEST_PINK_MAX : TEST_PARAMS.level.max;

/** What counts for a number that was typed in one of its boxes: freq, from, to, or the level at the place it goes to. */
function testNumber(form, key, typed) {
    const v = parseFloat(String(typed).replace(',', '.')), spec = TEST_PARAMS[key === 'level' ? 'level' : 'freq'];
    if (Number.isNaN(v)) return form;
    const tidy = Math.max(spec.min, Math.min(key === 'level' ? testMax(form) : spec.max, Math.round(v * 10) / 10));
    return { ...form, [key === 'level' ? testPlace(form) : key]: tidy };
}

/** Its line in the CLI. */
function testLine(form) {
    const at = testPlace(form), hz = form.kind === 'sine' ? ` freq=${form.freq}` : form.kind === 'sweep' ? ` from=${form.from} to=${form.to}` : '';
    return `test ${form.kind}${hz} level=${Math.min(form[at], testMax(form))} out=${form.out} at=${at}`;
}

// ── Numbers ──

const steps = (row) => Math.round(1 / row.step);
const shown = (row, value) => Number((value / row.per).toFixed(row.step < 0.1 ? 2 : row.step < 1 ? 1 : 0));

/** What the device gets for what was typed, within its limits. undefined: that is no number. */
function taken(row, typed) {
    const v = parseFloat(String(typed).replace(',', '.'));
    if (Number.isNaN(v)) return undefined;
    const tidy = row.step < 1 ? Math.round(v * steps(row)) / steps(row) : Math.round(v);
    return Math.max(row.min, Math.min(row.max, row.per === 1 ? tidy : Math.round(tidy * row.per)));
}

/** The word for a value that means something of its own. */
const note = (row, value) => row.special && value === row.special[0] ? row.special[1] : '';

return { layout, text, level, soundText, shown, taken, note, keyOf, testForm, testPlace, testMax, testNumber, testLine, SCALE };
})();

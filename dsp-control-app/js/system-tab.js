/**
 * @file system-tab.js
 * @brief "System" tab: the settings of the device (`sys` in the CLI), its sounds, and what it says about itself. What is shown for
 *        which device: sys-core.js. The device stores every change at once, none of it is part of a preset.
 *
 * The tab stays hidden until the device has reported a setting. While it is shown it asks for all of them twice a second: for the
 * levels, and for what was changed elsewhere (CLI, encoder). Sounds, a restart and a reset are lines of the CLI, see runCliLine().
 * Presets and settings as a file: backup.js.
 */

import { CMD, MODULE, buildFrame, floatToLE } from './protocol.js';
import { registerOutTab, setOutTabPresent, getActiveOutTab } from './out-tabs.js';
import { blockModel } from './block-model.js';
import { cliTables } from './cli-core.js';
import { sysCore } from './sys-core.js';
import { accessCore } from './access.js';
import { backup } from './backup.js';
import { chooseFile, downloadText } from './download.js';

export const systemTab = (() => {
const TAB = 'system', POLL_MS = 500, ANSWER_MS = 1500;
const TYPING_MS = 400;          // a number that is still being changed is not sent: every change is a write to the flash
const AGAIN_MS = 4000;          // a button that asks again does so for this long
const { SYS, SYS_TEXTS, SYS_TEXT_MAX } = cliTables;

let api, root, device = blockModel.createDevice();
let built = '', painters = [], drawing = 0;
let job = null;                 // a line of the CLI is running, or a backup: { name, says }
let notes = [];                 // what could not be restored from the last backup
let form = sysCore.testForm();  // the test signal that Start gives; what runs is in the model
const sent = new Map();         // key, or 't' + key of a text -> { value, label, timer, out }: the device has not reported it yet

function el(parent, tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    parent?.appendChild(e);
    return e;
}

const shownNow = () => getActiveOutTab() === TAB;

/** May something be sent now? */
function ready() {
    if (!api.connected() || job) return false;
    if (!api.busy()) return true;
    api.status('Wait until the file in the Schematic tab is applied', 'error');
    return false;
}

// ── Changes ──

/** Sends a value, once nothing else came for `wait` ms. Until the device reports it, it is shown as if it were set. */
function put(id, value, label, frame, wait = 0) {
    if (!ready()) { draw(); return; }
    clearTimeout(sent.get(id)?.timer);
    const change = { value, label };
    const go = () => {
        change.out = true;
        change.timer = setTimeout(() => { sent.delete(id); api.status(`${label}: the device did not take it`, 'error'); draw(); }, ANSWER_MS);
        api.sendFrame(frame);
    };
    sent.set(id, change);
    if (wait) change.timer = setTimeout(go, wait); else go();
    draw();
}

const valueOf = (name) => sent.get(sysCore.keyOf(name))?.value ?? device.model.sys[sysCore.keyOf(name)];
const textOf = (name) => sent.get('t' + SYS_TEXTS[name])?.value ?? device.model.sysText[SYS_TEXTS[name]];

function setValue(row, value, wait) {
    const key = sysCore.keyOf(row.name);
    if (value === undefined || Math.fround(value) === Math.fround(valueOf(row.name))) { draw(); return; }
    put(key, value, row.label, buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [key, ...floatToLE(value)]), wait);
}

function setText(row, text) {
    const key = SYS_TEXTS[row.name], bytes = new TextEncoder().encode(text);
    if (text === textOf(row.name) || !bytes.length) { draw(); return; }
    if (bytes.length > SYS_TEXT_MAX) { api.status(`${row.label}: ${SYS_TEXT_MAX} characters at most`, 'error'); return; }
    put('t' + key, text, row.label, buildFrame(CMD.SYS_TEXT_SET, MODULE.SYSTEM, [key, ...bytes]));
}

/** The device has reported a value: is it one that was sent? */
function arrived(id, value) {
    const change = sent.get(id);
    if (!change?.out || value !== (typeof change.value === 'number' ? Math.fround(change.value) : change.value)) return;
    clearTimeout(change.timer);
    sent.delete(id);
    api.status(`${change.label}: stored`, 'ok');
}

/** Runs a line of the CLI. done: what is said then instead of its answer; file: for `sound ... load` */
async function run(name, line, done, file) {
    if (!ready()) return;
    job = { name, says: '' };
    draw();
    let error = '', last = '';
    await api.run(line, (text, cls) => {
        if (cls === 'cli-err') error = text;
        else if (cls === 'cli-ok') last = text;
        job.says = /^\d+ %$/.test(text) ? text : /^storing/.test(text) ? 'storing' : /to send/.test(text) ? '0 %' : job.says;
        draw();
    }, file);
    job = null;
    if (error || last) api.status(error || done || last.replace(/^ok\s+/, ''), error ? 'error' : 'ok');
    draw();
}

/** Asks for the file in the click itself, see chooseSound(). Nothing is locked until there is one. */
async function load(row) {
    if (!ready()) return;
    const file = await api.chooseSound();
    if (!file) return;
    if (!api.connected()) { api.status(`${row.label}: the connection was lost, load the file again`, 'error'); return; }
    run(row.name, `sound ${row.sound} load`, undefined, file);
}

/** Does something with the whole device: work(transfer, device, progress) returns what is said then. */
async function whole(name, work) {
    if (!ready()) return;
    job = { name, says: '' };
    notes = [];
    const progress = (text) => { job.says = text; api.status(text, 'info'); draw(); };
    let said = '', error = '';
    progress('Reading the device');
    try { said = await api.task((t, d) => work(t, d, progress)); } catch (e) { error = e.message; }
    job = null;
    api.status(error || said, error ? 'error' : 'ok');
    draw();
}
const saveBackup = () => whole('backup', async (t, d, progress) => `Saved: ${downloadText('dsp-backup', 'json', await backup.save(t, d, { where: api.where(), progress }))}`);

/** Asks for the file in the click itself, see chooseFile(). */
async function loadBackup() {
    if (!ready()) return;
    const file = await chooseFile('.json,application/json', 'backup');
    if (!file) return;
    let text = '';
    try { text = await file.text(); backup.parse(text); } catch (e) { api.status(`${file.name}: ${e.message}`, 'error'); return; }
    if (!api.connected() || !confirm(`Replace all presets and settings of the device with those of ${file.name}?`)) return;
    whole('restore', async (t, d, progress) => {
        notes = await backup.restore(t, d, text, { connected: api.connected, progress, keepWifi: api.transport() === 'websocket' });
        return notes.length ? `Loaded: ${file.name}, but not all of it` : `Loaded: ${file.name}`;
    });
}

// ── Rows: each function builds one and returns what paints its value ──

function line(parent, row, tag = 'label') {
    const r = el(parent, tag, 'sy-row');
    Object.assign(r.dataset, { name: row.name, kind: row.kind });
    el(r, 'span', 'sy-label', row.label);
    return r;
}

/** A number with its unit. What is typed counts when it is done, the arrows once they rest. */
function numberBox(parent, row, onInput) {
    const box = el(parent, 'span', 'sy-number'), i = el(box, 'input', 'num-input');
    Object.assign(i, { type: 'number', min: sysCore.shown(row, row.min), max: sysCore.shown(row, row.max), step: row.step });
    i.setAttribute('aria-label', row.label);
    const unit = el(box, 'span', 'sy-unit', row.unit), word = row.special ? el(box, 'span', 'sy-word') : null;
    let typing = false;
    const paint = () => {
        const v = valueOf(row.name);
        if (!typing) i.value = sysCore.shown(row, v);
        if (word) word.textContent = sysCore.note(row, v);
        unit.hidden = !!word?.textContent;
    };
    i.addEventListener('input', () => { typing = true; onInput?.(sysCore.taken(row, i.value)); });
    i.addEventListener('change', () => { typing = false; setValue(row, sysCore.taken(row, i.value), TYPING_MS); });
    i.addEventListener('blur', () => { typing = false; draw(); });
    return paint;
}

const ROWS = {
    number(parent, row) { return numberBox(line(parent, row), row); },
    ends(parent, row) {
        const r = line(parent, row, 'div'), low = numberBox(r, { ...row.low, unit: '' });
        el(r, 'span', 'sy-to', 'to');
        const high = numberBox(r, row.high);
        return () => { low(); high(); };
    },
    slider(parent, row) {
        const r = line(parent, row, 'div'), s = el(r, 'input', 'param-slider');
        Object.assign(s, { type: 'range', min: row.min, max: row.max, step: row.step });
        s.setAttribute('aria-label', row.label);
        const box = el(r, 'span', 'sy-side'), number = numberBox(box, row, (v) => { if (v !== undefined) s.value = v; }), i = box.querySelector('input');
        let held = false;
        s.addEventListener('input', () => { held = true; i.value = sysCore.shown(row, Number(s.value)); });
        s.addEventListener('change', () => { held = false; setValue(row, Number(s.value), TYPING_MS); });
        return () => { if (!held) { s.value = valueOf(row.name); number(); } };
    },
    switch(parent, row) {
        const r = line(parent, row), c = el(r, 'input', 'acc-toggle');
        c.type = 'checkbox';
        const last = row.name === 'wifi' ? againButton(el(r, 'span'), 'Switch off', 'This connection ends', () => { last.hidden = true; setValue(row, 0); }) : null;
        if (last) last.hidden = true;
        c.addEventListener('change', () => {
            if (last && !c.checked && api.transport() === 'websocket') { c.checked = true; last.hidden = false; last.click(); return; }
            setValue(row, Number(c.checked));
        });
        return () => { c.checked = !!valueOf(row.name); if (last && !c.checked) last.hidden = true; };
    },
    choice(parent, row) {
        const s = el(line(parent, row), 'select', 'drc-select');
        for (const o of row.options) Object.assign(el(s, 'option', '', o.label), { value: o.value, hidden: o.hidden });
        s.addEventListener('change', () => setValue(row, Number(s.value)));
        return () => { s.value = valueOf(row.name); };
    },
    text(parent, row) {
        const i = el(line(parent, row), 'input', 'sy-text');
        Object.assign(i, { type: 'text', maxLength: SYS_TEXT_MAX, spellcheck: false, autocomplete: 'off' });
        i.setAttribute('autocapitalize', 'off');
        let typing = false;
        i.addEventListener('input', () => { typing = true; });
        i.addEventListener('change', () => { typing = false; setText(row, i.value.trim()); });
        i.addEventListener('blur', () => { typing = false; draw(); });
        i.addEventListener('keydown', (e) => { if (e.key === 'Enter') i.blur(); });
        return () => { if (!typing) i.value = textOf(row.name); };
    },
    level(parent, row) {
        const r = line(parent, row, 'div'), fill = el(el(r, 'span', 'sy-track'), 'span', 'sy-fill'), side = el(r, 'span', 'sy-side sy-value');
        return () => {
            const l = sysCore.level(device.model, row.name);
            fill.style.width = `${l.part * 100}%`;
            fill.classList.toggle('sy-quiet', l.db < valueOf('mute_db'));
            side.textContent = l.text;
        };
    },
    info(parent, row) {
        const r = line(parent, row, 'div'), v = el(r, 'span', 'sy-value');
        if (row.name === 'firmware') {
            const b = el(r, 'button', 'btn btn-outline btn-sm', 'Install...'), way = () => api.firmware(device.model);
            b.type = 'button';
            b.addEventListener('click', () => { if (ready()) way()?.(); });
            return () => { v.textContent = sysCore.text(device.model, row); b.hidden = !way(); };
        }
        return () => { v.textContent = sysCore.text(device.model, row); };
    },
    password(parent, row) {
        const r = line(parent, row, 'div'), i = el(r, 'input', 'sy-text'), buttons = el(r, 'span', 'sy-buttons');
        Object.assign(i, { type: 'password', autocomplete: 'new-password', maxLength: accessCore.PASSWORD_MAX });
        i.setAttribute('aria-label', row.label);
        const act = (label, then) => { const b = el(buttons, 'button', 'btn btn-outline btn-sm', label); b.type = 'button'; b.addEventListener('click', then); return b; };
        const set = () => { const wrong = accessCore.wrong(i.value); if (wrong) api.status(wrong, 'error'); else { run(row.name, `password set ${i.value}`); i.value = ''; } };
        act('Set', set);
        i.addEventListener('keydown', (e) => { if (e.key === 'Enter') set(); });
        const remove = act('Remove', () => run(row.name, 'password off'));
        return () => { const on = device.model.access === 2; i.placeholder = on ? 'set' : 'none'; remove.disabled = !on; };
    },
    sound(parent, row) {
        const r = line(parent, row, 'div'), length = el(r, 'span', 'sy-length'), volume = row.volume ? numberBox(r, row.volume) : () => {};
        const buttons = el(r, 'span', 'sy-buttons'), act = (label, then) => {
            const b = el(buttons, 'button', 'btn btn-outline btn-sm', label);
            b.type = 'button';
            b.setAttribute('aria-label', `${label}: ${row.label}`);
            b.addEventListener('click', then);
            return b;
        };
        act('Load', () => load(row));
        const play = act('Play', () => run(row.name, `sound ${row.sound} play`)), remove = act('Remove', () => run(row.name, `sound ${row.sound} remove`));
        return () => {
            const s = device.model.sounds?.[row.slot], mine = job?.name === row.name;
            length.textContent = mine ? job.says : sysCore.soundText(s);
            length.classList.toggle('sy-busy', mine);
            play.disabled = remove.disabled = !s?.frames;
            volume();
        };
    },
    test(parent, row) {
        const plays = () => !!device.model.test?.kind;
        const start = () => run(row.name, sysCore.testLine(form), 'Test signal on');
        const change = (next) => { form = next; draw(); if (plays()) start(); };             // one that plays follows at once
        const choice = (key, label, options) => {
            const r = line(parent, { kind: row.kind, name: `test_${key}`, label }), s = el(r, 'select', 'drc-select');
            for (const [value, text] of options) el(s, 'option', '', text).value = value;
            s.addEventListener('change', () => change({ ...form, [key]: s.value }));
            return s;
        };
        const number = (r, key, unit, label) => {
            const box = el(r, 'span', 'sy-number'), i = el(box, 'input', 'num-input');
            Object.assign(i, { type: 'number', step: key === 'level' ? 1 : 10 });
            i.setAttribute('aria-label', label);
            el(box, 'span', 'sy-unit', unit);
            i.addEventListener('change', () => change(sysCore.testNumber(form, key, i.value)));
            i.addEventListener('blur', draw);
            return i;
        };
        const signal = choice('kind', row.label, [['sine', 'Sine'], ['pink', 'Pink noise'], ['sweep', 'Sweep']]);
        const one = line(parent, { kind: row.kind, name: 'test_freq', label: 'Frequency' }), freq = number(one, 'freq', 'Hz', 'Frequency');
        const two = line(parent, { kind: row.kind, name: 'test_sweep', label: 'Frequency' }, 'div'), from = number(two, 'from', '', 'From');
        el(two, 'span', 'sy-to', 'to');
        const to = number(two, 'to', 'Hz', 'To');
        const out = choice('out', 'Output', row.outs), at = choice('at', 'Way', [['input', 'Through the effects'], ['output', 'Straight to the output']]);
        const level = number(line(parent, { kind: row.kind, name: 'test_level', label: 'Level' }), 'level', 'dB', 'Level');
        const go = el(actions(parent), 'button', 'btn btn-outline btn-sm');
        go.type = 'button';
        go.addEventListener('click', () => plays() ? run(row.name, 'test stop', 'Test signal off') : start());
        return () => {
            signal.value = form.kind;
            out.value = form.out;
            at.value = sysCore.testPlace(form);
            at.disabled = form.out === 'sub';
            one.hidden = form.kind !== 'sine';
            two.hidden = form.kind !== 'sweep';
            for (const [i, v] of [[freq, form.freq], [from, form.from], [to, form.to], [level, Math.min(form[sysCore.testPlace(form)], sysCore.testMax(form))]]) if (i !== document.activeElement) i.value = v;
            go.textContent = plays() ? 'Stop' : 'Start';
        };
    },
    backup(parent, row) { return wholeButton(parent, row, saveBackup); },
    restore(parent, row) {
        const paint = wholeButton(parent, row, loadBackup), list = el(parent, 'ul', 'sy-notes');
        return () => { paint(); if (list.childElementCount !== notes.length) list.replaceChildren(...notes.map(n => el(null, 'li', '', n))); };
    },
    action(parent, row) {
        againButton(actions(parent), row.label, row.again, () => run(row.name, row.line, row.done));
        return () => {};
    }
};

const actions = (parent) => parent.querySelector('.sy-actions') ?? el(parent, 'div', 'sy-actions');

/** While it works it says what it does. */
function wholeButton(parent, row, then) {
    const b = el(actions(parent), 'button', 'btn btn-outline btn-sm', row.label);
    b.type = 'button';
    b.addEventListener('click', then);
    return () => { b.textContent = job?.name === row.name && job.says || row.label; };
}

/** A button that has to be clicked twice. */
function againButton(parent, label, again, then) {
    const b = el(parent, 'button', 'btn btn-outline btn-sm', label);
    let timer = null;
    const rest = () => { clearTimeout(timer); timer = null; b.textContent = label; b.classList.remove('sy-again'); };
    b.type = 'button';
    b.addEventListener('click', () => {
        if (timer) { rest(); then(); return; }
        b.textContent = again;
        b.classList.add('sy-again');
        timer = setTimeout(rest, AGAIN_MS);
    });
    b.addEventListener('blur', () => { if (timer) rest(); });
    return b;
}

// ── The page ──

/** Draws the tab with the next picture. */
function draw() {
    if (drawing || !shownNow()) return;
    drawing = requestAnimationFrame(() => {
        drawing = 0;
        const groups = sysCore.layout(device.model), now = JSON.stringify(groups);
        if (now !== built) {
            built = now;
            root.textContent = '';
            painters = groups.flatMap(g => {
                const box = el(root, 'section', 'sy-group');
                el(box, 'h2', 'sy-title', g.title);
                return g.rows.map(row => ROWS[row.kind](box, row));
            });
        }
        root.disabled = !!job;
        painters.forEach(paint => paint());
    });
}

/** Every frame of the device; others need them too. */
function onFrame(frame) {
    const state = device.onFrame(frame) === 'state';
    if (state && !job && !api.busy() && backup.unfinished(api.where())) whole('backup', async (t, d) => { await backup.resume(t, d); return 'The device is as it was before the backup'; });
    if (frame.cmd === CMD.SYS_REPORT) {
        if (frame.data[0] === SYS.MUTE_SOURCE) setOutTabPresent(TAB, true);
        arrived(frame.data[0], device.model.sys[frame.data[0]]);
    } else if (frame.cmd === CMD.SYS_TEXT_REPORT) arrived('t' + frame.data[0], device.model.sysText[frame.data[0]]);
    else if (frame.cmd !== CMD.SOUND_REPORT && frame.cmd !== CMD.TEST_REPORT && !state) return;
    draw();
}

/** Connected or disconnected: nothing is known until the device reports it. */
function connection() {
    device = blockModel.createDevice();
    sent.forEach(c => clearTimeout(c.timer));
    sent.clear();
    notes = [];
    setOutTabPresent(TAB, false);
}

/**
 * @param io.sendFrame(frame), io.status(text, 'ok' | 'error'), io.connected(), io.transport()
 * @param io.busy()             a file goes to the device: nothing else meanwhile
 * @param io.run(line, print, file)   runs a line of the CLI
 * @param io.chooseSound()      the user chooses an audio file
 * @param io.task(job)          the device for one job alone, see schematic.task().   io.where(): its port or address
 * @param io.firmware(model)    what opens the screen that installs one; undefined where there is none
 */
function init(io) {
    api = io;
    root = el(null, 'fieldset', 'sy-root');
    root.id = 'system';
    document.getElementById('main-content').appendChild(root);
    const ask = () => { if (shownNow() && api.connected() && !job && !api.busy()) api.sendFrame(buildFrame(CMD.SYS_GET, MODULE.SYSTEM)); };
    registerOutTab(TAB, 'System', root, () => { draw(); ask(); });
    setInterval(ask, POLL_MS);
}

return { init, onFrame, connection };
})();

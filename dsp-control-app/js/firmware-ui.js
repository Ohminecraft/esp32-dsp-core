/**
 * @file firmware-ui.js
 * @brief Installs a firmware from GitHub over USB, also on a chip that has none, and says when there is a newer one. Only in Electron:
 *        app.js loads this file there, the page that a device serves does not have it.
 *
 * The work is done in the main process (firmware/index.js). It changes nothing before the user has seen what gets lost: then it comes
 * back with a plan, and this screen offers a backup (backup.js).
 */

import { firmwareCore } from './firmware-core.js';
import { backup } from './backup.js';
import { downloadText } from './download.js';

export const firmwareUi = (() => {
const SCREEN = 'lobby-firmware', CHANNEL = 'dsp_fw_channel', LATER = 'dsp_fw_later';
const BOOT_MS = 20000;                          // from the reset until the firmware answers, the wait for the port included
const STEPS = { download: 'Loading the firmware', connect: 'Connecting to the chip', compare: 'Comparing with what is on the device', erase: 'Erasing the flash', write: 'Writing', restart: 'Restarting the device' };
const WRITES = new Set(['erase', 'write']);
const WHY = {
    format: 'This version stores presets and settings in another way. The flash has to be erased first.',
    partitions: 'This version divides the flash in another way. It has to be erased first.',
    other: 'There is other firmware on this device. The flash has to be erased first.'
};

let api, root;
let step = 'form';                              // 'form', 'confirm', 'work', 'done'
let ports = [], port = '';
let seen = null;                                // what a check of the device at `port` has said: { chip, flash, info, kind }
let channel = '', list = null, listError = '', loading = 0;
let tag = '', variant = '', fresh = false;
let ask = null;                                 // { why, lost, erase }: what the user has to agree to
let saved = null;                               // { text, name, port }: the backup made before an erase
let progress = { step: '' }, error = null;      // error: { text, boot }
let done = null;                                // { text, back, notes }
let was = '';                                   // the port that was connected when the work began

const stored = (key, value) => { try { if (value !== undefined) localStorage.setItem(key, value); return localStorage.getItem(key); } catch { return null; } };
const release = () => list?.find(r => r.tag === tag);
/** What runs on the device at `port`, as far as it is known. undefined: not known */
const installed = () => seen ? seen.info : api.usbPort() && api.usbPort() === port ? api.firmware() ?? null : undefined;
const chip = () => seen?.chip ?? firmwareCore.chipOf(installed());
const empty = () => seen?.kind === 'empty';

// ─── Building the page ───────────────────────────────────────────────────────

function el(parent, tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    parent?.appendChild(e);
    return e;
}
function button(parent, text, then, kind = 'outline', id) {
    const b = el(parent, 'button', `btn btn-${kind} btn-sm`, text);
    b.type = 'button';
    if (id) b.id = id;
    b.addEventListener('click', then);
    return b;
}
function row(parent, label) {
    const r = el(parent, 'div', 'fw-row');
    el(r, 'span', 'fw-label', label);
    return r;
}
function select(parent, label, id, groups, value, then) {
    const s = el(row(parent, label), 'select');
    s.id = id;
    s.setAttribute('aria-label', label);
    for (const g of groups) {
        const to = g.title ? el(s, 'optgroup') : s;
        if (g.title) to.label = g.title;
        for (const [v, text] of g.options) el(to, 'option', '', text).value = v;
    }
    s.value = value;
    s.addEventListener('change', () => { then(s.value); draw(); });
    return s;
}
function pick(parent, label, id, options, value, then) {
    const box = el(row(parent, label), 'div', 'fw-pick');
    for (const o of options) {
        const l = el(box, 'label'), i = el(l, 'input');
        Object.assign(i, { type: 'radio', name: id, value: o.value, id: `${id}-${o.value}`, checked: o.value === value, disabled: !!o.off });
        i.addEventListener('change', () => { then(o.value); draw(); });
        el(l, 'span', '', o.label);
        if (o.more) el(l, 'small', '', o.more);
    }
}
const problem = (parent) => { if (error) { const e = el(parent, 'div', 'lobby-error', error.text); e.setAttribute('role', 'alert'); } };

/** Draws the screen again; the focus stays where it was. */
function draw() {
    const at = document.activeElement?.id;
    root.replaceChildren();
    SCREENS[step](root);
    if (at) document.getElementById(at)?.focus();
}

const day = (date) => new Date(date).toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' });
const portName = (p) => p.manufacturer ? `${p.path} (${p.manufacturer})` : p.path;

const SCREENS = {
    form(page) {
        const usb = api.usbPort(), info = installed(), r = release();
        if (usb && usb === port) el(row(page, 'Device'), 'span', 'fw-value', `${port}: ${info ? firmwareCore.text(info) : 'older firmware'}`);
        else {
            const s = select(page, 'Device', 'fw-port', [{ options: [['', ports.length ? 'Choose the port...' : 'Connect the device with USB'], ...ports.map(p => [p.path, portName(p)])] }], port, (v) => { port = v; seen = null; error = null; fit(); });
            button(s.parentElement, '⟳', readPorts, 'outline', 'fw-refresh').setAttribute('aria-label', 'Read the ports again');
            button(s.parentElement, 'Check device', look, 'outline', 'fw-look').disabled = !port;
            if (seen) el(row(page, ''), 'span', 'fw-value', `${seen.chip}${seen.flash ? `, ${seen.flash >> 20} MB` : ''}: ${seen.info ? firmwareCore.text(seen.info) : { empty: 'no firmware', other: 'other firmware', dsp: 'older firmware' }[seen.kind]}`);
        }
        pick(page, 'Channel', 'fw-channel', [{ value: 'release', label: 'Release' }, { value: 'pre', label: 'Pre-release' }], channel, (v) => { channel = v; stored(CHANNEL, v); readList(); });
        if (list?.length) {
            const s = select(page, 'Version', 'fw-version', [{ options: list.map(x => [x.tag, `${firmwareCore.version(x)}${x.pre ? ', pre-release' : ''}, ${day(x.date)}`]) }], tag, (v) => { tag = v; fit(); });
            button(s.parentElement, 'What is new', () => window.firmwareAPI.notes(tag), 'outline', 'fw-notes');
            select(page, 'Built for', 'fw-variant', [{ options: variant ? [] : [['', 'Choose...']] }, ...firmwareCore.variants(r, chip()).map(g => ({ title: g.chip, options: g.list.map(v => [v.variant, v.name]) }))], variant, (v) => { variant = v; });
        } else el(row(page, 'Version'), 'span', 'fw-value fw-none', loading ? 'Asking GitHub...' : listError || 'There is no release to install yet');
        if (!empty()) pick(page, 'Install', 'fw-mode', [{ value: 'upgrade', label: 'Upgrade', more: 'Presets and settings stay' }, { value: 'fresh', label: 'Fresh install', more: 'Everything on the device is erased' }], fresh ? 'fresh' : 'upgrade', (v) => { fresh = v === 'fresh'; });
        problem(page);
        const b = el(page, 'div', 'lobby-buttons');
        button(b, '← Back', leave, 'outline', 'fw-back');
        if (listError && !loading) button(b, 'Try again', () => readList(true), 'outline', 'fw-again');
        button(b, 'Install', () => install(fresh || empty(), []), 'primary', 'fw-install').disabled = !port || !r || !variant;
    },
    confirm(page) {
        const mine = saved?.port === port, worth = ask.lost.some(l => l === 'presets' || l === 'settings');
        el(page, 'p', 'fw-text', ask.why ? WHY[ask.why] : ask.erase ? 'A fresh install erases everything on the device.' : 'Presets and settings stay. The place for the sounds changes.');
        el(page, 'p', 'fw-text', 'This gets lost:');
        const l = el(page, 'ul', 'fw-list');
        firmwareCore.lost(ask.lost).forEach(t => el(l, 'li', '', t));
        if (worth) el(page, 'p', 'fw-text fw-more', 'A backup keeps all presets with their schematics and the settings. Sounds and WiFi passwords are not in it.');
        if (mine) el(page, 'p', 'fw-text fw-ok', `Backup saved: ${saved.name}`);
        problem(page);
        const b = el(page, 'div', 'lobby-buttons');
        button(b, 'Cancel', giveUp, 'outline', 'fw-cancel');
        if (worth) button(b, mine ? 'Save again' : 'Save a backup', keep, mine ? 'outline' : 'primary', 'fw-backup');
        button(b, ask.erase ? 'Erase and install' : 'Install', () => install(ask.erase, ask.lost), 'danger', 'fw-go');
    },
    work(page) {
        const p = progress, part = p.total ? p.done / p.total : null;
        el(page, 'p', 'fw-text', `${p.text ?? STEPS[p.step] ?? ''}${part === null ? '' : ` ${Math.round(part * 100)} %`}`).setAttribute('role', 'status');
        const t = el(page, 'div', part === null ? 'fw-track fw-open' : 'fw-track'), f = el(t, 'div', 'fw-fill');
        if (part !== null) f.style.width = `${part * 100}%`;
        if (WRITES.has(p.step)) el(page, 'p', 'fw-text fw-more', 'Leave the device connected');
        const b = el(page, 'div', 'lobby-buttons');
        if (p.step === 'download') button(b, 'Cancel', () => window.firmwareAPI.cancel(), 'outline', 'fw-stop');
    },
    done(page) {
        el(page, 'p', 'fw-text', done.text);
        if (done.notes?.length) { const l = el(page, 'ul', 'fw-list'); done.notes.forEach(n => el(l, 'li', '', n)); }
        problem(page);
        const b = el(page, 'div', 'lobby-buttons');
        if (done.back) {
            button(b, 'Not now', close, 'outline', 'fw-close');
            button(b, 'Load the backup', putBack, 'primary', 'fw-restore');
        } else if (done.away) {
            button(b, 'Close', leave, 'outline', 'fw-close');
            button(b, 'Connect', () => comeBack(done.after), 'primary', 'fw-connect');
        } else button(b, 'Close', close, 'outline', 'fw-close');
    }
};

function go(to) { step = to; draw(); }

// ─── What is there ───────────────────────────────────────────────────────────

/** The version and the variant that fit the device, as long as the user has not chosen others. */
function fit() {
    if (!release()) tag = list?.[0]?.tag ?? '';
    const fits = firmwareCore.variants(release(), chip()).flatMap(g => g.list.map(v => v.variant));
    variant = [variant, firmwareCore.variantFor(release(), installed())].find(v => v && fits.includes(v)) ?? '';
}

async function readPorts() {
    ports = await api.ports().catch(() => []);
    if (!ports.some(p => p.path === port)) { seen = null; port = (ports.find(p => /^303a$/i.test(p.vendorId)) ?? (ports.length === 1 ? ports[0] : null))?.path ?? ''; }        // 303A: Espressif
    fit();
    if (step === 'form') draw();
}

/** The versions of the channel. Without a choice of the user: finished ones, or pre-releases as long as there are none. */
async function load(info, again = false) {
    const chosen = stored(CHANNEL);
    let name = channel || chosen || 'release', r = await window.firmwareAPI.list(name, info, again);
    if (r.result && !r.result.list.length && !chosen && !channel) { name = 'pre'; r = await window.firmwareAPI.list(name, info); }
    return { name, list: r.result?.list ?? null, update: r.result?.update ?? null, error: r.error ?? '' };
}

async function readList(again = false) {
    const mine = ++loading;
    list = null; listError = '';
    draw();
    const r = await load(installed(), again);
    if (mine !== loading) return;
    loading = 0;
    channel = r.name; list = r.list; listError = r.error;
    fit();
    if (step === 'form') draw();
}

/** Opens the screen. want: the tag of the version to begin with */
function open(want) {
    if (step === 'work') { api.show(SCREEN); return; }
    step = 'form'; error = done = ask = null; seen = null; fresh = false; variant = '';
    port = api.usbPort();
    if (want) tag = want;
    api.show(SCREEN);
    readPorts();
    readList();
}

function leave() {
    step = 'form'; error = null;
    if (api.connected()) api.hide(); else api.lobby();
}
const close = leave;

// ─── Work ────────────────────────────────────────────────────────────────────

/** The main process takes the port. */
async function begin(text) {
    error = null;
    progress = { step: 'connect', text };
    go('work');
    was ||= api.usbPort();
    if (api.connected()) await api.leave();
    api.show(SCREEN);
}

const failed = (r) => { error = { text: r.bootButton ? `${r.error}. Hold its BOOT button, press RESET, release BOOT, then try again` : r.error }; };

async function look() {
    await begin();
    const r = await window.firmwareAPI.look(port);
    if (r.error) failed(r); else { seen = r.result; fresh = false; }
    fit();
    was = '';
    go('form');
}

/** accepted: what the user knows to be lost */
async function install(erase, accepted) {
    await begin();
    const r = await window.firmwareAPI.install({ port, tag, variant, erase, accepted });
    if (r.error) {
        const broken = WRITES.has(progress.last);
        if (r.error === 'Cancelled') error = null; else failed(r);
        if (broken) error.text += '. The device does not start until the firmware is installed';
        if (broken || !was) { was = ''; go(ask ? 'confirm' : 'form'); return; }
        await comeHome();
        return;
    }
    const { plan, written, info } = r.result;
    if (plan) {
        const must = !erase && !plan.upgrade, lost = erase || must ? plan.fresh : plan.upgrade;
        if (!lost.length) { install(true, []); return; }            // there is nothing on it
        ask = { why: must ? plan.why : '', lost, erase: erase || must };
        go('confirm');
        return;
    }
    stored(LATER, tag);
    news();
    comeBack({ info, erased: erase, same: !written.length });
}

/** The device starts: connects to it. */
async function comeBack(after) {
    error = null;
    progress = { step: 'restart' };
    go('work');
    was = '';
    const name = after.info ? firmwareCore.version(after.info) : 'The firmware';
    const text = after.same ? `The device already had ${name}. Nothing was written` : `${name} is installed`;
    const ok = await api.open(port, BOOT_MS);
    api.show(SCREEN);
    if (!ok) { done = { text: `${text}. The device does not answer yet: press its RESET button`, away: true, after }; go('done'); return; }
    ask = null;
    done = { text, back: after.erased && saved?.port === port };
    api.status(text, 'ok');
    go('done');
}

/** Back to the device as it was, with the reason on the screen. */
async function comeHome() {
    const port_ = was;
    was = '';
    progress = { step: 'restart' };
    go('work');
    await api.open(port_, BOOT_MS);
    api.show(SCREEN);
    go('form');
}

function giveUp() {
    ask = null; error = null;
    if (was) comeHome(); else go('form');
}

// ─── Backup ──────────────────────────────────────────────────────────────────

const says = (text) => { progress = { step: 'backup', text }; draw(); };

async function keep() {
    error = null;
    progress = { step: 'restart', text: 'Connecting to the device' };
    go('work');
    const ok = api.usbPort() === port || await api.open(port, BOOT_MS);
    api.show(SCREEN);
    if (!ok) error = { text: 'The firmware on the device does not answer. Without it no backup is possible' };
    else {
        was = port;
        try {
            const text = await api.task((t, device) => backup.save(t, device, { where: port, progress: says }));
            saved = { text, port, name: downloadText('dsp-backup', 'json', text) };
        } catch (e) { error = { text: `No backup was saved. ${e.message}` }; }
    }
    go('confirm');
}

async function putBack() {
    error = null;
    says('Loading the backup');
    go('work');
    try {
        const notes = await api.task((t, device) => backup.restore(t, device, saved.text, { connected: api.connected, progress: says }));
        done = { text: notes.length ? 'The backup is on the device again, but not all of it:' : 'The backup is on the device again', notes };
        saved = null;
    } catch (e) { error = { text: `The backup was not loaded. ${e.message}. It is still in the file ${saved.name}` }; }
    go('done');
}

// ─── A newer version ─────────────────────────────────────────────────────────

let update = null;                              // { tag, version, build } that the connected device does not have
let checked = false;                            // GitHub was asked since the device was connected

function news() {
    const box = document.getElementById('fw-news'), on = !!update && api.connected() && stored(LATER) !== update.tag;
    box.hidden = !on;
    if (on) box.firstChild.textContent = `Firmware ${firmwareCore.version(update)}`;
}

/** The device has reported what it is. */
async function check() {
    if (checked) return;
    checked = true;
    const info = api.firmware() ?? null, r = await load(info);
    if (!api.connected()) return;
    update = r.list?.find(x => x.tag === r.update) ?? null;
    news();
}

/**
 * @param io.show(id), io.lobby(), io.hide()     a screen of the lobby, its first one, none
 * @param io.connected(), io.usbPort()           the port in use, '' = none
 * @param io.ports()                             the ports of the computer
 * @param io.leave(), io.open(port, ms)          disconnect; connect, once the device answers: a promise of true or false
 * @param io.firmware(), io.busy(), io.task(job) what the device reported about its firmware; see schematic.js
 * @param io.on(event, then), io.status(text, 'ok' | 'error')
 */
function init(io) {
    api = { ports: () => window.serialAPI.listPorts(), ...io };
    const css = el(document.head, 'link');
    Object.assign(css, { rel: 'stylesheet', href: 'css/firmware.css' });
    const card = document.querySelector('#scan-overlay .scan-card'), screen = el(card, 'div');
    screen.id = SCREEN;
    screen.style.display = 'none';
    el(screen, 'div', 'scan-title', 'Firmware');
    root = el(screen, 'div', 'fw-body');

    const wifi = document.getElementById('btn-choice-wifi'), first = button(wifi.parentElement, 'Install firmware', () => open(), 'outline', 'btn-choice-firmware');
    first.className = 'btn btn-outline';
    first.style.cssText = 'width: 280px; font-size: 14px; padding: 10px;';

    const box = el(document.getElementById('bottom-bar'), 'div', 'fw-news');
    box.id = 'fw-news';
    box.hidden = true;
    button(box, '', () => { if (api.busy()) api.status('Wait until the file is applied', 'error'); else open(update.tag); }, 'primary', 'fw-news-open');
    button(box, 'Later', () => { stored(LATER, update.tag); news(); }, 'outline', 'fw-news-later');

    window.firmwareAPI.onProgress((p) => {
        if (step !== 'work') return;
        progress = { ...p, last: p.step === 'restart' ? progress.last ?? progress.step : p.step };
        draw();
    });
    api.on('device:synced', check);
    api.on('connection:changed', () => { if (api.connected()) return; update = null; checked = false; news(); });
    api.on('firmware:open', () => open(update?.tag));
}

return { init, open };
})();

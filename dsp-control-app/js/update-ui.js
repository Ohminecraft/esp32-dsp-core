/**
 * @file update-ui.js
 * @brief The screen that installs a firmware over WiFi, on a phone as on a computer: a version of the project or a file. The work is done in
 *        wifi-update.js. Only for devices that report that they can do it.
 */
import { CMD } from './protocol.js';
import { firmwareCore } from './firmware-core.js';
import { updateCore, WifiUpdate } from './wifi-update.js';
import { chooseFile } from './download.js';

export const updateUi = (() => {
const SCREEN = 'lobby-update', WANTED = 'dsp_update';
let api, root, sender;
let list = null, listError = '', asked = 0;
let tag = '', variant = '', file = null;        // file: { name, chip, info, data } that the user has chosen
let work = null, error = '';                    // work: { text, part }

function el(parent, tag_, cls, text) {
    const e = document.createElement(tag_);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    parent?.appendChild(e);
    return e;
}
function button(parent, text, then, kind, id) {
    const b = el(parent, 'button', `btn btn-${kind} btn-sm`, text);
    Object.assign(b, { type: 'button', id });
    b.addEventListener('click', then);
    return b;
}
function row(parent, label) { const r = el(parent, 'div', 'fw-row'); el(r, 'span', 'fw-label', label); return r; }
function select(parent, label, id, options, value, then) {
    const s = el(row(parent, label), 'select');
    s.id = id;
    s.setAttribute('aria-label', label);
    for (const [v, text] of options) el(s, 'option', '', text).value = v;
    s.value = value;
    s.addEventListener('change', () => { then(s.value); error = ''; draw(); });
}
const day = (date) => new Date(date).toLocaleDateString(undefined, { year: 'numeric', month: 'short', day: 'numeric' });
const device = () => api.model();
const release = () => list?.find(r => r.tag === tag);

function fit() {
    if (!release()) tag = list?.[0]?.tag ?? '';
    const fits = firmwareCore.variants(release(), firmwareCore.chipOf(device().firmware)).flatMap(g => g.list.map(v => v.variant));
    variant = [variant, firmwareCore.variantFor(release(), device().firmware)].find(v => v && fits.includes(v)) ?? fits[0] ?? '';
}

function draw() {
    const at = document.activeElement?.id;
    root.replaceChildren();
    if (work) {
        el(root, 'p', 'fw-text', work.part === undefined ? work.text : `${work.text} ${Math.round(work.part * 100)} %`).setAttribute('role', 'status');
        const fill = el(el(root, 'div', work.part === undefined ? 'fw-track fw-open' : 'fw-track'), 'div', 'fw-fill');
        if (work.part !== undefined) fill.style.width = `${work.part * 100}%`;
        el(root, 'p', 'fw-text fw-more', 'The sound is off meanwhile. Keep this page open');
        button(el(root, 'div', 'lobby-buttons'), 'Cancel', () => sender.stop(), 'outline', 'up-stop').hidden = !sender.active;
        return;
    }
    const d = device(), room = d.update?.room;
    el(row(root, 'Device'), 'span', 'fw-value', d.firmware ? firmwareCore.text(d.firmware) : 'older firmware');
    if (!room) el(root, 'p', 'fw-text', updateCore.refused({}, d));
    else if (file) {
        el(row(root, 'File'), 'span', 'fw-value', `${file.name}: ${firmwareCore.text(file.info)}`);
    } else if (list?.length) {
        select(root, 'Version', 'up-version', list.map(x => [x.tag, `${firmwareCore.version(x)}${x.pre ? ', pre-release' : ''}, ${day(x.date)}`]), tag, (v) => { tag = v; fit(); });
        select(root, 'Built for', 'up-variant', firmwareCore.variants(release(), firmwareCore.chipOf(d.firmware)).flatMap(g => g.list.map(v => [v.variant, v.name])), variant, (v) => { variant = v; });
    } else el(row(root, 'Version'), 'span', 'fw-value fw-none', asked ? 'Asking GitHub...' : listError || 'There is no version to install yet');
    if (error) el(root, 'div', 'lobby-error', error).setAttribute('role', 'alert');
    const b = el(root, 'div', 'lobby-buttons');
    button(b, '← Back', () => { if (file) { file = null; error = ''; draw(); } else api.hide(); }, 'outline', 'up-back');
    if (room) {
        if (listError && !asked && !file) button(b, 'Try again', read, 'outline', 'up-again');
        button(b, 'Choose a file', choose, 'outline', 'up-file');
        button(b, 'Install', install, 'primary', 'up-install').disabled = !file && !variant;
    }
    if (at) document.getElementById(at)?.focus();
}

async function read() {
    const mine = ++asked;
    list = null; listError = '';
    draw();
    try { list = await updateCore.list(); } catch { listError = 'GitHub does not answer. Without the internet: choose a file'; }
    if (mine !== asked) return;
    asked = 0;
    fit();
    if (!work) draw();
}

/** The window for the file is opened in the click itself, see chooseFile(). */
async function choose() {
    const f = await chooseFile('.bin,application/octet-stream', 'firmware');
    if (!f) return;
    error = '';
    try { file = { name: f.name, ...updateCore.read(new Uint8Array(await f.arrayBuffer())) }; error = updateCore.refused(file, device()); }
    catch (e) { file = null; error = `${f.name}: ${e.message}`; }
    draw();
}

async function install() {
    error = '';
    const from = file, says = (text, part) => { work = { text, part }; draw(); };
    try {
        let image = from;
        if (!image) { says('Loading the firmware'); image = updateCore.read(await updateCore.download(release(), variant)); }
        const no = updateCore.refused(image, device());
        if (no) throw new Error(no);
        const sent = sender.send(image.data, (part) => part < 1 ? says('Installing', part) : says('Checking'));
        says('Installing', 0);
        await sent;
        file = null;
        try { sessionStorage.setItem(WANTED, JSON.stringify(image.info)); } catch { /* then nothing is said afterwards */ }
        says('The new firmware starts');                // until the connection is gone
        api.restarting();
        return;
    } catch (e) { error = e.message || 'The file could not be loaded'; }
    work = null;
    draw();
}

/** Every frame of the device. */
function onFrame(frame) {
    sender.onFrame(frame);
    if (frame.cmd !== CMD.FIRMWARE_REPORT) return;
    const wanted = taken(), is = device().firmware;
    if (!wanted || !is) return;
    sessionStorage.removeItem(WANTED);
    const same = ['version', 'build', 'variant'].every(k => wanted[k] === is[k]);
    setTimeout(() => api.status(same ? `${firmwareCore.version(is)} is installed` : `The new firmware did not run properly, the device went back to ${firmwareCore.version(is)}`, same ? 'ok' : 'error'), 1500);
}
function taken() { try { return JSON.parse(sessionStorage.getItem(WANTED)); } catch { return null; } }

/** A device that was updated is back. In a browser the page is still that of the old firmware: true once, then it has to be loaded again. */
function pageIsOld() {
    const wanted = taken();
    if (!wanted || wanted.page) return false;
    sessionStorage.setItem(WANTED, JSON.stringify({ ...wanted, page: true }));
    return true;
}

function open() {
    error = ''; file = null; variant = '';
    api.show(SCREEN);
    if (device().update?.room) read(); else draw();
}

/**
 * @param io.show(id), io.hide()    a screen of the lobby, none
 * @param io.model()                what the device reported, see block-model.js
 * @param io.sendFrame(frame), io.status(text, 'ok' | 'error')
 * @param io.restarting()           the device restarts now, with the new firmware
 */
function init(io) {
    api = io;
    sender = new WifiUpdate({ send: io.sendFrame });
    const screen = el(document.querySelector('#scan-overlay .scan-card'), 'div');
    screen.id = SCREEN;
    screen.style.display = 'none';
    el(screen, 'div', 'scan-title', 'Firmware');
    root = el(screen, 'div', 'fw-body');
}
/** Connected or disconnected */
const connection = () => { sender.stop('The connection was lost. The device goes on with the firmware that it had'); if (!sender.active) work = null; };

return { init, open, onFrame, connection, pageIsOld };
})();

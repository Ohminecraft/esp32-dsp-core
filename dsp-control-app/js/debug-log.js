/**
 * @file debug-log.js
 * @brief "Debug" tab: firmware log (LOG_I / LOG_W / LOG_E ...) and per-module CPU profile.
 *
 * All frames use MODULE.SYSTEM:
 *   app -> device  LOG_CONTROL  [stream 0/1][cpu profile 0/1]   the firmware stops by itself 10 s after the last one
 *   device -> app  LOG_DATA     up to 64 bytes of log text; empty payload = "this firmware has the log"
 *
 * The tab stays hidden until the empty LOG_DATA arrives (sent inside GET_ALL_STATE), so older firmware shows
 * no change. Capture starts when the tab is first opened. Reuses the bt-* styles of the BT Passthrough tab.
 */

import { CMD, buildLogControl } from './protocol.js';
import { registerOutTab, setOutTabPresent } from './out-tabs.js';

const DBG_MAX_LINES = 3000;
const DBG_KEEPALIVE_MS = 3000;

const dbg = {
    present: false,
    opened: false,                  // tab opened at least once
    capture: false,
    profile: false,
    auto: true,
    filter: '',
    lines: [],                      // { t: Date, text: string }
    partial: '',                    // text after the last newline
    decoder: new TextDecoder('utf-8'),
    timer: null
};

let dbgSendFn = async () => {};
let dbgRoot = null, dbgLogEl = null, dbgBadge = null, dbgCaptureBox = null, dbgProfileBox = null;

// ─── Public API ──────────────────────────────────────────────────────────────

export function initDebugLog(api) {
    dbgSendFn = api.sendFrame;
    const main = document.getElementById('main-content');
    if (!main) return;
    dbgBuildUi();
    main.appendChild(dbgRoot);
    registerOutTab('debug', 'Debug', dbgRoot, () => {
        if (!dbg.opened) { dbg.opened = true; dbgSetCapture(true); }
        dbgScrollEnd(true);
    });
}

/** Called for every frame; returns true when the frame belonged to the log. */
export function handleDebugFrame(frame) {
    if (frame.cmd !== CMD.LOG_DATA) return false;
    const bytes = Uint8Array.from(frame.data || []);
    if (!dbg.present) {
        dbg.present = true;
        setOutTabPresent('debug', true);
        dbgUpdateBadge();
        if (dbg.capture) dbgSendControl();          // reconnected while capture was on
    }
    if (bytes.length) dbgOnText(dbg.decoder.decode(bytes, { stream: true }));
    return true;
}

/** Connection (re)started: forget the capability until the firmware reports it again. The lines are kept. */
export function resetDebugLog() {
    dbg.present = false;
    dbg.partial = '';
    dbg.decoder = new TextDecoder('utf-8');
    setOutTabPresent('debug', false);
    dbgUpdateBadge();
}

// ─── Capture control ─────────────────────────────────────────────────────────

function dbgSendControl() {
    if (dbg.present) dbgSendFn(buildLogControl(dbg.capture, dbg.capture && dbg.profile));
}

function dbgSetCapture(on) {
    dbg.capture = !!on;
    if (!dbg.capture) dbg.profile = false;
    if (dbgCaptureBox) dbgCaptureBox.checked = dbg.capture;
    if (dbgProfileBox) dbgProfileBox.checked = dbg.profile;
    clearInterval(dbg.timer);
    dbg.timer = dbg.capture ? setInterval(dbgSendControl, DBG_KEEPALIVE_MS) : null;
    dbgSendControl();
    dbgUpdateBadge();
}

function dbgSetProfile(on) {
    dbg.profile = !!on;
    if (dbg.profile && !dbg.capture) dbgSetCapture(true);   // the profile arrives as log text
    else dbgSendControl();
}

// ─── Log ─────────────────────────────────────────────────────────────────────

function dbgEl(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
}

function dbgPad(n, w) { return String(n).padStart(w, '0'); }
function dbgStamp(d) { return `${dbgPad(d.getHours(), 2)}:${dbgPad(d.getMinutes(), 2)}:${dbgPad(d.getSeconds(), 2)}.${dbgPad(d.getMilliseconds(), 3)}`; }

function dbgOnText(text) {
    const parts = (dbg.partial + text).split('\n');
    dbg.partial = parts.pop();
    if (dbg.partial.length > 1024) { parts.push(dbg.partial); dbg.partial = ''; }
    for (const p of parts) {
        const s = p.replace(/[\u0000-\u0008\u000B-\u001F\u007F]/g, '');
        if (s) dbgAddLine(s);
    }
}

function dbgClass(text) {
    if (text.startsWith('[E]')) return 'dbg-e';
    if (text.startsWith('[W]') || text.startsWith('[LOG]')) return 'dbg-w';
    if (text.startsWith('[PROF]')) return 'dbg-p';
    return '';
}

function dbgMatches(text) {
    return !dbg.filter || text.toLowerCase().includes(dbg.filter);
}

function dbgLineEl(l) {
    const row = dbgEl('div', `bt-line ${dbgClass(l.text)}`);
    row.appendChild(dbgEl('span', 'bt-ts', dbgStamp(l.t)));
    row.appendChild(dbgEl('span', 'bt-text', l.text));
    if (!dbgMatches(l.text)) row.style.display = 'none';
    return row;
}

function dbgScrollEnd(force) {
    if (dbgLogEl && (force || dbg.auto)) dbgLogEl.scrollTop = dbgLogEl.scrollHeight;
}

function dbgAddLine(text) {
    const l = { t: new Date(), text };
    dbg.lines.push(l);
    if (dbg.lines.length > DBG_MAX_LINES) {
        dbg.lines.shift();
        if (dbgLogEl && dbgLogEl.firstChild) dbgLogEl.removeChild(dbgLogEl.firstChild);
    }
    if (dbgLogEl) { dbgLogEl.appendChild(dbgLineEl(l)); dbgScrollEnd(false); }
}

function dbgRerender() {
    dbgLogEl.innerHTML = '';
    dbg.lines.forEach(l => dbgLogEl.appendChild(dbgLineEl(l)));
    dbgScrollEnd(false);
}

function dbgAsText() {
    return dbg.lines.filter(l => dbgMatches(l.text)).map(l => `[${dbgStamp(l.t)}] ${l.text}`).join('\n') + '\n';
}

// ─── UI ──────────────────────────────────────────────────────────────────────

function dbgUpdateBadge() {
    if (!dbgBadge) return;
    dbgBadge.textContent = !dbg.present ? 'not available' : (dbg.capture ? 'capturing' : 'paused');
}

function dbgCheck(label, checked, set) {
    const l = dbgEl('label', 'bt-check');
    const c = dbgEl('input'); c.type = 'checkbox'; c.checked = checked;
    c.addEventListener('change', () => set(c.checked));
    l.appendChild(c); l.appendChild(dbgEl('span', null, label));
    return { label: l, box: c };
}

function dbgDownload(name, text) {
    const url = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
    const a = dbgEl('a'); a.href = url; a.download = name;
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function dbgBuildUi() {
    dbgRoot = dbgEl('div', 'bt-panel');
    dbgRoot.id = 'dbg-panel';

    const head = dbgEl('div', 'bt-head');
    head.appendChild(dbgEl('span', 'bt-title', 'Firmware debug'));
    dbgBadge = dbgEl('span', 'bt-badge', 'not available');
    head.appendChild(dbgBadge);
    head.appendChild(dbgEl('span', 'bt-spacer'));
    const cap = dbgCheck('Capture', false, dbgSetCapture);
    const prof = dbgCheck('CPU profile', false, dbgSetProfile);
    dbgCaptureBox = cap.box; dbgProfileBox = prof.box;
    head.appendChild(cap.label);
    head.appendChild(prof.label);
    head.appendChild(dbgCheck('Auto-scroll', true, (v) => { dbg.auto = v; dbgScrollEnd(false); }).label);
    const filter = dbgEl('input', 'dbg-filter');
    filter.type = 'text'; filter.placeholder = 'Filter, e.g. PROF'; filter.spellcheck = false;
    filter.addEventListener('input', () => { dbg.filter = filter.value.trim().toLowerCase(); dbgRerender(); });
    head.appendChild(filter);
    const mk = (label, fn) => { const b = dbgEl('button', 'btn btn-outline btn-sm', label); b.addEventListener('click', fn); head.appendChild(b); return b; };
    mk('Clear', () => { dbg.lines = []; dbg.partial = ''; dbgRerender(); });
    const copyBtn = mk('Copy', async () => {
        try { await navigator.clipboard.writeText(dbgAsText()); copyBtn.textContent = 'Copied'; }
        catch (e) { copyBtn.textContent = 'Copy failed'; }
        setTimeout(() => { copyBtn.textContent = 'Copy'; }, 1200);
    });
    mk('Save', () => {
        const d = new Date();
        dbgDownload(`dsp-log-${d.getFullYear()}${dbgPad(d.getMonth() + 1, 2)}${dbgPad(d.getDate(), 2)}-${dbgPad(d.getHours(), 2)}${dbgPad(d.getMinutes(), 2)}${dbgPad(d.getSeconds(), 2)}.txt`, dbgAsText());
    });
    dbgRoot.appendChild(head);

    dbgLogEl = dbgEl('div', 'dbg-log');
    dbgLogEl.tabIndex = 0;
    dbgRoot.appendChild(dbgLogEl);
}

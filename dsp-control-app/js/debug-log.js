/**
 * @file debug-log.js
 * @brief "CLI" tab: command line for every effect and system setting (language: cli-core.js) and for AT commands to the
 *        Bluetooth module, plus the firmware log (LOG_I / LOG_W / LOG_E ...) and per-module CPU profile in the same window.
 *
 * All frames use MODULE.SYSTEM:
 *   app -> device  LOG_CONTROL  [stream 0/1][cpu profile 0/1]   the firmware stops by itself 10 s after the last one
 *   device -> app  LOG_DATA     up to 64 bytes of log text; empty payload = "this firmware has the log"
 *
 * The tab stays hidden until the empty LOG_DATA or a SYS_REPORT arrives (both sent inside GET_ALL_STATE), so
 * older firmware shows no change. The log is off until asked for ("Log" box or `log on`), so it does not bury
 * the command output.
 */

import { CMD, buildLogControl, buildLoadPreset, buildSavePreset } from './protocol.js';
import { registerOutTab, setOutTabPresent } from './out-tabs.js';
import { downloadText } from './download.js';
import { createCli } from './cli-core.js';
import { store } from './store.js';
import { chooseSound, readSound } from './sound-file.js';

const DBG_MAX_LINES = 3000;
const DBG_KEEPALIVE_MS = 3000;
const DBG_HISTORY_KEY = 'dspCliHistory';

const dbg = {
    present: false,
    greeted: false,                 // the hint line was printed
    history: [],
    historyPos: 0,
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
let dbgBusy = () => false;
let dbgCli = null;
let dbgRoot = null, dbgLogEl = null, dbgBadge = null, dbgCaptureBox = null, dbgProfileBox = null, dbgInput = null;

// ─── Public API ──────────────────────────────────────────────────────────────

/**
 * @param api.sendFrame(frame)
 * @param api.requestSync()      ask for a state dump, which redraws the app's controls
 * @param api.restarts()         the device was told to restart
 * @param api.loadPreset(i)      same as clicking the preset button
 * @param api.isfOverrides       { module ID: dB }, shared with the panels of the ISFs
 * @param api.password(text)     see AccessClient.change()
 * @param api.busy()             the Schematic tab sends a file: no commands meanwhile
 */
export function initDebugLog(api) {
    dbgSendFn = api.sendFrame;
    dbgBusy = api.busy;
    dbgCli = createCli({
        send: (frame) => dbgSendFn(frame),
        print: dbgPrint,
        connected: () => store.system.connected,
        transport: () => store.system.transport,
        requestSync: () => api.requestSync(),
        restarts: () => api.restarts(),
        loadPreset: (i) => (api.loadPreset ? api.loadPreset(i) : dbgSendFn(buildLoadPreset(i))),
        savePreset: (i) => { store.setActivePreset(i); dbgSendFn(buildSavePreset(i)); },
        isfOverrides: api.isfOverrides,
        chooseSound,
        readSound,
        password: api.password,
        log: dbgSetCapture,
        profile: dbgSetProfile,
        clear: () => { dbg.lines = []; dbg.partial = ''; dbgRerender(); }
    });
    const main = document.getElementById('main-content');
    if (!main) return;
    dbgBuildUi();
    main.appendChild(dbgRoot);
    registerOutTab('debug', 'CLI', dbgRoot, () => {
        if (!dbg.greeted) { dbg.greeted = true; dbgPrint("Type help for the commands. The firmware log is off: log on", 'cli-dim'); }
        dbgScrollEnd(true);
        dbgInput.focus();
    });
}

/** The CLI reads the device's reports: call for EVERY frame, before any handler consumes it. */
export function watchCliFrame(frame) { if (dbgCli) dbgCli.onFrame(frame); }

/** Runs a line for another tab, after those that are waiting. print(text, cls) gets what it prints; the log does not show it. file: for `sound ... load` */
export function runCliLine(line, print, file) { return dbgCli.exec(line, print, file); }

/** Called for every frame; returns true when the frame belonged to the log / CLI only. */
export function handleDebugFrame(frame) {
    if (frame.cmd === CMD.BT_AT_RX || frame.cmd === CMD.REPORT_BT_AT || frame.cmd === CMD.SOUND_REPORT || frame.cmd === CMD.TEST_REPORT || frame.cmd === CMD.SYS_TEXT_REPORT || frame.cmd === CMD.CRASH_REPORT || frame.cmd === CMD.FIRMWARE_REPORT || frame.cmd === CMD.ACCESS_REPORT || frame.cmd === CMD.UPDATE_REPORT) return true;      // the CLI has read it, see watchCliFrame()
    if (frame.cmd !== CMD.LOG_DATA && frame.cmd !== CMD.SYS_REPORT) return false;
    if (!dbg.present) {
        dbg.present = true;
        setOutTabPresent('debug', true);
        dbgUpdateBadge();
        if (dbg.capture) dbgSendControl();          // reconnected while capture was on
    }
    if (frame.cmd === CMD.LOG_DATA) {
        const bytes = Uint8Array.from(frame.data || []);
        if (bytes.length) dbgOnText(dbg.decoder.decode(bytes, { stream: true }));
    }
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
    const row = dbgEl('div', `dbg-line ${l.cli !== undefined ? 'cli-line ' + l.cli : dbgClass(l.text)}`);
    if (l.cli === undefined) row.appendChild(dbgEl('span', 'dbg-ts', dbgStamp(l.t)));
    row.appendChild(dbgEl('span', 'dbg-text', l.text));
    if (l.cli === undefined && !dbgMatches(l.text)) row.style.display = 'none';    // the filter is for log lines
    return row;
}

function dbgScrollEnd(force) {
    if (dbgLogEl && (force || dbg.auto)) dbgLogEl.scrollTop = dbgLogEl.scrollHeight;
}

function dbgAddLine(text, cli) {
    const l = { t: new Date(), text, cli };
    dbg.lines.push(l);
    if (dbg.lines.length > DBG_MAX_LINES) {
        dbg.lines.shift();
        if (dbgLogEl && dbgLogEl.firstChild) dbgLogEl.removeChild(dbgLogEl.firstChild);
    }
    if (dbgLogEl) { dbgLogEl.appendChild(dbgLineEl(l)); dbgScrollEnd(false); }
}

// Output of a command: always shown, and the view follows it. The Bluetooth module also talks by itself: only with auto-scroll
function dbgPrint(text, cls) {
    dbgAddLine(String(text), cls || '');
    dbgScrollEnd(cls !== 'cli-at');
}

function dbgHistoryLoad() {
    try { const h = JSON.parse(localStorage.getItem(DBG_HISTORY_KEY)); return Array.isArray(h) ? h.map(String) : []; }
    catch (e) { return []; }
}

function dbgSubmit() {
    const line = dbgInput.value.trim();
    if (!line) return;
    if (dbgBusy()) { dbgPrint('wait until the file in the Schematic tab is applied', 'cli-err'); return; }
    dbgInput.value = '';
    const shown = line.replace(/^(password\s+set\s+).+/i, '$1****');          // neither on the screen nor in the history
    if (shown === line && dbg.history[dbg.history.length - 1] !== line) {
        dbg.history.push(line);
        if (dbg.history.length > 100) dbg.history.shift();
        try { localStorage.setItem(DBG_HISTORY_KEY, JSON.stringify(dbg.history)); } catch (e) { /* history is a convenience */ }
    }
    dbg.historyPos = dbg.history.length;
    dbgPrint('> ' + shown, 'cli-cmd');
    dbgCli.exec(line);
}

function dbgOnKey(e) {
    if (e.key === 'Enter') { e.preventDefault(); dbgSubmit(); return; }
    if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
        e.preventDefault();
        const pos = Math.max(0, Math.min(dbg.history.length, dbg.historyPos + (e.key === 'ArrowUp' ? -1 : 1)));
        dbg.historyPos = pos;
        dbgInput.value = dbg.history[pos] ?? '';
        dbgInput.setSelectionRange(dbgInput.value.length, dbgInput.value.length);
        return;
    }
    if (e.key === 'Tab' && !e.shiftKey && dbgInput.value.trim()) {
        const text = dbgInput.value;
        const last = text.split(/\s+/).pop();
        const hits = dbgCli.complete(text);
        if (!last || !hits.length) return;
        e.preventDefault();
        let common = hits[0];
        for (const h of hits) while (!h.startsWith(common)) common = common.slice(0, -1);
        if (common.length > last.length) dbgInput.value = text.slice(0, text.length - last.length) + common + (hits.length === 1 ? ' ' : '');
        else if (hits.length > 1) dbgPrint(hits.slice(0, 40).join('  ') + (hits.length > 40 ? '  ...' : ''), 'cli-dim');
    }
}

function dbgRerender() {
    dbgLogEl.innerHTML = '';
    dbg.lines.forEach(l => dbgLogEl.appendChild(dbgLineEl(l)));
    dbgScrollEnd(false);
}

function dbgAsText() {
    return dbg.lines.filter(l => l.cli !== undefined || dbgMatches(l.text)).map(l => `[${dbgStamp(l.t)}] ${l.text}`).join('\n') + '\n';
}

// ─── UI ──────────────────────────────────────────────────────────────────────

function dbgUpdateBadge() {
    if (!dbgBadge) return;
    dbgBadge.textContent = !dbg.present ? 'not available' : (dbg.capture ? 'log on' : 'log off');
}

function dbgCheck(label, checked, set) {
    const l = dbgEl('label', 'dbg-check');
    const c = dbgEl('input'); c.type = 'checkbox'; c.checked = checked;
    c.addEventListener('change', () => set(c.checked));
    l.appendChild(c); l.appendChild(dbgEl('span', null, label));
    return { label: l, box: c };
}

function dbgBuildUi() {
    dbgRoot = dbgEl('div', 'dbg-panel');
    dbgRoot.id = 'dbg-panel';

    const head = dbgEl('div', 'dbg-head');
    head.appendChild(dbgEl('span', 'dbg-title', 'CLI'));
    dbgBadge = dbgEl('span', 'dbg-badge', 'not available');
    head.appendChild(dbgBadge);
    head.appendChild(dbgEl('span', 'dbg-spacer'));
    const cap = dbgCheck('Log', false, dbgSetCapture);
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
    mk('Save', () => downloadText('dsp-log', 'txt', dbgAsText()));
    dbgRoot.appendChild(head);

    dbgLogEl = dbgEl('div', 'dbg-log');
    dbgLogEl.tabIndex = 0;
    dbgRoot.appendChild(dbgLogEl);

    const row = dbgEl('div', 'dbg-input-row cli-row');
    row.appendChild(dbgEl('span', 'cli-prompt', '>'));
    dbgInput = dbgEl('input', 'dbg-input cli-input');
    dbgInput.type = 'text';
    dbgInput.placeholder = 'help    get comp    set comp.threshold -20    atcmd AT+VER';
    dbgInput.spellcheck = false;
    dbgInput.autocomplete = 'off';
    dbgInput.setAttribute('autocapitalize', 'off');
    dbgInput.addEventListener('keydown', dbgOnKey);
    row.appendChild(dbgInput);
    const run = dbgEl('button', 'btn btn-outline btn-sm', 'Run');
    run.addEventListener('click', () => { dbgSubmit(); dbgInput.focus(); });
    row.appendChild(run);
    dbgRoot.appendChild(row);
    dbg.history = dbgHistoryLoad();
    dbg.historyPos = dbg.history.length;
}

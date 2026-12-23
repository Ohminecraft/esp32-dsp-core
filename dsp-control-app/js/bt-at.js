/**
 * @file bt-at.js
 * @brief "BT Passthrough" tab: send AT commands to the Bluetooth module through the DSP Core and watch its replies.
 *
 * Firmware (built with USING_AT_COMMAND_FOR_BT) bridges the BT module's UART (Serial2) to these frames,
 * all with MODULE.SYSTEM:
 *   app -> device  BT_AT_SEND   raw bytes (<= 64, terminator included)   empty payload = capability probe
 *   device -> app  BT_AT_RX     [direction = 0][bytes received from the BT module]
 *   device -> app  REPORT_BT_AT [1][baud u32 LE] present | [0] absent  (sent inside GET_ALL_STATE)
 *
 * The tab stays hidden until REPORT_BT_AT says the passthrough exists, so firmware without the flag
 * shows no change. Self-contained like sub-out.js: it only talks to the app through
 * initBtAt({ sendFrame }), handleBtAtFrame(frame) and resetBtAt().
 */

import { CMD, buildBtAtSend, buildBtAtProbe } from './protocol.js';
import { registerOutTab, setOutTabPresent } from './out-tabs.js';

const BT_MAX_PAYLOAD = 64;          // UART_MAX_DATA_LEN in the firmware
const BT_MAX_LINES = 2000;
const BT_RX_IDLE_MS = 150;          // flush a half line when the module stops talking
const BT_TERMS = { crlf: [13, 10], cr: [13], lf: [10], none: [] };
const BT_QUICK_KEY = 'dspBtAtQuick';

const bt = {
    present: false,
    baud: 0,
    lines: [],                      // { t: Date, dir: 'tx' | 'rx' | 'sys', bytes: number[] | null, text: string }
    ts: true,
    hex: false,
    auto: true,
    term: 'crlf',
    history: [],
    histIdx: -1,
    quick: [],
    rx: [],                         // bytes of the line being received
    rxTimer: null
};

let btSendFn = async () => {};
let btRoot = null, btLog = null, btInput = null, btBadge = null, btQuickBox = null;

// ─── Public API ──────────────────────────────────────────────────────────────

export function initBtAt(api) {
    btSendFn = api.sendFrame;
    const main = document.getElementById('main-content');
    if (!main) return;
    btLoadQuick();
    btBuildUi();
    main.appendChild(btRoot);
    registerOutTab('bt', 'BT Passthrough', btRoot, () => { if (btInput) btInput.focus(); btScrollEnd(true); });
}

/** Called for every frame; returns true when the frame belonged to the passthrough. */
export function handleBtAtFrame(frame) {
    if (frame.cmd === CMD.REPORT_BT_AT) {
        const d = Array.from(frame.data || []);
        const present = d[0] === 1;
        const was = bt.present;
        bt.present = present;
        bt.baud = present && d.length >= 5 ? ((d[1] | (d[2] << 8) | (d[3] << 16) | (d[4] << 24)) >>> 0) : 0;
        setOutTabPresent('bt', present);
        btUpdateBadge();
        if (present && !was) btAddSys('Passthrough ready: what you send goes to the BT module as is, its replies appear here.');
        return true;
    }
    if (frame.cmd === CMD.BT_AT_RX) {
        const d = Array.from(frame.data || []);
        if (d.length >= 2 && d[0] === 0) btOnRxBytes(d.slice(1));
        return true;
    }
    return false;
}

/** Connection (re)started: forget the capability until the firmware reports it again. */
export function resetBtAt() {
    bt.present = false;
    bt.baud = 0;
    clearTimeout(bt.rxTimer);
    bt.rx = [];
    setOutTabPresent('bt', false);
    btUpdateBadge();
}

// ─── Log ─────────────────────────────────────────────────────────────────────

function btEl(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
}

function btPad(n, w) { return String(n).padStart(w, '0'); }
function btStamp(d) { return `${btPad(d.getHours(), 2)}:${btPad(d.getMinutes(), 2)}:${btPad(d.getSeconds(), 2)}.${btPad(d.getMilliseconds(), 3)}`; }

// Printable text of a byte string: trailing CR/LF dropped, other control bytes shown as \xNN
function btBytesToText(bytes) {
    let end = bytes.length;
    while (end > 0 && (bytes[end - 1] === 10 || bytes[end - 1] === 13)) end--;
    let s = new TextDecoder('utf-8').decode(Uint8Array.from(bytes.slice(0, end)));
    return s.replace(/[\u0000-\u0008\u000B-\u001F\u007F]/g, (c) => '\\x' + btPad(c.charCodeAt(0).toString(16).toUpperCase(), 2));
}

function btBytesToHex(bytes) {
    return bytes.map(b => btPad(b.toString(16).toUpperCase(), 2)).join(' ');
}

function btLineText(l) {
    if (l.dir === 'sys') return l.text;
    return bt.hex ? btBytesToHex(l.bytes) : btBytesToText(l.bytes);
}

const BT_MARK = { tx: '→', rx: '←', sys: '•' };

function btLineEl(l) {
    const row = btEl('div', `bt-line bt-${l.dir}`);
    if (bt.ts) row.appendChild(btEl('span', 'bt-ts', btStamp(l.t)));
    row.appendChild(btEl('span', 'bt-mark', BT_MARK[l.dir]));
    row.appendChild(btEl('span', 'bt-text', btLineText(l)));
    return row;
}

function btNearBottom() {
    return btLog.scrollHeight - btLog.scrollTop - btLog.clientHeight < 40;
}

function btScrollEnd(force) {
    if (btLog && (force || bt.auto)) btLog.scrollTop = btLog.scrollHeight;
}

function btAddLine(dir, bytes, text) {
    const l = { t: new Date(), dir, bytes, text: text || '' };
    bt.lines.push(l);
    if (bt.lines.length > BT_MAX_LINES) { bt.lines.shift(); if (btLog && btLog.firstChild) btLog.removeChild(btLog.firstChild); }
    if (btLog) { btLog.appendChild(btLineEl(l)); btScrollEnd(false); }
}

function btAddSys(text) { btAddLine('sys', null, text); }

function btRerender() {
    if (!btLog) return;
    btLog.innerHTML = '';
    bt.lines.forEach(l => btLog.appendChild(btLineEl(l)));
    btScrollEnd(false);
}

function btLogAsText() {
    return bt.lines.map(l => `[${btStamp(l.t)}] ${BT_MARK[l.dir]} ${btLineText(l)}`).join('\n') + '\n';
}

// ─── Receive: bytes -> lines ─────────────────────────────────────────────────

function btFlushRx() {
    clearTimeout(bt.rxTimer);
    if (bt.rx.length) { btAddLine('rx', bt.rx, ''); bt.rx = []; }
}

function btOnRxBytes(bytes) {
    for (const b of bytes) {
        bt.rx.push(b);
        if (b === 10) btFlushRx();                      // LF ends a line (a CR before it stays in the raw bytes)
    }
    clearTimeout(bt.rxTimer);
    if (bt.rx.length) bt.rxTimer = setTimeout(btFlushRx, BT_RX_IDLE_MS);
}

// ─── Send ────────────────────────────────────────────────────────────────────

// "\r", "\n", "\t", "\\" and "\xNN" can be typed to send control bytes
function btParseEscapes(text) {
    const out = [];
    const enc = new TextEncoder();
    for (let i = 0; i < text.length;) {
        if (text[i] === '\\' && i + 1 < text.length) {
            const n = text[i + 1];
            if (n === 'r') { out.push(13); i += 2; continue; }
            if (n === 'n') { out.push(10); i += 2; continue; }
            if (n === 't') { out.push(9); i += 2; continue; }
            if (n === '\\') { out.push(92); i += 2; continue; }
            if (n === 'x' && /^[0-9a-fA-F]{2}$/.test(text.substr(i + 2, 2))) { out.push(parseInt(text.substr(i + 2, 2), 16)); i += 4; continue; }
        }
        const cp = text.codePointAt(i);
        const ch = String.fromCodePoint(cp);
        out.push(...enc.encode(ch));
        i += ch.length;
    }
    return out;
}

function btSend(text) {
    const term = BT_TERMS[bt.term] || [];
    if (text === '' && term.length === 0) return false;
    const bytes = btParseEscapes(text).concat(term);
    if (bytes.length > BT_MAX_PAYLOAD) {
        btAddSys(`Command too long: ${bytes.length} bytes, the limit is ${BT_MAX_PAYLOAD} (terminator included).`);
        return false;
    }
    btFlushRx();                                        // keep the log in the order things happened
    btAddLine('tx', bytes, '');
    btSendFn(buildBtAtSend(bytes));
    return true;
}

function btSubmit() {
    const text = btInput.value;
    if (!btSend(text)) return;
    if (text && bt.history[bt.history.length - 1] !== text) bt.history.push(text);
    if (bt.history.length > 100) bt.history.shift();
    bt.histIdx = -1;
    btInput.value = '';
}

// ─── Quick commands (kept in this browser only) ──────────────────────────────

function btLoadQuick() {
    try {
        const v = JSON.parse(localStorage.getItem(BT_QUICK_KEY) || '[]');
        if (Array.isArray(v)) bt.quick = v.filter(x => typeof x === 'string').slice(0, 20);
    } catch (e) { bt.quick = []; }
}

function btSaveQuick() {
    try { localStorage.setItem(BT_QUICK_KEY, JSON.stringify(bt.quick)); } catch (e) { /* storage unavailable: chips last for this session only */ }
}

function btRenderQuick() {
    if (!btQuickBox) return;
    btQuickBox.innerHTML = '';
    bt.quick.forEach((cmd, i) => {
        const chip = btEl('span', 'bt-chip');
        const go = btEl('button', 'bt-chip-go', cmd);
        go.title = 'Send';
        go.addEventListener('click', () => btSend(cmd));
        const del = btEl('button', 'bt-chip-del', '×');
        del.title = 'Remove';
        del.addEventListener('click', () => { bt.quick.splice(i, 1); btSaveQuick(); btRenderQuick(); });
        chip.appendChild(go); chip.appendChild(del);
        btQuickBox.appendChild(chip);
    });
}

// ─── UI ──────────────────────────────────────────────────────────────────────

function btUpdateBadge() {
    if (!btBadge) return;
    btBadge.textContent = bt.present ? (bt.baud ? `UART ${bt.baud} baud` : 'UART ready') : 'not available';
}

function btCheck(label, get, set) {
    const l = btEl('label', 'bt-check');
    const c = btEl('input'); c.type = 'checkbox'; c.checked = get();
    c.addEventListener('change', () => set(c.checked));
    l.appendChild(c); l.appendChild(btEl('span', null, label));
    return l;
}

function btDownload(name, text) {
    const url = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
    const a = btEl('a'); a.href = url; a.download = name;
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}

function btBuildUi() {
    btRoot = btEl('div', 'bt-panel');
    btRoot.id = 'bt-list';

    const head = btEl('div', 'bt-head');
    head.appendChild(btEl('span', 'bt-title', 'Bluetooth AT passthrough'));
    btBadge = btEl('span', 'bt-badge', 'not available');
    head.appendChild(btBadge);
    head.appendChild(btEl('span', 'bt-spacer'));
    head.appendChild(btCheck('Timestamps', () => bt.ts, (v) => { bt.ts = v; btRerender(); }));
    head.appendChild(btCheck('Hex', () => bt.hex, (v) => { bt.hex = v; btRerender(); }));
    head.appendChild(btCheck('Auto-scroll', () => bt.auto, (v) => { bt.auto = v; btScrollEnd(false); }));
    const mk = (label, fn) => { const b = btEl('button', 'btn btn-outline btn-sm', label); b.addEventListener('click', fn); head.appendChild(b); return b; };
    mk('Clear', () => { bt.lines = []; bt.rx = []; clearTimeout(bt.rxTimer); btRerender(); });
    const copyBtn = mk('Copy', async () => {
        try { await navigator.clipboard.writeText(btLogAsText()); copyBtn.textContent = 'Copied'; }
        catch (e) { copyBtn.textContent = 'Copy failed'; }
        setTimeout(() => { copyBtn.textContent = 'Copy'; }, 1200);
    });
    mk('Save', () => {
        const d = new Date();
        btDownload(`bt-at-log-${d.getFullYear()}${btPad(d.getMonth() + 1, 2)}${btPad(d.getDate(), 2)}-${btPad(d.getHours(), 2)}${btPad(d.getMinutes(), 2)}${btPad(d.getSeconds(), 2)}.txt`, btLogAsText());
    });
    btRoot.appendChild(head);

    btLog = btEl('div', 'bt-log');
    btLog.tabIndex = 0;
    btLog.addEventListener('scroll', () => { /* manual scroll up pauses auto-follow until the next send */ });
    btRoot.appendChild(btLog);

    const row = btEl('div', 'bt-input-row');
    btInput = btEl('input', 'bt-input');
    btInput.type = 'text';
    btInput.placeholder = 'AT command, e.g. AT+VER   (\\r \\n \\xNN send control bytes)';
    btInput.spellcheck = false;
    btInput.autocomplete = 'off';
    btInput.addEventListener('keydown', (e) => {
        if (e.key === 'Enter') { e.preventDefault(); btSubmit(); }
        else if (e.key === 'ArrowUp' && bt.history.length) {
            e.preventDefault();
            bt.histIdx = bt.histIdx < 0 ? bt.history.length - 1 : Math.max(0, bt.histIdx - 1);
            btInput.value = bt.history[bt.histIdx];
        } else if (e.key === 'ArrowDown' && bt.histIdx >= 0) {
            e.preventDefault();
            bt.histIdx++;
            if (bt.histIdx >= bt.history.length) { bt.histIdx = -1; btInput.value = ''; } else btInput.value = bt.history[bt.histIdx];
        }
    });
    row.appendChild(btInput);
    const sel = btEl('select', 'bt-term');
    sel.title = 'Line terminator appended to every command';
    [['crlf', 'CR+LF'], ['cr', 'CR'], ['lf', 'LF'], ['none', 'None']].forEach(([v, n]) => { const o = btEl('option', null, n); o.value = v; sel.appendChild(o); });
    sel.addEventListener('change', () => { bt.term = sel.value; });
    row.appendChild(sel);
    const send = btEl('button', 'btn btn-primary bt-send', 'Send');
    send.addEventListener('click', () => { btSubmit(); btInput.focus(); });
    row.appendChild(send);
    const star = btEl('button', 'btn btn-outline btn-sm', '☆ Save command');
    star.title = 'Keep the text in the box as a one-click command';
    star.addEventListener('click', () => {
        const t = btInput.value.trim();
        if (!t || bt.quick.includes(t) || bt.quick.length >= 20) return;
        bt.quick.push(t); btSaveQuick(); btRenderQuick();
    });
    row.appendChild(star);
    btRoot.appendChild(row);

    btQuickBox = btEl('div', 'bt-quick');
    btRoot.appendChild(btQuickBox);
    btRenderQuick();
}

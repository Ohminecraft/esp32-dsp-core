/**
 * @file sub-out.js
 * @brief "Sub Out" tab: Dynamic Bass, Virtual Bass, EQ, Dynamic EQ and DRC of the sub output chain.
 *
 * Self-contained on purpose: it has its own state and its own panels, and only talks to the rest of
 * the app through initSubOut({ sendFrame }) and handleSubFrame(frame). The main accordion UI is not
 * touched. The tab stays hidden until the firmware reports the sub chain (firmware built with
 * USING_SUB_OUT sends those frames inside GET_ALL_STATE).
 *
 * Wire units are the same as the main chain (see protocol.js):
 *   - SET_PARAM values are real-world numbers (dB, ms, Hz, enum index)
 *   - EQ bands: pregain in dB, gain sent as Q8.8 (dbToQ88), Q sent as Q6.10 (qToQ610); reports use real units
 *   - DRC ratio is sent x100; DRC crossover Q is sent as a real number
 */

import { store } from './store.js';
import {
    MODULE, CMD,
    buildFrame, buildEnableModule, buildDisableModule,
    buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds,
    buildGetModuleMeter, buildSetLookahead,
    leToFloat, dbToQ88, qToQ610
} from './protocol.js';

const EQ_TYPES = ['Peaking', 'Low Shelf', 'High Shelf', 'Low Pass', 'High Pass',
                  'Band Pass', 'Notch', 'Low Pass 1st', 'High Pass 1st'];
const NUM_EQ_BANDS = 10;

const makeEq = () => ({
    pregain: 0,
    bands: Array.from({ length: NUM_EQ_BANDS }, () => ({ enabled: false, type: 0, freq: 1000, gain: 0, q: 0.707 }))
});
const makeDrcBand = () => ({ threshold: -15, ratio: 4, attackMs: 5, releaseMs: 50, pregain: 0, lookaheadMs: 0 });

export const sub = {
    present: false,
    enabled: { gain: false, dynBass: false, vBass: false, eq: false, dynEq: false, drc: false },
    gain: { db: 0, mute: false },
    dynBass: { cutoff: 80, gainBoost: 6, enhanced: 0, boostThr: -24, neutralThr: -16, clipThr: -8,
               clipAttack: 5, clipRelease: 200, lookahead: 0 },
    vBass: { xover: 90, intensity: 60, gainDb: 0, evenMix: 50, fundCut: 0 },
    eq: makeEq(),
    dynEq: { low: -40, normal: -20, high: -6, attackMs: 50, releaseMs: 200, lookaheadMs: 0,
             eqLow: makeEq(), eqHigh: makeEq() },
    drc: { mode: 0, cfType: 1, fc1: 300, fc2: 2000, qLp: 0.707, qHp: 0.707, activeBand: 0,
           bands: [makeDrcBand(), makeDrcBand(), makeDrcBand(), makeDrcBand()] },
    meter: { dynBassDb: null, dynBassAlpha: 0, dynEqDb: null, drcGr: [0, 0, 0, 0] }
};

let sendFn = async () => {};
let root = null;           // #sub-list
let tabBar = null;
let activeView = 'main';
let meterTimer = null;
const debounce = {};

// ─── Public API ──────────────────────────────────────────────────────────────

export function initSubOut(api) {
    sendFn = api.sendFrame;
    const main = document.getElementById('main-content');
    const list = document.getElementById('modules-list');
    if (!main || !list) return;

    tabBar = document.createElement('div');
    tabBar.id = 'out-tabs';
    tabBar.className = 'out-tabs';
    tabBar.style.display = 'none';
    tabBar.innerHTML = '<button class="out-tab active" data-view="main">Main Out</button>' +
                       '<button class="out-tab" data-view="sub">Sub Out</button>';
    tabBar.addEventListener('click', (e) => {
        const b = e.target.closest('.out-tab');
        if (b) showView(b.dataset.view);
    });
    main.insertBefore(tabBar, list);

    root = document.createElement('div');
    root.id = 'sub-list';
    root.style.display = 'none';
    main.appendChild(root);

    store.on('state:loaded', () => { renderSub(); });
    meterTimer = setInterval(pollMeters, 250);
}

/** Called on (re)connect: forget the sub chain until the firmware reports it again. */
export function resetSub() {
    sub.present = false;
    renderSub();
}

/** Returns true when the frame belongs to the sub chain (and was consumed). */
export function handleSubFrame(frame) {
    const id = frame.moduleId;
    if (id < MODULE.SUB_GAIN || id > MODULE.SUB_VIRTUAL_BASS) return false;
    const d = frame.data;

    switch (frame.cmd) {
        case CMD.SET_PARAM:
            if (d.length >= 5) { sub.present = true; applyParam(id, d[0], leToFloat(d, 1)); }
            break;
        case CMD.SET_EQ_BAND:
        case CMD.SET_DYNEQ_LOW_BAND:
        case CMD.SET_DYNEQ_HIGH_BAND:
            if (d.length >= 19) {
                sub.present = true;
                let eq = null;
                if (id === MODULE.SUB_EQ) eq = sub.eq;
                else if (id === MODULE.SUB_DYNAMIC_EQ) eq = frame.cmd === CMD.SET_DYNEQ_HIGH_BAND ? sub.dynEq.eqHigh : sub.dynEq.eqLow;
                const band = eq && eq.bands[d[4]];
                if (band) {
                    eq.pregain = leToFloat(d, 0);
                    Object.assign(band, { enabled: d[5] === 1, type: d[6], freq: leToFloat(d, 7),
                                          gain: leToFloat(d, 11), q: leToFloat(d, 15) });
                }
            }
            break;
        case CMD.SET_DYNEQ_THRESH:
            if (d.length >= 24 && id === MODULE.SUB_DYNAMIC_EQ) {
                sub.present = true;
                Object.assign(sub.dynEq, { low: leToFloat(d, 0), normal: leToFloat(d, 4), high: leToFloat(d, 8),
                                           attackMs: leToFloat(d, 12), releaseMs: leToFloat(d, 16),
                                           lookaheadMs: leToFloat(d, 20) });
            }
            break;
        case CMD.REPORT_ENABLE_MASK:
            if (d.length === 1) {
                sub.present = true;
                const m = d[0];
                sub.enabled = { gain: !!(m & 1), dynBass: !!(m & 2), eq: !!(m & 4), dynEq: !!(m & 8), drc: !!(m & 16), vBass: !!(m & 32) };
            }
            break;
        case CMD.REPORT_DYNBASS:
            if (d.length >= 8) { sub.meter.dynBassDb = leToFloat(d, 0); sub.meter.dynBassAlpha = leToFloat(d, 4); paintMeters(); }
            break;
        case CMD.REPORT_DYNEQ:
            if (d.length >= 12) { sub.meter.dynEqDb = leToFloat(d, 0); paintMeters(); }
            break;
        case CMD.REPORT_DRC:
            if (d.length >= 16) { for (let i = 0; i < 4; i++) sub.meter.drcGr[i] = leToFloat(d, i * 4); paintMeters(); }
            break;
        default:
            break;   // ACKs etc. are handled by the main app
    }
    return true;
}

// ─── Incoming params ─────────────────────────────────────────────────────────

function applyParam(id, p, v) {
    switch (id) {
        case MODULE.SUB_GAIN:
            if (p === 0) sub.gain.db = v; else if (p === 1) sub.gain.mute = v !== 0;
            break;
        case MODULE.SUB_DYNAMIC_BASS: {
            const b = sub.dynBass;
            const keys = ['cutoff', 'gainBoost', 'enhanced', 'boostThr', 'neutralThr', 'clipThr', 'clipAttack', 'clipRelease', 'lookahead'];
            if (keys[p]) b[keys[p]] = v;
            break;
        }
        case MODULE.SUB_VIRTUAL_BASS: {
            const keys = ['xover', 'intensity', 'gainDb', 'evenMix', 'fundCut'];
            if (keys[p]) sub.vBass[keys[p]] = v;
            break;
        }
        case MODULE.SUB_DRC: {
            const d = sub.drc;
            // The firmware REPORTS: 2 fc1, 3 Q(LP) as Q6.10, 4 fc2, 5 Q(HP) as Q6.10 (the SET layout differs, see sendDrcGlobal)
            if (p === 0) d.mode = v; else if (p === 1) d.cfType = v;
            else if (p === 2) d.fc1 = v; else if (p === 3) d.qLp = v / 1024;
            else if (p === 4) d.fc2 = v; else if (p === 5) d.qHp = v / 1024;
            else if (p >= 0x20 && p <= 0x3F) {
                const band = d.bands[(p - 0x20) >> 3];
                const k = (p - 0x20) & 7;
                if (band) {
                    if (k === 0) band.threshold = v; else if (k === 1) band.ratio = v; else if (k === 2) band.attackMs = v;
                    else if (k === 3) band.releaseMs = v; else if (k === 4) band.pregain = v; else if (k === 5) band.lookaheadMs = v;
                }
            }
            break;
        }
        default: break;
    }
}

// ─── Sending ─────────────────────────────────────────────────────────────────

function send(key, frame, delay = 16) {
    clearTimeout(debounce[key]);
    debounce[key] = setTimeout(() => sendFn(frame), delay);
}
const sendParam = (mod, p, v) => send(`p_${mod}_${p}`, buildSetParam(mod, p, v));
const sendEqBand = (eq, i) => { const b = eq.bands[i];
    send(`eq_${i}`, buildSetEqBand(MODULE.SUB_EQ, i, eq.pregain, b.enabled, b.type, b.freq, dbToQ88(b.gain), qToQ610(b.q))); };
const sendDynEqBand = (isHigh, i) => { const eq = isHigh ? sub.dynEq.eqHigh : sub.dynEq.eqLow; const b = eq.bands[i];
    send(`deq_${isHigh}_${i}`, buildSetDynEqBand(isHigh, i, eq.pregain, b.enabled, b.type, b.freq, dbToQ88(b.gain), qToQ610(b.q), MODULE.SUB_DYNAMIC_EQ)); };
const sendDynEqThresh = () => { const e = sub.dynEq;
    send('deq_thresh', buildSetDynEqThresholds(e.low, e.normal, e.high, e.attackMs, e.releaseMs, e.lookaheadMs, MODULE.SUB_DYNAMIC_EQ)); };

// ─── Small DOM helpers ───────────────────────────────────────────────────────

function el(tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
}

function slider(parent, label, min, max, step, unit, get, set) {
    const row = el('div', 'param-row');
    row.appendChild(el('label', 'param-label', label));
    const s = el('input', 'param-slider');
    s.type = 'range'; s.min = min; s.max = max; s.step = step; s.value = get();
    const t = el('input', 'param-input');
    t.type = 'text';
    const dec = step < 1 ? (step < 0.1 ? 2 : 1) : 0;
    const paint = () => { t.value = parseFloat(s.value).toFixed(dec); };
    paint();
    s.addEventListener('input', () => { paint(); set(parseFloat(s.value)); });
    t.addEventListener('change', () => {
        let v = parseFloat(t.value);
        if (isNaN(v)) { paint(); return; }
        v = Math.max(min, Math.min(max, v));
        s.value = v; paint(); set(parseFloat(s.value));
    });
    t.addEventListener('keydown', (e) => { if (e.key === 'Enter') t.blur(); });
    row.appendChild(s); row.appendChild(t);
    const u = el('span', null, unit ? ` ${unit}` : '');
    u.style.cssText = 'font-size:10px;color:var(--text-dim);min-width:20px';
    row.appendChild(u);
    parent.appendChild(row);
    return s;
}

function toggleRow(parent, label, get, set) {
    const row = el('div', 'param-row');
    row.appendChild(el('label', 'param-label', label));
    const wrap = el('div', 'switch-wrap');
    const c = el('input', 'param-switch'); c.type = 'checkbox'; c.checked = get();
    c.addEventListener('change', () => set(c.checked));
    wrap.appendChild(c); row.appendChild(wrap); parent.appendChild(row);
}

function selectRow(parent, label, options, get, set) {
    const row = el('div', 'drc-row');
    row.appendChild(el('label', null, label));
    const s = el('select', 'drc-select');
    options.forEach(([v, name]) => { const o = el('option', null, name); o.value = v; if (get() === v) o.selected = true; s.appendChild(o); });
    s.addEventListener('change', () => set(parseInt(s.value, 10)));
    row.appendChild(s); parent.appendChild(row);
    return s;
}

function numInput(parent, cls, min, max, step, value, onChange) {
    const i = el('input', cls); i.type = 'number'; i.min = min; i.max = max; i.step = step; i.value = value;
    i.addEventListener('change', () => { const v = parseFloat(i.value); if (!isNaN(v)) onChange(Math.max(min, Math.min(max, v)), i); });
    parent.appendChild(i);
    return i;
}

// Accordion section with an enable switch bound to a sub module
function section(title, icon, modId, enabledKey, buildBody) {
    const acc = el('div', 'accordion');
    const head = el('div', 'accordion-header');
    const tog = el('input', 'acc-toggle'); tog.type = 'checkbox'; tog.checked = sub.enabled[enabledKey];
    tog.addEventListener('change', (e) => {
        e.stopPropagation();
        sub.enabled[enabledKey] = tog.checked;
        sendFn(tog.checked ? buildEnableModule(modId) : buildDisableModule(modId));
        if (modId === MODULE.SUB_GAIN) renderSub();   // master switch also greys the other sections
    });
    head.appendChild(tog);
    head.appendChild(el('span', 'acc-title', `${icon}  ${title}`));
    head.appendChild(el('span', 'acc-chevron', '▼'));
    head.addEventListener('click', (e) => { if (e.target !== tog) acc.classList.toggle('open'); });
    const body = el('div', 'accordion-body');
    buildBody(body);
    acc.appendChild(head); acc.appendChild(body);
    if (openSections.has(modId)) acc.classList.add('open');
    acc.dataset.mod = modId;
    return acc;
}
let openSections = new Set([MODULE.SUB_GAIN]);

// ─── Panels ──────────────────────────────────────────────────────────────────

function meterBox(id, text) { const m = el('div', 'sub-meter', text); m.id = id; return m; }

function buildGainBody(b) {
    b.appendChild(el('div', 'sub-note', 'Sub output = mono sum of the final main output → Dynamic Bass → EQ → Dynamic EQ → DRC → gain. ' +
        'The switch in the header turns the whole sub output on or off. Default EQ holds an 80 Hz 4th-order low-pass.'));
    slider(b, 'Sub Gain', -96, 24, 0.1, 'dB', () => sub.gain.db, (v) => { sub.gain.db = v; sendParam(MODULE.SUB_GAIN, 0, v); });
    toggleRow(b, 'Mute', () => sub.gain.mute, (v) => { sub.gain.mute = v; sendFn(buildSetParam(MODULE.SUB_GAIN, 1, v ? 1 : 0)); });
}

function buildDynBassBody(b) {
    const d = sub.dynBass, M = MODULE.SUB_DYNAMIC_BASS;
    b.appendChild(meterBox('sub-meter-dynbass', 'Bass level: —'));
    slider(b, 'Cutoff Freq', 30, 300, 5, 'Hz', () => d.cutoff, (v) => { d.cutoff = v; sendParam(M, 0, v); });
    slider(b, 'Gain Boost', 0, 20, 0.1, 'dB', () => d.gainBoost, (v) => { d.gainBoost = v; sendParam(M, 1, v); });
    toggleRow(b, 'Boost Enhanced', () => d.enhanced > 0, (v) => { d.enhanced = v ? 1 : 0; sendFn(buildSetParam(M, 2, d.enhanced)); });
    slider(b, 'Boost Full Thres', -60, 0, 0.1, 'dB', () => d.boostThr, (v) => { d.boostThr = v; sendParam(M, 3, v); });
    slider(b, 'Neutral Thres', -60, 0, 0.1, 'dB', () => d.neutralThr, (v) => { d.neutralThr = v; sendParam(M, 4, v); });
    slider(b, 'Clip Full Thres', -60, 0, 0.1, 'dB', () => d.clipThr, (v) => { d.clipThr = v; sendParam(M, 5, v); });
    slider(b, 'Clip Attack', 0, 2000, 1, 'ms', () => d.clipAttack, (v) => { d.clipAttack = v; sendParam(M, 6, v); });
    slider(b, 'Clip Release', 0, 2000, 1, 'ms', () => d.clipRelease, (v) => { d.clipRelease = v; sendParam(M, 7, v); });
    slider(b, 'Lookahead', 0, 10, 0.1, 'ms', () => d.lookahead, (v) => { d.lookahead = v; send('db_la', buildSetLookahead(M, 8, v)); });
}

function buildVBassBody(b) {
    const v = sub.vBass, M = MODULE.SUB_VIRTUAL_BASS;
    b.appendChild(el('div', 'sub-note', 'Synthesises harmonics of the bass below the crossover (missing-fundamental) and adds them to the sub signal. ' +
        'Harmonics sit above the crossover, so a low-pass in the Sub EQ below that frequency removes them. Put the Sub EQ low-pass above them, or switch it off, if you want them to reach the sub output.'));
    slider(b, 'Crossover', 40, 250, 1, 'Hz', () => v.xover, (x) => { v.xover = x; sendParam(M, 0, x); });
    slider(b, 'Intensity', 0, 100, 1, '%', () => v.intensity, (x) => { v.intensity = x; sendParam(M, 1, x); });
    slider(b, 'Harmonic Gain', -12, 12, 0.1, 'dB', () => v.gainDb, (x) => { v.gainDb = x; sendParam(M, 2, x); });
    slider(b, 'Even Mix', 0, 100, 1, '%', () => v.evenMix, (x) => { v.evenMix = x; sendParam(M, 3, x); });
    // 0 = keep the fundamental; the firmware accepts 0 or 20..200 Hz
    slider(b, 'Fundamental Cut', 0, 200, 1, 'Hz', () => v.fundCut, (x) => { x = (x > 0 && x < 20) ? 20 : x; v.fundCut = x; sendParam(M, 4, x); });
}

function eqTable(parent, eq, onBand) {
    slider(parent, 'Pregain', -24, 24, 0.1, 'dB', () => eq.pregain, (v) => { eq.pregain = v; onBand(0); });
    const table = el('div', 'sub-eq-table');
    const head = el('div', 'sub-eq-row sub-eq-head');
    ['On', 'Type', 'Freq (Hz)', 'Gain (dB)', 'Q'].forEach(h => head.appendChild(el('span', null, h)));
    table.appendChild(head);
    eq.bands.forEach((band, i) => {
        const row = el('div', 'sub-eq-row');
        const on = el('input'); on.type = 'checkbox'; on.checked = band.enabled;
        on.addEventListener('change', () => { band.enabled = on.checked; onBand(i); });
        row.appendChild(on);
        const ty = el('select', 'drc-select');
        EQ_TYPES.forEach((n, k) => { const o = el('option', null, n); o.value = k; if (band.type === k) o.selected = true; ty.appendChild(o); });
        ty.addEventListener('change', () => { band.type = parseInt(ty.value, 10); onBand(i); });
        row.appendChild(ty);
        numInput(row, 'drc-num', 10, 20000, 1, Math.round(band.freq), (v, inp) => { band.freq = Math.round(v); inp.value = band.freq; onBand(i); });
        numInput(row, 'drc-num', -24, 24, 0.1, band.gain.toFixed(1), (v, inp) => { band.gain = v; inp.value = v.toFixed(1); onBand(i); });
        numInput(row, 'drc-num', 0.1, 20, 0.01, band.q.toFixed(2), (v, inp) => { band.q = v; inp.value = v.toFixed(2); onBand(i); });
        table.appendChild(row);
    });
    parent.appendChild(table);
}

function buildEqBody(b) { eqTable(b, sub.eq, (i) => { for (const k of (i === 0 ? [...Array(NUM_EQ_BANDS).keys()] : [i])) sendEqBand(sub.eq, k); }); }

function buildDynEqBody(b) {
    const e = sub.dynEq;
    b.appendChild(meterBox('sub-meter-dyneq', 'Signal level: —'));
    slider(b, 'Low Thresh', -60, 0, 0.1, 'dB', () => e.low, (v) => { e.low = v; if (e.normal < v) e.normal = v; if (e.high < e.normal) e.high = e.normal; sendDynEqThresh(); });
    slider(b, 'Normal Thresh', -60, 0, 0.1, 'dB', () => e.normal, (v) => { e.normal = v; if (e.low > v) e.low = v; if (e.high < v) e.high = v; sendDynEqThresh(); });
    slider(b, 'High Thresh', -60, 0, 0.1, 'dB', () => e.high, (v) => { e.high = v; if (e.normal > v) e.normal = v; if (e.low > e.normal) e.low = e.normal; sendDynEqThresh(); });
    slider(b, 'Attack', 1, 2000, 1, 'ms', () => e.attackMs, (v) => { e.attackMs = v; sendDynEqThresh(); });
    slider(b, 'Release', 10, 2000, 1, 'ms', () => e.releaseMs, (v) => { e.releaseMs = v; sendDynEqThresh(); });
    slider(b, 'Lookahead', 0, 10, 0.1, 'ms', () => e.lookaheadMs, (v) => { e.lookaheadMs = v; sendDynEqThresh(); });
    b.appendChild(el('div', 'sub-subtitle', 'EQ Low (used at low level)'));
    eqTable(b, e.eqLow, (i) => { for (const k of (i === 0 ? [...Array(NUM_EQ_BANDS).keys()] : [i])) sendDynEqBand(false, k); });
    b.appendChild(el('div', 'sub-subtitle', 'EQ High (used at high level)'));
    eqTable(b, e.eqHigh, (i) => { for (const k of (i === 0 ? [...Array(NUM_EQ_BANDS).keys()] : [i])) sendDynEqBand(true, k); });
}

function buildDrcBody(b) {
    const d = sub.drc, M = MODULE.SUB_DRC;
    b.appendChild(meterBox('sub-meter-drc', 'Gain reduction: —'));
    const bandCount = () => (d.mode === 0 ? 1 : d.mode === 1 ? 2 : 3);
    const bandIdx = (tabPos) => (d.mode === 0 ? 0 : tabPos + 1);   // band[0] = fullband, 1..3 = low/mid/high
    const tabs = el('div', 'drc-tabs');
    const controls = el('div', 'sub-drc-band');

    const renderBand = () => {
        controls.innerHTML = '';
        if (d.mode === 0) d.activeBand = 0;
        else if (d.activeBand < 1 || d.activeBand > bandCount()) d.activeBand = 1;
        const band = d.bands[d.activeBand], base = 0x20 + d.activeBand * 8;
        slider(controls, 'Threshold', -90, 0, 0.1, 'dB', () => band.threshold, (v) => { band.threshold = v; sendParam(M, base, v); });
        slider(controls, 'Ratio', 1, 100, 1, ':1', () => band.ratio, (v) => { band.ratio = v; sendParam(M, base + 1, v * 100); });
        slider(controls, 'Attack', 1, 2000, 1, 'ms', () => band.attackMs, (v) => { band.attackMs = v; sendParam(M, base + 2, v); });
        slider(controls, 'Release', 10, 2000, 1, 'ms', () => band.releaseMs, (v) => { band.releaseMs = v; sendParam(M, base + 3, v); });
        slider(controls, 'Pregain', -24, 24, 0.1, 'dB', () => band.pregain, (v) => { band.pregain = v; sendParam(M, base + 4, v); });
        slider(controls, 'Lookahead', 0, 10, 0.1, 'ms', () => band.lookaheadMs, (v) => { band.lookaheadMs = v; send(`drc_la${base}`, buildSetLookahead(M, base + 5, v)); });
    };
    const renderTabs = () => {
        tabs.innerHTML = '';
        const names = d.mode === 0 ? ['Fullband'] : d.mode === 1 ? ['Low', 'High'] : ['Low', 'Mid', 'High'];
        names.forEach((n, pos) => {
            const t = el('button', 'drc-tab' + (bandIdx(pos) === d.activeBand ? ' active' : ''), '● ' + n);
            t.addEventListener('click', () => { d.activeBand = bandIdx(pos); renderTabs(); renderBand(); });
            tabs.appendChild(t);
        });
    };

    const cfRows = [];
    const vis = () => {
        const multi = d.mode !== 0;
        cfRows.forEach(r => { r.style.display = multi ? '' : 'none'; });
        cf2.style.display = d.mode === 2 ? '' : 'none';
        qRow.style.display = multi && d.cfType === 3 ? '' : 'none';
    };
    selectRow(b, 'Mode', [[0, 'Fullband'], [1, '2-Band'], [2, '3-Band']], () => d.mode,
        (v) => { d.mode = v; sendFn(buildSetParam(M, 0, v)); vis(); renderTabs(); renderBand(); });
    const cfSel = selectRow(b, 'Crossover Filter', [[0, 'Butterworth, order=1'], [1, 'Linkwitz-Riley, order=2'],
        [2, 'Linkwitz-Riley, order=4'], [3, 'Q-controller, order=2']], () => d.cfType,
        (v) => { d.cfType = v; sendFn(buildSetParam(M, 1, v)); vis(); });
    cfRows.push(cfSel.parentElement);
    const cf1 = el('div', 'drc-row'); cf1.appendChild(el('label', null, 'Crossover Freq1'));
    numInput(cf1, 'drc-num', 20, 20000, 10, Math.round(d.fc1), (v, i) => { d.fc1 = Math.round(v); i.value = d.fc1; sendFn(buildSetParam(M, 2, d.fc1)); });
    b.appendChild(cf1); cfRows.push(cf1);
    const cf2 = el('div', 'drc-row'); cf2.appendChild(el('label', null, 'Crossover Freq2'));
    numInput(cf2, 'drc-num', 20, 20000, 10, Math.round(d.fc2), (v, i) => { d.fc2 = Math.round(v); i.value = d.fc2; sendFn(buildSetParam(M, 3, d.fc2)); });
    b.appendChild(cf2);
    const qRow = el('div', 'drc-row'); qRow.appendChild(el('label', null, 'Q (LP / HP)'));
    numInput(qRow, 'drc-num drc-q', 0.1, 4, 0.001, d.qLp.toFixed(3), (v, i) => { d.qLp = v; i.value = v.toFixed(3); sendFn(buildSetParam(M, 4, v)); });
    numInput(qRow, 'drc-num drc-q', 0.1, 4, 0.001, d.qHp.toFixed(3), (v, i) => { d.qHp = v; i.value = v.toFixed(3); sendFn(buildSetParam(M, 5, v)); });
    b.appendChild(qRow);
    b.appendChild(tabs); b.appendChild(controls);
    vis(); renderTabs(); renderBand();
}

// ─── Render / views ──────────────────────────────────────────────────────────

export function renderSub() {
    if (!root) return;
    tabBar.style.display = sub.present ? '' : 'none';
    if (!sub.present) { if (activeView === 'sub') showView('main'); return; }

    root.querySelectorAll('.accordion.open').forEach(a => openSections.add(Number(a.dataset.mod)));
    root.querySelectorAll('.accordion:not(.open)').forEach(a => openSections.delete(Number(a.dataset.mod)));
    root.innerHTML = '';
    root.appendChild(section('Sub Output', '🔈', MODULE.SUB_GAIN, 'gain', buildGainBody));
    root.appendChild(section('Dynamic Bass', '🔊', MODULE.SUB_DYNAMIC_BASS, 'dynBass', buildDynBassBody));
    root.appendChild(section('Virtual Bass', '🎶', MODULE.SUB_VIRTUAL_BASS, 'vBass', buildVBassBody));
    root.appendChild(section('EQ', '📈', MODULE.SUB_EQ, 'eq', buildEqBody));
    root.appendChild(section('Dynamic EQ', '⚡', MODULE.SUB_DYNAMIC_EQ, 'dynEq', buildDynEqBody));
    root.appendChild(section('Dynamic Range Compression', '🛡️', MODULE.SUB_DRC, 'drc', buildDrcBody));
    root.classList.toggle('sub-off', !sub.enabled.gain);
    paintMeters();
}

function showView(view) {
    activeView = view;
    const list = document.getElementById('modules-list');
    if (list) list.style.display = view === 'main' ? '' : 'none';
    if (root) root.style.display = view === 'sub' ? '' : 'none';
    tabBar.querySelectorAll('.out-tab').forEach(b => b.classList.toggle('active', b.dataset.view === view));
    if (view === 'sub') renderSub();
}

// ─── Meters ──────────────────────────────────────────────────────────────────

function paintMeters() {
    const set = (id, t) => { const e = document.getElementById(id); if (e) e.textContent = t; };
    const m = sub.meter;
    set('sub-meter-dynbass', m.dynBassDb === null ? 'Bass level: —' : `Bass level: ${m.dynBassDb.toFixed(1)} dB   (blend ${m.dynBassAlpha.toFixed(2)})`);
    set('sub-meter-dyneq', m.dynEqDb === null ? 'Signal level: —' : `Signal level: ${m.dynEqDb.toFixed(1)} dB`);
    set('sub-meter-drc', 'Gain reduction: ' + m.drcGr.map((g, i) => `${['Full', 'Low', 'Mid', 'High'][i]} ${g.toFixed(1)} dB`).join('   '));
}

function pollMeters() {
    if (activeView !== 'sub' || !sub.present || !sub.enabled.gain) return;
    if (sub.enabled.dynBass) sendFn(buildGetModuleMeter(MODULE.SUB_DYNAMIC_BASS));
    if (sub.enabled.dynEq)   sendFn(buildGetModuleMeter(MODULE.SUB_DYNAMIC_EQ));
    if (sub.enabled.drc)     sendFn(buildGetModuleMeter(MODULE.SUB_DRC));
}

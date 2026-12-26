/**
 * @file sub-out.js
 * @brief "Sub Out" tab: Dynamic Bass, Virtual Bass, EQ, Dynamic EQ and DRC of the sub output chain (with EQ / DRC graphs).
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
import { EQGraph } from './eq-graph.js';
import { DRCGraph } from './drc-graph.js';
import { registerOutTab, addOutTabView, setOutTabPresent, getActiveOutTab } from './out-tabs.js';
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

const makeDrcBand = () => ({ threshold: -15, ratio: 4, attackMs: 5, releaseMs: 50, pregain: 0, lookaheadMs: 0 });

export const sub = {
    present: false,
    enabled: { gain: false, dynBass: false, vBass: false, eq: false, dynEq: false, drc: false, isf: false },
    gain: { db: 0, mute: false, invert: null },     // invert stays null on firmware that does not report it
    dynBass: { cutoff: 80, gainBoost: 6, enhanced: 0, boostThr: -24, neutralThr: -16, clipThr: -8,
               clipAttack: 5, clipRelease: 200, lookahead: 0 },
    vBass: { xover: 90, intensity: 60, gainDb: 0, evenMix: 50, fundCut: 0 },
    eq: store.subEq,      // shared with the EQGraph instances (see eq-graph.js 'SUB_*' keys)
    dynEq: { low: -40, normal: -20, high: -6, attackMs: 50, releaseMs: 200, lookaheadMs: 0,
             eqLow: store.subDynEq.eqLow, eqHigh: store.subDynEq.eqHigh },
    drc: { mode: 0, cfType: 1, fc1: 300, fc2: 2000, qLp: 0.707, qHp: 0.707, activeBand: 0,
           bands: [makeDrcBand(), makeDrcBand(), makeDrcBand(), makeDrcBand()] },
    meter: { dynBassDb: null, dynBassAlpha: 0, dynEqDb: null, dynEqAlphaLow: 0, dynEqAlphaHigh: 0, drcGr: [0, 0, 0, 0] }
};

let sendFn = async () => {};
let root = null;           // #sub-list
let gainRoot = null;       // #sub-gain-list: the Sub Post Gain / master switch, shown on the Main tab
let meterTimer = null;
const debounce = {};

// ─── Public API ──────────────────────────────────────────────────────────────

export function initSubOut(api) {
    sendFn = api.sendFrame;
    const main = document.getElementById('main-content');
    const list = document.getElementById('modules-list');
    if (!main || !list) return;

    root = document.createElement('div');
    root.id = 'sub-list';
    root.style.display = 'none';
    main.appendChild(root);
    registerOutTab('sub', 'Sub Out', root, () => { renderSub(); });

    // "Post Gain — Sub" (the Sub Output master switch + gain) sits on the Main tab next to the L/R Post Gain
    gainRoot = document.createElement('div');
    gainRoot.id = 'sub-gain-list';
    main.appendChild(gainRoot);
    addOutTabView('main', gainRoot);

    store.on('state:loaded', () => { renderSub(); });
    // Edits made on a sub EQ graph (drag / wheel / double-click): send the band and keep the band list in sync
    store.on('sub:eq-edit', (key, i) => { onGraphEdit(key, i); });
    meterTimer = setInterval(pollMeters, 250);
}

/** Called on (re)connect: forget the sub chain until the firmware reports it again. */
export function resetSub() {
    sub.present = false;
    subOrder = null;
    clearSubState();
    renderSub();
}

// Preset load: the firmware answers with a full state dump. Forget the old bands (a dump may only
// describe some of them) but keep the tab where it is.
export function prepareSubSync() { clearSubState(); }

/** True once the firmware has reported a sub chain (so ISF 2 and the Sub Post Gain live there). */
export function isSubPresent() { return sub.present; }

// Order of the sub modules as the chain editor / firmware reports it (module IDs, movable slots only)
let subOrder = null;
export function setSubOrder(ids) { subOrder = Array.from(ids); applySubOrder(); }
function applySubOrder() {
    if (!root || !subOrder) return;
    const pos = new Map(subOrder.map((id, i) => [id, i]));
    const accs = [...root.querySelectorAll(':scope > .accordion')];
    const p = (a) => { const v = pos.get(parseInt(a.dataset.mod, 10)); return v === undefined ? 999 : v; };
    accs.map((a, i) => ({ a, i })).sort((x, y) => (p(x.a) - p(y.a)) || (x.i - y.i)).forEach(x => root.appendChild(x.a));   // appendChild keeps open panels and graphs
}

// Like the main app on a preset change (every module switched off, then the state dump fills it in):
// forget EVERY sub value so nothing from the previous preset can survive if the dump omits it.
function clearSubState() {
    Object.assign(sub.enabled, { gain: false, dynBass: false, vBass: false, eq: false, dynEq: false, drc: false, isf: false });
    if (sub.present) store.setModuleEnabled(MODULE.ISF_2, false);   // ISF 2 runs in the sub chain on this firmware
    Object.assign(sub.gain, { db: 0, mute: false, invert: null });
    Object.assign(sub.dynBass, { cutoff: 60, gainBoost: 6, enhanced: 0, boostThr: -24, neutralThr: -16, clipThr: -8,
                                 clipAttack: 5, clipRelease: 200, lookahead: 0 });
    Object.assign(sub.vBass, { xover: 90, intensity: 60, gainDb: 0, evenMix: 50, fundCut: 0 });
    Object.assign(sub.dynEq, { low: -40, normal: -20, high: -6, attackMs: 10, releaseMs: 100, lookaheadMs: 0 });
    Object.assign(sub.drc, { mode: 0, cfType: 0, fc1: 120, fc2: 6000, qLp: 0.707, qHp: 0.707, activeBand: 0 });
    sub.drc.bands.forEach(b => Object.assign(b, { threshold: -15, ratio: 4, attackMs: 5, releaseMs: 160, pregain: 0, lookaheadMs: 0 }));
    [store.subEq, store.subDynEq.eqLow, store.subDynEq.eqHigh].forEach(eq => {
        eq.pregain = 0;
        eq.bands.forEach(b => Object.assign(b, { enabled: false, type: 0, freq: 1000, gain: 0, q: 0.707 }));
    });
    sub.meter.dynBassDb = null; sub.meter.dynEqDb = null; sub.meter.drcGr = [0, 0, 0, 0];
}

// The state dump can arrive after the ACK that triggers 'state:loaded', so (re)draw the tab shortly
// after the last state frame. Dumps are the only time the firmware sends sub state to the app.
let renderTimer = null;
function scheduleRender() {
    if (!root) return;
    clearTimeout(renderTimer);
    renderTimer = setTimeout(() => { renderTimer = null; renderSub(); }, 120);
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
                sub.enabled = { gain: !!(m & 1), dynBass: !!(m & 2), eq: !!(m & 4), dynEq: !!(m & 8), drc: !!(m & 16), vBass: !!(m & 32), isf: !!(m & 64) };
                store.setModuleEnabled(MODULE.ISF_2, sub.enabled.isf);   // ISF 2 is module 0x0C: the main app's accordion reads store.modules
                syncSwitches();
            }
            break;
        case CMD.REPORT_DYNBASS:
            if (d.length >= 8) { sub.meter.dynBassDb = leToFloat(d, 0); sub.meter.dynBassAlpha = leToFloat(d, 4); paintMeters(); }
            break;
        case CMD.REPORT_DYNEQ:
            if (d.length >= 12) { sub.meter.dynEqDb = leToFloat(d, 0); sub.meter.dynEqAlphaLow = leToFloat(d, 4); sub.meter.dynEqAlphaHigh = leToFloat(d, 8); paintMeters(); }
            break;
        case CMD.REPORT_DRC:
            if (d.length >= 16) { for (let i = 0; i < 4; i++) sub.meter.drcGr[i] = leToFloat(d, i * 4); paintMeters();
                if (subDrcGraph) subDrcGraph.updateLiveMeter(sub.meter.drcGr[sub.drc.activeBand]); }
            break;
        default:
            break;   // ACKs etc. are handled by the main app
    }
    if (frame.cmd !== CMD.REPORT_DYNBASS && frame.cmd !== CMD.REPORT_DYNEQ && frame.cmd !== CMD.REPORT_DRC) scheduleRender();
    return true;
}

// ─── Incoming params ─────────────────────────────────────────────────────────

function applyParam(id, p, v) {
    switch (id) {
        case MODULE.SUB_GAIN:
            if (p === 0) sub.gain.db = v; else if (p === 1) sub.gain.mute = v !== 0; else if (p === 2) sub.gain.invert = v !== 0;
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

// ─── Small DOM helpers (same markup / classes as the main app's addSlider, addSwitch ...) ──────────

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
    const dec = step < 1 ? 2 : 0;
    const paint = () => { s.value = get(); t.value = parseFloat(s.value).toFixed(dec); };
    paint();
    s.addEventListener('input', () => { t.value = parseFloat(s.value).toFixed(dec); set(parseFloat(s.value)); });
    t.addEventListener('change', () => {
        let v = parseFloat(t.value);
        if (isNaN(v)) { paint(); return; }
        v = Math.max(min, Math.min(max, v));
        v = Math.round(v / step) * step;
        s.value = v; t.value = v.toFixed(dec); set(parseFloat(s.value));
    });
    t.addEventListener('keydown', (e) => { if (e.key === 'Enter') t.blur(); });
    row.appendChild(s); row.appendChild(t);
    const u = el('span', null, unit ? ` ${unit}` : '');
    u.style.cssText = 'font-size:10px;color:var(--text-dim);min-width:20px';
    row.appendChild(u);
    parent.appendChild(row);
    return { slider: s, valInput: t, paint };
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

// Accordion with an enable switch bound to a sub module. `sec` is a unique id (Dynamic EQ has three
// accordions that share one module: their switches are kept in sync).
function section(title, icon, modId, enabledKey, sec, buildBody) {
    const acc = el('div', 'accordion');
    acc.dataset.mod = modId; acc.dataset.sec = sec;
    const head = el('div', 'accordion-header');
    const tog = el('input', 'acc-toggle'); tog.type = 'checkbox'; tog.checked = sub.enabled[enabledKey];
    tog.addEventListener('change', (e) => {
        e.stopPropagation();
        sub.enabled[enabledKey] = tog.checked;
        sendFn(tog.checked ? buildEnableModule(modId) : buildDisableModule(modId));
        syncSwitches();
    });
    head.appendChild(tog);
    head.appendChild(el('span', 'acc-title', `${icon}  ${title}`));
    head.appendChild(el('span', 'acc-chevron', '▼'));
    head.addEventListener('click', (e) => {
        if (e.target === tog) return;
        if (modId !== MODULE.SUB_GAIN && !sub.enabled.gain) return;   // Sub Output is off: other modules stay locked
        acc.classList.toggle('open');
    });
    const body = el('div', 'accordion-body');
    buildBody(body);
    acc.appendChild(head); acc.appendChild(body);
    if (openSections.has(sec)) acc.classList.add('open');
    return acc;
}
let openSections = new Set(['gain']);

// ─── Graph bookkeeping ───────────────────────────────────────────────────────
// EQGraph / DRCGraph are the same classes the main tabs use. They are created per render and
// destroyed before the next one (renderSub), so no canvas or ResizeObserver leaks.

const subEqGraphs = new Map();     // key ('SUB_EQ' | 'SUB_DYNEQ_LOW' | 'SUB_DYNEQ_HIGH') -> EQGraph
const eqPanels = {};               // key -> { sig, render(), syncRow(i) }
let subDrcGraph = null;

function destroyGraphs() {
    subEqGraphs.forEach(g => g.destroy());
    subEqGraphs.clear();
    for (const k of Object.keys(eqPanels)) delete eqPanels[k];
    if (subDrcGraph) { subDrcGraph.destroy(); subDrcGraph = null; }
}

const EQ_KEYS = {
    SUB_EQ:         { eq: () => store.subEq,             send: (i) => sendEqBand(store.subEq, i) },
    SUB_DYNEQ_LOW:  { eq: () => store.subDynEq.eqLow,    send: (i) => sendDynEqBand(false, i) },
    SUB_DYNEQ_HIGH: { eq: () => store.subDynEq.eqHigh,   send: (i) => sendDynEqBand(true, i) }
};

// A graph drag / wheel / double-click changed a band: send it, then refresh the band list
function onGraphEdit(key, i) {
    const k = EQ_KEYS[key];
    if (!k) return;
    k.send(i);
    const p = eqPanels[key];
    if (!p) return;
    const sig = EQ_KEYS[key].eq().bands.map(b => (b.enabled ? 1 : 0)).join('');
    if (sig !== p.sig) p.render(); else p.syncRow(i);
}

// ─── Panels ──────────────────────────────────────────────────────────────────

// Level meter: bar + zone pills (same markup as the main app's buildDynMeter)
function lmDyn(opts) {
    const wrap = el('div', 'lm-wrap');
    const head = el('div', 'lm-head');
    head.appendChild(el('span', 'lm-label', opts.label));
    const val = el('span', 'lm-value', '-- dB'); val.id = `lm-${opts.id}-db`;
    head.appendChild(val); wrap.appendChild(head);
    const track = el('div', 'lm-track');
    const fill = el('div', 'lm-fill'); fill.id = `lm-${opts.id}-fill`;
    track.appendChild(fill); wrap.appendChild(track);
    const pills = el('div', 'lm-zones');
    opts.zones.forEach(z => {
        const p = el('span', 'lm-zone-pill', z.label); p.id = z.id; p.dataset.color = z.color; pills.appendChild(p);
    });
    wrap.appendChild(pills);
    return wrap;
}

// 4-bar gain-reduction meter (Full / Low / Mid / High) like the main DRC
function lmGr(id) {
    const wrap = el('div', 'lm-wrap');
    const rows = el('div', 'lm-gr-rows');
    ['Full', 'Low', 'Mid', 'High'].forEach((name, i) => {
        const row = el('div', 'lm-gr-row');
        row.appendChild(el('span', 'lm-gr-row-label', name));
        const track = el('div', 'lm-track lm-track-sm');
        const fill = el('div', 'lm-fill lm-fill-red'); fill.id = `lm-${id}-fill-${i}`;
        track.appendChild(fill); row.appendChild(track);
        const v = el('span', 'lm-gr-row-val', '0.0'); v.id = `lm-${id}-val-${i}`;
        row.appendChild(v); rows.appendChild(row);
    });
    wrap.appendChild(rows);
    return wrap;
}

function buildGainBody(b) {
    slider(b, 'Gain', -96, 24, 0.1, 'dB', () => sub.gain.db, (v) => { sub.gain.db = v; sendParam(MODULE.SUB_GAIN, 0, v); });
    toggleRow(b, 'Mute', () => sub.gain.mute, (v) => { sub.gain.mute = v; sendFn(buildSetParam(MODULE.SUB_GAIN, 1, v ? 1 : 0)); });
}

function buildDynBassBody(b) {
    const d = sub.dynBass, M = MODULE.SUB_DYNAMIC_BASS;
    b.appendChild(lmDyn({ id: 'subdynbass', label: 'Bass Level', zones: [
        { id: 'subdynbass-zone-boost', label: 'Boost',   color: 'var(--accent)' },
        { id: 'subdynbass-zone-flat',  label: 'Neutral', color: 'var(--accent-green)' },
        { id: 'subdynbass-zone-clip',  label: 'Protect', color: 'var(--accent-red)' } ] }));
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
    slider(b, 'Crossover', 40, 250, 1, 'Hz', () => v.xover, (x) => { v.xover = x; sendParam(M, 0, x); });
    slider(b, 'Intensity', 0, 100, 1, '%', () => v.intensity, (x) => { v.intensity = x; sendParam(M, 1, x); });
    slider(b, 'Harmonic Gain', -12, 12, 0.1, 'dB', () => v.gainDb, (x) => { v.gainDb = x; sendParam(M, 2, x); });
    slider(b, 'Even Mix', 0, 100, 1, '%', () => v.evenMix, (x) => { v.evenMix = x; sendParam(M, 3, x); });
    // 0 = keep the fundamental; the firmware accepts 0 or 20..200 Hz
    slider(b, 'Fundamental Cut', 0, 200, 1, 'Hz', () => v.fundCut, (x) => { x = (x > 0 && x < 20) ? 20 : x; v.fundCut = x; sendParam(M, 4, x); });
}

// One compact band row, same markup as the main app's buildBandRow
const BAND_TYPES = ['PK', 'LS', 'HS', 'LP', 'HP', 'BP', 'Notch', 'LP1', 'HP1'];

function numCell(value, min, max, step, unit, field, onChange) {
    const wrap = el('div', 'num-input-wrap');
    const input = el('input', 'num-input');
    input.type = 'number'; input.value = value; input.min = min; input.max = max; input.step = step;
    input.dataset.field = field;
    input.addEventListener('input', () => {
        let v = parseFloat(input.value);
        if (isNaN(v)) return;
        onChange(Math.max(min, Math.min(max, v)));
    });
    wrap.appendChild(input); wrap.appendChild(el('span', 'num-unit', unit));
    return wrap;
}

// EQ panel as in the main app: graph, pregain, one row per ENABLED band, + Add Band / Reset
function eqPanel(body, key) {
    const eq = EQ_KEYS[key].eq();
    const send = EQ_KEYS[key].send;
    const gc = el('div', 'eq-graph-container');
    const canvas = document.createElement('canvas');
    gc.appendChild(canvas); body.appendChild(gc);
    subEqGraphs.set(key, new EQGraph(canvas, key));
    const refresh = (i) => { const g = subEqGraphs.get(key); if (g) g.refresh(i); };

    const controls = el('div', 'eq-controls');
    body.appendChild(controls);
    slider(controls, 'Pregain', -24, 24, 0.5, 'dB', () => eq.pregain, (v) => {
        eq.pregain = v;
        const i = eq.bands.findIndex(b => b.enabled);
        send(i < 0 ? 0 : i);
    });

    const list = el('div', 'sub-eq-list');
    body.appendChild(list);
    const panel = {
        sig: '',
        syncRow(i) {
            const b = eq.bands[i];
            const row = list.querySelector(`.eq-band-row[data-band="${i}"]`);
            if (!row || !b) return;
            const set = (sel, v) => { const f = row.querySelector(sel); if (f && f !== document.activeElement) f.value = v; };
            set('select', b.type);
            set('[data-field="freq"]', Math.round(b.freq));
            set('[data-field="gain"]', Math.round(b.gain * 10) / 10);
            set('[data-field="q"]', Math.round(b.q * 100) / 100);
        },
        render() {
            list.innerHTML = '';
            const enabled = eq.bands.filter(b => b.enabled).length;
            panel.sig = eq.bands.map(b => (b.enabled ? 1 : 0)).join('');
            if (enabled === 0) list.appendChild(el('p', 'hint', 'Double-click the EQ graph to add bands, or press + Add Band'));
            eq.bands.forEach((band, i) => {
                if (!band.enabled) return;
                const row = el('div', 'eq-band-row');
                row.dataset.bandIndex = i; row.dataset.band = i; row.dataset.key = key;
                row.appendChild(el('span', 'band-num', i + 1));
                const ty = el('select', 'band-type');
                BAND_TYPES.forEach((n, k) => {
                    if (k >= 7 && band.type !== k) return;
                    const o = el('option', null, n); o.value = k; if (band.type === k) o.selected = true; ty.appendChild(o);
                });
                ty.addEventListener('change', () => { band.type = parseInt(ty.value, 10); refresh(i); send(i); });
                row.appendChild(ty);
                row.appendChild(numCell(Math.round(band.freq), 20, 20000, 1, 'Hz', 'freq', (v) => { band.freq = v; refresh(i); send(i); }));
                row.appendChild(numCell(band.gain, -24, 24, 0.5, 'dB', 'gain', (v) => { band.gain = v; refresh(i); send(i); }));
                row.appendChild(numCell(band.q, 0.1, 20, 0.1, 'Q', 'q', (v) => { band.q = v; refresh(i); send(i); }));
                const del = el('button', 'btn-del', '×');
                del.addEventListener('click', () => {
                    Object.assign(band, { enabled: false, type: 0, freq: 1000, gain: 0, q: 0.707 });
                    refresh(i); send(i); panel.render();
                });
                row.appendChild(del);
                list.appendChild(row);
            });
            const actions = el('div', 'eq-actions');
            if (enabled >= NUM_EQ_BANDS) {
                actions.appendChild(el('span', 'band-limit-msg', '⚠ Max 10 bands'));
            } else {
                const add = el('button', 'btn btn-outline btn-sm', '+ Add Band');
                add.addEventListener('click', () => {
                    const slot = eq.bands.findIndex(b => !b.enabled);
                    if (slot === -1) return;
                    Object.assign(eq.bands[slot], { enabled: true, freq: 1000, gain: 0, q: 0.707, type: 0 });
                    refresh(slot); send(slot); panel.render();
                });
                actions.appendChild(add);
            }
            const reset = el('button', 'btn btn-sm', 'Reset');
            reset.style.color = 'var(--accent-red)';
            reset.addEventListener('click', () => {
                eq.bands.forEach(b => Object.assign(b, { enabled: false, type: 0, freq: 1000, gain: 0, q: 0.707 }));
                refresh(-1);
                eq.bands.forEach((_, i) => send(i));
                panel.render();
            });
            actions.appendChild(reset);
            list.appendChild(actions);
        }
    };
    eqPanels[key] = panel;
    panel.render();
}

function buildEqBody(b) { eqPanel(b, 'SUB_EQ'); }
function buildDynEqLowBody(b) { eqPanel(b, 'SUB_DYNEQ_LOW'); }
function buildDynEqHighBody(b) { eqPanel(b, 'SUB_DYNEQ_HIGH'); }

function buildDynEqThreshBody(b) {
    const e = sub.dynEq;
    b.appendChild(lmDyn({ id: 'subdyneq', label: 'Signal Level', zones: [
        { id: 'subdyneq-zone-low',  label: 'EQ Low',  color: 'var(--accent)' },
        { id: 'subdyneq-zone-flat', label: 'Neutral', color: 'var(--accent-green)' },
        { id: 'subdyneq-zone-high', label: 'EQ High', color: 'var(--accent-orange)' } ] }));
    // low <= normal <= high: moving one threshold pushes the others, and the sliders follow
    let sLow, sNorm, sHigh;
    const sync = () => { sLow.paint(); sNorm.paint(); sHigh.paint(); };
    sLow  = slider(b, 'Low Thresh', -60, 0, 0.1, 'dB', () => e.low, (v) => { e.low = v; if (e.normal < v) e.normal = v; if (e.high < e.normal) e.high = e.normal; sync(); sendDynEqThresh(); });
    sNorm = slider(b, 'Normal Thresh', -60, 0, 0.1, 'dB', () => e.normal, (v) => { e.normal = v; if (e.low > v) e.low = v; if (e.high < v) e.high = v; sync(); sendDynEqThresh(); });
    sHigh = slider(b, 'High Thresh', -60, 0, 0.1, 'dB', () => e.high, (v) => { e.high = v; if (e.normal > v) e.normal = v; if (e.low > e.normal) e.low = e.normal; sync(); sendDynEqThresh(); });
    slider(b, 'Attack', 1, 2000, 1, 'ms', () => e.attackMs, (v) => { e.attackMs = v; sendDynEqThresh(); });
    slider(b, 'Release', 10, 2000, 1, 'ms', () => e.releaseMs, (v) => { e.releaseMs = v; sendDynEqThresh(); });
    slider(b, 'Lookahead', 0, 10, 0.1, 'ms', () => e.lookaheadMs, (v) => { e.lookaheadMs = v; sendDynEqThresh(); });
}

function buildDrcBody(body) {
    const d = sub.drc, M = MODULE.SUB_DRC;
    body.appendChild(lmGr('subdrc'));
    const layout = el('div', 'drc-layout');
    const graphWrap = el('div', 'drc-graph-wrap');
    const canvas = document.createElement('canvas');
    graphWrap.appendChild(canvas);
    const b = el('div', 'drc-controls');
    layout.appendChild(graphWrap); layout.appendChild(b);
    body.appendChild(layout);
    if (subDrcGraph) subDrcGraph.destroy();
    subDrcGraph = new DRCGraph(canvas);
    const drawCurve = () => { const bd = d.bands[d.activeBand]; if (bd && subDrcGraph) subDrcGraph.draw(bd.threshold, bd.ratio); };
    drawCurve();

    const bandCount = () => (d.mode === 0 ? 1 : d.mode === 1 ? 2 : 3);
    const bandIdx = (tabPos) => (d.mode === 0 ? 0 : tabPos + 1);   // band[0] = fullband, 1..3 = low/mid/high
    const tabs = el('div', 'drc-tabs');
    const controls = el('div', 'drc-band-controls sub-drc-band');

    const renderBand = () => {
        controls.innerHTML = '';
        if (d.mode === 0) d.activeBand = 0;
        else if (d.activeBand < 1 || d.activeBand > bandCount()) d.activeBand = 1;
        const band = d.bands[d.activeBand], base = 0x20 + d.activeBand * 8;
        slider(controls, 'Pregain', -72, 18, 0.1, 'dB', () => band.pregain, (v) => { band.pregain = v; sendParam(M, base + 4, v); });
        slider(controls, 'Threshold', -90, 0, 0.1, 'dB', () => band.threshold, (v) => { band.threshold = v; sendParam(M, base, v); drawCurve(); });
        slider(controls, 'Ratio', 1, 100, 1, ':1', () => band.ratio, (v) => { band.ratio = v; sendParam(M, base + 1, v * 100); drawCurve(); });
        slider(controls, 'Attack', 1, 2000, 1, 'ms', () => band.attackMs, (v) => { band.attackMs = v; sendParam(M, base + 2, v); });
        slider(controls, 'Release', 10, 2000, 1, 'ms', () => band.releaseMs, (v) => { band.releaseMs = v; sendParam(M, base + 3, v); });
        slider(controls, 'Lookahead', 0, 10, 0.1, 'ms', () => band.lookaheadMs, (v) => { band.lookaheadMs = v; send(`drc_la${base}`, buildSetLookahead(M, base + 5, v)); });
        drawCurve();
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

    const vis = () => {
        const multi = d.mode !== 0;
        cfRow.style.display = multi ? '' : 'none';
        cf1.style.display = multi ? '' : 'none';
        cf2.style.display = d.mode === 2 ? '' : 'none';
        const q = multi && d.cfType === 3;
        qLpLbl.style.display = qLp.style.display = q ? '' : 'none';
        qHpLbl.style.display = qHp.style.display = (d.mode === 2 && d.cfType === 3) ? '' : 'none';
    };
    selectRow(b, 'Mode', [[0, 'Fullband'], [1, '2-Band'], [2, '3-Band']], () => d.mode,
        (v) => { d.mode = v; sendFn(buildSetParam(M, 0, v)); vis(); renderTabs(); renderBand(); paintMeters(); });
    const cfSel = selectRow(b, 'Crossover Filter', [[0, 'Butterworth, order=1'], [1, 'Linkwitz-Riley, order=2'],
        [2, 'Linkwitz-Riley, order=4'], [3, 'Q-controller, order=2']], () => d.cfType,
        (v) => { d.cfType = v; sendFn(buildSetParam(M, 1, v)); vis(); });
    const cfRow = cfSel.parentElement;
    const cf1 = el('div', 'drc-row drc-cf-row'); cf1.appendChild(el('label', null, 'Crossover Freq1'));
    numInput(cf1, 'drc-num', 20, 20000, 10, Math.round(d.fc1), (v, i) => { d.fc1 = Math.round(v); i.value = d.fc1; sendFn(buildSetParam(M, 2, d.fc1)); });
    const qLpLbl = el('span', 'drc-qlabel', 'Q(LP)'); cf1.appendChild(qLpLbl);
    const qLp = numInput(cf1, 'drc-num drc-q', 0.1, 4, 0.001, d.qLp.toFixed(3), (v, i) => { d.qLp = v; i.value = v.toFixed(3); sendFn(buildSetParam(M, 4, v)); });
    b.appendChild(cf1);
    const cf2 = el('div', 'drc-row drc-cf-row'); cf2.appendChild(el('label', null, 'Crossover Freq2'));
    numInput(cf2, 'drc-num', 20, 20000, 10, Math.round(d.fc2), (v, i) => { d.fc2 = Math.round(v); i.value = d.fc2; sendFn(buildSetParam(M, 3, d.fc2)); });
    const qHpLbl = el('span', 'drc-qlabel', 'Q(HP)'); cf2.appendChild(qHpLbl);
    const qHp = numInput(cf2, 'drc-num drc-q', 0.1, 4, 0.001, d.qHp.toFixed(3), (v, i) => { d.qHp = v; i.value = v.toFixed(3); sendFn(buildSetParam(M, 5, v)); });
    b.appendChild(cf2);
    b.appendChild(tabs); b.appendChild(controls);
    vis(); renderTabs(); renderBand();
}

// ─── Render / views ──────────────────────────────────────────────────────────

export function renderSub() {
    if (!root) return;
    setOutTabPresent('sub', sub.present);
    setPostGainTitle();
    if (!sub.present) { if (gainRoot) gainRoot.innerHTML = ''; return; }

    // ISF 2 is built by the main app (same panel and graph as ISF 1) and adopted here
    const isfAcc = document.querySelector('.accordion[data-module-id="' + MODULE.ISF_2 + '"]');
    const all = [root, gainRoot].filter(Boolean);
    all.forEach(r => r.querySelectorAll('.accordion.open').forEach(a => { if (a.dataset.sec) openSections.add(a.dataset.sec); }));
    all.forEach(r => r.querySelectorAll('.accordion:not(.open)').forEach(a => { if (a.dataset.sec) openSections.delete(a.dataset.sec); }));
    destroyGraphs();
    root.innerHTML = '';
    gainRoot.innerHTML = '';
    gainRoot.appendChild(section('Post Gain — Sub', '🎚️', MODULE.SUB_GAIN, 'gain', 'gain', buildGainBody));
    if (sub.gain.invert !== null) {
        // polarity of the whole sub output: top of the Sub Out tab, outside the reorderable effects
        const card = el('div', 'sub-phase');
        toggleRow(card, 'Phase invert (180°)', () => sub.gain.invert, (v) => {
            sub.gain.invert = v; sendFn(buildSetParam(MODULE.SUB_GAIN, 2, v ? 1 : 0));
        });
        root.appendChild(card);
    }
    root.appendChild(section('Dynamic Bass', '🔊', MODULE.SUB_DYNAMIC_BASS, 'dynBass', 'dynbass', buildDynBassBody));
    root.appendChild(section('Virtual Bass', '🎶', MODULE.SUB_VIRTUAL_BASS, 'vBass', 'vbass', buildVBassBody));
    root.appendChild(section('Parametric EQ', '📈', MODULE.SUB_EQ, 'eq', 'eq', buildEqBody));
    root.appendChild(section('Dynamic EQ — Thresholds', '⚡', MODULE.SUB_DYNAMIC_EQ, 'dynEq', 'deqt', buildDynEqThreshBody));
    root.appendChild(section('Dynamic EQ — Low', '🔉', MODULE.SUB_DYNAMIC_EQ, 'dynEq', 'deql', buildDynEqLowBody));
    root.appendChild(section('Dynamic EQ — High', '🔊', MODULE.SUB_DYNAMIC_EQ, 'dynEq', 'deqh', buildDynEqHighBody));
    if (isfAcc) {
        isfAcc.dataset.mod = String(MODULE.ISF_2);
        isfAcc.dataset.group = 'sub';
        const t = isfAcc.querySelector('.acc-title');
        if (t) t.textContent = '🎛️  ISF EQ';
        root.appendChild(isfAcc);
    }
    root.appendChild(section('Dynamic Range Compression', '🛡️', MODULE.SUB_DRC, 'drc', 'drc', buildDrcBody));
    applySubOrder();
    syncSwitches();
    paintMeters();
}

// Bring every switch and the master lock in line with sub.enabled (no re-render).
// While Sub Output is off the other modules cannot be opened or switched.
const SW_KEY = { [MODULE.SUB_GAIN]: 'gain', [MODULE.SUB_DYNAMIC_BASS]: 'dynBass', [MODULE.SUB_EQ]: 'eq',
                 [MODULE.SUB_DYNAMIC_EQ]: 'dynEq', [MODULE.SUB_DRC]: 'drc', [MODULE.SUB_VIRTUAL_BASS]: 'vBass' };
function syncSwitches() {
    if (!root) return;
    const masterOn = !!sub.enabled.gain;
    root.classList.toggle('sub-off', !masterOn);
    [root, gainRoot].filter(Boolean).forEach(r => r.querySelectorAll('.accordion').forEach(acc => {
        const mod = parseInt(acc.dataset.mod, 10);
        const t = acc.querySelector('.acc-toggle');
        if (t) {
            // ISF 2 is a main-app accordion: its switch state lives in store.modules (kept in step with the sub mask)
            t.checked = mod === MODULE.ISF_2 ? !!(store.modules[MODULE.ISF_2] && store.modules[MODULE.ISF_2].enabled)
                                             : !!sub.enabled[SW_KEY[mod]];
            t.disabled = mod !== MODULE.SUB_GAIN && !masterOn;
        }
        if (mod !== MODULE.SUB_GAIN && !masterOn) acc.classList.remove('open');
    }));
}

// With a sub output the Main tab has two Post Gains: the stereo one (Left/Right) and the Sub one
function setPostGainTitle() {
    const t = document.querySelector('#modules-list .accordion[data-module-id="' + MODULE.POST_GAIN + '"] .acc-title');
    if (t) t.textContent = sub.present ? '🎚️  Post Gain — Left/Right' : '🎚️  Post Gain';
}

// ─── Meters (same behaviour as the main app's renderDynBassMeter / renderDynEqMeter / renderDrcMeter) ──

function levelBar(id, db) {
    const fill = document.getElementById(`lm-${id}-fill`);
    const val = document.getElementById(`lm-${id}-db`);
    if (!fill || !val) return false;
    fill.style.width = `${Math.max(0, Math.min(100, (db + 60) / 60 * 100))}%`;
    fill.style.background = db > -6 ? 'var(--accent-red)' : db > -18 ? 'var(--accent-orange)' : 'var(--accent-green)';
    val.textContent = `${db.toFixed(1)} dB`;
    return true;
}

function pill(id, active, strength) {
    const p = document.getElementById(id);
    if (!p) return;
    p.style.background = active ? p.dataset.color : '';
    p.style.color = active ? '#fff' : '';
    p.style.opacity = active ? String(0.4 + (strength === undefined ? 1 : strength) * 0.6) : '0.35';
}

function paintMeters() {
    const m = sub.meter;
    if (m.dynBassDb !== null && levelBar('subdynbass', m.dynBassDb)) {
        const a = m.dynBassAlpha;
        pill('subdynbass-zone-boost', a > 0.05); pill('subdynbass-zone-flat', Math.abs(a) <= 0.05); pill('subdynbass-zone-clip', a < -0.05);
    }
    if (m.dynEqDb !== null && levelBar('subdyneq', m.dynEqDb)) {
        const lo = m.dynEqAlphaLow, hi = m.dynEqAlphaHigh, flat = Math.max(0, 1 - lo - hi);
        pill('subdyneq-zone-low', lo > 0.02, lo); pill('subdyneq-zone-flat', flat > 0.5, flat); pill('subdyneq-zone-high', hi > 0.02, hi);
    }
    // DRC: gains[] = [full, low, mid, high] as reported; map them to the 4 bars by mode
    const maps = { 0: [[0, 0]], 1: [[1, 1], [2, 3]], 2: [[1, 1], [2, 2], [3, 3]] };
    const active = new Map((maps[sub.drc.mode] || []).map(([src, dom]) => [dom, src]));
    for (let dom = 0; dom <= 3; dom++) {
        const fill = document.getElementById(`lm-subdrc-fill-${dom}`);
        const val = document.getElementById(`lm-subdrc-val-${dom}`);
        if (!fill) continue;
        if (active.has(dom)) {
            const g = m.drcGr[active.get(dom)];
            fill.style.width = `${Math.max(0, Math.min(100, (-g) / 24 * 100))}%`;
            if (val) val.textContent = g.toFixed(1);
        } else {
            fill.style.width = '0%';
            if (val) val.textContent = '0.0';
        }
    }
}

function pollMeters() {
    if (getActiveOutTab() !== 'sub' || !sub.present || !sub.enabled.gain) return;
    if (sub.enabled.dynBass) sendFn(buildGetModuleMeter(MODULE.SUB_DYNAMIC_BASS));
    if (sub.enabled.dynEq)   sendFn(buildGetModuleMeter(MODULE.SUB_DYNAMIC_EQ));
    if (sub.enabled.drc)     sendFn(buildGetModuleMeter(MODULE.SUB_DRC));
}

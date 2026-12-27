/**
 * @file block-panels.js
 * @brief Settings panel of one block, by its type: the same for built-in and added blocks.
 *
 * blockPanels.build(body, ctx) fills `body` and returns { meter(frame), poll, destroy() }.
 *   ctx.id, ctx.type    block ID and graphCore.TYPE.*
 *   ctx.model           what the device reported (block-model.js); changes are written into it and sent at once
 *   ctx.ui              an object of this block that keeps the open tab, band or preset until the panel is built again
 *   ctx.overrides       { ID: dB }, override of the ISFs (the device does not report it)
 *   ctx.send(key, frame)   the last frame of a key wins if several come at once
 *   ctx.changed()       an EQ was changed
 *   poll                frame that asks for the live values, or null; meter() gets every answer
 *
 * Units on the wire: gain of a band dB * 256, its Q * 1024, ratios * 100. Reports are in real units (see block-model.js).
 */

import { EQGraph, BAND_COLORS } from './eq-graph.js';
import { DRCGraph } from './drc-graph.js';
import { graphCore } from './graph-core.js';
import { blockModel } from './block-model.js';
import { stretch } from './stretch.js';
import {
    CMD, MODULE, buildFrame, buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds, buildGetModuleMeter, buildSetLookahead,
    buildSetIsfPreset, buildSetIsfBandParams, buildSetIsfConfig, leToFloat, dbToQ88, qToQ610
} from './protocol.js';

export const blockPanels = (() => {
const TYPE = graphCore.TYPE;
const BANDS = 10, PRESETS = 10;
const BAND_TYPES = ['PK', 'LS', 'HS', 'LP', 'HP', 'BP', 'Notch', 'LP1', 'HP1'];

// ─── Plain parameters: [ID, label, min, max, step, unit, scale of the wire] or [ID, label] for a switch ──

const GAIN = [[0, 'Gain', -96, 24, 0.1, 'dB'], [1, 'Mute']];
const PLAIN = {
    [TYPE.COMPANDER]: [
        [0, 'Threshold', -60, 0, 0.1, 'dB'], [1, 'Ratio below', 0.1, 10, 0.1, ':1', 100], [2, 'Ratio above', 1, 10, 0.1, ':1', 100],
        [3, 'Attack', 1, 2000, 1, 'ms'], [4, 'Release', 10, 2000, 1, 'ms'], [6, 'Lookahead', 0, 10, 0.1, 'ms']],
    [TYPE.EXCITER]: [[0, 'Cutoff', 300, 10000, 100, 'Hz'], [1, 'Dry', 0, 100, 1, '%'], [2, 'Wet', 0, 100, 1, '%']],
    [TYPE.DYNAMIC_BASS]: [
        [0, 'Cutoff', 30, 300, 5, 'Hz'], [1, 'Gain boost', 0, 20, 0.1, 'dB'], [2, 'Boost enhanced'],
        [3, 'Boost threshold', -60, 0, 0.1, 'dB'], [4, 'Neutral threshold', -60, 0, 0.1, 'dB'], [5, 'Clip threshold', -60, 0, 0.1, 'dB'],
        [6, 'Clip attack', 1, 2000, 1, 'ms'], [7, 'Clip release', 1, 2000, 1, 'ms'], [8, 'Lookahead', 0, 10, 0.1, 'ms']],
    [TYPE.VIRTUAL_BASS]: [
        [0, 'Crossover', 40, 250, 1, 'Hz'], [1, 'Intensity', 0, 100, 1, '%'], [2, 'Harmonic gain', -12, 12, 0.1, 'dB'],
        [3, 'Even mix', 0, 100, 1, '%'], [4, 'Fundamental cut', 0, 200, 1, 'Hz']]
};
const volumeParams = (id) => id === MODULE.SUB_GAIN ? [...GAIN, [2, 'Phase invert']]
                           : [...GAIN, [2, 'Mono'], ...(graphCore.isAdded(id) ? [[3, 'Phase invert']] : [])];

// ─── Controls ────────────────────────────────────────────────────────────────

function el(parent, tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    parent?.appendChild(e);
    return e;
}

const clamp = (v, min, max) => Math.max(min, Math.min(max, v));
const onStep = (v, step) => Number((Math.round(v / step) * step).toFixed(3));

function button(parent, label, onClick, cls = 'btn btn-outline btn-sm') {
    const b = el(parent, 'button', cls, label);
    b.type = 'button';
    b.addEventListener('click', onClick);
    return b;
}

function slider(parent, [, label, min, max, step, unit], get, set) {
    const row = el(parent, 'label', 'param-row');
    el(row, 'span', 'param-label', label);
    const s = el(row, 'input', 'param-slider');
    Object.assign(s, { type: 'range', min, max, step });
    const t = el(row, 'input', 'param-input');
    t.type = 'text';
    t.inputMode = 'decimal';
    t.setAttribute('aria-label', label);
    el(row, 'span', 'param-unit', unit);
    const text = () => { t.value = Number(s.value).toFixed(step < 1 ? (step < 0.1 ? 2 : 1) : 0); };
    const paint = () => { s.value = get() ?? min; text(); };
    paint();
    s.addEventListener('input', () => { text(); set(Number(s.value)); });
    s.addEventListener('change', paint);                // the value it has now: set() may have changed it
    t.addEventListener('change', () => {
        const v = parseFloat(t.value.replace(',', '.'));
        if (Number.isNaN(v)) { paint(); return; }
        s.value = onStep(clamp(v, min, max), step);
        set(Number(s.value));
        paint();
    });
    t.addEventListener('keydown', (e) => { if (e.key === 'Enter') t.blur(); });
    return paint;
}

function toggle(parent, label, get, set) {
    const row = el(parent, 'label', 'param-row');
    el(row, 'span', 'param-label', label);
    const c = el(row, 'input', 'acc-toggle');
    c.type = 'checkbox';
    c.checked = get();
    c.addEventListener('change', () => set(c.checked));
}

function select(parent, label, names, get, set) {
    const row = el(parent, 'label', 'drc-row');
    el(row, 'span', 'param-label', label);
    const s = el(row, 'select', 'drc-select');
    names.forEach((name, i) => { el(s, 'option', '', name).value = i; });
    s.value = get();
    s.addEventListener('change', () => set(Number(s.value)));
    return row;
}

/** A number with its unit. live: every keystroke counts, otherwise when it is done. */
function number(parent, value, [min, max, step], unit, label, set, live = false) {
    const wrap = el(parent, 'span', 'num-input-wrap');
    const i = el(wrap, 'input', 'num-input');
    Object.assign(i, { type: 'number', min, max, step, value });
    i.setAttribute('aria-label', label);
    if (unit) el(wrap, 'span', 'num-unit', unit);
    const take = (done) => {
        const v = parseFloat(i.value);
        if (Number.isNaN(v)) return;
        if (done) i.value = clamp(v, min, max);
        if (done !== live) set(clamp(v, min, max));
    };
    i.addEventListener('input', () => take(false));
    i.addEventListener('change', () => take(true));
    return i;
}

/** Tabs: names[], the open one, what to do for another one. Returns a function that marks a tab. */
function tabs(parent, names, open, pick, cls = 'eq-tab') {
    const row = el(parent, 'div', cls === 'eq-tab' ? 'eq-tabs' : 'drc-tabs');
    const all = names.map((n, i) => button(row, n, () => { mark(i); pick(i); }, cls));
    const mark = (k) => all.forEach((b, i) => b.classList.toggle('active', i === k));
    mark(open);
    return mark;
}

// ─── Meters ──────────────────────────────────────────────────────────────────

const levelColor = (db) => db > -6 ? 'var(--accent-red)' : db > -18 ? 'var(--accent-orange)' : 'var(--accent-green)';
const percent = (v) => `${clamp(v * 100, 0, 100)}%`;

/** Level, and what the block does with it: zones [name, colour]. set(dB, strength of each zone 0..1) */
function levelMeter(parent, label, zones) {
    const wrap = el(parent, 'div', 'lm-wrap'), head = el(wrap, 'div', 'lm-head');
    el(head, 'span', 'lm-label', label);
    const val = el(head, 'span', 'lm-value', '-- dB');
    const fill = el(el(wrap, 'div', 'lm-track'), 'div', 'lm-fill');
    const row = el(wrap, 'div', 'lm-zones');
    const pills = zones.map(([name]) => el(row, 'span', 'lm-zone-pill', name));
    return (db, on) => {
        fill.style.width = percent((db + 60) / 60);
        fill.style.background = levelColor(db);
        val.textContent = `${db.toFixed(1)} dB`;
        pills.forEach((p, i) => {
            p.style.background = on[i] ? zones[i][1] : '';
            p.style.color = on[i] ? '#fff' : '';
            p.style.opacity = on[i] ? String(0.4 + on[i] * 0.6) : '';
        });
    };
}

/** Gain reduction, a bar for each name. set([dB or undefined]) */
function reductionMeter(parent, names) {
    const rows = el(el(parent, 'div', 'lm-wrap'), 'div', 'lm-gr-rows');
    const bars = names.map(name => {
        const row = el(rows, 'div', 'lm-gr-row');
        el(row, 'span', 'lm-gr-row-label', name);
        return { fill: el(el(row, 'div', 'lm-track lm-track-sm'), 'div', 'lm-fill lm-fill-red'), val: el(row, 'span', 'lm-gr-row-val', '0.0') };
    });
    return (db) => bars.forEach((b, i) => {
        b.fill.style.width = percent(-(db[i] ?? 0) / 24);
        b.val.textContent = (db[i] ?? 0).toFixed(1);
    });
}

// ─── Graphs ──────────────────────────────────────────────────────────────────

/** Box for a graph, with a bar under it that changes the height of all of them. Returns its canvas. */
function graphBox(parent, cls) {
    const box = el(parent, 'div', cls);
    stretch.bar(parent, 'sc-stretch-graph', 'Height of the graph', () => ({
        name: '--graph-h', side: 'bottom', size: box.offsetHeight, min: 160, max: Math.max(280, box.closest('.sc-panel').clientHeight - 70) }));       // it fits into the panel
    return el(box, 'canvas');
}

// ─── EQ ──────────────────────────────────────────────────────────────────────

/** EQ of the model with every slot filled. */
function eqIn(model, key) {
    const eq = (model.eq[key] ||= blockModel.emptyEq());
    for (let i = 0; i < BANDS; i++) eq.bands[i] ||= blockModel.emptyBand();
    return eq;
}

const clearBand = (b) => Object.assign(b, blockModel.emptyBand());

/** Graph and band list. view: see eq-graph.js; bands(), pregain(), curves, fixedGain, and send(i) for a band that has changed. */
function eqEditor(parent, view) {
    const canvas = graphBox(parent, 'eq-graph-container');
    const list = el(parent, 'div', 'eq-band-list');
    let shown = '';
    const rows = [];
    const on = () => view.bands().map(b => b.enabled ? 1 : 0).join('');
    const graph = new EQGraph(canvas, {
        ...view,
        onEdit(i) { view.send(i); if (on() !== shown) render(); else rows[i]?.(); },
        onSelect(i) { list.querySelectorAll('.eq-band-row').forEach(r => r.classList.toggle('selected', Number(r.dataset.band) === i)); }
    });
    const edit = (i, changes) => {
        const b = Object.assign(view.bands()[i], changes);
        if (view.fixedGain) Object.assign(b, { enabled: 1, freq: b.freq >= 20 ? b.freq : 1000, q: b.q >= 0.1 ? b.q : 0.707 });      // it always has all its bands
        graph.markDirty();
        view.send(i);
    };

    function row(i) {
        const band = () => view.bands()[i];
        const r = el(list, 'div', 'eq-band-row');
        r.dataset.band = i;
        r.addEventListener('focusin', () => graph.selectBand(i));
        const num = el(r, 'span', 'band-num', i + 1);
        num.style.background = BAND_COLORS[i % BAND_COLORS.length];
        const type = el(r, 'select', 'band-type');
        type.setAttribute('aria-label', `Type of band ${i + 1}`);
        BAND_TYPES.forEach((n, k) => { if (k < 7 || band().type === k) el(type, 'option', '', n).value = k; });
        type.addEventListener('change', () => edit(i, { type: Number(type.value) }));
        const name = (what) => `${what} of band ${i + 1}`;
        const freq = number(r, 0, [20, 20000, 1], 'Hz', name('Frequency'), (v) => edit(i, { freq: Math.round(v) }), true);
        const gain = view.fixedGain ? null : number(r, 0, [-24, 24, 0.5], 'dB', name('Gain'), (v) => edit(i, { gain: v }), true);
        const q = number(r, 0, [0.1, 20, 0.1], 'Q', name('Q'), (v) => edit(i, { q: v }), true);
        if (!view.fixedGain) {
            const del = button(r, '×', () => { clearBand(band()); edit(i, {}); render(); }, 'btn-del');
            del.setAttribute('aria-label', `Remove band ${i + 1}`);
        }
        rows[i] = () => {
            const set = (f, v) => { if (f && f !== document.activeElement) f.value = v; };
            set(type, band().type);
            set(freq, Math.round(band().freq));
            set(gain, Math.round(band().gain * 10) / 10);
            set(q, Math.round(band().q * 100) / 100);
        };
        rows[i]();
    }

    function render() {
        list.textContent = '';
        rows.length = 0;
        shown = on();
        view.bands().forEach((b, i) => { if (b.enabled || view.fixedGain) row(i); });
        if (view.fixedGain) { el(list, 'p', 'hint', 'The gain is set on the display'); return; }
        if (!shown.includes('1')) el(list, 'p', 'hint', 'Double-click the graph to add a band');
        const actions = el(list, 'div', 'eq-actions');
        const add = button(actions, 'Add band', () => {
            const i = view.bands().findIndex(b => !b.enabled);
            if (i < 0) return;
            edit(i, { ...blockModel.emptyBand(), enabled: 1 });
            render();
            graph.selectBand(i);
        });
        add.disabled = !shown.includes('0');
        button(actions, 'Remove all', () => { view.bands().forEach((b, i) => { clearBand(b); edit(i, {}); }); render(); }, 'btn btn-sm btn-quiet-red').disabled = !shown.includes('1');
    }
    render();
    return { graph, render: () => { graph.selectBand(-1); render(); graph.markDirty(); }, destroy: () => graph.destroy() };
}

/** One EQ of a block, or one of two with tabs. sides: [{ key, label, color, frame(i, eq, band) }] */
function eqPanel(body, ctx, sides, view = {}) {
    let now = Math.min(ctx.ui.side ?? 0, sides.length - 1);
    const eq = (k = now) => eqIn(ctx.model, `${ctx.id}:${sides[k].key}`);
    const send = (i) => {
        const b = eq().bands[i], k = sides[now];
        ctx.send(`${ctx.id}:${k.key}:${i}`, k.frame(i, eq(), b));
        ctx.changed();
    };
    if (sides.length > 1) tabs(body, sides.map(s => s.label), now, (k) => { now = ctx.ui.side = k; editor.render(); paint(); });
    const editor = eqEditor(body, {
        ...view, send,
        bands: () => view.count ? eq().bands.slice(0, view.count) : eq().bands,
        pregain: () => eq().pregain,
        curves: sides.length > 1 ? () => sides.map((s, k) => ({ bands: eq(k).bands, pregain: eq(k).pregain, color: s.color, label: s.label, style: k === now ? 'main' : undefined }))
                                 : undefined
    });
    let paint = () => {};
    if (!view.fixedGain) {
        const pre = el(null, 'div', 'eq-pregain');
        body.insertBefore(pre, body.querySelector('.eq-band-list'));
        paint = slider(pre, [0, 'Pregain', -24, 24, 0.5, 'dB'], () => eq().pregain, (v) => {
            eq().pregain = v;
            editor.graph.markDirty();
            send(Math.max(0, eq().bands.findIndex(b => b.enabled)));        // it travels with a band
        });
    }
    return editor;
}

const eqFrame = (id, flag = 0) => (i, eq, b) => buildSetEqBand(id, i | flag, eq.pregain, b.enabled, b.type, b.freq, dbToQ88(b.gain), qToQ610(b.q));
const dynEqFrame = (id, high) => (i, eq, b) => buildSetDynEqBand(high, i, eq.pregain, b.enabled, b.type, b.freq, dbToQ88(b.gain), qToQ610(b.q), id);

// ─── Panels by type ──────────────────────────────────────────────────────────

function plainParams(body, ctx, params) {
    const values = (ctx.model.flat[ctx.id] ||= {});
    for (const p of params) {
        const [id, label, , max, , unit, scale = 1] = p;
        const set = (v) => {
            values[id] = v * scale;
            ctx.send(`${ctx.id}:p${id}`, buildSetParam(ctx.id, id, scale === 1 ? v : Math.round(v * scale)));
        };
        if (max === undefined) toggle(body, label, () => !!values[id], (v) => set(v ? 1 : 0));
        else if (label === 'Fundamental cut') slider(body, p, () => values[id], (v) => set(v > 0 && v < 20 ? 20 : v));    // 0 or 20..200
        else if (unit === 'ms' && label === 'Lookahead') slider(body, p, () => values[id], (v) => { values[id] = v; ctx.send(`${ctx.id}:p${id}`, buildSetLookahead(ctx.id, id, v)); });
        else slider(body, p, () => values[id] === undefined ? undefined : values[id] / scale, set);
    }
}

function dynBassPanel(body, ctx) {
    const show = levelMeter(body, 'Bass level', [['Boost', 'var(--accent)'], ['Neutral', 'var(--accent-green)'], ['Protect', 'var(--accent-red)']]);
    plainParams(body, ctx, PLAIN[TYPE.DYNAMIC_BASS]);
    return { meter(d) { const a = leToFloat(d, 4); show(leToFloat(d, 0), [a > 0.05, Math.abs(a) <= 0.05, a < -0.05].map(Number)); } };
}

function companderPanel(body, ctx) {
    const show = reductionMeter(body, ['Gain']);
    plainParams(body, ctx, PLAIN[TYPE.COMPANDER]);
    return { meter(d) { show([leToFloat(d, 4)]); } };
}

function dynEqPanel(body, ctx) {
    const show = levelMeter(body, 'Signal level', [['EQ Low', 'var(--accent)'], ['Neutral', 'var(--accent-green)'], ['EQ High', 'var(--accent-orange)']]);
    const v = Object.assign(ctx.model.dyneq[ctx.id] ||= {}, { low_thr: -40, normal_thr: -20, high_thr: -6, attack: 50, release: 200, lookahead: 0, ...ctx.model.dyneq[ctx.id] });
    const send = () => ctx.send(`${ctx.id}:thr`, buildSetDynEqThresholds(v.low_thr, v.normal_thr, v.high_thr, v.attack, v.release, v.lookahead, ctx.id));
    // low <= normal <= high: a threshold takes the others with it
    const thresholds = [];
    const order = (k) => {
        if (k === 'normal_thr') { v.low_thr = Math.min(v.low_thr, v.normal_thr); v.high_thr = Math.max(v.high_thr, v.normal_thr); }
        if (k === 'low_thr')  { v.normal_thr = Math.max(v.normal_thr, v.low_thr); v.high_thr = Math.max(v.high_thr, v.normal_thr); }
        if (k === 'high_thr') { v.normal_thr = Math.min(v.normal_thr, v.high_thr); v.low_thr = Math.min(v.low_thr, v.normal_thr); }
        thresholds.forEach(paint => paint());
    };
    for (const [k, label] of [['low_thr', 'Low threshold'], ['normal_thr', 'Normal threshold'], ['high_thr', 'High threshold']])
        thresholds.push(slider(body, [0, label, -60, 0, 0.1, 'dB'], () => v[k], (x) => { v[k] = x; order(k); send(); }));
    for (const [k, label, min, max, step] of [['attack', 'Attack', 1, 2000, 1], ['release', 'Release', 10, 2000, 1], ['lookahead', 'Lookahead', 0, 10, 0.1]])
        slider(body, [0, label, min, max, step, 'ms'], () => v[k], (x) => { v[k] = x; send(); });
    const editor = eqPanel(body, ctx, [{ key: 'lo', label: 'EQ Low', color: '#64ffda', frame: dynEqFrame(ctx.id, false) },
                                       { key: 'hi', label: 'EQ High', color: '#ffa06b', frame: dynEqFrame(ctx.id, true) }]);
    return {
        destroy: editor.destroy,
        meter(d) {
            const lo = leToFloat(d, 4), hi = leToFloat(d, 8), flat = Math.max(0, 1 - lo - hi);
            show(leToFloat(d, 0), [lo > 0.02 ? lo : 0, flat > 0.5 ? flat : 0, hi > 0.02 ? hi : 0]);
        }
    };
}

function drcPanel(body, ctx) {
    const M = ctx.id;
    const g = (ctx.model.drcG[M] ||= {}), bands = (ctx.model.drcB[M] ||= []);
    const mode = () => g.mode ?? 0;
    // band 0 = full range, 1.. = low, (mid,) high
    const names = () => [['Full'], ['Low', 'High'], ['Low', 'Mid', 'High']][mode()] ?? ['Full'];
    const bandOf = (tab) => mode() === 0 ? 0 : tab + 1;
    const show = reductionMeter(body, ['Full', 'Low', 'Mid', 'High']);
    const graph = new DRCGraph(graphBox(body, 'drc-graph-wrap'));
    const param = (id, v) => ctx.send(`${M}:p${id}`, buildSetParam(M, id, v));

    select(body, 'Mode', ['Fullband', '2-band', '3-band'], mode, (v) => { g.mode = v; param(0, v); render(); });
    const cross = el(body, 'div'), rest = el(body, 'div');

    function crossover() {
        cross.textContent = '';
        if (mode() === 0) return;
        select(cross, 'Crossover', ['Butterworth, order 1', 'Linkwitz-Riley, order 2', 'Linkwitz-Riley, order 4', 'Q-controlled, order 2'], () => g.xover ?? 0,
               (v) => { g.xover = v; param(1, v); crossover(); });
        const freq = (label, f, fId, q, qId) => {           // IDs of the commands, the reports have others
            const row = el(cross, 'div', 'drc-row');
            el(row, 'span', 'param-label', label);
            number(row, Math.round(g[f] ?? 0), [20, 20000, 10], 'Hz', label, (v) => { g[f] = Math.round(v); param(fId, g[f]); });
            if (g.xover === 3) number(row, (g[q] ?? 0.707).toFixed(3), [0.1, 4, 0.001], 'Q', `Q of ${label}`, (v) => { g[q] = v; param(qId, v + 0.0005); });     // stored in 1/1024, rounded down
        };
        freq(mode() === 1 ? 'Frequency' : 'Low to mid', 'fc1', 2, 'q_lp', 4);
        if (mode() === 2) freq('Mid to high', 'fc2', 3, 'q_hp', 5);
    }

    let now = 0;
    const band = () => (bands[now] ||= { threshold: -15, ratio: 4, attack: 5, release: 50, pregain: 0, lookahead: 0 });
    const curve = () => graph.draw(Math.round((band().threshold ?? 0) * 10) / 10, band().ratio ?? 1);
    function bandControls() {
        rest.textContent = '';
        const n = names(), tab = Math.min(ctx.ui.tab ?? 0, n.length - 1);
        now = bandOf(tab);
        if (n.length > 1) tabs(rest, n, tab, (k) => { ctx.ui.tab = k; bandControls(); }, 'drc-tab');
        const base = 0x20 + 8 * now, b = band();
        for (const [k, id, label, min, max, step, unit] of [
            ['pregain', 4, 'Pregain', -72, 18, 0.1, 'dB'], ['threshold', 0, 'Threshold', -90, 0, 0.1, 'dB'], ['ratio', 1, 'Ratio', 1, 100, 1, ':1'],
            ['attack', 2, 'Attack', 1, 2000, 1, 'ms'], ['release', 3, 'Release', 10, 2000, 1, 'ms'], ['lookahead', 5, 'Lookahead', 0, 10, 0.1, 'ms']])
            slider(rest, [0, label, min, max, step, unit], () => b[k], (v) => { b[k] = v; param(base + id, k === 'ratio' ? v * 100 : v); curve(); });
        curve();
    }
    const render = () => { crossover(); bandControls(); };
    render();
    return {
        destroy: () => graph.destroy(),
        meter(d) {
            const db = [0, 4, 8, 12].map(o => leToFloat(d, o));
            show([[db[0]], [undefined, db[1], undefined, db[2]], [undefined, db[1], db[2], db[3]]][mode()] ?? []);
            graph.updateLiveMeter(Math.round(db[now] * 10) / 10);
        }
    };
}

function isfPanel(body, ctx) {
    const id = ctx.id, isf = (ctx.model.isf[id] ||= { presets: [] });
    const count = () => isf.presetsCount || 1;
    const preset = (p) => {
        const pr = (isf.presets[p] ||= { threshold: Math.min(0, -96 + p * 5), pregain: 0, bands: [] });
        for (let i = 0; i < BANDS; i++) pr.bands[i] ||= blockModel.emptyBand();
        return pr;
    };
    let now = Math.min(ctx.ui.preset ?? 0, count() - 1), active = 0;
    const config = () => ctx.send(`${id}:cfg`, buildSetIsfConfig(id, count(), isf.rms ?? 300, isf.slew ?? 500, ctx.overrides[id] ?? null, isf.lookahead ?? 0));
    const common = (p) => ctx.send(`${id}:pr${p}`, buildSetIsfPreset(id, p, { thresholdDb: preset(p).threshold, pregainDb: preset(p).pregain }));
    const sendBand = (p, i) => ctx.send(`${id}:pr${p}:${i}`, buildSetIsfBandParams(id, p, i, preset(p)));

    const head = el(body, 'div', 'isf-meter-wrap');
    el(head, 'span', 'isf-meter-label', 'Level');
    const fill = el(el(head, 'div', 'isf-meter-track'), 'div', 'isf-meter-fill');
    const level = el(head, 'span', 'isf-level-label', '-- dB'), place = el(head, 'span', 'isf-idx-label', '');

    const row = el(body, 'div', 'isf-config-row');
    const item = (parent, label, value, range, unit, set) => {
        const box = el(parent, 'label', 'isf-config-item');
        el(box, 'span', '', label);
        return number(box, value, range, unit, label, set);
    };
    item(row, 'RMS window', isf.rms ?? 300, [10, 30000, 10], 'ms', (v) => { isf.rms = Math.round(v); config(); });
    item(row, 'Slew time', isf.slew ?? 500, [10, 30000, 50], 'ms/step', (v) => { isf.slew = Math.round(v); config(); });
    item(row, 'Lookahead', Math.round((isf.lookahead ?? 0) * 10) / 10, [0, 10, 0.1], 'ms', (v) => { isf.lookahead = v; config(); });
    const ov = el(row, 'div', 'isf-config-item');
    const box = el(el(ov, 'label', 'isf-config-item'), 'input');
    box.type = 'checkbox';
    box.checked = ctx.overrides[id] !== undefined;
    el(box.parentElement, 'span', '', 'Override');
    const level0 = number(ov, ctx.overrides[id] ?? -20, [-96, 0, 1], 'dB', 'Override', () => override());
    const override = () => {
        level0.disabled = !box.checked;
        if (box.checked) ctx.overrides[id] = Number(level0.value); else delete ctx.overrides[id];
        config();
    };
    level0.disabled = !box.checked;
    box.addEventListener('change', override);

    const bar = el(body, 'div', 'isf-tab-bar'), meta = el(body, 'div', 'isf-preset-meta');
    const editor = eqEditor(body, {
        bands: () => preset(now).bands, pregain: () => preset(now).pregain,
        curves: () => Array.from({ length: count() }, (_, p) => ({
            bands: preset(p).bands, pregain: preset(p).pregain, color: BAND_COLORS[p % BAND_COLORS.length], label: `P${p + 1}: ${preset(p).threshold.toFixed(0)} dB`,
            style: p === active ? 'main' : p === now ? 'edit' : undefined })),
        send: (i) => sendBand(now, i)
    });
    let marks = [];
    const mark = (a, b) => marks.forEach((t, p) => { t.classList.toggle('fw-active', p === a); t.classList.toggle('fw-next', p === b && a !== b); });
    function open(p) {
        now = ctx.ui.preset = p;
        bar.textContent = '';
        marks = Array.from({ length: count() }, (_, k) => button(bar, `P${k + 1}`, () => open(k), 'isf-tab btn' + (k === p ? ' active' : '')));
        const add = button(bar, '+', () => {
            const n = count(), fresh = !isf.presets[n];
            isf.presetsCount = n + 1;
            config();
            preset(n);
            common(n);                                                          // the device reports a preset only when it was set
            if (fresh) for (let i = 0; i < BANDS; i++) sendBand(n, i);          // it may still have bands from before
            open(n);
        }, 'isf-tab btn');
        add.setAttribute('aria-label', 'Add a preset');
        add.disabled = count() >= PRESETS;
        const del = button(bar, '−', () => { isf.presetsCount = count() - 1; config(); open(Math.min(now, count() - 1)); }, 'isf-tab btn');
        del.setAttribute('aria-label', 'Remove the last preset');
        del.disabled = count() <= 1;
        mark(active, active);
        meta.textContent = '';
        item(meta, 'Threshold', preset(p).threshold.toFixed(1), [-96, 0, 0.5], 'dB', (v) => { preset(p).threshold = v; common(p); editor.graph.markDirty(); });
        item(meta, 'Pregain', preset(p).pregain.toFixed(1), [-24, 24, 0.5], 'dB', (v) => { preset(p).pregain = v; common(p); editor.graph.markDirty(); });
        editor.render();
    }
    open(now);
    return {
        destroy: editor.destroy,
        meter(d) {
            const db = leToFloat(d, 1), slew = leToFloat(d, 5), a = d[13], b = d[14], part = Math.round((slew - Math.floor(slew)) * 100);
            fill.style.width = percent((db + 60) / 60);
            fill.style.background = levelColor(db);
            level.textContent = `${db.toFixed(1)} dB`;
            place.textContent = part > 1 ? `P${a + 1} → P${b + 1}, ${part} %` : `P${a + 1}`;
            if (a !== active) { active = a; editor.graph.markDirty(); }
            mark(a, b);
        }
    };
}

// ─── Entry ───────────────────────────────────────────────────────────────────

function panelOf(body, ctx) {
    switch (ctx.type) {
        case TYPE.VOLUME:
            if (ctx.id === MODULE.MMPARAMGAIN) { el(body, 'p', 'hint', 'Set on the display'); return {}; }
            plainParams(body, ctx, volumeParams(ctx.id));
            return {};
        case TYPE.EQ:
            return eqPanel(body, ctx, [{ key: 'm', frame: eqFrame(ctx.id) }], ctx.id === MODULE.PRE_EQ ? { fixedGain: true, count: 3 } : {});
        case TYPE.LEFTRIGHT_EQ:
            return eqPanel(body, ctx, [{ key: 'm', label: 'Left', color: '#64ffda', frame: eqFrame(ctx.id) },
                                       { key: 'r', label: 'Right', color: '#ffa06b', frame: eqFrame(ctx.id, 0x80) }]);
        case TYPE.COMPANDER:    return companderPanel(body, ctx);
        case TYPE.DYNAMIC_BASS: return dynBassPanel(body, ctx);
        case TYPE.DYNAMIC_EQ:   return dynEqPanel(body, ctx);
        case TYPE.ISF:          return isfPanel(body, ctx);
        case TYPE.DRC:          return drcPanel(body, ctx);
        case TYPE.EXCITER: case TYPE.VIRTUAL_BASS:
            plainParams(body, ctx, PLAIN[ctx.type]);
            return {};
        default:
            el(body, 'p', 'hint', 'This app does not know this block');
            return {};
    }
}

const METERS = { [CMD.REPORT_DYNBASS]: 8, [CMD.REPORT_DYNEQ]: 12, [CMD.REPORT_COMPANDER]: 8, [CMD.REPORT_DRC]: 16 };      // shortest payload

function build(body, ctx) {
    const p = panelOf(body, ctx), isf = ctx.type === TYPE.ISF;
    // ISF 1 and 2 answer together, with their number; an added one with its ID
    const instance = { [MODULE.ISF_1]: 0, [MODULE.ISF_2]: 1 }[ctx.id] ?? ctx.id;
    return {
        poll: !p.meter ? null : isf ? buildFrame(CMD.GET_ISF_STATE, ctx.id) : buildGetModuleMeter(ctx.id),
        meter(frame) {
            const d = frame.data;
            if (isf ? frame.cmd === CMD.REPORT_ISF && d.length >= 16 && d[0] === instance : frame.moduleId === ctx.id && d.length >= METERS[frame.cmd]) p.meter?.(d);
        },
        destroy() { p.destroy?.(); }
    };
}

/** Is it an EQ that cuts the highs: switched on, with a low-pass band that is on? */
const hasLowPass = (model, id) => !!model.blocks[id]?.on && !!model.eq[`${id}:m`]?.bands.some(b => b && b.enabled && (b.type === 3 || b.type === 7));

return { build, hasLowPass };
})();

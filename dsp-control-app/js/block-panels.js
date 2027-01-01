/**
 * @file block-panels.js
 * @brief Settings panel of one block, by its type: the same for built-in and added blocks.
 *
 * blockPanels.mixer(body, inputs, get, set) is the panel of a mixer, which has no settings but those of its wires.
 * blockPanels.build(body, ctx) fills `body` and returns { meter(frame), poll, destroy() }.
 *   ctx.id, ctx.type    block ID and graphCore.TYPE.*
 *   ctx.model           what the device reported (block-model.js); changes are written into it and sent at once
 *   ctx.ui              an object of this block that keeps the open tab, band or preset until the panel is built again
 *   ctx.overrides       { ID: dB }, override of the ISFs (the device does not report it)
 *   ctx.send(key, frame)   the last frame of a key wins if several come at once
 *   ctx.changed()       an EQ or a crossover was changed
 *   poll                frame that asks for the live values, or null; meter() gets every answer
 *
 * Units on the wire: gain of a band dB * 256, its Q or ripple * 1024, ratios * 100. Reports are in real units (see block-model.js).
 */

import { EQGraph, BAND_COLORS } from './eq-graph.js';
import { DRCGraph } from './drc-graph.js';
import { compGraph } from './comp-graph.js';
import { xoverGraph } from './xover-graph.js';
import { graphCore } from './graph-core.js';
import { blockModel } from './block-model.js';
import { eqTypes } from './eq-types.js';
import { cliTables } from './cli-core.js';
import { stretch } from './stretch.js';
import {
    CMD, MODULE, PARAM_FILTER_FORM, PARAM_HIDDEN, buildFrame, buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds, buildGetModuleMeter, buildSetLookahead,
    buildSetIsfPreset, buildSetIsfBandParams, buildSetIsfConfig, leToFloat, dbToQ88, qToQ610
} from './protocol.js';

export const blockPanels = (() => {
const TYPE = graphCore.TYPE;
const BANDS = 10, PRESETS = 10;

// ─── Plain parameters: [ID, label, min, max, step, unit, scale of the wire, smallest] or [ID, label] for a switch ──
// smallest: value besides 0 where a logarithmic slider begins, for a range of several decades

const GAIN = [[0, 'Gain', -96, 24, 0.1, 'dB'], [1, 'Mute']];
const PLAIN = {
    [TYPE.EXCITER]: [[0, 'Cutoff', 300, 10000, 100, 'Hz'], [1, 'Dry', 0, 100, 1, '%'], [2, 'Wet', 0, 100, 1, '%'], [3, 'Oversampling']],
    [TYPE.DYNAMIC_BASS]: [
        [0, 'Cutoff', 30, 300, 5, 'Hz'], [1, 'Gain boost', 0, 20, 0.1, 'dB'], [2, 'Boost enhanced'],
        [3, 'Boost threshold', -60, 0, 0.1, 'dB'], [4, 'Neutral threshold', -60, 0, 0.1, 'dB'], [5, 'Clip threshold', -60, 0, 0.1, 'dB'],
        [6, 'Clip attack', 1, 2000, 1, 'ms'], [7, 'Clip release', 1, 2000, 1, 'ms'], [8, 'Lookahead', 0, 10, 0.1, 'ms']],
    [TYPE.BASS_ENHANCER]: [
        [0, 'Effect strength', 0, 100, 1, '%'], [1, 'Low-pass corner', 40, 400, 1, 'Hz'], [2, 'High-pass corner', 20, 200, 1, 'Hz'],
        [3, 'Harmonic content', 0, 100, 1, '%'], [4, 'Crossover', 40, 500, 1, 'Hz'], [5, 'Mixing balance', 0, 100, 1, '%'],
        [6, 'Lookahead', 0, 5, 0.1, 'ms']],
    [TYPE.DC_BLOCKER]: [[0, 'Cutoff', 1, 20, 0.1, 'Hz']],
    [TYPE.LIMITER]: [[0, 'Ceiling', -24, 0, 0.1, 'dBTP'], [1, 'Release', 10, 2000, 1, 'ms'], [2, 'Lookahead', 0.5, 5, 0.1, 'ms'], [3, 'Low battery cut', 0, 24, 0.5, 'dB']],
    [TYPE.DELAY]: [[0, 'Left', 0, 20, 0.01, 'ms'], [1, 'Right', 0, 20, 0.01, 'ms']],
    [TYPE.OLD_CROSSOVER]: [[2, 'Frequency', 20, 20000, 1, 'Hz', 1, 20]],
    [TYPE.LOUDNESS]: [[0, 'Strength', 0, 100, 1, '%'], [1, 'SPL at 0 LUFS', 70, 120, 0.5, 'dB'], [2, 'Reference level', 60, 90, 0.5, 'phon'], [3, 'Max boost', 0, 20, 0.1, 'dB']],
    [TYPE.LEVELER]: [[0, 'Target', -40, -8, 0.5, 'LUFS'], [1, 'Max boost', 0, 20, 0.5, 'dB'], [2, 'Max cut', 0, 24, 0.5, 'dB'], [3, 'Response time', 1, 60, 1, 's']],
    [TYPE.STEREO_WIDTH]: [[0, 'Width', 0, 200, 1, '%'], [1, 'Mono bass', 0, 500, 1, 'Hz', 1, 20],
        [2, '3D', 0, 100, 1, '%'], [3, 'Speaker spacing', 5, 100, 1, 'cm'], [4, 'Listening distance', 30, 500, 5, 'cm']]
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

/** Range of the bar, and value <-> place on it. */
function barOf([, , min, max, step, , , lowest]) {
    if (!lowest) return { range: { min, max, step }, at: (v) => v, value: Number, tidy: (v) => onStep(clamp(v, min, max), step), text: (v) => v.toFixed(step < 1 ? (step < 0.1 ? 2 : 1) : 0) };
    const first = min < lowest ? 1 : 0, STEPS = 1000, tidy = (v) => v < lowest ? (first && v < lowest / 2 ? min : lowest) : Number(Math.min(v, max).toPrecision(4));
    return { range: { min: 0, max: STEPS, step: 1 }, tidy, text: String,
             at: (v) => v < lowest ? 0 : first + Math.log(v / lowest) / Math.log(max / lowest) * (STEPS - first),
             value: (at) => at < first ? min : Number((lowest * Math.pow(max / lowest, (at - first) / (STEPS - first))).toPrecision(2)) };
}

function slider(parent, p, get, set) {
    const [, label, min, , , unit] = p, bar = barOf(p);
    const row = el(parent, 'label', 'param-row');
    el(row, 'span', 'param-label', label);
    const s = el(row, 'input', 'param-slider');
    Object.assign(s, { type: 'range', ...bar.range });
    const t = el(row, 'input', 'param-input');
    t.type = 'text';
    t.inputMode = 'decimal';
    t.setAttribute('aria-label', label);
    el(row, 'span', 'param-unit', unit);
    const text = (v) => { t.value = bar.text(v); };
    const paint = () => { const v = get() ?? min; s.value = bar.at(v); text(p[7] ? bar.tidy(v) : Number(s.value)); };
    paint();
    s.addEventListener('input', () => { const v = bar.value(s.value); text(v); set(v); });
    s.addEventListener('change', paint);                // the value it has now: set() may have changed it
    t.addEventListener('change', () => {
        const v = parseFloat(t.value.replace(',', '.'));
        if (Number.isNaN(v)) { paint(); return; }
        const tidy = bar.tidy(v);
        s.value = bar.at(tidy);
        set(p[7] ? tidy : Number(s.value));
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
    const paint = () => { c.checked = get(); };
    paint();
    c.addEventListener('change', () => set(c.checked));
    return paint;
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
function levelMeter(parent, label, zones, unit = 'dB') {
    const wrap = el(parent, 'div', 'lm-wrap'), head = el(wrap, 'div', 'lm-head');
    el(head, 'span', 'lm-label', label);
    const val = el(head, 'span', 'lm-value', `-- ${unit}`);
    const fill = el(el(wrap, 'div', 'lm-track'), 'div', 'lm-fill');
    const row = el(wrap, 'div', 'lm-zones');
    const pills = zones.map(([name]) => el(row, 'span', 'lm-zone-pill', name));
    return (db, on) => {
        fill.style.width = percent((db + 60) / 60);
        fill.style.background = levelColor(db);
        val.textContent = `${db > -96 || unit === 'dB' ? db.toFixed(1) : '--'} ${unit}`;
        pills.forEach((p, i) => {
            p.style.background = on[i] ? zones[i][1] : '';
            p.style.color = on[i] ? '#fff' : '';
            p.style.opacity = on[i] ? String(0.4 + on[i] * 0.6) : '';
        });
    };
}

/** Gain reduction, a bar for each name. set([dB or undefined]). boost: the bars show what is added instead. */
function reductionMeter(parent, names, boost = false) {
    const rows = el(el(parent, 'div', 'lm-wrap'), 'div', 'lm-gr-rows');
    const bars = names.map(name => {
        const row = el(rows, 'div', 'lm-gr-row');
        el(row, 'span', 'lm-gr-row-label', name);
        return { fill: el(el(row, 'div', 'lm-track lm-track-sm'), 'div', `lm-fill ${boost ? 'lm-fill-boost' : 'lm-fill-red'}`), val: el(row, 'span', 'lm-gr-row-val', '0.0') };
    });
    return (db) => bars.forEach((b, i) => {
        b.fill.style.width = percent((boost ? 1 : -1) * (db[i] ?? 0) / 24);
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

/** Graph and band list. view: see eq-graph.js; bands(), pregain(), curves, fixedGain, and send(i) for a band that has changed.
 *  newTypes: the device has all of eq-types.js; steep: a band can have more than 12 dB per octave. */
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
        eqTypes.TITLES.forEach((n, k) => { if (view.newTypes || !eqTypes.isNew(k) || band().type === k) el(type, 'option', '', n).value = k; });
        type.addEventListener('change', () => { edit(i, { type: Number(type.value) }); rows[i](); });
        const name = (what) => `${what} of band ${i + 1}`;
        const freq = number(r, 0, [20, 20000, 1], 'Hz', name('Frequency'), (v) => edit(i, { freq: Math.round(v) }), true);
        const gain = view.fixedGain ? null : number(r, 0, [-24, 24, 0.5], 'dB', name('Gain'), (v) => edit(i, { gain: v }), true);
        const steep = view.steep && el(r, 'span', 'num-input-wrap band-slope'), slope = steep && el(steep, 'select', 'num-input');
        if (slope) {
            slope.setAttribute('aria-label', name('Slope'));
            eqTypes.SLOPES.forEach((n, k) => { el(slope, 'option', '', n).value = k; });
            slope.addEventListener('change', () => edit(i, { slope: Number(slope.value) }));
            el(steep, 'span', 'num-unit', 'dB/oct');
        }
        const q = number(r, 0, [0.1, 20, 0.1], 'Q', name('Q'), (v) => edit(i, { q: v }), true);
        const ripple = number(r, 0, [0.1, 3, 0.1], 'dB', name('Ripple'), (v) => edit(i, { ripple: v }), true);
        if (!view.fixedGain) {
            const del = button(r, '×', () => { clearBand(band()); edit(i, {}); render(); }, 'btn-del');
            del.setAttribute('aria-label', `Remove band ${i + 1}`);
        }
        rows[i] = () => {
            const set = (f, v) => { if (f && f !== document.activeElement) f.value = v; };
            set(type, band().type);
            set(freq, Math.round(band().freq));
            set(gain, Math.round(band().gain * 10) / 10);
            set(slope, band().slope);
            set(q, Math.round(band().q * 100) / 100);
            set(ripple, Math.round(band().ripple * 100) / 100);
            // Gain and slope have one place, Q and ripple the other. It stays empty for a type that has neither
            for (const [a, b, fa, fb] of [[gain, slope, 'gain', 'slope'], [q, ripple, 'q', 'ripple']]) {
                const second = b && eqTypes.has(band().type, fb);
                if (b) b.parentElement.style.display = second ? '' : 'none';
                if (a) Object.assign(a.parentElement.style, { display: second ? 'none' : '', visibility: eqTypes.has(band().type, fa) ? '' : 'hidden' });
            }
        };
        rows[i]();
    }

    function render() {
        list.textContent = '';
        rows.length = 0;
        shown = on();
        view.bands().forEach((b, i) => { if (b.enabled || view.fixedGain) row(i); });
        if (view.fixedGain) { el(list, 'p', 'hint', 'The gain is set on the device'); return; }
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
        ...view, send, newTypes: ctx.model.graph?.canSlope, key: () => `${ctx.id} ${now}`,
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

const onWire = (b) => [b.enabled, eqTypes.byteOf(b), b.freq, dbToQ88(b.gain), qToQ610(eqTypes.qOf(b))];
const eqFrame = (id, flag = 0) => (i, eq, b) => buildSetEqBand(id, i | flag, eq.pregain, ...onWire(b));
const dynEqFrame = (id, high) => (i, eq, b) => buildSetDynEqBand(high, i, eq.pregain, ...onWire(b), id);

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
        else if (unit === 'ms' && label === 'Lookahead') slider(body, p, () => values[id], (v) => { values[id] = v; ctx.send(`${ctx.id}:p${id}`, buildSetLookahead(ctx.id, id, v)); });
        else slider(body, p, () => values[id] === undefined ? undefined : values[id] / scale, set);
    }
}

function dynBassPanel(body, ctx) {
    const show = levelMeter(body, 'Bass level', [['Boost', 'var(--accent)'], ['Neutral', 'var(--accent-green)'], ['Protect', 'var(--accent-red)']]);
    plainParams(body, ctx, PLAIN[TYPE.DYNAMIC_BASS]);
    return { meter(d) { const a = leToFloat(d, 4); show(leToFloat(d, 0), [a > 0.05, Math.abs(a) <= 0.05, a < -0.05].map(Number)); } };
}

function bassEnhancerPanel(body, ctx) {
    const level = levelMeter(body, 'Bass level', []), boost = reductionMeter(body, ['Boost'], true);
    plainParams(body, ctx, PLAIN[TYPE.BASS_ENHANCER]);
    return { meter(d) { level(leToFloat(d, 0), []); boost([leToFloat(d, 4)]); } };
}

function limiterPanel(body, ctx) {
    const level = levelMeter(body, 'True peak in', []), cut = reductionMeter(body, ['Reduction']);
    const battery = ctx.model.sys[cliTables.SYS.BATT_LIMIT_V] !== undefined;             // the device has a battery monitor that tells them
    plainParams(body, ctx, PLAIN[TYPE.LIMITER].filter(([id]) => id !== 3 || battery));
    return { meter(d) { level(leToFloat(d, 0), []); cut([leToFloat(d, 4)]); } };
}

function loudnessPanel(body, ctx) {
    const show = ['Momentary', 'Short-term', 'Integrated'].map(name => levelMeter(body, name, [], 'LUFS')), boost = reductionMeter(body, ['Boost'], true);
    plainParams(body, ctx, PLAIN[TYPE.LOUDNESS]);
    return { meter(d) { show.forEach((s, i) => s(leToFloat(d, 4 * i), [])); boost([leToFloat(d, 12)]); } };
}

function levelerPanel(body, ctx) {
    const level = levelMeter(body, 'Music', [], 'LUFS'), boost = reductionMeter(body, ['Boost'], true), cut = reductionMeter(body, ['Cut']);
    plainParams(body, ctx, PLAIN[TYPE.LEVELER]);
    return { meter(d) { const gain = leToFloat(d, 4); level(leToFloat(d, 0), []); boost([Math.max(0, gain)]); cut([Math.min(0, gain)]); } };
}

/** The crossover of firmware 2.0: one side for each block. */
function oldCrossoverPanel(body, ctx) {
    const values = (ctx.model.flat[ctx.id] ||= {});
    for (const [id, label, names] of [[0, 'Type', ['Low-pass', 'High-pass']], [1, 'Slope', ['24 dB/oct', '48 dB/oct']]])
        select(body, label, names, () => values[id] ?? 0, (v) => { values[id] = v; ctx.send(`${ctx.id}:p${id}`, buildSetParam(ctx.id, id, v)); ctx.changed(); });
    plainParams(body, ctx, PLAIN[TYPE.OLD_CROSSOVER]);
    return {};
}

// dB per octave behind the name; the order of the firmware
const XOVER_FILTERS = ['Linkwitz-Riley 12', 'Linkwitz-Riley 24', 'Linkwitz-Riley 48', 'Butterworth 12', 'Butterworth 18', 'Butterworth 24', 'Bessel 12', 'Bessel 24'];
const XOVER_NEW = [2, 1, 80, 80, 3000, 3000, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0];          // by parameter: ways, link, 4 x Hz, 4 x filter, 3 x gain, 3 x inverted

function crossoverPanel(body, ctx) {
    const v = (ctx.model.flat[ctx.id] ||= {}), hidden = [0.70711, 0.5412, 1.30656];
    XOVER_NEW.forEach((x, id) => { v[id] ??= x; });
    const four = (id) => [0, 1, 2, 3].map(i => v[id + i]), three = (id) => [0, 1, 2].map(i => v[id + i]);
    const set = () => ({ ways: v[0], link: !!v[1], freq: four(2), type: four(6), gain: three(10), invert: three(13), q: hidden.map((q, i) => v[PARAM_HIDDEN + i] ?? q) });
    let paints = [];
    const send = (id, value) => { v[id] = value; ctx.send(`${ctx.id}:p${id}`, buildSetParam(ctx.id, id, value)); graph.markDirty(); ctx.changed(); };
    /** With link the device gives both edges of a point the same. */
    const sendEdge = (id, edge, value) => { if (v[1]) v[id + (edge ^ 1)] = value; send(id + edge, value); paints.forEach(paint => paint()); };
    /** The middle band does not end below where it begins. */
    const sendFreq = (edge, hz) => sendEdge(2, edge, v[0] < 3 ? hz : edge < 2 ? Math.min(hz, edge === 1 || v[1] ? v[4] : hz) : Math.max(hz, edge === 2 || v[1] ? v[3] : hz));

    const graph = new xoverGraph.Graph(graphBox(body, 'eq-graph-container'), { set, onFreq: sendFreq });
    const top = el(body, 'div', 'xo-top'), cards = el(body, 'div', 'xo-bands');
    tabs(top, ['2-way', '3-way'], v[0] - 2, (i) => { send(0, i + 2); if (i && v[4] < v[3]) sendFreq(2, v[3]); render(); }, 'drc-tab');
    toggle(top, 'Link', () => !!v[1], (on) => {
        if (on) for (const id of [2, 4, 6, 8]) v[id + 1] = v[id];      // as the device does
        send(1, on ? 1 : 0);
        paints.forEach(paint => paint());
    });

    function render() {
        cards.textContent = '';
        paints = [];
        for (const band of xoverGraph.bandsOf(set())) {
            const name = ['Low', 'Mid', 'High'][band], card = el(cards, 'section', 'xo-band'), is = v[0] < 3;
            card.style.setProperty('--band', xoverGraph.COLORS[band]);
            el(card, 'h3', '', name);
            const field = (label, value, range, unit, of, take) => {
                const row = el(card, 'div', 'xo-row');
                el(row, 'span', 'xo-label', label);
                const f = number(row, value(), range, unit, `${of} of ${name}`, (x) => { take(x); if (f !== document.activeElement || Number(f.value) !== value()) f.value = value(); });
                f.addEventListener('keydown', (e) => { if (e.key === 'Enter') f.blur(); });
                paints.push(() => { if (f !== document.activeElement) f.value = value(); });
            };
            field('Gain', () => Number(v[10 + band].toFixed(1)), [-24, 24, 0.1], 'dB', 'Gain', (x) => send(10 + band, onStep(x, 0.1)));
            toggle(card, 'Phase invert', () => !!v[13 + band], (on) => send(13 + band, on ? 1 : 0));
            for (const [edge, label] of [[[0, 'To']], [[1, 'From'], [2, 'To']], [[is ? 1 : 3, 'From']]][band]) {
                field(label, () => Math.round(v[2 + edge]), [20, 20000, 1], 'Hz', label === 'To' ? 'Upper end' : 'Lower end', (x) => sendFreq(edge, Math.round(x)));
                const s = el(card, 'select', 'drc-select xo-filter');
                s.setAttribute('aria-label', `Filter at the ${label === 'To' ? 'upper' : 'lower'} end of ${name}`);
                XOVER_FILTERS.forEach((text, i) => { el(s, 'option', '', text).value = i; });
                s.addEventListener('change', () => sendEdge(6, edge, Number(s.value)));
                const paint = () => { s.value = v[6 + edge]; };
                paint();
                paints.push(paint);
            }
        }
    }
    render();
    return { destroy: () => graph.destroy() };
}

const POINT_COLUMNS = [['level', 'Level', -90, 0], ['gain', 'Gain', -60, 24], ['width', 'Knee', 0, 24]];         // dB
const EASY_POINT = { enabled: 1, gain: 0, width: 0 };

function companderPanel(body, ctx) {
    const v = (ctx.model.flat[ctx.id] ||= {}), full = v[0x10] !== undefined;              // older firmware has one point and nothing below
    const show = reductionMeter(body, ['Gain']);
    const send = (id, value, scale = 1) => { v[id] = value * scale; ctx.send(`${ctx.id}:p${id}`, buildSetParam(ctx.id, id, scale === 1 ? value : Math.round(value * scale))); };

    // Points of the curve. The first one is always on, and its level is parameter 0
    const idOf = (i, k) => i === 0 && k === 'level' ? 0 : 0x20 + 4 * i + { enabled: 0, level: 1, gain: 2, width: 3 }[k];
    const slots = [0, 1, 2, 3, 4].filter(i => !i || v[idOf(i, 'enabled')] !== undefined);        // as many as the device reports
    const points = () => slots.map(i => ({ enabled: i ? v[idOf(i, 'enabled')] ?? 0 : 1, level: v[idOf(i, 'level')] ?? -20, gain: v[idOf(i, 'gain')] ?? 0, width: v[idOf(i, 'width')] ?? 0 }));
    const set = (i, changes) => { for (const [k, x] of Object.entries(changes)) if (i || k !== 'enabled') send(idOf(i, k), x); };
    const used = () => points().map((p, i) => p.enabled ? i : -1).filter(i => i >= 0);
    const curve = () => ({ points: points().filter(p => p.enabled), below: (v[1] ?? 100) / 100, above: (v[2] ?? 100) / 100, limits: [-(v[PARAM_HIDDEN + 1] ?? 96), v[PARAM_HIDDEN] ?? 36] });

    const graph = new compGraph.Graph(graphBox(body, 'eq-graph-container'), {
        points, fixed: !full, below: () => curve().below, above: () => curve().above, limits: () => curve().limits, makeup: () => v[0x14] ?? 0,
        onPoint(i, changes) { set(i, changes); if ('enabled' in changes) list(); else rows[i]?.(); },
        onRatio(which, r) { send(which === 'below' ? 1 : 2, r, 100); ratios.forEach(paint => paint()); },
        onSelect: (i) => mark(i)
    });

    const box = el(body, 'div', 'eq-band-list comp-points'), rows = {};
    const mark = (i) => { ctx.ui.point = i; box.querySelectorAll('.eq-band-row').forEach(r => r.classList.toggle('selected', Number(r.dataset.point) === i)); };
    function remove(i) {
        const last = used().at(-1);
        if (i === 0) { const { enabled, ...p } = points()[last]; set(0, p); i = last; }     // the first one takes the place of another
        set(i, { enabled: 0 });
        graph.select(-1);
        graph.markDirty();
        list();
    }
    /** A new point in the widest gap, on the curve: nothing is heard until it is moved. */
    function add() {
        const now = curve(), at = [-90, ...now.points.map(p => p.level), 0].sort((a, b) => a - b), gap = at.slice(1).map((x, i) => x - at[i]), k = gap.indexOf(Math.max(...gap));
        const level = onStep((at[k] + at[k + 1]) / 2, 0.1), i = points().findIndex(p => !p.enabled);
        set(i, { ...EASY_POINT, level, gain: onStep(clamp(compGraph.gain(now, level), -60, 24), 0.1) });
        list();
        graph.markDirty();
        graph.select(i);
    }
    function list() {
        box.textContent = '';
        for (const i in rows) delete rows[i];
        const shown = used();
        const head = el(box, 'div', 'comp-point-head');
        POINT_COLUMNS.slice(0, full ? 3 : 1).forEach(([, label]) => el(head, 'span', '', label));
        for (const i of shown) {
            const r = el(box, 'div', 'eq-band-row');
            r.dataset.point = i;
            r.addEventListener('focusin', () => graph.select(i));
            el(r, 'span', 'band-num', i + 1).style.background = BAND_COLORS[i];
            const inputs = POINT_COLUMNS.slice(0, full ? 3 : 1).map(([k, label, min, max]) =>
                [k, number(r, 0, [min, max, 0.5], 'dB', `${label} of point ${i + 1}`, (x) => { set(i, { [k]: x }); graph.markDirty(); }, true)]);
            if (full) {
                const del = button(r, '×', () => remove(i), 'btn-del');
                del.setAttribute('aria-label', `Remove point ${i + 1}`);
                del.disabled = shown.length < 2;
            }
            rows[i] = () => { const p = points()[i]; for (const [k, f] of inputs) if (f !== document.activeElement) f.value = Math.round(p[k] * 10) / 10; };
            rows[i]();
        }
        if (full) button(el(box, 'div', 'eq-actions'), 'Add point', add).disabled = shown.length === slots.length;
        mark(graph.selected);
    }
    if (points()[ctx.ui.point]?.enabled) graph.select(ctx.ui.point);
    list();

    const row = (parent, p) => slider(parent, p, () => v[p[0]] === undefined ? undefined : v[p[0]] / (p[6] ?? 1), (x) => { send(p[0], x, p[6]); graph.markDirty(); });
    const ratios = [row(body, [1, 'Ratio below', 0.1, 10, 0.1, ':1', 100]), row(body, [2, 'Ratio above', 1, 100, 0.1, ':1', 100, 1])];
    const TIME = [0.01, 5000, 0.01, 'ms', 1, 0.01], GAIN_TIME = [0, ...TIME.slice(1)];
    if (full) select(body, 'Detector', ['Peak', 'RMS'], () => v[0x10], (x) => { send(0x10, x); times(); });
    const level = el(body, 'div');
    const times = () => {
        level.textContent = '';
        if (v[0x10]) row(level, [0x11, 'Average time', ...TIME]);
        else for (const [id, label] of [[3, 'Attack'], [4, 'Release']]) row(level, full ? [id, label, ...TIME] : [id, label, 1, 2000, 1, 'ms']);
    };
    times();
    if (full) for (const p of [[0x12, 'Gain attack', ...GAIN_TIME], [0x13, 'Gain release', ...GAIN_TIME], [0x14, 'Make-up gain', -24, 24, 0.1, 'dB']]) row(body, p);
    row(body, [6, 'Lookahead', 0, 10, 0.1, 'ms']);
    return {
        destroy: () => graph.destroy(),
        meter(d) { const env = leToFloat(d, 0), g = leToFloat(d, 4); show([g]); graph.show(20 * Math.log10(Math.max(env, 1e-9)), g); }
    };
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
        newTypes: ctx.model.graph?.canSlope, key: () => `${ctx.id} ${now}`,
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

// ─── Mixer ───────────────────────────────────────────────────────────────────

/** inputs: [{ pin, name of what feeds it }]. get(pin): its wire in the graph. set(pin, { gain } | { invert } | { off } | { early }) */
function mixer(body, inputs, get, set) {
    const { min, max } = cliTables.MIX_PARAMS.gain, paints = [];
    if (!inputs.length) el(body, 'p', 'hint', 'No input connected');
    for (const { pin, name } of inputs) {
        const part = el(body, 'section', 'mix-input'), of = (what) => () => get(pin)?.[what];
        el(part, 'h3', '', `Input ${pin + 1}: ${name}`);
        paints.push(toggle(part, 'On', () => !of('off')(), (on) => set(pin, { off: on ? 0 : 1 })),
                    slider(part, [0, 'Gain', min, max, 0.1, 'dB'], of('gain'), (v) => set(pin, { gain: Math.round(v * 256) / 256 })),
                    toggle(part, 'Phase invert', () => !!of('invert')(), (on) => set(pin, { invert: on ? 1 : 0 })),
                    toggle(part, 'Sync delay', () => !of('early')(), (on) => set(pin, { early: on ? 0 : 1 })));
    }
    return { refresh: () => paints.forEach(paint => paint()) };
}

// ─── Entry ───────────────────────────────────────────────────────────────────

function panelOf(body, ctx) {
    switch (ctx.type) {
        case TYPE.VOLUME:
            if (ctx.id === MODULE.MMPARAMGAIN) { el(body, 'p', 'hint', 'Set on the device'); return {}; }
            plainParams(body, ctx, volumeParams(ctx.id));
            return {};
        case TYPE.EQ:
            return eqPanel(body, ctx, [{ key: 'm', frame: eqFrame(ctx.id) }], { steep: true, ...(ctx.id === MODULE.PRE_EQ && { fixedGain: true, count: 3 }) });
        case TYPE.LEFTRIGHT_EQ:
            return eqPanel(body, ctx, [{ key: 'm', label: 'Left', color: '#64ffda', frame: eqFrame(ctx.id) },
                                       { key: 'r', label: 'Right', color: '#ffa06b', frame: eqFrame(ctx.id, 0x80) }], { steep: true });
        case TYPE.COMPANDER:    return companderPanel(body, ctx);
        case TYPE.DYNAMIC_BASS: return dynBassPanel(body, ctx);
        case TYPE.BASS_ENHANCER: return bassEnhancerPanel(body, ctx);
        case TYPE.LIMITER:      return limiterPanel(body, ctx);
        case TYPE.LOUDNESS:     return loudnessPanel(body, ctx);
        case TYPE.LEVELER:      return levelerPanel(body, ctx);
        case TYPE.CROSSOVER:    return crossoverPanel(body, ctx);
        case TYPE.OLD_CROSSOVER: return oldCrossoverPanel(body, ctx);
        case TYPE.DYNAMIC_EQ:   return dynEqPanel(body, ctx);
        case TYPE.ISF:          return isfPanel(body, ctx);
        case TYPE.DRC:          return drcPanel(body, ctx);
        case TYPE.DC_BLOCKER:
        case TYPE.DELAY:
        case TYPE.STEREO_WIDTH:
            plainParams(body, ctx, PLAIN[ctx.type]);
            return {};
        case TYPE.EXCITER:                              // older firmware does not report the last one
            plainParams(body, ctx, PLAIN[ctx.type].filter(([id]) => id < 3 || ctx.model.flat[ctx.id]?.[id] !== undefined));
            return {};
        default:
            el(body, 'p', 'hint', 'This app does not know this block');
            return {};
    }
}

/** The form of the filters, for a block that has reported one: below the graph of an EQ, or at the end. */
function filterRow(body, ctx) {
    const flat = ctx.model.flat[ctx.id];
    if (flat?.[PARAM_FILTER_FORM] === undefined) return;
    const row = select(body, 'Filter', ['Biquad', 'SVF'], () => flat[PARAM_FILTER_FORM], (v) => {
        flat[PARAM_FILTER_FORM] = v;
        ctx.send(`${ctx.id}:p${PARAM_FILTER_FORM}`, buildSetParam(ctx.id, PARAM_FILTER_FORM, v));
    });
    body.insertBefore(row, body.querySelector('.eq-band-list, .xo-bands'));
}

const METERS = { [CMD.REPORT_DYNBASS]: 8, [CMD.REPORT_DYNEQ]: 12, [CMD.REPORT_COMPANDER]: 8, [CMD.REPORT_DRC]: 16, [CMD.REPORT_BASSENH]: 8, [CMD.REPORT_LIMITER]: 8, [CMD.REPORT_LOUDNESS]: 16, [CMD.REPORT_LEVELER]: 8 };      // shortest payload

function build(body, ctx) {
    const p = panelOf(body, ctx), isf = ctx.type === TYPE.ISF;
    filterRow(body, ctx);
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

return { build, mixer };
})();

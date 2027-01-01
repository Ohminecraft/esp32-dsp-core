/**
 * @file eq-graph.js
 * @brief Interactive EQ frequency response graph — Canvas-based
 *
 * Log frequency axis (20 Hz – 20 kHz), ±3 to ±48 dB: chosen above the axis, one choice for all graphs, kept in this browser.
 * Bands are dragged by their nodes, the wheel sets Q or ripple, a double click adds a band or sets the gain of one to 0. A band beyond
 * the range is an arrow at the edge, a band of a type without a gain stays at 0 dB. What the graph shows and edits comes from a view, so it works for any EQ of any block:
 *
 *   view.bands()       band slots that are edited here: see eq-types.js, every slot filled
 *   view.pregain()     dB
 *   view.curves()      optional, total curves drawn instead of that of bands(): [{ bands, pregain, color, label, style }]
 *                      style: 'main' thick | 'edit' dashed | undefined = in the background
 *   view.key()         optional, the same for a graph that takes the place of this one: its curves glide from here to there
 *   view.fixedGain     true: only frequency and Q can be changed here
 *   view.onEdit(i)     band i was changed or switched on
 *   view.onSelect(i)   band i was selected, -1: none
 *
 * Curves are cached by their parameters. One rAF loop draws, only when something has changed.
 */

import { computeBandCurve, computeCombinedCurve, freqAtIndex } from './eq-designer.js';
import { eqTypes } from './eq-types.js';

const DSP_SAMPLE_RATE = 96000;
const FREQ_MIN = 20;
const FREQ_MAX = 20000;
const BAND_DB_MAX = 24;
const DB_RANGES = { 3: 1, 6: 2, 12: 3, 18: 6, 24: 6, 36: 12, 48: 12 };      // ± what is shown -> distance of the lines
const DB_RANGE_KEY = 'dspEqRange';
const NODE_REACH = 15;                      // px, how far from its node a band can be taken
const NUM_POINTS = 512;
const GLIDE_MS = 200, GONE_MS = 1500;       // a panel is built again when settings were loaded: so long after the old one the curves glide

const FREQ_MARKERS = [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000];
const FREQ_LABELS = ['20', '50', '100', '200', '500', '1k', '2k', '5k', '10k', '20k'];

let dbRange = 24;
try { const kept = Number(localStorage.getItem(DB_RANGE_KEY)); if (DB_RANGES[kept]) dbRange = kept; } catch (e) { /* nothing kept */ }

const COLORS = {
    bg: '#1a1a2e',
    gridLine: 'rgba(255, 255, 255, 0.06)',
    gridLabel: 'rgba(255, 255, 255, 0.35)',
    zeroLine: 'rgba(16, 185, 129, 0.2)',
    combined: '#10b981',
    nodeNormal: '#8892b0',
    nodeHover: '#ccd6f6'
};

export const BAND_COLORS = [
    '#ff6b6b', '#ffa06b', '#ffd93d', '#6bcb77',
    '#4ecdc4', '#45b7d1', '#96c4ff', '#a78bfa',
    '#f472b6', '#fb923c'
];

let goneGraph = null;                       // the graph that was destroyed last: { key, at: time, shown, dots }

const eqBandKey = (b) => `${eqTypes.byteOf(b)}|${b.freq}|${b.gain}|${eqTypes.qOf(b)}`;
const eqNodeDb = (b) => eqTypes.has(b.type, 'gain') ? b.gain : 0;

export class EQGraph {
    constructor(canvas, view) {
        this.canvas = canvas;
        this.view = view;
        this.ctx = canvas.getContext('2d');
        this.dpr = window.devicePixelRatio || 1;
        this.pad = { left: 40, right: 14, top: 28, bottom: 28 };

        this.dragBand = -1;
        this.hoverBand = -1;
        this.selectedBand = -1;

        this._dirty = true;
        this._cache = new Map();        // what it belongs to -> { key, curve }
        this._xLut = null;              // x position of every point of a curve
        this._shown = new Map();        // what it belongs to -> curve as it was drawn
        this._dots = [];                // band -> { freq, gain } as it was drawn
        const from = goneGraph;
        this._glide = from && from.key === view.key?.() && performance.now() - from.at < GONE_MS && !matchMedia('(prefers-reduced-motion: reduce)').matches ? { ...from, at: undefined } : null;
        this._addRange();
        this._listen();
        this._resize();
        const loop = () => {
            this._draw();
            this._raf = requestAnimationFrame(loop);
        };
        loop();
    }

    _draw() {
        if (!this._dirty) return;
        this._dirty = false;
        try { this._render(); } catch (e) { console.warn('EQGraph render error:', e); }
    }

    /** Redraw after the data of the view has changed. */
    markDirty() { this._dirty = true; }

    selectBand(index) {
        if (index === this.selectedBand) return;
        this.selectedBand = index;
        this.markDirty();
        this.view.onSelect?.(index);
    }

    destroy() {
        cancelAnimationFrame(this._raf);
        goneGraph = { key: this.view.key?.(), at: performance.now(), shown: this._shown, dots: this._dots };
        this._observer.disconnect();
        this._listeners.forEach(([target, name, fn]) => target.removeEventListener(name, fn));
    }

    _addRange() {
        const s = document.createElement('select');
        s.className = 'eq-range';
        s.title = 'Gain range';
        s.setAttribute('aria-label', 'Gain range');
        for (const db of Object.keys(DB_RANGES)) s.add(new Option(`±${db} dB`, db));
        s.value = dbRange;
        s.addEventListener('change', () => {
            dbRange = Number(s.value);
            try { localStorage.setItem(DB_RANGE_KEY, dbRange); } catch (e) { /* until the page is closed */ }
            this.markDirty();
        });
        this.canvas.parentElement.appendChild(s);
    }

    // ─── Coordinates ─────────────────────────────────────────────

    get gx() { return this.pad.left; }
    get gy() { return this.pad.top; }
    get gw() { return this.canvas.width / this.dpr - this.pad.left - this.pad.right; }
    get gh() { return this.canvas.height / this.dpr - this.pad.top - this.pad.bottom; }

    freqToX(freq) { return this.gx + Math.log10(freq / FREQ_MIN) / Math.log10(FREQ_MAX / FREQ_MIN) * this.gw; }
    xToFreq(x)    { return FREQ_MIN * Math.pow(FREQ_MAX / FREQ_MIN, (x - this.gx) / this.gw); }
    dbToY(db)     { return this.gy + (1 - db / dbRange) / 2 * this.gh; }
    yToDb(y)      { return (1 - (y - this.gy) / this.gh * 2) * dbRange; }
    nodeY(db)     { return Math.max(this.gy, Math.min(this.gy + this.gh, this.dbToY(db))); }
    /** Gain of a band whose node is put at y. */
    gainAt(y)     { const max = Math.min(dbRange, BAND_DB_MAX); return Math.round(Math.max(-max, Math.min(max, this.yToDb(y))) * 10) / 10; }

    // ─── Rendering ───────────────────────────────────────────────

    _render() {
        const w = this.canvas.width / this.dpr, h = this.canvas.height / this.dpr;
        if (w < 10 || h < 10) return;
        if (!this._xLut) this._xLut = Float32Array.from({ length: NUM_POINTS }, (_, i) => this.freqToX(freqAtIndex(i, NUM_POINTS)));

        if (this._glide) {
            const now = performance.now(), t = (now - (this._glide.at ??= now)) / GLIDE_MS;
            if (t < 1) { this._way = 1 - (1 - t) ** 3; this._dirty = true; } else this._glide = null;
        }
        const ctx = this.ctx;
        ctx.save();
        ctx.fillStyle = COLORS.bg;
        ctx.fillRect(0, 0, w, h);
        this._drawGrid(ctx);
        const curves = this.view.curves?.();
        curves?.forEach((c, i) => this._drawTotal(ctx, `curve${i}`, c));
        this._drawBands(ctx);
        if (!curves) this._drawTotal(ctx, 'total', { bands: this.view.bands(), pregain: this.view.pregain(), color: COLORS.combined, style: 'main' });
        this._drawNodes(ctx);
        if (curves) this._drawLegend(ctx, curves);
        ctx.restore();
    }

    _curve(owner, key, compute) {
        const have = this._cache.get(owner);
        if (have?.key === key) return have.curve;
        const curve = compute();
        this._cache.set(owner, { key, curve });
        return curve;
    }

    /** A curve on its way from the graph before. */
    _onWay(owner, curve) {
        const from = this._glide?.shown.get(owner), now = from ? curve.map((v, i) => from[i] + (v - from[i]) * this._way) : curve;
        this._shown.set(owner, now);
        return now;
    }

    _trace(ctx, curve) {
        for (let i = 0; i < NUM_POINTS; i++) {
            if (i === 0) ctx.moveTo(this._xLut[i], this.dbToY(curve[i])); else ctx.lineTo(this._xLut[i], this.dbToY(curve[i]));
        }
    }

    _drawTotal(ctx, owner, { bands, pregain, color, style }) {
        const on = bands.filter(b => b && b.enabled);
        const curve = this._onWay(owner, this._curve(owner, [pregain, ...on.map(eqBandKey)].join(), () => computeCombinedCurve(on, DSP_SAMPLE_RATE, NUM_POINTS, pregain || 0)));
        const zeroY = this.dbToY(0);
        ctx.save();
        ctx.beginPath();
        ctx.rect(this.gx, this.gy, this.gw, this.gh);
        ctx.clip();
        if (style !== 'edit') {
            ctx.beginPath();
            this._trace(ctx, curve);
            ctx.lineTo(this.gx + this.gw, zeroY);
            ctx.lineTo(this.gx, zeroY);
            ctx.closePath();
            ctx.fillStyle = `${color}${style === 'main' ? '18' : '08'}`;
            ctx.fill();
        }
        ctx.beginPath();
        this._trace(ctx, curve);
        ctx.strokeStyle = style ? color : `${color}66`;
        ctx.lineWidth = style === 'main' ? 2.5 : style === 'edit' ? 2 : 1.5;
        ctx.setLineDash(style === 'main' ? [] : style === 'edit' ? [4, 3] : [6, 4]);
        ctx.stroke();
        ctx.restore();
    }

    _drawLegend(ctx, curves) {
        ctx.font = '10px Inter, sans-serif';
        ctx.textAlign = 'left';
        let x = this.gx + 32;                   // beside the choice of the range
        for (const c of curves) {
            const text = ctx.measureText(c.label).width + 14;
            if (x + text > this.gx + this.gw) break;
            ctx.fillStyle = c.style ? c.color : `${c.color}99`;
            ctx.fillRect(x, this.gy - 16, 10, 3);
            ctx.fillText(c.label, x + 14, this.gy - 12);
            x += text + 12;
        }
    }

    _drawGrid(ctx) {
        ctx.font = '11px "Inter", sans-serif';
        ctx.lineWidth = 1;
        FREQ_MARKERS.forEach((f, i) => {
            const x = this.freqToX(f);
            ctx.strokeStyle = COLORS.gridLine;
            ctx.beginPath();
            ctx.moveTo(x, this.gy);
            ctx.lineTo(x, this.gy + this.gh);
            ctx.stroke();
            ctx.fillStyle = COLORS.gridLabel;
            ctx.textAlign = 'center';
            ctx.fillText(FREQ_LABELS[i], x, this.gy + this.gh + 16);
        });
        for (let db = -dbRange; db <= dbRange; db += DB_RANGES[dbRange]) {
            const y = this.dbToY(db);
            ctx.strokeStyle = db === 0 ? COLORS.zeroLine : COLORS.gridLine;
            ctx.lineWidth = db === 0 ? 1.5 : 1;
            ctx.beginPath();
            ctx.moveTo(this.gx, y);
            ctx.lineTo(this.gx + this.gw, y);
            ctx.stroke();
            ctx.fillStyle = COLORS.gridLabel;
            ctx.textAlign = 'right';
            ctx.fillText(`${db > 0 ? '+' : ''}${db}`, this.gx - 8, y + 4);
        }
        ctx.strokeStyle = 'rgba(255,255,255, 0.1)';
        ctx.lineWidth = 1;
        ctx.strokeRect(this.gx, this.gy, this.gw, this.gh);
    }

    _drawBands(ctx) {
        ctx.save();
        ctx.beginPath();
        ctx.rect(this.gx, this.gy, this.gw, this.gh);
        ctx.clip();
        this.view.bands().forEach((band, i) => {
            if (!band.enabled) return;
            const curve = this._onWay(`band${i}`, this._curve(`band${i}`, eqBandKey(band), () => computeBandCurve(band, DSP_SAMPLE_RATE, NUM_POINTS)));
            const color = BAND_COLORS[i % BAND_COLORS.length];
            ctx.strokeStyle = i === this.selectedBand ? color : `${color}44`;
            ctx.lineWidth   = i === this.selectedBand ? 1.5 : 1;
            ctx.beginPath();
            this._trace(ctx, curve);
            ctx.stroke();
        });
        ctx.restore();
    }

    _drawNodes(ctx) {
        ctx.font = 'bold 9px Inter, sans-serif';
        ctx.textAlign = 'center';
        this._dots = this.view.bands().map((b, i) => {
            const from = this._glide?.dots[i];
            return !b.enabled ? null : !from ? { freq: b.freq, gain: eqNodeDb(b) } : { freq: from.freq * (b.freq / from.freq) ** this._way, gain: from.gain + (eqNodeDb(b) - from.gain) * this._way };
        });
        this._dots.forEach((band, i) => {
            if (!band) return;
            const x = this.freqToX(band.freq), y = this.nodeY(band.gain), beyond = Math.abs(band.gain) > dbRange ? Math.sign(band.gain) : 0;
            const color = BAND_COLORS[i % BAND_COLORS.length], selected = i === this.selectedBand;
            if (selected) { ctx.shadowColor = color; ctx.shadowBlur = 16; }
            ctx.beginPath();
            if (beyond) {
                ctx.moveTo(x, y - 8 * beyond);
                ctx.lineTo(x + 8, y + 6 * beyond);
                ctx.lineTo(x - 8, y + 6 * beyond);
                ctx.closePath();
            } else ctx.arc(x, y, 7, 0, 2 * Math.PI);
            ctx.fillStyle = selected ? color : (i === this.hoverBand ? COLORS.nodeHover : COLORS.nodeNormal);
            ctx.fill();
            ctx.strokeStyle = color;
            ctx.lineWidth = 2;
            ctx.stroke();
            ctx.shadowColor = 'transparent';
            ctx.shadowBlur = 0;
            ctx.fillStyle = selected ? '#fff' : 'rgba(255,255,255,0.6)';
            ctx.fillText(i + 1, x, y - 12);
        });
    }

    // ─── Mouse and touch ─────────────────────────────────────────

    _listen() {
        this._listeners = [];
        const on = (target, name, fn, opts) => { target.addEventListener(name, fn, opts); this._listeners.push([target, name, fn]); };
        const c = this.canvas;
        on(c, 'mousedown',  (e) => this._down(e));
        on(c, 'mousemove',  (e) => this._move(e));
        on(c, 'mouseup',    () => this._up());
        on(c, 'mouseleave', () => { this.hoverBand = -1; this._up(); this.markDirty(); });
        on(c, 'wheel',      (e) => this._wheel(e), { passive: false });
        on(c, 'dblclick',   (e) => this._double(e));
        let lastTap = 0;
        on(c, 'touchstart', (e) => {
            if (!e.touches.length) return;
            const now = Date.now();
            if (now - lastTap < 300) { this._double(e.touches[0]); e.preventDefault(); }
            else { this._down(e.touches[0]); if (this.dragBand >= 0) e.preventDefault(); }        // no band there: the page scrolls
            lastTap = now;
        }, { passive: false });
        on(c, 'touchmove', (e) => {
            if (this.dragBand >= 0) e.preventDefault();
            if (e.touches.length) this._move(e.touches[0]);
        }, { passive: false });
        on(c, 'touchend',    (e) => { if (this.dragBand >= 0) e.preventDefault(); this._up(); }, { passive: false });
        on(c, 'touchcancel', () => this._up());
        this._observer = new ResizeObserver(() => this._resize());
        this._observer.observe(c.parentElement);
        on(window, 'resize', () => this._resize());
    }

    _pos(e) {
        const r = this.canvas.getBoundingClientRect();
        return { x: e.clientX - r.left, y: e.clientY - r.top };
    }

    _bandAt(x, y) {
        let closest = -1, min = NODE_REACH;
        this.view.bands().forEach((b, i) => {
            if (!b.enabled) return;
            const dist = Math.hypot(x - this.freqToX(b.freq), y - this.nodeY(eqNodeDb(b)));
            if (dist < min) { min = dist; closest = i; }
        });
        return closest;
    }

    _down(e) {
        const { x, y } = this._pos(e);
        this._glide = null;                     // what is taken is at its place
        this.dragBand = this._bandAt(x, y);
        this.selectBand(this.dragBand);
        if (this.dragBand < 0) return;
        const band = this.view.bands()[this.dragBand];
        this._taken = { x: x - this.freqToX(band.freq), y: y - this.nodeY(eqNodeDb(band)), gain: band.gain };
        this.canvas.style.cursor = 'grabbing';
    }

    _move(e) {
        const { x, y } = this._pos(e);
        if (this.dragBand >= 0) {
            const from = this._taken, nodeY = y - from.y;           // the node keeps its distance to the pointer
            const freq = Math.round(Math.max(FREQ_MIN, Math.min(FREQ_MAX, this.xToFreq(x - from.x))));
            // beyond the range: the gain stays until the node is clearly moved into the graph
            const stays = Math.abs(from.gain) > dbRange && (nodeY - this.nodeY(from.gain)) * Math.sign(from.gain) < NODE_REACH;
            const gain = stays ? from.gain : this.gainAt(nodeY);
            this._change(this.dragBand, this.view.fixedGain || !eqTypes.has(this.view.bands()[this.dragBand].type, 'gain') ? { freq } : { freq, gain });
            return;
        }
        const band = this._bandAt(x, y);
        if (band !== this.hoverBand) {
            this.hoverBand = band;
            this.canvas.style.cursor = band >= 0 ? 'grab' : 'crosshair';
            this.markDirty();
        }
    }

    _up() {
        this.dragBand = -1;
        this.canvas.style.cursor = this.hoverBand >= 0 ? 'grab' : 'crosshair';
    }

    _wheel(e) {
        const { x, y } = this._pos(e);
        const i = this.view.bands()[this.selectedBand]?.enabled ? this.selectedBand : this._bandAt(x, y);
        const band = this.view.bands()[i];
        if (!band?.enabled) return;             // the page scrolls
        e.preventDefault();
        const step = (v, max) => Math.max(0.1, Math.min(max, Math.round((v + (e.deltaY > 0 ? -0.1 : 0.1)) * 100) / 100));
        if (eqTypes.has(band.type, 'q')) this._change(i, { q: step(band.q, 20) });
        else if (eqTypes.has(band.type, 'ripple')) this._change(i, { ripple: step(band.ripple, 3) });
    }

    _double(e) {
        const { x, y } = this._pos(e);
        if (this.view.fixedGain) return;
        const band = this._bandAt(x, y);
        if (band >= 0) { if (eqTypes.has(this.view.bands()[band].type, 'gain')) this._change(band, { gain: 0 }); return; }
        if (x < this.gx || x > this.gx + this.gw || y < this.gy || y > this.gy + this.gh) return;
        const slot = this.view.bands().findIndex(b => !b.enabled);
        if (slot < 0) return;
        this._change(slot, { ...eqTypes.empty(), enabled: 1, freq: Math.round(this.xToFreq(x)), gain: this.gainAt(y) });
        this.selectBand(slot);
    }

    _change(i, changes) {
        this._glide = null;
        Object.assign(this.view.bands()[i], changes);
        this.markDirty();
        this.view.onEdit(i);
    }

    // ─── Size ────────────────────────────────────────────────────

    _resize() {
        const r = this.canvas.parentElement?.getBoundingClientRect();
        if (!r || r.width < 10 || r.height < 10) return;
        this.dpr = window.devicePixelRatio || 1;
        this.canvas.width = Math.round(r.width * this.dpr);
        this.canvas.height = Math.round(r.height * this.dpr);
        this.canvas.style.width = `${Math.round(r.width)}px`;
        this.canvas.style.height = `${Math.round(r.height)}px`;
        this.ctx.setTransform(this.dpr, 0, 0, this.dpr, 0, 0);
        this._xLut = null;
        this.markDirty();
        this._draw();                           // a canvas with a new size is empty, and this frame is shown before the loop runs again
    }
}

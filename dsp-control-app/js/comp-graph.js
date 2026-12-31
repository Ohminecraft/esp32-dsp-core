/**
 * @file comp-graph.js
 * @brief Curve of a Compander: input level against output level, with its points to drag.
 *
 * compGraph.gain(curve, level) is the calculation of the firmware (Compander::gainAt). A curve is { points: [{ level, gain, width }]
 * in any order, below, above: ratios, limits: [smallest, largest gain] }.
 *
 * new compGraph.Graph(canvas, view): points are dragged, a double click adds one or puts one back on the 1:1 line, the wheel sets the
 * width of a knee. The two squares at the ends are dragged to set the ratio below the lowest and above the highest point.
 *   view.points()             every slot: [{ enabled, level, gain, width }]
 *   view.below(), above()     ratios            view.makeup()   dB, moves the whole curve
 *   view.limits()             [smallest, largest gain] of the curve, dB
 *   view.fixed                true: older firmware, the curve has one point and that stays on the 1:1 line
 *   view.onPoint(i, changes)  view.onRatio('below' | 'above', ratio)      view.onSelect(i)   -1: none
 */

import { BAND_COLORS } from './eq-graph.js';

export const compGraph = (() => {
const LOW = -90, HIGH = 12;                             // dB. The input ends at 0, the output can go beyond it
const GAIN = [-60, 24], WIDTH = [0, 24], RATIO = { below: [0.1, 10], above: [1, 100] };
const REACH = 15;                                       // px, how far from a point it can be taken
const LIVE_MS = 1500;                                   // the level is not shown any longer without a new one

const clamp = (v, [min, max]) => Math.max(min, Math.min(max, v));
const tenth = (v) => Math.round(v * 10) / 10;

/** Gain in dB at a level, without the make-up gain. */
function gain({ points, below, above, limits }, level) {
    const p = [...points].sort((a, b) => a.level - b.level), n = p.length;
    const slope = [1 / below - 1, ...p.slice(1).map((q, i) => (q.gain - p[i].gain) / Math.max(q.level - p[i].level, 0.01)), 1 / above - 1];
    const half = p.map((q, i) => Math.min(q.width / 2, i ? (q.level - p[i - 1].level) / 2 : Infinity, i + 1 < n ? (p[i + 1].level - q.level) / 2 : Infinity));
    const section = p.filter(q => level > q.level).length, from = p[Math.max(section - 1, 0)];
    let g = from.gain + (level - from.level) * slope[section];
    p.forEach((q, i) => { const inside = half[i] - Math.abs(level - q.level); if (inside > 0) g += (slope[i + 1] - slope[i]) * inside * inside / (4 * half[i]); });
    return clamp(g, limits);
}

/** A ratio as people say it: 4:1, 1:2, or ∞:1 where the output does not rise. */
function ratioText(rise) {
    const short = (r) => String(r >= 10 ? Math.round(r) : tenth(r));
    if (rise <= 0.01) return '∞:1';
    return rise > 1 ? `1:${short(rise)}` : `${short(1 / rise)}:1`;
}

class Graph {
    constructor(canvas, view) {
        this.canvas = canvas;
        this.view = view;
        this.ctx = canvas.getContext('2d');
        this.pad = { left: 40, right: 16, top: 16, bottom: 28 };
        this.selected = -1;
        this.hover = null;                              // { point: i } or { ratio: 'below' | 'above' }
        this.drag = null;
        this.level = null;                              // { in, gain }: where the signal is
        this._listen();
        this._resize();
    }

    /** Redraw after something has changed. */
    markDirty() { this._raf ??= requestAnimationFrame(() => { this._raf = null; this._draw(); }); }

    select(i) {
        if (i === this.selected) return;
        this.selected = i;
        this.markDirty();
        this.view.onSelect?.(i);
    }

    /** Level at the input and the gain it gets, in dB. */
    show(level, g) {
        this.level = { in: level, gain: g };
        clearTimeout(this._timer);
        this._timer = setTimeout(() => { this.level = null; this.markDirty(); }, LIVE_MS);
        this.markDirty();
    }

    destroy() {
        cancelAnimationFrame(this._raf);
        clearTimeout(this._timer);
        this._observer.disconnect();
    }

    // ─── Coordinates ─────────────────────────────────────────────

    get w() { return this.canvas.clientWidth - this.pad.left - this.pad.right; }
    get h() { return this.canvas.clientHeight - this.pad.top - this.pad.bottom; }
    x(db)    { return this.pad.left + (db - LOW) / -LOW * this.w; }
    y(db)    { return this.pad.top + (HIGH - db) / (HIGH - LOW) * this.h; }
    levelAt(x) { return LOW + (x - this.pad.left) / this.w * -LOW; }
    outAt(y)   { return HIGH - (y - this.pad.top) / this.h * (HIGH - LOW); }

    _curve() {
        const points = this.view.points().map((p, i) => ({ ...p, i })).filter(p => p.enabled).sort((a, b) => a.level - b.level);
        return { points, below: this.view.below(), above: this.view.above(), limits: this.view.limits() };
    }
    _out(curve, level) { return level + gain(curve, level) + this.view.makeup(); }
    /** Where a point is drawn: at the edge if it is outside. */
    _at(p) { return [this.x(clamp(p.level, [LOW, 0])), this.y(clamp(p.level + p.gain + this.view.makeup(), [LOW, HIGH]))]; }

    /** Places of the two squares, on the straight part of the curve and inside the graph. */
    _ends(curve) {
        const first = curve.points[0], last = curve.points.at(-1), up = this.view.makeup();
        const start = first.level + first.gain + up, end = last.level + last.gain + up;
        const ends = {};
        if (first.level > LOW + 2 && start > LOW + 1) {
            const level = Math.max(LOW, first.level - (start - LOW) * curve.below);
            ends.below = [this.x(level), this.y(clamp(start - (first.level - level) / curve.below, [LOW, HIGH]))];
        }
        if (last.level < -2 && end < HIGH - 1) {
            const level = Math.min(0, last.level + (HIGH - end) * curve.above);
            ends.above = [this.x(level), this.y(clamp(end + (level - last.level) / curve.above, [LOW, HIGH]))];
        }
        return ends;
    }

    // ─── Rendering ───────────────────────────────────────────────

    _draw() {
        const ctx = this.ctx, W = this.canvas.clientWidth, H = this.canvas.clientHeight;
        if (this.w < 20 || this.h < 20) return;
        const curve = this._curve(), { left, top } = this.pad, right = left + this.w, bottom = top + this.h;
        ctx.fillStyle = '#1a1a2e';
        ctx.fillRect(0, 0, W, H);

        // Grid. Above 0 dB the output is too loud for the DAC
        ctx.fillStyle = 'rgba(239, 68, 68, 0.08)';
        ctx.fillRect(left, top, this.w, this.y(0) - top);
        ctx.font = '11px "Inter", sans-serif';
        ctx.lineWidth = 1;
        const sparse = this.h / (HIGH - LOW) * 10 < 13 ? 20 : 10;
        const line = (x0, y0, x1, y1, color) => { ctx.strokeStyle = color; ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke(); };
        for (let db = LOW; db <= 0; db += 10) {
            const x = this.x(db), y = this.y(db);
            line(x, top, x, bottom, 'rgba(255, 255, 255, 0.06)');
            line(left, y, right, y, db ? 'rgba(255, 255, 255, 0.06)' : 'rgba(239, 68, 68, 0.45)');
            ctx.fillStyle = 'rgba(255, 255, 255, 0.35)';
            ctx.textAlign = 'center';
            if (this.w >= 260 || db % 20 === -10) ctx.fillText(db, x, bottom + 16);
            ctx.textAlign = 'right';
            if (sparse === 10 || db % sparse === 0) ctx.fillText(db, left - 8, y + 4);
        }
        ctx.strokeStyle = 'rgba(255, 255, 255, 0.1)';
        ctx.strokeRect(left, top, this.w, this.h);

        ctx.save();
        ctx.beginPath();
        ctx.rect(left, top, this.w, this.h);
        ctx.clip();
        ctx.setLineDash([4, 4]);
        line(this.x(LOW), this.y(LOW), this.x(0), this.y(0), 'rgba(255, 255, 255, 0.25)');       // 1:1
        ctx.setLineDash([]);
        ctx.beginPath();
        for (let px = 0; px <= this.w; px++) ctx.lineTo(left + px, this.y(this._out(curve, this.levelAt(left + px))));
        ctx.strokeStyle = '#10b981';
        ctx.lineWidth = 2.5;
        ctx.stroke();
        ctx.restore();

        this._drawRatios(ctx, curve);
        if (this.level && this.level.in > LOW) this._drawLevel(ctx);
        const ends = this._ends(curve);
        for (const [k, [x, y]] of Object.entries(ends)) {
            ctx.fillStyle = this.hover?.ratio === k || this.drag?.ratio === k ? '#fff' : '#1a1a2e';
            ctx.strokeStyle = '#10b981';
            ctx.lineWidth = 2;
            ctx.beginPath();
            ctx.rect(x - 5, y - 5, 10, 10);
            ctx.fill();
            ctx.stroke();
        }
        for (const p of curve.points) this._drawPoint(ctx, p);
    }

    _drawPoint(ctx, p) {
        const [x, y] = this._at(p), color = BAND_COLORS[p.i], selected = p.i === this.selected;
        if (selected) { ctx.shadowColor = color; ctx.shadowBlur = 16; }
        ctx.beginPath();
        ctx.arc(x, y, 7, 0, 2 * Math.PI);
        ctx.fillStyle = selected ? color : this.hover?.point === p.i ? '#ccd6f6' : '#8892b0';
        ctx.fill();
        ctx.strokeStyle = color;
        ctx.lineWidth = 2;
        ctx.stroke();
        ctx.shadowColor = 'transparent';
        ctx.shadowBlur = 0;
        ctx.font = 'bold 10px Inter, sans-serif';
        ctx.textAlign = 'center';
        ctx.fillStyle = selected ? '#fff' : 'rgba(255, 255, 255, 0.6)';
        ctx.fillText(p.i + 1, x, y - 12);
        if (this.drag?.point !== p.i) return;
        ctx.textAlign = x > this.pad.left + this.w * 0.6 ? 'right' : 'left';
        ctx.fillStyle = '#fff';
        ctx.fillText(`${tenth(p.level)} → ${tenth(p.level + p.gain + this.view.makeup())} dB`, x + (ctx.textAlign === 'left' ? 14 : -14), Math.min(y + 18, this.pad.top + this.h - 4));
    }

    /** The ratio of every part that is wide enough, beside its middle. */
    _drawRatios(ctx, { points, below, above }) {
        const up = this.view.makeup(), at = [LOW, ...points.map(p => p.level), 0];
        ctx.font = '10px Inter, sans-serif';
        ctx.textAlign = 'left';
        ctx.fillStyle = 'rgba(255, 255, 255, 0.55)';
        for (let i = 0; i + 1 < at.length; i++) {
            const [a, b] = [points[i - 1], points[i]];
            const rise = !a ? 1 / below : !b ? 1 / above : 1 + (b.gain - a.gain) / Math.max(b.level - a.level, 0.01);
            const p = a ?? b, out = (l) => p.level + p.gain + up + (l - p.level) * rise;
            // the part of it that is inside the graph
            const from = Math.max(at[i], rise > 0 ? p.level + (LOW - out(p.level)) / rise : LOW), middle = (from + at[i + 1]) / 2;
            if (this.x(at[i + 1]) - this.x(from) < 44 || out(middle) > HIGH || out(middle) < LOW) continue;
            ctx.fillText(ratioText(rise), Math.min(this.x(middle) + 6, this.pad.left + this.w - 26), Math.min(this.y(out(middle)) + 14, this.pad.top + this.h - 4));
        }
    }

    _drawLevel(ctx) {
        const x = this.x(clamp(this.level.in, [LOW, 0])), y = this.y(clamp(this.level.in + this.level.gain + this.view.makeup(), [LOW, HIGH]));
        ctx.strokeStyle = 'rgba(255, 204, 51, 0.5)';
        ctx.lineWidth = 1;
        ctx.setLineDash([3, 3]);
        ctx.beginPath();
        ctx.moveTo(x, this.pad.top + this.h);
        ctx.lineTo(x, y);
        ctx.lineTo(this.pad.left, y);
        ctx.stroke();
        ctx.setLineDash([]);
        ctx.fillStyle = '#ffcc33';
        ctx.beginPath();
        ctx.arc(x, y, 4, 0, 2 * Math.PI);
        ctx.fill();
    }

    // ─── Mouse and touch ─────────────────────────────────────────

    _listen() {
        const c = this.canvas, on = (name, fn) => c.addEventListener(name, fn, { passive: false });
        on('mousedown',  (e) => { if (e.button === 0) this._down(e); });
        on('mousemove',  (e) => this._move(e));
        on('mouseup',    () => this._up());
        on('mouseleave', () => { this.hover = null; this._up(); });
        on('wheel',      (e) => this._wheel(e));
        on('dblclick',   (e) => this._double(e));
        let lastTap = 0;
        on('touchstart', (e) => {
            const now = Date.now();
            if (now - lastTap < 300) { this._double(e.touches[0]); e.preventDefault(); }
            else { this._down(e.touches[0]); if (this.drag) e.preventDefault(); }                 // nothing there: the page scrolls
            lastTap = now;
        });
        on('touchmove',   (e) => { if (this.drag) { e.preventDefault(); this._move(e.touches[0]); } });
        on('touchend',    (e) => { if (this.drag) e.preventDefault(); this._up(); });
        on('touchcancel', () => this._up());
        this._observer = new ResizeObserver(() => this._resize());
        this._observer.observe(c.parentElement);
    }

    _pos(e) { const r = this.canvas.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; }

    /** What can be taken at a place: a point before a square. */
    _find([x, y]) {
        const curve = this._curve(), near = (list) => list.map(([what, [px, py]]) => ({ what, d: Math.hypot(px - x, py - y) })).filter(f => f.d < REACH).sort((a, b) => a.d - b.d)[0]?.what;
        return near(curve.points.map(p => [{ point: p.i }, this._at(p)])) ?? near(Object.entries(this._ends(curve)).map(([k, at]) => [{ ratio: k }, at])) ?? null;
    }

    _down(e) {
        const pos = this._pos(e), what = this._find(pos);
        this.select(what?.point ?? -1);
        this.drag = what && { ...what, from: pos };
        if (what?.point !== undefined) { const [x, y] = this._at(this.view.points()[what.point]); this.drag.off = [pos[0] - x, pos[1] - y]; }
        this.canvas.style.cursor = what ? 'grabbing' : 'crosshair';
        this.markDirty();
    }

    _move(e) {
        const pos = this._pos(e), d = this.drag;
        if (!d) {
            const what = this._find(pos);
            if (what?.point !== this.hover?.point || what?.ratio !== this.hover?.ratio) { this.hover = what; this.markDirty(); }
            this.canvas.style.cursor = what ? 'grab' : 'crosshair';
            return;
        }
        if (!d.moved && Math.hypot(pos[0] - d.from[0], pos[1] - d.from[1]) < 2) return;            // only pressed
        d.moved = true;
        if (d.ratio) { this._pull(d.ratio, pos); return; }
        const level = tenth(clamp(this.levelAt(pos[0] - d.off[0]), [LOW, 0]));
        this._change(d.point, this.view.fixed ? { level } : { level, gain: tenth(clamp(this.outAt(pos[1] - d.off[1]) - this.view.makeup() - level, GAIN)) });
    }

    /** A square: the line from its point goes through the pointer. */
    _pull(which, [x, y]) {
        const { points } = this._curve(), p = which === 'below' ? points[0] : points.at(-1), sign = which === 'below' ? -1 : 1;
        const run = Math.max((this.levelAt(x) - p.level) * sign, 0.5), rise = (this.outAt(y) - p.level - p.gain - this.view.makeup()) * sign;
        const r = clamp(rise > 0 ? run / rise : Infinity, RATIO[which]);
        this.view.onRatio(which, r >= 10 ? Math.round(r) : tenth(r));
        this.markDirty();
    }

    _up() {
        this.drag = null;
        this.canvas.style.cursor = this.hover ? 'grab' : 'crosshair';
        this.markDirty();
    }

    _wheel(e) {
        const p = this.view.points(), i = p[this.selected]?.enabled ? this.selected : this._find(this._pos(e))?.point;
        if (i === undefined || this.view.fixed) return;                         // the page scrolls
        e.preventDefault();
        this._change(i, { width: clamp(Math.round(p[i].width * 2) / 2 + (e.deltaY > 0 ? -0.5 : 0.5), WIDTH) });
    }

    _double(e) {
        if (this.view.fixed) return;
        const [x, y] = this._pos(e), at = this._find([x, y]);
        if (at?.point !== undefined) { this._change(at.point, { gain: 0 }); return; }
        if (at || x < this.pad.left || x > this.pad.left + this.w || y < this.pad.top || y > this.pad.top + this.h) return;
        const i = this.view.points().findIndex(p => !p.enabled), level = tenth(this.levelAt(x));
        if (i < 0) return;
        this._change(i, { enabled: 1, level, gain: tenth(clamp(this.outAt(y) - this.view.makeup() - level, GAIN)), width: 0 });
        this.select(i);
    }

    _change(i, changes) { this.view.onPoint(i, changes); this.markDirty(); }

    // ─── Size ────────────────────────────────────────────────────

    _resize() {
        const box = this.canvas.parentElement, w = box.clientWidth, h = box.clientHeight, dpr = window.devicePixelRatio || 1;
        if (w < 10 || h < 10) return;
        Object.assign(this.canvas, { width: Math.round(w * dpr), height: Math.round(h * dpr) });
        Object.assign(this.canvas.style, { width: `${w}px`, height: `${h}px` });
        this.ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
        this._draw();                                   // a canvas with a new size is empty
    }
}

return { gain, ratioText, Graph };
})();

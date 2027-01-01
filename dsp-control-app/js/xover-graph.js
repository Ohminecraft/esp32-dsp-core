/**
 * @file xover-graph.js
 * @brief What the bands of a Crossover let through, and its points to drag.
 *
 * xoverGraph.response(set, freqs) is the calculation of the firmware (Crossover::sections): { bands: [dB at each frequency] for low, mid and
 * high, sum: dB of all of them together }. A set is
 *   ways: 2 or 3, link, freq: [Hz], type: [number of the filter], both for the edges (0 upper end of low, 1 lower end of the next band,
 *   2 upper end of mid, 3 lower end of high), gain: [dB], invert: [0 or 1] for the bands, q: [Q of 24 dB, two of 48 dB per octave]
 *
 * new xoverGraph.Graph(canvas, view): a point is dragged to set its frequency. With link both edges of a point are one.
 *   view.set()             as above
 *   view.onFreq(edge, hz)  the point of an edge was dragged
 */

import { designBiquad } from './eq-designer.js';

export const xoverGraph = (() => {
const FS = 96000;                                       // as the graph of an EQ: what the device plays at is not known here
const LOW = 20, HIGH = 20000, FLOOR = -48;              // Hz, Hz, dB
const REACH = 15;                                       // px, how far from a point it can be taken
const COLORS = ['#ffa06b', '#64ffda', '#8ab4ff'], NAMES = ['Low', 'Mid', 'High'];
const LINKWITZ = 2;                                     // up to this number a filter is a Linkwitz-Riley
const SILENT = -200;

const clamp = (v, min, max) => Math.max(min, Math.min(max, v));
const isThree = (s) => s.ways === 3;
/** The edges that a set has. */
const edgesOf = (s) => isThree(s) ? [0, 1, 2, 3] : [0, 1];
const bandsOf = (s) => isThree(s) ? [0, 1, 2] : [0, 2];

// ─── Calculation ─────────────────────────────────────────────────────────────

/** First order: kind 'low', 'high' or 'all'. */
function first(kind, f) {
    const k = Math.tan(Math.PI * f / FS), a1 = (k - 1) / (k + 1);
    const [b0, b1] = { low: [k / (1 + k), k / (1 + k)], high: [1 / (1 + k), -1 / (1 + k)], all: [a1, 1] }[kind];
    return { b0, b1, b2: 0, a1, a2: 0 };
}
const lowPass = (f, q) => designBiquad(3, f, q, 0, FS), highPass = (f, q) => designBiquad(4, f, q, 0, FS);
function allPass(f, q) {
    const { a1, a2 } = lowPass(f, q);
    return { b0: a2, b1: a1, b2: 1, a1, a2 };
}

/** The filters that a band goes through. */
function sections(s, band) {
    const out = [], [q4, q8a, q8b] = s.q;
    const filter = (edge, high) => {
        const f = s.freq[edge], pass = high ? highPass : lowPass;
        const scaled = (by) => FS / Math.PI * Math.atan((high ? 1 / by : by) * Math.tan(Math.PI * f / FS));
        out.push(...[() => [pass(f, 0.5)], () => [pass(f, q4), pass(f, q4)], () => [pass(f, q8a), pass(f, q8b), pass(f, q8a), pass(f, q8b)],
                     () => [pass(f, 0.70711)], () => [first(high ? 'high' : 'low', f), pass(f, 1)], () => [pass(f, 0.5412), pass(f, 1.30656)],
                     () => [pass(scaled(1.27202), 0.57735)], () => [pass(scaled(1.43017), 0.52194), pass(scaled(1.60336), 0.80554)]][s.type[edge]]());
    };
    const both = (edge) => { const f = s.freq[edge]; out.push(...[() => [first('all', f)], () => [allPass(f, q4)], () => [allPass(f, q8a), allPass(f, q8b)]][s.type[edge]]()); };
    const three = isThree(s), flat = three && s.link && s.type[2] <= LINKWITZ;
    if (band === 0) { filter(0, false); if (flat) both(2); }
    else if (band === 1) { filter(1, true); filter(2, false); }
    else { if (!three || flat) filter(1, true); if (three) filter(3, true); }
    return out;
}

function response(s, freqs) {
    const there = bandsOf(s), dB = (re, im) => Math.max(SILENT, 10 * Math.log10(re * re + im * im));
    const filters = [0, 1, 2].map(band => there.includes(band) ? sections(s, band) : []);
    const factor = [0, 1, 2].map(band => there.includes(band) ? (s.invert[band] ? -1 : 1) * 10 ** (s.gain[band] / 20) : 0);
    const bands = [0, 1, 2].map(() => []), sum = [];
    for (const f of freqs) {
        const w = 2 * Math.PI * f / FS, [c1, s1, c2, s2] = [Math.cos(w), Math.sin(w), Math.cos(2 * w), Math.sin(2 * w)];
        let all = [0, 0];
        for (const band of [0, 1, 2]) {
            let re = factor[band], im = 0;
            for (const h of filters[band]) {
                const nr = h.b0 + h.b1 * c1 + h.b2 * c2, ni = -h.b1 * s1 - h.b2 * s2, dr = 1 + h.a1 * c1 + h.a2 * c2, di = -h.a1 * s1 - h.a2 * s2, d = dr * dr + di * di;
                const hr = (nr * dr + ni * di) / d, hi = (ni * dr - nr * di) / d;
                [re, im] = [re * hr - im * hi, re * hi + im * hr];
            }
            bands[band].push(dB(re, im));
            all = [all[0] + re, all[1] + im];
        }
        sum.push(dB(...all));
    }
    return { bands, sum };
}

// ─── Graph ───────────────────────────────────────────────────────────────────

class Graph {
    constructor(canvas, view) {
        this.canvas = canvas;
        this.view = view;
        this.ctx = canvas.getContext('2d');
        this.pad = { left: 40, right: 16, top: 16, bottom: 28 };
        this.hover = null;                              // edge of a point
        this.drag = null;                               // { edge, off }
        this._listen();
        this._resize();
    }

    markDirty() { this._raf ??= requestAnimationFrame(() => { this._raf = null; this._draw(); }); }
    destroy() { cancelAnimationFrame(this._raf); this._observer.disconnect(); }

    get w() { return this.canvas.clientWidth - this.pad.left - this.pad.right; }
    get h() { return this.canvas.clientHeight - this.pad.top - this.pad.bottom; }
    /** dB at the upper edge: more than usual for a band that is raised. */
    get top() { const s = this.view.set(); return Math.max(12, 6 * Math.ceil(Math.max(...bandsOf(s).map(b => s.gain[b])) / 6) + 6); }
    x(f)     { return this.pad.left + Math.log(f / LOW) / Math.log(HIGH / LOW) * this.w; }
    y(db)    { return this.pad.top + (this.top - db) / (this.top - FLOOR) * this.h; }
    freqAt(x) { return LOW * (HIGH / LOW) ** ((x - this.pad.left) / this.w); }

    /** Where the points are: [{ edge, x, y, color }]. With link one in the middle between two bands. */
    _points() {
        const s = this.view.set(), three = isThree(s), at = (edge) => clamp(s.freq[edge], LOW, HIGH);
        const bandOf = (edge) => edge === 0 ? 0 : edge === 3 || !three ? 2 : 1;
        const level = (edge) => clamp(response(s, [at(edge)]).bands[bandOf(edge)][0], FLOOR, this.top);
        if (!s.link) return edgesOf(s).map(edge => ({ edge, x: this.x(at(edge)), y: this.y(level(edge)), color: COLORS[bandOf(edge)] }));
        return (three ? [0, 2] : [0]).map(edge => ({ edge, x: this.x(at(edge)), y: this.y((level(edge) + level(edge + 1)) / 2), color: '#ffffff' }));
    }

    _draw() {
        const ctx = this.ctx, W = this.canvas.clientWidth, H = this.canvas.clientHeight;
        if (this.w < 20 || this.h < 20) return;
        const s = this.view.set(), { left, top } = this.pad, right = left + this.w, bottom = top + this.h;
        ctx.fillStyle = '#1a1a2e';
        ctx.fillRect(0, 0, W, H);

        ctx.font = '11px "Inter", sans-serif';
        ctx.lineWidth = 1;
        const line = (x0, y0, x1, y1, color) => { ctx.strokeStyle = color; ctx.beginPath(); ctx.moveTo(x0, y0); ctx.lineTo(x1, y1); ctx.stroke(); };
        ctx.textAlign = 'right';
        for (let db = Math.floor(this.top / 12) * 12; db >= FLOOR; db -= 12) {
            line(left, this.y(db), right, this.y(db), `rgba(255, 255, 255, ${db ? 0.06 : 0.25})`);
            ctx.fillStyle = 'rgba(255, 255, 255, 0.35)';
            ctx.fillText(db, left - 8, this.y(db) + 4);
        }
        ctx.textAlign = 'center';
        for (const f of [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000]) {
            line(this.x(f), top, this.x(f), bottom, 'rgba(255, 255, 255, 0.06)');
            if (this.w >= 300 || /^[125]0*$/.test(f) && !/^5/.test(f)) ctx.fillText(f < 1000 ? f : `${f / 1000}k`, this.x(f), bottom + 16);
        }
        ctx.strokeStyle = 'rgba(255, 255, 255, 0.1)';
        ctx.strokeRect(left, top, this.w, this.h);

        const n = Math.max(2, Math.ceil(this.w / 2)), freqs = Array.from({ length: n + 1 }, (_, i) => LOW * (HIGH / LOW) ** (i / n)), { bands, sum } = response(s, freqs);
        ctx.save();
        ctx.beginPath();
        ctx.rect(left, top, this.w, this.h);
        ctx.clip();
        const curve = (values, color, width, dash = []) => {
            ctx.beginPath();
            values.forEach((db, i) => ctx.lineTo(left + i / n * this.w, this.y(Math.max(db, FLOOR - 6))));
            Object.assign(ctx, { strokeStyle: color, lineWidth: width });
            ctx.setLineDash(dash);
            ctx.stroke();
            ctx.setLineDash([]);
        };
        for (const band of bandsOf(s)) {
            curve(bands[band], COLORS[band], 2.5);
            ctx.lineTo(right, bottom + 20);
            ctx.lineTo(left, bottom + 20);
            ctx.globalAlpha = 0.12;
            ctx.fillStyle = COLORS[band];
            ctx.fill();
            ctx.globalAlpha = 1;
        }
        curve(sum, 'rgba(255, 255, 255, 0.75)', 1.5, [5, 4]);
        ctx.restore();

        // Names: in the middle of each band, and what the dashed line is
        const edge = (e) => this.x(clamp(s.freq[e], LOW, HIGH)), three = isThree(s);
        const middle = { 0: (left + edge(0)) / 2, 1: (edge(1) + edge(2)) / 2, 2: (edge(three ? 3 : 1) + right) / 2 };
        ctx.font = 'bold 11px Inter, sans-serif';
        ctx.textAlign = 'center';
        for (const band of bandsOf(s)) {
            ctx.fillStyle = COLORS[band];
            ctx.fillText(NAMES[band], clamp(middle[band], left + 16, right - 16), bottom - 8);
        }
        ctx.font = '10px Inter, sans-serif';
        ctx.textAlign = 'right';
        ctx.fillStyle = 'rgba(255, 255, 255, 0.55)';
        ctx.fillText('Sum', right - 6, top + 13);
        ctx.setLineDash([5, 4]);
        line(right - 52, top + 9.5, right - 31, top + 9.5, 'rgba(255, 255, 255, 0.75)');
        ctx.setLineDash([]);

        for (const p of this._points()) this._drawPoint(ctx, p, s);
    }

    _drawPoint(ctx, { edge, x, y, color }, s) {
        const held = this.drag?.edge === edge;
        if (held) { ctx.shadowColor = color; ctx.shadowBlur = 16; }
        ctx.beginPath();
        ctx.arc(x, y, 7, 0, 2 * Math.PI);
        ctx.fillStyle = held ? color : this.hover === edge ? '#ccd6f6' : '#8892b0';
        ctx.fill();
        ctx.strokeStyle = color;
        ctx.lineWidth = 2;
        ctx.stroke();
        ctx.shadowColor = 'transparent';
        ctx.shadowBlur = 0;
        if (!held) return;
        ctx.font = 'bold 11px Inter, sans-serif';
        ctx.textAlign = x > this.pad.left + this.w * 0.6 ? 'right' : 'left';
        ctx.fillStyle = '#fff';
        ctx.fillText(`${s.freq[edge]} Hz`, x + (ctx.textAlign === 'left' ? 14 : -14), y + 4);
    }

    _listen() {
        const c = this.canvas, on = (name, fn) => c.addEventListener(name, fn, { passive: false });
        on('mousedown',   (e) => { if (e.button === 0) this._down(e); });
        on('mousemove',   (e) => this._move(e));
        on('mouseup',     () => this._up());
        on('mouseleave',  () => { this.hover = null; this._up(); });
        on('touchstart',  (e) => { this._down(e.touches[0]); if (this.drag) e.preventDefault(); });             // nothing there: the page scrolls
        on('touchmove',   (e) => { if (this.drag) { e.preventDefault(); this._move(e.touches[0]); } });
        on('touchend',    (e) => { if (this.drag) e.preventDefault(); this.hover = null; this._up(); });
        on('touchcancel', () => this._up());
        this._observer = new ResizeObserver(() => this._resize());
        this._observer.observe(c.parentElement);
    }

    _pos(e) { const r = this.canvas.getBoundingClientRect(); return [e.clientX - r.left, e.clientY - r.top]; }
    _find([x, y]) { return this._points().map(p => ({ ...p, d: Math.hypot(p.x - x, p.y - y) })).filter(p => p.d < REACH).sort((a, b) => a.d - b.d)[0]; }

    _down(e) {
        const pos = this._pos(e), p = this._find(pos);
        this.drag = p ? { edge: p.edge, off: pos[0] - p.x, from: pos[0] } : null;
        this.canvas.style.cursor = p ? 'ew-resize' : 'default';
        this.markDirty();
    }

    _move(e) {
        const pos = this._pos(e), d = this.drag;
        if (!d) {
            const edge = this._find(pos)?.edge ?? null;
            if (edge !== this.hover) { this.hover = edge; this.markDirty(); }
            this.canvas.style.cursor = edge === null ? 'default' : 'ew-resize';
            return;
        }
        if (!d.moved && Math.abs(pos[0] - d.from) < 2) return;      // only pressed
        d.moved = true;
        this.view.onFreq(d.edge, Math.round(Number(clamp(this.freqAt(pos[0] - d.off), LOW, HIGH).toPrecision(3))));
        this.markDirty();
    }

    _up() {
        this.drag = null;
        this.canvas.style.cursor = this.hover === null ? 'default' : 'ew-resize';
        this.markDirty();
    }

    _resize() {
        const box = this.canvas.parentElement, w = box.clientWidth, h = box.clientHeight, dpr = window.devicePixelRatio || 1;
        if (w < 10 || h < 10) return;
        Object.assign(this.canvas, { width: Math.round(w * dpr), height: Math.round(h * dpr) });
        Object.assign(this.canvas.style, { width: `${w}px`, height: `${h}px` });
        this.ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
        this._draw();                                   // a canvas with a new size is empty
    }
}

return { response, edgesOf, bandsOf, COLORS, Graph };
})();

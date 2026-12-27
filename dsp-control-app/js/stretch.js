/**
 * @file stretch.js
 * @brief Bars that are dragged to make what is next to them larger or smaller. Arrow keys do it too, a double click gives the
 *        original size back. A size is a CSS variable on the page; without one the style sheet decides. Kept in this browser.
 */

export const stretch = (() => {
const KEY = 'dspSizes', KEY_STEP = 20;
const GROW = {                                          // side of the thing where the bar is -> which way makes it larger
    left:   { x: -1, y: 0, ArrowLeft: 1, ArrowRight: -1 },
    top:    { x: 0, y: -1, ArrowUp: 1, ArrowDown: -1 },
    bottom: { x: 0, y: 1, ArrowDown: 1, ArrowUp: -1 }
};

let sizes = {};                                         // variable -> pixels
try { sizes = JSON.parse(localStorage.getItem(KEY)) || {}; } catch (e) { /* nothing kept */ }

function show(name) {
    const style = document.documentElement.style;
    if (sizes[name] > 0) style.setProperty(name, `${sizes[name]}px`); else style.removeProperty(name);
}
function keep() { try { localStorage.setItem(KEY, JSON.stringify(sizes)); } catch (e) { /* until the page is closed */ } }
Object.keys(sizes).forEach(show);

/**
 * A new bar at the end of `parent`.
 * @param what   () => { name: the CSS variable, side: left | top | bottom, size: now, min, max }, in pixels. Asked every time:
 *               the page may be laid out in another way.
 * @param done   called after the size was changed
 */
function bar(parent, cls, label, what, done = () => {}) {
    const b = document.createElement('div');
    b.className = `sc-stretch ${cls}`;
    b.tabIndex = 0;
    b.setAttribute('role', 'separator');
    b.setAttribute('aria-label', label);
    b.title = 'Drag to resize, double-click for the original size';
    parent.appendChild(b);

    let from = null;                                    // while it is dragged: where that began, and what()
    const set = (w, size) => {
        sizes[w.name] = Math.round(Math.max(w.min, Math.min(w.max, size)));
        show(w.name);
    };
    const end = () => {
        const moved = from?.moved;
        from = null;
        if (moved) { keep(); done(); }
    };
    b.addEventListener('pointerdown', (e) => {
        if (e.button !== 0) return;
        b.setPointerCapture(e.pointerId);
        from = { x: e.clientX, y: e.clientY, ...what() };
    });
    b.addEventListener('pointermove', (e) => {
        if (!from) return;
        const g = GROW[from.side], by = (e.clientX - from.x) * g.x + (e.clientY - from.y) * g.y;
        if (!by && !from.moved) return;
        from.moved = true;
        set(from, from.size + by);
    });
    b.addEventListener('lostpointercapture', end);
    b.addEventListener('dblclick', () => { const { name } = what(); delete sizes[name]; show(name); keep(); done(); });
    b.addEventListener('keydown', (e) => {
        const w = what(), by = GROW[w.side][e.key];
        if (!by) return;
        e.preventDefault();
        set(w, w.size + by * KEY_STEP);
        keep();
        done();
    });
    return b;
}

return { bar };
})();

/**
 * @file chain-edit.js
 * @brief Effects-chain editors: reorder the movable modules of the main chain (Left Right tab) and of the sub chain (Sub Out tab).
 *
 * Protocol (same commands for both chains; the frame's module ID picks the chain: SYSTEM = main, SUB_GAIN 0x10 = sub):
 *   app -> device  SET_CHAIN_ORDER    IDs of the movable slots, each exactly once   (ACK 0 = applied, 1 = refused)
 *   app -> device  GET_CHAIN_ORDER    no payload
 *   device -> app  REPORT_CHAIN_ORDER [headLocked][tailLocked][IDs of the whole chain in order]
 *                  (also sent inside GET_ALL_STATE, so presets that carry their own order update the editors)
 *
 * Main chain locks: MM Param Gain, Pre EQ, Pre Gain (head) and Post Gain (tail). Sub chain lock: Sub Post Gain (tail).
 * The order can only be changed here; the TFT display just follows the main order.
 * Firmware without the feature never sends the report: the editor stays hidden and the order is the default.
 *
 * Self-contained like sub-out.js: initChainEdit({ sendFrame, onMainOrder, onSubOrder }), handleChainFrame(frame),
 * chainSortModules(list), resetChainEdit().
 */

import { CMD, MODULE, buildSetChainOrder, buildGetChainOrder } from './protocol.js';
import { addOutTabView } from './out-tabs.js';

const CHAIN_NAMES = {
    [MODULE.MMPARAMGAIN]: 'MM Param Gain',
    [MODULE.PRE_EQ]: 'Pre EQ (Tone)',
    [MODULE.PRE_GAIN]: 'Pre Gain',
    [MODULE.COMPANDER]: 'Compander',
    [MODULE.EXCITER]: 'Exciter',
    [MODULE.DYNAMIC_BASS]: 'Dynamic Bass',
    [MODULE.VIRTUAL_BASS]: 'Virtual Bass',
    [MODULE.DYNAMIC_EQ]: 'Dynamic EQ',
    [MODULE.ISF_1]: 'ISF 1 EQ',
    [MODULE.ISF_2]: 'ISF 2 EQ',
    [MODULE.EQ_DSP_1]: 'Parametric EQ 1',
    [MODULE.EQ_DSP_2]: 'Parametric EQ 2',
    [MODULE.LEFTRIGHT_EQ]: 'Left / Right EQ',
    [MODULE.DRC]: 'Dynamic Range Compression',
    [MODULE.POST_GAIN]: 'Post Gain',
    [MODULE.SUB_DYNAMIC_BASS]: 'Dynamic Bass',
    [MODULE.SUB_VIRTUAL_BASS]: 'Virtual Bass',
    [MODULE.SUB_EQ]: 'Parametric EQ',
    [MODULE.SUB_DYNAMIC_EQ]: 'Dynamic EQ',
    [MODULE.SUB_DRC]: 'Dynamic Range Compression',
    [MODULE.SUB_GAIN]: 'Post Gain — Sub'
};
const CHAIN_KEEP_KEY = 'dspChainCollapsed_';

// Factory orders (same as DspPipeline::init); modules the firmware does not have are skipped
const CHAIN_DEFS = {
    main: {
        frameModule: MODULE.SYSTEM, tab: 'lr', title: 'Effects chain', drc: MODULE.DRC,
        names: {},
        factory: [MODULE.COMPANDER, MODULE.EXCITER, MODULE.DYNAMIC_BASS, MODULE.VIRTUAL_BASS, MODULE.DYNAMIC_EQ,
                  MODULE.ISF_1, MODULE.ISF_2, MODULE.EQ_DSP_1, MODULE.EQ_DSP_2, MODULE.LEFTRIGHT_EQ, MODULE.DRC]
    },
    sub: {
        frameModule: MODULE.SUB_GAIN, tab: 'sub', title: 'Sub effects chain', drc: MODULE.SUB_DRC,
        names: { [MODULE.ISF_2]: 'ISF EQ' },
        factory: [MODULE.SUB_DYNAMIC_BASS, MODULE.SUB_VIRTUAL_BASS, MODULE.SUB_EQ, MODULE.SUB_DYNAMIC_EQ, MODULE.ISF_2, MODULE.SUB_DRC]
    }
};

const chainEds = {};          // key -> editor
let chainSend = async () => {};
let chainOrderCb = { main: () => {}, sub: () => {} };

// ─── Public API ──────────────────────────────────────────────────────────────

export function initChainEdit(api) {
    chainSend = api.sendFrame;
    chainOrderCb = { main: api.onMainOrder || (() => {}), sub: api.onSubOrder || (() => {}) };
    const main = document.getElementById('main-content');
    const list = document.getElementById('modules-list');
    if (!main || !list) return;
    for (const key of ['main', 'sub']) {
        const ed = chainMakeEditor(key);
        chainEds[key] = ed;
        // the sub editor goes right after the (hidden by default) Sub Out container's start: before #sub-list when it exists
        const anchor = key === 'sub' ? (document.getElementById('sub-list') || null) : list;
        main.insertBefore(ed.root, anchor);
        ed.root.classList.add('chain-absent');
        addOutTabView(ed.def.tab, ed.root);
    }
}

/** Returns true when the frame belonged to a chain editor. */
export function handleChainFrame(frame) {
    if (frame.cmd !== CMD.REPORT_CHAIN_ORDER) return false;
    const ed = frame.moduleId === MODULE.SUB_GAIN ? chainEds.sub : chainEds.main;
    if (!ed) return true;
    const d = Array.from(frame.data || []);
    if (d.length < 2) return true;             // 2 bytes, no IDs: the effect graph is not two plain chains, no order to edit
    ed.st.head = d[0];
    ed.st.tail = d[1];
    ed.st.ids = d.slice(2);
    ed.st.present = ed.st.ids.length > ed.st.head + ed.st.tail;
    chainRender(ed);
    chainOrderCb[ed.key](chainMovable(ed));
    return true;
}

export function resetChainEdit() {
    for (const ed of Object.values(chainEds)) {
        ed.st.present = false; ed.st.head = 0; ed.st.tail = 0; ed.st.ids = [];
        chainRender(ed);
    }
}

/**
 * Sort accordion definitions by the main chain order. Only entries whose module (id, or parentId for the grouped
 * accordions) is a movable module take part; every other entry keeps its index. Stable for grouped accordions.
 */
export function chainSortModules(mods) {
    const ed = chainEds.main;
    if (!ed || !ed.st.present) return mods.slice();
    const pos = new Map(chainMovable(ed).map((id, i) => [id, i]));
    const key = (m) => pos.get(m.parentId !== undefined ? m.parentId : m.id);
    const slots = [], items = [];
    mods.forEach((m, i) => { if (key(m) !== undefined) { slots.push(i); items.push(m); } });
    items.sort((a, b) => key(a) - key(b));    // Array.prototype.sort is stable
    const out = mods.slice();
    slots.forEach((slot, n) => { out[slot] = items[n]; });
    return out;
}

// ─── Internals ───────────────────────────────────────────────────────────────

function chainMovable(ed) { return ed.st.ids.slice(ed.st.head, ed.st.ids.length - ed.st.tail); }
function chainName(ed, id) { return ed.def.names[id] || CHAIN_NAMES[id] || ('Module 0x' + id.toString(16)); }

function chainCollapsedLoad(key) { try { return localStorage.getItem(CHAIN_KEEP_KEY + key) === '1'; } catch (e) { return false; } }
function chainCollapsedSave(key, v) { try { localStorage.setItem(CHAIN_KEEP_KEY + key, v ? '1' : '0'); } catch (e) { /* storage may be blocked */ } }

function chainMakeEditor(key) {
    const def = CHAIN_DEFS[key];
    const ed = { key, def, st: { present: false, head: 0, tail: 0, ids: [] }, dragId: null };
    const root = document.createElement('div');
    root.id = key === 'main' ? 'chain-editor' : 'chain-editor-sub';
    root.className = 'chain-editor';
    const head = document.createElement('div');
    head.className = 'chain-head';
    const fold = document.createElement('button');
    fold.className = 'chain-fold';
    fold.type = 'button';
    fold.title = 'Show / hide the chain';
    const title = document.createElement('span');
    title.className = 'chain-title';
    title.textContent = def.title;
    ed.badge = document.createElement('span');
    ed.badge.className = 'chain-badge';
    const reset = document.createElement('button');
    reset.className = 'btn btn-outline btn-sm chain-reset';
    reset.textContent = 'Factory order';
    reset.title = 'Put the movable modules back in the factory order';
    reset.addEventListener('click', () => { const cur = chainMovable(ed); chainApply(ed, def.factory.filter(id => cur.includes(id))); });
    head.append(fold, title, ed.badge, reset);
    const setFold = (c) => { root.classList.toggle('collapsed', c); fold.textContent = c ? '▸' : '▾'; };
    fold.addEventListener('click', () => { const c = !root.classList.contains('collapsed'); setFold(c); chainCollapsedSave(key, c); });
    title.addEventListener('click', () => fold.click());
    setFold(chainCollapsedLoad(key));
    ed.warn = document.createElement('div');
    ed.warn.className = 'chain-warn';
    ed.warn.style.display = 'none';
    ed.list = document.createElement('div');
    ed.list.className = 'chain-list';
    const hint = document.createElement('div');
    hint.className = 'chain-hint';
    hint.textContent = key === 'main'
        ? 'Drag a module or use ▲ ▼. Signal flows from top to bottom. The order is saved with the preset; the display only shows it.'
        : 'Drag a module or use ▲ ▼. Order of the sub output chain, saved with the preset.';
    root.append(head, ed.warn, ed.list, hint);
    ed.root = root;
    return ed;
}

function chainRow(ed, id, locked, idx, count) {
    const row = document.createElement('div');
    row.className = 'chain-row' + (locked ? ' locked' : '');
    row.dataset.id = id;
    const grip = document.createElement('span');
    grip.className = 'chain-grip';
    grip.textContent = locked ? '🔒' : '⠿';
    const name = document.createElement('span');
    name.className = 'chain-name';
    name.textContent = chainName(ed, id);
    row.append(grip, name);
    if (!locked) {
        row.draggable = true;
        row.classList.toggle('drc', id === ed.def.drc);
        const mk = (txt, title, dis, fn) => {
            const b = document.createElement('button');
            b.className = 'chain-btn'; b.textContent = txt; b.title = title; b.disabled = dis;
            b.addEventListener('click', (e) => { e.stopPropagation(); fn(); });
            return b;
        };
        row.append(mk('▲', 'Move up', idx === 0, () => chainMove(ed, idx, idx - 1)),
                   mk('▼', 'Move down', idx === count - 1, () => chainMove(ed, idx, idx + 1)));
        row.addEventListener('dragstart', (e) => {
            ed.dragId = id; row.classList.add('dragging');
            e.dataTransfer.effectAllowed = 'move'; e.dataTransfer.setData('text/plain', String(id));
        });
        row.addEventListener('dragend', () => { ed.dragId = null; row.classList.remove('dragging'); chainClearOver(ed); });
        row.addEventListener('dragover', (e) => {
            if (ed.dragId === null || ed.dragId === id) return;
            e.preventDefault(); e.dataTransfer.dropEffect = 'move';
            chainClearOver(ed); row.classList.add('over');
        });
        row.addEventListener('drop', (e) => {
            e.preventDefault();
            const from = chainMovable(ed).indexOf(ed.dragId);
            chainClearOver(ed);
            if (from >= 0) chainMove(ed, from, idx);
        });
    }
    return row;
}

function chainClearOver(ed) { ed.list.querySelectorAll('.over').forEach(r => r.classList.remove('over')); }

function chainRender(ed) {
    // out-tabs.js shows the element on its tab only; .chain-absent hides it for firmware without the feature
    ed.root.classList.toggle('chain-absent', !ed.st.present);
    if (!ed.st.present) return;
    const mov = chainMovable(ed);
    ed.list.innerHTML = '';
    ed.st.ids.slice(0, ed.st.head).forEach(id => ed.list.appendChild(chainRow(ed, id, true)));
    mov.forEach((id, i) => ed.list.appendChild(chainRow(ed, id, false, i, mov.length)));
    ed.st.ids.slice(ed.st.ids.length - ed.st.tail).forEach(id => ed.list.appendChild(chainRow(ed, id, true)));
    ed.badge.textContent = `${mov.length} movable`;
    const drcAt = mov.indexOf(ed.def.drc);
    const warn = drcAt >= 0 && drcAt !== mov.length - 1;
    ed.warn.style.display = warn ? '' : 'none';
    ed.warn.textContent = warn
        ? '⚠ DRC is not the last stage. Modules after it can raise the level again, so its protection no longer covers them.'
        : '';
}

function chainMove(ed, from, to) {
    const mov = chainMovable(ed);
    if (from === to || from < 0 || to < 0 || from >= mov.length || to >= mov.length) return;
    const [m] = mov.splice(from, 1);
    mov.splice(to, 0, m);
    chainApply(ed, mov);
}

function chainApply(ed, mov) {
    const cur = chainMovable(ed);
    if (mov.length !== cur.length || mov.every((id, i) => id === cur[i])) return;
    // optimistic update, the device's report (asked for right after) is the final word
    ed.st.ids = [...ed.st.ids.slice(0, ed.st.head), ...mov, ...ed.st.ids.slice(ed.st.ids.length - ed.st.tail)];
    chainRender(ed);
    chainOrderCb[ed.key](mov);
    Promise.resolve(chainSend(buildSetChainOrder(mov, ed.def.frameModule)))
        .then(() => setTimeout(() => chainSend(buildGetChainOrder(ed.def.frameModule)), 120));
}

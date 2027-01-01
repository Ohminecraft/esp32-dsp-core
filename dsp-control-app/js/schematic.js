/**
 * @file schematic.js
 * @brief "Schematic" tab: the effect graph as a drawing. Blocks and wires are edited as a draft that the device gets with Apply;
 *        the switch on a block and the settings in its panel (block-panels.js) act at once.
 *
 * Decisions without a page are in schem-core.js, the graph and its edits in graph-core.js, the reports of the device in
 * block-model.js. The device alone decides whether a graph is allowed: a refusal is shown at the block it names.
 *
 * Wires: drag from an output to a block, or tap the output and then the block. A crossover has an output for each band; dropped on
 * the block, a wire comes from the nearest one. A pin that is held turns the block: input and output change places, the outputs of a
 * crossover with each other. The app looks for the way of a wire, until the user lays it: drag one of its pieces, or tap an output and then
 * a corner after the other. A double click gives it back to the app. Blocks: drag them; dropped on a wire they go into it. New ones come from the list on the left, dragged or
 * tapped and then placed. A box drawn on an empty place selects several, which are moved together.
 * The right button moves the drawing about, the wheel zooms. What the user calls a block is typed into its panel.
 *
 * Files (schem-file.js): Export writes the drawing with the settings that the device has. An imported one is an edit like others: the
 * device gets it with Apply, until then its blocks cannot be switched or set.
 */

import {
    CMD, MODULE, buildFrame, buildGetAllState, buildEnableModule, buildDisableModule, buildSetParam, floatToLE
} from './protocol.js';
import { graphCore } from './graph-core.js';
import { schemCore } from './schem-core.js';
import { blockModel } from './block-model.js';
import { blockSettings } from './block-settings.js';
import { schemFile } from './schem-file.js';
import { graphTransfer } from './graph-transfer.js';
import { compare } from './compare.js';
import { blockPanels } from './block-panels.js';
import { cliTables } from './cli-core.js';
import { downloadText } from './download.js';
import { stretch } from './stretch.js';
import { registerOutTab, getActiveOutTab } from './out-tabs.js';

export const schematic = (() => {
const { KIND, isSplit } = graphCore;
const { UNIT, WIDTH, HEIGHT } = schemCore;
const ALWAYS_ON = new Set([MODULE.MMPARAMGAIN, MODULE.PRE_EQ, MODULE.PRE_GAIN, MODULE.POST_GAIN]);      // no switch
const PALETTE = [['eq', 'EQ'], ['lreq', 'Left/Right EQ'], ['dyneq', 'Dynamic EQ'], ['isf', 'ISF'], ['drc', 'DRC'], ['comp', 'Compander'],
                 ['exciter', 'Exciter'], ['dynbass', 'Dynamic Bass'], ['bassenh', 'Bass Enhancer'], ['dcblock', 'DC Blocker'], ['limiter', 'Limiter'],
                 ['xover', 'Crossover'], ['delay', 'Delay'], ['loudness', 'Loudness'], ['leveler', 'Leveler'], ['width', 'Stereo Width'], ['gain', 'Gain'], ['mix', 'Mixer'], ['mono', 'Mono'], ['aux', 'AUX IN']];
const MARGIN = 20, MIN_ZOOM = 0.4, MAX_ZOOM = 1.5, FIT_ZOOM = 0.6;     // FIT_ZOOM: not smaller by itself
const DRAG_FROM = 5;                                    // pixels; less is a tap
const HOLD_MS = 500;                                    // a pin that is held so long turns the block
const IN_SIGHT = 80;                                    // so much of the drawing stays in the view when it is moved about
const PANEL_MIN = [360, 180], DRAWING_MIN = [200, 80];  // width, height
const GLIDE_MS = 180, LIT_MS = 900;                     // blocks on the way to another place; those that Apply has changed
const ON_WIRE = 22;                                     // a block that is dropped so close to a wire goes into it
const SVG = 'http://www.w3.org/2000/svg';

let api = null;                                         // see init()
const device = blockModel.createDevice();
const draft = schemCore.createDraft();
const ui = {};                                          // open tabs of the panels, by block ID
const overrides = {};                                   // ISF override by block ID, shared with the CLI
const transfer = graphTransfer.create({ send: (frame) => api.sendFrame(frame), device, overrides });
const ab = compare.create({ device, transfer });
const debounce = {};

let selected = null;                                    // { blocks: [ID] } | { wire: see keyOf() }
let mode = null;                                        // { place: type } | { from: ID, out } | { to: ID }: waiting for a tap. from with { side, corners }: the wire is laid
let drag = null;                                        // see onDown()
let applying = null;                                    // { graph, settings }: on its way to the device; settings: those of a file
let exporting = false;
let working = false;                                    // see task()
let changing = null;                                    // 0 or 1: A or B is on its way to the device, see inComparison()
let refused = null;                                     // { text, block }
let readAgain = 0;                                      // when a refused change had the settings read again
let lit = null;                                         // { ids, at: time }: what the last Apply has changed
let glide = 0;                                          // animation frame, 0: every block is at its place
let overloaded = [];                                    // cores with almost no time left
let synced = false;                                     // a complete state dump has come in
let zoom = 1, zoomByHand = false;
let pad = { x: 0, y: 0 };                               // free space around the drawing, in pixels
let panel = null;                                       // { id, live } + what blockPanels.build() returned
let panelStale = false;                                 // build it again when the blocks have been reported
const SYS_SOURCE = 18;                                  // sys.source: 0 Bluetooth, 1 AUX, 2 both
const midWired = new Set();                             // new crossovers whose output Mid has a wire: they get three ways, see onBlocks()
const switched = {};                                    // block ID -> time of a tap on its switch: older reports do not turn it back
const dom = {};

// ─── Small helpers ───────────────────────────────────────────────────────────

function el(parent, tag, cls, text) {
    const e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    parent?.appendChild(e);
    return e;
}
function button(parent, cls, text, onClick, label) {
    const b = el(parent, 'button', cls, text);
    b.type = 'button';
    if (label) { b.title = label; b.setAttribute('aria-label', label); }
    if (onClick) b.addEventListener('click', onClick);
    return b;
}
const shape = (parent, tag, attrs) => {
    const e = document.createElementNS(SVG, tag);
    for (const k in attrs) e.setAttribute(k, attrs[k]);
    parent.appendChild(e);
    return e;
};

const graph    = () => draft.graph;
const nodeOf   = (id) => graph()?.nodes.find(n => n.id === id);
const nameOf   = (id) => graphCore.nameOf(graph(), id);
const titleOf  = (id) => schemCore.titleOf(graph(), id);
const labelOf  = (id) => schemCore.labelOf(graph(), id);
const keyOf    = (w) => w.dst * 8 + w.pin;              // a wire is known by where it leads to: a mixer has several inputs
const wireAt   = (key, g = graph()) => g?.wires.find(w => keyOf(w) === key);
const wiresTo  = (id) => graphCore.inputsOf(graph(), id);
const isMixer  = (n) => n?.kind === KIND.MIXER;
const isEffect = (n) => n.kind < KIND.IN;
const hasInput  = (n) => !graphCore.isInput(n);
const intoWire  = (type) => type !== 'aux';             // AUX IN has no input: it is only put beside the others
const hasOutput = (n) => n.kind !== KIND.OUT && n.kind !== KIND.OUT_SUB;
const onDevice  = (n) => !!device.model.graph?.nodes.some(b => b.id === n.id && b.kind === n.kind);
const fromFile  = (id) => draft.file?.settings[id];     // settings that the device does not have yet
const WAYS      = cliTables.TYPE_GROUPS[graphCore.TYPE.CROSSOVER].params.ways.id;
/** Of a crossover; undefined: it is not on the device yet. */
const waysOf    = (n) => fromFile(n.id)?.ways ?? (onDevice(n) ? device.model.flat[n.id]?.[WAYS] : undefined);
const hasWire   = (id, out) => graph().wires.some(w => w.src === id && (w.out ?? 0) === out);
const outputOf  = (id, out) => schemCore.outOf(schemCore.rect(nodeOf(id)), out);          // where its wires begin
const shown     = () => getActiveOutTab() === 'schem';
const subOff    = () => (fromFile(MODULE.SUB_GAIN)?.enable ?? device.model.blocks[MODULE.SUB_GAIN]?.on) === 0;
const isSelected = (id) => !!selected?.blocks?.includes(id);
const finePointer = matchMedia('(pointer: fine)');      // a mouse; a finger scrolls the drawing as it is
const calm = matchMedia('(prefers-reduced-motion: reduce)');
const send = (key, frame) => { clearTimeout(debounce[key]); debounce[key] = setTimeout(() => api.sendFrame(frame), 16); };

// ─── Frames ──────────────────────────────────────────────────────────────────

/** Every frame of the device. true: only this tab and the CLI are interested in it. */
function onFrame(frame) {
    const event = device.onFrame(frame);
    transfer.onFrame(frame, event);
    const ofBlock = frame.moduleId >= 0x01 && frame.moduleId < MODULE.SYSTEM && frame.cmd !== CMD.ERROR;
    if (working || changing !== null) return ofBlock || OWN_FRAMES.has(frame.cmd);
    if (event === 'state' || event === 'graph') onGraph(event === 'state');
    else if (event === 'blocks') onBlocks();
    else if (frame.cmd === CMD.REPORT_CORE_LOAD) showCores();
    else if (frame.cmd === CMD.SYS_REPORT) showSource();
    else if (frame.cmd === CMD.COMPARE_REPORT) showCompare();
    else panel?.meter?.(frame);
    if (ofBlock && frame.cmd === CMD.ACK_RESPONSE && frame.data[0] !== 0 && nodeOf(frame.moduleId)) {
        api.status(`The device refused a change of ${labelOf(frame.moduleId)}`, 'error');
        // The panel shows what was wanted: it is read again, but not without end if the dump itself leads to a refusal
        if (Date.now() - readAgain > 2000) { readAgain = Date.now(); clearTimeout(debounce.again); debounce.again = setTimeout(() => { if (api.connected()) api.sendFrame(buildGetAllState()); }, 200); }
    }
    return ofBlock || OWN_FRAMES.has(frame.cmd);
}
const OWN_FRAMES = new Set([CMD.REPORT_GRAPH, CMD.REPORT_BLOCKS, CMD.REPORT_CORE_LOAD, CMD.REPORT_CHAIN_ORDER, CMD.REPORT_ENABLE_MASK, CMD.REPORT_ISF, CMD.COMPARE_REPORT]);

function onGraph(isDump) {
    const g = device.model.graph;
    if (isDump) {
        synced = true;
        api.synced?.();
        if (!applying && !exporting && !working && changing === null && Date.now() - readAgain > 1500) api.status('State synchronized successfully!', 'ok');
        for (const id of ALWAYS_ON) {                   // a preset of the display left it off
            const b = device.model.blocks[id];
            if (b && !b.on && id !== MODULE.MMPARAMGAIN) { b.on = 1; api.sendFrame(buildEnableModule(id)); }
        }
    }
    if (!g) { draft.clear(); selected = null; draw(); showPanel(); return; }
    if (draft.load(g, !!applying)) api.status('The graph on the device has changed. Your changes were not applied and are gone', 'error');
    for (const id in ui) if (!g.nodes.some(n => n.id === Number(id))) delete ui[id];
    refused = null;
    panelStale = !isDump;                               // the settings of new blocks follow, then the list of blocks
    if (drag) stopDrag();
    keepSelection();
    draw();
    if (isDump) showPanel(true);
}

function onBlocks() {
    for (const id in switched) {
        const b = device.model.blocks[id];
        if (Date.now() - switched[id].at > 700) delete switched[id];
        else if (b) b.on = switched[id].on;
    }
    for (const id of midWired) if (device.model.flat[id]) {
        midWired.delete(id);
        if (device.model.flat[id][WAYS] !== 3) { device.model.flat[id][WAYS] = 3; api.sendFrame(buildSetParam(id, WAYS, 3)); }
    }
    showStates();
    if (panelStale) { panelStale = false; showPanel(true); }
}

/** Connected or not. The drawing stays: when the same graph comes back, a short interruption costs no edits. */
function connection() {
    transfer.cancel('The connection was lost');
    ab.lost();
    mode = null;
    synced = false;
    if (drag) stopDrag();
    draw();
}

// ─── Apply ───────────────────────────────────────────────────────────────────

function apply() {
    if (!draft.changed || applying || changing !== null) return;
    const settings = draft.file?.settings;
    applying = { graph: graph(), settings: settings && Object.keys(settings).length ? settings : undefined };
    applying.changed = [...schemCore.changed(graph(), draft.base), ...Object.keys(applying.settings ?? {}).map(Number)];
    midWired.clear();
    graph().nodes.filter(n => isSplit(n) && waysOf(n) === undefined && hasWire(n.id, 1)).forEach(n => midWired.add(n.id));
    refused = null;
    if (drag) stopDrag();
    draw();
    transfer.apply(applying.graph, applying.settings).then(() => finish(), (e) => finish(e.message, e.block));
}

function finish(error, block) {
    const { graph: sent, settings, changed } = applying, what = settings ? 'file' : 'graph';
    applying = null;
    refused = error ? { text: `Not applied. ${error}`, block } : null;
    if (!error && graph() === sent) draft.applied();
    lit = error ? null : { ids: changed, at: Date.now() };
    if (error) midWired.clear();
    if (error && api.connected()) api.status(`The device did not take the ${what}`, 'error');
    else if (!error) api.status(`${settings ? 'File' : 'Graph'} applied. Save keeps it in the preset`, 'ok');
    if (block !== undefined && nodeOf(block)) reveal(block);
    draw();
    showPanel();
}

// ─── Two settings side by side ───────────────────────────────────────────────

const canCompare = () => api.connected() && synced && !!device.model.compare && !!graph() && !applying && !exporting && !working && changing === null;

/** to: 0 or 1 if A or B is to run then, undefined: nothing else changes. */
async function inComparison(job, to) {
    if (!canCompare()) return;
    changing = to ?? -1;
    if (drag) stopDrag();
    dom.main.inert = to !== undefined;
    showBar();
    try { await job(); }
    catch (e) { if (api.connected()) api.status(`${to === undefined ? 'No comparison' : `${'AB'[to]} is not complete`}. ${e.message}`, 'error'); }
    if (to !== undefined) {
        for (const id in switched) delete switched[id];
        if (api.connected()) onGraph(true);
    }
    changing = null;
    dom.main.inert = false;
    showBar();
}

function pick(i) { if (i !== ab.slot && !draft.changed) inComparison(() => ab.pick(i), i); }

function showCompare() {
    const slot = changing >= 0 && changing !== null ? changing : ab.slot, trims = ab.trims(), able = canCompare();
    dom.compare.style.display = device.model.compare ? '' : 'none';
    dom.compare.classList.toggle('sc-comparing', ab.on);
    dom.compareOn.setAttribute('aria-pressed', ab.on);
    dom.compareOn.disabled = !able;
    dom.picks.forEach((b, i) => {
        b.setAttribute('aria-pressed', slot === i);
        b.setAttribute('aria-disabled', !able || draft.changed);
        b.lastChild.textContent = trims ? `${(Math.round(trims[i] * 10) / 10 || 0).toFixed(1)} dB` : '–';
    });
    dom.copy.textContent = slot === 1 ? 'Copy B to A' : 'Copy A to B';
    dom.copy.disabled = !able || ab.slot === null;
}

// ─── Files ───────────────────────────────────────────────────────────────────

/**
 * Something else has the device for itself: job(transfer, device). It may load other graphs; the drawing stands still until it is done, and
 * edits that are not applied are still there if the graph is the same then.
 */
async function task(job) {
    if (applying || exporting || working || changing !== null) throw new Error('Wait until the file is applied');
    working = true;
    draw();
    try { return await job(transfer, device); }
    finally {
        if (api.connected()) onGraph(true);
        working = false;
        draw();
        showPanel();
    }
}

/** The drawing as it is shown, with the settings that the device has now. */
async function exportFile() {
    exporting = true;
    showBar();
    try {
        await transfer.read();
        const text = schemFile.write(graph(), blockSettings.ofGraph(device.model, graph(), draft.file?.settings));
        api.status(`Exported: ${downloadText('dsp-schematic', 'json', text)}`, 'ok');
    } catch (e) {
        if (api.connected()) api.status(`Not exported. ${e.message}`, 'error');
    }
    exporting = false;
    showBar();
}

async function importFile(file) {
    try {
        const { graph: g, settings, notes } = schemFile.read(await file.slice(0, schemFile.MAX_SIZE + 1).text(), draft.base);
        draft.open(g, { settings, notes });
    } catch (e) { api.status(`${file.name}: ${e.message}`, 'error'); return; }
    selected = mode = refused = null;
    afterEdit();
    dom.view.scrollTo(pad.x, pad.y);
    api.status(`${file.name}: opened, not applied yet`, 'info');
}

// ─── Edits ───────────────────────────────────────────────────────────────────

/** Change the draft. What is not possible is said and changes nothing. key: edits with the same one are one step of Undo. */
function edit(fn, key) {
    let result;
    try { result = draft.edit(g => { const r = fn(g); schemCore.spread(g); schemCore.follow(g, graph()); return r; }, key); }
    catch (e) { api.status(e.message.replace(/^./, c => c.toUpperCase()), 'error'); return undefined; }
    refused = null;
    afterEdit();
    return result;
}

function afterEdit() {
    keepSelection();
    draw();
    showPanel();
}

/** Another drawing: what is selected may not be in it. */
function keepSelection() {
    if (mode && [mode.from, mode.to].some(id => id !== undefined && !nodeOf(id))) mode = null;
    if (selected?.blocks) selected.blocks = selected.blocks.filter(nodeOf);
    if (selected && !(selected.blocks ? selected.blocks.length : wireAt(selected.wire))) selected = null;
}

function step(back) {
    if (back) draft.undo(); else draft.redo();
    refused = null;
    afterEdit();
}

/** out: number of the output. laid: the mode in which its corners were tapped. */
function connect(from, out, to, laid) {
    if (from === to) return;
    const same = (w) => w.src === from && (w.out ?? 0) === out;
    edit(g => {
        graphCore.connect(g, graphCore.sourceName(g, { src: from, out }), graphCore.nameOf(g, to));
        if (laid) graphCore.lay(g, graphCore.inputsOf(g, to).find(same), schemCore.finish(wayOf(laid), laid.side, schemCore.rect(g.nodes.find(n => n.id === to))));
    });
    const w = wiresTo(to).find(same);
    if (w) select({ wire: keyOf(w) });
}

/** A new block of a type: into the wire `into`, or at a place (upper left corner, in units). */
function add(type, into, place) {
    if (!intoWire(type)) into = undefined;
    const name = edit(g => {
        const made = graphCore.add(g, type, into === undefined ? undefined : graphCore.inputName(g, wireAt(into, g)), draft.base);
        if (into === undefined) schemCore.settle(g, Object.assign(g.nodes.at(-1), place));
        return made;
    });
    if (name) select({ blocks: [graph().nodes.find(n => nameOf(n.id) === name).id] });
}

const removable = () => selected?.blocks?.filter(id => !graphCore.isFixed(nodeOf(id))) ?? [];
const canRemove = () => !!selected && (selected.wire !== undefined || removable().length > 0);

/** The app looks for the way of the selected wire again. */
function unlay() { if (wireAt(selected?.wire)?.course) edit(g => graphCore.lay(g, wireAt(selected.wire, g))); }

function removeSelected() {
    if (!selected) return;
    if (selected.wire !== undefined) {
        const w = wireAt(selected.wire);
        edit(g => graphCore.cut(g, graphCore.sourceName(g, w), graphCore.inputName(g, w)));
        return;
    }
    const ids = canRemove() ? removable() : selected.blocks;       // only fixed ones: it says so
    edit(g => ids.forEach(id => graphCore.remove(g, graphCore.nameOf(g, id))));
}

function setSwitch(id, on) {
    const b = device.model.blocks[id];
    if (!b) return;
    b.on = on ? 1 : 0;
    switched[id] = { at: Date.now(), on: b.on };
    api.sendFrame(on ? buildEnableModule(id) : buildDisableModule(id));
    showStates();
    showNotes();
    if (id === MODULE.SUB_GAIN) lockPanel();
}

/** An input of a mixer: { gain }, { invert }, { off } or { early }. At once if the device has it, else it waits for Apply. */
function setInput(id, pin, change) {
    if (!draft.input(id, pin, change)) {
        edit(g => Object.assign(graphCore.inputsOf(g, id).find(w => w.pin === pin), change), `mixer ${id} ${pin}`);
        return;
    }
    const { gain, invert, enabled, sync } = cliTables.MIX_PARAMS, w = wiresTo(id).find(w => w.pin === pin);
    const [spec, value] = 'gain' in change ? [gain, w.gain] : 'invert' in change ? [invert, w.invert] : 'off' in change ? [enabled, 1 - w.off] : [sync, 1 - w.early];
    send(`${id}:${spec.id + pin}`, buildSetParam(id, spec.id + pin, value));
    dom.wires.get(keyOf(w)).group.classList.toggle('sc-wire-off', !!w.off);
    showNotesSoon();
}

// ─── Selection and modes ─────────────────────────────────────────────────────

function select(what) {
    selected = what;
    mode = null;
    showSelection();
    showNotes();
    showBar();
    showPanel();
    if (what?.blocks?.length === 1) reveal(what.blocks[0]);
}

function setMode(m) {
    mode = m;
    if (m) selected = null;
    showSelection();
    showNotes();
    showBar();
    showPanel();
}

/** Scroll a block into view, above the panel on a phone. */
function reveal(id) {
    requestAnimationFrame(() => dom.blocks.get(id)?.scrollIntoView({ block: 'nearest', inline: 'nearest' }));
}

// ─── Drawing ─────────────────────────────────────────────────────────────────

/** Everything new from the draft. */
function draw() {
    const g = graph(), focus = document.activeElement?.closest?.('.sc-block')?.dataset.id;
    cancelAnimationFrame(glide);
    glide = 0;
    dom.stage.querySelectorAll('.sc-block').forEach(b => b.remove());
    dom.svg.textContent = '';
    dom.blocks = new Map();
    dom.wires = new Map();
    dom.root.inert = !api.connected() || !!applying?.settings || working;
    dom.empty.style.display = g && api.connected() ? 'none' : '';
    dom.empty.firstChild.textContent = !api.connected() ? 'Not connected' : synced ? 'This firmware has no effect graph. Update the firmware' : 'Loading the graph…';
    if (g) {
        const lane = schemCore.paths(g).lane;
        for (const w of g.wires) {
            const group = shape(dom.svg, 'g', { class: `sc-wire sc-lane-${lane[w.dst] ?? 'none'}${w.off ? ' sc-wire-off' : ''}`, 'data-wire': keyOf(w) });
            dom.wires.set(keyOf(w), { group, hit: shape(group, 'path', { class: 'sc-wire-hit' }), line: shape(group, 'path', { class: 'sc-wire-line' }) });
        }
        for (const n of g.nodes) dom.blocks.set(n.id, drawBlock(n, lane[n.id]));
        showStates();                                   // before the first layout: a switch that is on does not slide there
        placeAll();
        if (focus !== undefined) dom.blocks.get(Number(focus))?.focus({ preventScroll: true });
    } else dom.at = null;
    showSelection();
    showNotes();
    showBar();
}

function drawBlock(n, lane) {
    const title = titleOf(n.id), port = !isEffect(n), full = labelOf(n.id);
    const b = el(dom.stage, 'div', `sc-block sc-lane-${lane ?? 'none'}${port ? ' sc-port' : ''}${graphCore.isFixed(n) ? ' sc-fixed' : ''}`);
    b.dataset.id = n.id;
    if (dom.at && !dom.at.has(n.id)) b.classList.add('sc-new');
    if (lit?.ids.includes(n.id) && Date.now() - lit.at < LIT_MS) { b.classList.add('sc-done'); b.style.animationDelay = `${lit.at - Date.now()}ms`; }        // drawn again: it goes on
    b.tabIndex = 0;
    b.setAttribute('role', 'group');
    b.setAttribute('aria-label', full);
    if (n.label) b.title = full;                        // it may be too long for the block
    const text = el(b, 'div', 'sc-text');
    el(text, 'span', 'sc-title', n.label || title);
    if (!port) {
        const info = el(text, 'span', 'sc-info');
        if (n.label) el(info, 'span', 'sc-kind', title);
        el(info, 'span', 'sc-load', '');
    }
    if (!port && !ALWAYS_ON.has(n.id)) {
        const s = el(b, 'input', 'acc-toggle');
        s.type = 'checkbox';
        s.setAttribute('aria-label', `${full} on`);
        s.addEventListener('change', () => setSwitch(n.id, s.checked));
    }
    const pins = schemCore.sides(n);
    const pin = (kind, side, name) => {
        const p = button(b, `sc-pin sc-${side} sc-${kind}`, '');
        p.setAttribute('aria-label', `${name} of ${full}`);
        p.tabIndex = -1;
        p.dataset.side = side;
        return p;
    };
    pins.in.forEach(side => pin('in', side, 'Input'));
    if (isSplit(n)) drawBands(b, n, pin);
    else pins.out.forEach(side => { pin('out', side, 'Output').dataset.out = 0; });
    return b;
}

/** The outputs of a crossover, each with its name in the block. */
function drawBands(b, n, pin) {
    const { outs, out: [side] } = schemCore.rect(n), along = side === 'right' ? 'top' : 'left';
    b.classList.add('sc-split', `sc-to-${side}`);
    outs.forEach((at, i) => {
        const name = schemCore.BANDS[i], p = pin('out', side, `Output ${name}`), label = el(b, 'span', 'sc-band', name);
        p.dataset.out = label.dataset.band = i;
        p.dataset.name = name;
        p.style[along] = `${at - 6}px`;                 // half of a pin, and the border of the block
        label.style[along] = `${at - 1}px`;
    });
}

/** Blocks and wires to their places; blocks that were somewhere else glide there. moved: { ids, x, y }: blocks that are being dragged, and
 *  how far in pixels. */
function placeAll(moved) {
    cancelAnimationFrame(glide);
    glide = 0;
    const at = new Map(graph().nodes.map(n => [n.id, schemCore.rect(n)])), was = dom.at;
    const shifted = (by) => { const away = new Map([...at.keys()].map(id => [id, by(id)])); show(new Map([...at].map(([id, r]) => [id, { ...r, x: r.x + away.get(id).x, y: r.y + away.get(id).y }])), away); };
    if (moved) { shifted(id => moved.ids.includes(id) ? moved : { x: 0, y: 0 }); return; }
    const ways = new Map([...at].map(([id, r]) => { const o = was?.get(id) ?? r; return [id, { x: o.x - r.x, y: o.y - r.y }]; }));
    dom.width = Math.max(0, ...[...at.values()].map(r => r.x + r.w));
    dom.height = Math.max(0, ...[...at.values()].map(r => r.y + r.h));
    if (calm.matches || document.hidden || !shown() || ![...ways.values()].some(w => w.x || w.y)) show(at);
    else {
        const from = performance.now(), frame = (now) => {
            const left = (1 - Math.max(0, now - from) / GLIDE_MS) ** 3;
            glide = left > 0 ? requestAnimationFrame(frame) : 0;
            if (glide) shifted(id => ({ x: ways.get(id).x * left, y: ways.get(id).y * left })); else show(at);
        };
        frame(from);
    }
    fit();
}

/** Every block at the place it has in `at`, with its wires. away: see schemCore.routes() */
function show(at, away) {
    const g = graph();
    dom.at = at;
    for (const n of g.nodes) {
        const r = at.get(n.id), b = dom.blocks.get(n.id);
        b.style.width = `${r.w}px`;
        b.style.height = `${r.h}px`;
        b.style.transform = `translate(${r.x}px, ${r.y}px)`;
        b.querySelectorAll('.sc-pin').forEach(p => { p.classList.remove('sc-used'); if (isSplit(n) && p.dataset.out) p.classList.toggle('sc-open-pin', !hasWire(n.id, Number(p.dataset.out))); });
        b.classList.toggle('sc-open-in', !wiresTo(n.id).length);
        b.classList.toggle('sc-open-out', !isSplit(n) && !g.wires.some(w => w.src === n.id));
    }
    for (const [w, r] of schemCore.routes(g, at, away)) {
        showWire(keyOf(w), r);
        dom.blocks.get(w.src).querySelector(`.sc-out.sc-${r.from}[data-out="${w.out ?? 0}"]`)?.classList.add('sc-used');
        dom.blocks.get(w.dst).querySelector(`.sc-in.sc-${r.to}`)?.classList.add('sc-used');
    }
}

function showWire(key, r) {
    const e = dom.wires.get(key);
    e.route = r;
    e.line.setAttribute('d', r.d);
    e.hit.setAttribute('d', r.d);
}

/** Zoom, and the size of the drawing with free space around it. What is in the upper left corner of the view stays there. */
function fit(byHand = zoomByHand ? zoom : undefined) {
    const p = dom.palette, beside = p.offsetHeight > p.offsetWidth ? p.offsetWidth + 8 : 0;
    const room = dom.main.clientWidth - beside, v = dom.view;       // the panel does not count: it comes and goes
    if (room <= 0) return;                              // another tab is shown
    const x = (v.scrollLeft - pad.x) / zoom, y = (v.scrollTop - pad.y) / zoom;
    zoom = byHand ?? Math.max(FIT_ZOOM, Math.min(1, (room - 12) / (dom.width + 2 * MARGIN)));
    const free = (size) => finePointer.matches ? Math.max(0, size - IN_SIGHT) : 0;
    pad = { x: free(room), y: free(dom.root.clientHeight) };
    const s = dom.sizer.style;
    s.setProperty('--zoom', zoom);
    s.setProperty('--left', `${pad.x + MARGIN}px`);
    s.setProperty('--top', `${pad.y + MARGIN}px`);
    s.width = `${2 * (pad.x + MARGIN) + dom.width * zoom}px`;
    s.height = `${2 * (pad.y + MARGIN) + dom.height * zoom}px`;
    dom.stage.style.width = `${dom.width}px`;
    dom.stage.style.height = `${dom.height}px`;
    v.scrollLeft = pad.x + x * zoom;
    v.scrollTop = pad.y + y * zoom;
    dom.zoom.textContent = `${Math.round(zoom * 100)} %`;
}

/** Zoom by hand. e: what is under the pointer stays there. */
function setZoom(z, e) {
    if (!graph()) return;
    const p = e && toStage(e);
    zoomByHand = true;
    fit(Math.max(MIN_ZOOM, Math.min(MAX_ZOOM, z)));
    if (e) bring(p, e);
}

/** Moves the drawing until its point p is at the pointer. */
function bring(p, e) {
    const q = toStage(e);
    dom.view.scrollLeft += (p.x - q.x) * zoom;
    dom.view.scrollTop += (p.y - q.y) * zoom;
}

function onWheel(e) {
    if (!e.deltaY || e.shiftKey) return;                // sideways: it scrolls
    e.preventDefault();
    const pinch = e.ctrlKey && Math.abs(e.deltaY) < 50; // two fingers on a touchpad: small steps
    const by = -e.deltaY * [1, 33, 300][e.deltaMode] * (pinch ? 0.01 : 0.0015);
    setZoom(zoom * Math.exp(Math.max(-0.3, Math.min(0.3, by))), e);
}

/** Switches, load and what depends on them. */
function showStates() {
    if (!graph()) return;
    const off = subOff();
    for (const n of graph().nodes) {
        const b = dom.blocks.get(n.id), s = device.model.blocks[n.id], there = isEffect(n) && onDevice(n), file = fromFile(n.id);
        const on = !!(file?.enable ?? (there && s?.on)), locked = off && b.classList.contains('sc-lane-sub') && n.id !== MODULE.SUB_GAIN;
        b.classList.toggle('sc-new', isEffect(n) && (!there || !!file));
        b.classList.toggle('sc-off', (there || !!file) && !on);
        b.classList.toggle('sc-locked', locked);
        const sw = b.querySelector('.acc-toggle'), load = b.querySelector('.sc-load');
        if (sw) { sw.checked = on; sw.disabled = !there || !!file || locked; }
        if (isSplit(n)) b.classList.toggle('sc-two', waysOf(n) === 2 && !hasWire(n.id, 1));       // no output for a band that there is not
        if (load) load.textContent = file ? 'from file' : !there ? 'new' : s?.runs ? `${s.load.toFixed(1)} %` : '';
    }
    if (panel?.load) { const s = device.model.blocks[panel.id]; panel.load.textContent = panel.live && s?.runs ? `${s.load.toFixed(1)} %` : ''; }
}

/** Which input is heard: a setting of the device, neither part of the drawing nor of a preset. */
function showSource() {
    const v = device.model.sys[SYS_SOURCE];
    dom.listen.style.display = v !== undefined && device.model.graph?.nodes.some(n => n.kind === KIND.IN_AUX) ? '' : 'none';
    dom.listenTo.value = v;
}

function showCores() {
    const c = device.model.cores;
    dom.cores.textContent = '';
    c?.forEach((v, i) => {
        if (v === null) return;
        const e = el(dom.cores, 'span', `sc-core${v > 90 ? ' sc-over' : v > 75 ? ' sc-high' : ''}`, `Core ${i} `);
        el(e, 'b', '', `${v.toFixed(0)} %`);
    });
    const now = schemCore.overload(c, overloaded);
    if (now.join() === overloaded.join()) return;
    overloaded = now;
    showNotes();
}

function showSelection() {
    dom.blocks?.forEach((b, id) => {
        const n = nodeOf(id);
        b.classList.toggle('sc-selected', isSelected(id));
        b.classList.toggle('sc-refused', refused?.block === id);
        b.classList.toggle('sc-source', mode?.from === id || mode?.to === id);
        b.classList.toggle('sc-target', !!n && (mode?.from !== undefined && mode.from !== id && hasInput(n) || mode?.to !== undefined && mode.to !== id && hasOutput(n)));
        b.querySelectorAll('.sc-pin').forEach(p => { p.tabIndex = isSelected(id) || mode ? 0 : -1; });
    });
    dom.wires?.forEach((w, key) => w.group.classList.toggle('sc-selected', selected?.wire === key));
    if (!mode?.corners) dom.laying?.remove();
    dom.view.classList.toggle('sc-placing', !!mode?.place);
    dom.view.classList.toggle('sc-from', mode?.from !== undefined);
    dom.view.classList.toggle('sc-to', mode?.to !== undefined);
    dom.palette.querySelectorAll('button').forEach(b => { b.classList.toggle('active', mode?.place === b.dataset.type); b.setAttribute('aria-pressed', mode?.place === b.dataset.type); });
}

function showBar() {
    const g = graph();
    dom.apply.disabled = !draft.changed || !!applying || working || changing !== null;
    dom.apply.textContent = applying ? 'Applying…' : 'Apply';
    dom.pending.style.visibility = draft.changed ? '' : 'hidden';
    dom.undo.disabled = !draft.canUndo;
    dom.redo.disabled = !draft.canRedo;
    dom.remove.disabled = !canRemove();
    dom.auto.style.display = g && !g.canLay ? 'none' : '';
    dom.auto.disabled = !wireAt(selected?.wire)?.course;
    dom.arrange.disabled = dom.factory.disabled = !g;
    dom.exp.disabled = dom.imp.disabled = !g || !!applying || exporting || changing !== null;
    showCompare();
    showSource();
    const sub = !!g?.nodes.some(n => n.kind === KIND.OUT_SUB);
    const aux = !!g?.nodes.some(n => n.kind === KIND.IN_AUX), there = { mono: !g || sub, aux: aux || blockModel.hasAux(device.model), xover: g?.canSplit !== false };
    dom.palette.querySelectorAll('button').forEach(b => { const type = b.dataset.type; b.disabled = !g || type === 'aux' && aux; b.style.display = there[type] ?? true ? '' : 'none'; });
}

function showNotes() {
    dom.notes.textContent = '';
    const note = (cls, text) => el(dom.notes, 'div', `sc-note ${cls}`, text);
    if (mode?.place) note('sc-hint', `${PALETTE.find(p => p[0] === mode.place)[1]}: tap ${intoWire(mode.place) ? 'a wire to put it in there, or ' : ''}an empty place`);
    if (mode?.from !== undefined) {
        const n = note('sc-hint', `Tap the block that gets the signal of ${schemCore.sourceLabel(graph(), { src: mode.from, out: mode.out })}${mode.corners ? ', or first the corners of the wire' : ''}`);
        if (mode.corners) button(n, 'sc-cancel', 'Cancel', () => setMode(null));         // an empty place is a corner here
    }
    if (mode?.to !== undefined) note('sc-hint', `Tap the block that feeds ${labelOf(mode.to)}`);
    if (refused) note('sc-error', refused.text);
    if (draft.file?.notes.length) note('sc-warning sc-list', draft.file.notes.join('\n'));
    if (!graph()) return;
    overloaded.forEach(i => note('sc-warning', `Core ${i} has almost no time left, the sound can drop out. Switch off effects or take them out of the graph.`));
    const settings = blockSettings.ofGraph(device.model, graph(), draft.file?.settings);
    const raises = (id) => [settings[id], ...(isSplit(nodeOf(id)) ? graphCore.OUTS.map(band => settings[id]?.[band]) : [])].some(s => s?.gain > 0);
    schemCore.warnings(graph(), (id, out) => blockSettings.hasLowPass(settings[id], out), (id) => blockSettings.shiftsPhase(nodeOf(id), settings[id]),
        raises, (id) => ({ on: settings[id]?.enable !== 0, ways: settings[id]?.ways ?? 3 })).forEach(t => note('sc-warning', t));
}

// ─── Panel ───────────────────────────────────────────────────────────────────

/** The panel of the selected block. again: also if it is that of the same block. */
function showPanel(again = false) {
    const n = selected?.blocks?.length === 1 ? nodeOf(selected.blocks[0]) : undefined;
    const id = n && graphCore.hasLabel(n) ? n.id : undefined, live = n && onDevice(n) && !fromFile(n.id);
    const inputs = isMixer(n) ? wiresTo(id).map(w => ({ pin: w.pin, name: schemCore.sourceLabel(graph(), w) })) : [], sources = JSON.stringify(inputs);
    if (!again && panel?.id === id && panel?.live === live && (!panel || panel.sources === sources)) { showLabel(); panel?.refresh?.(); return; }
    const top = again && panel?.id === id ? dom.panel.scrollTop : 0;
    panel?.destroy?.();
    panel = dom.label = null;
    dom.panel.textContent = '';
    dom.main.classList.toggle('sc-open', id !== undefined);
    if (id === undefined) return;
    const head = el(dom.panel, 'div', 'sc-panel-head');
    el(head, 'h2', '', titleOf(id));
    dom.label = labelField(head, id);
    el(head, 'span', 'sc-cli-name', nameOf(id));
    const load = el(head, 'span', 'sc-load', '');
    button(head, 'btn-del', '×', () => select(null), 'Close');
    if (n.kind === KIND.MONO) { panel = { id, live, load, sources }; showLabel(); return; }          // there is nothing else to set
    const body = el(dom.panel, 'div', 'sc-panel-body');
    if (isMixer(n)) {
        panel = { id, live, load, sources, ...blockPanels.mixer(body, inputs, (pin) => wiresTo(id).find(w => w.pin === pin), (pin, change) => setInput(id, pin, change)) };
    } else if (live && !panelStale) {
        panel = { id, live, load, sources, ...blockPanels.build(body, { id, type: n.kind, model: device.model, ui: (ui[id] ||= {}), overrides, send, changed: () => { if (isSplit(n)) showStates(); showNotesSoon(); } }) };
    } else {
        el(body, 'p', 'hint', live ? 'Loading…' : 'Apply the graph to set this block up');
        panel = { id, live, load, sources };
    }
    showLabel();
    lockPanel();
    showStates();
    dom.panel.scrollTop = top;
}

/** What the user calls a block: the drawing shows it while it is typed. Part of the draft, all that is typed is one step of Undo. */
function labelField(parent, id) {
    const field = el(parent, 'input', 'sc-label');
    field.type = 'text';
    field.placeholder = 'Name';
    field.autocomplete = 'off';
    field.spellcheck = false;
    field.setAttribute('aria-label', `Name of ${titleOf(id)}`);
    let key, before;
    const put = () => edit(g => graphCore.setLabel(g, graphCore.nameOf(g, id), field.value), key);
    field.addEventListener('focus', () => { key = {}; before = nodeOf(id)?.label ?? ''; });
    field.addEventListener('input', (e) => {
        const fits = graphCore.cutLabel(field.value), at = field.selectionStart;
        if (!e.isComposing && fits.length < field.value.normalize('NFC').length) { field.value = fits; field.setSelectionRange(at, at); }
        put();
    });
    field.addEventListener('keydown', (e) => {
        if (e.isComposing || e.key !== 'Enter' && e.key !== 'Escape') return;
        e.stopPropagation();
        if (e.key === 'Escape') { field.value = before; put(); }
        field.blur();
    });
    field.addEventListener('blur', showLabel);
    return field;
}

/** What is being typed stays as it is, unless the drawing has another name now (Undo). */
function showLabel() {
    const f = dom.label, now = panel && nodeOf(panel.id)?.label || '';
    if (f && (f !== document.activeElement || graphCore.cleanLabel(f.value) !== now)) f.value = now;
}

function rename() {
    dom.label?.focus();
    dom.label?.select();
}

let notesTimer = null;
function showNotesSoon() { clearTimeout(notesTimer); notesTimer = setTimeout(showNotes, 200); }

/** The blocks of a sub output that is off cannot be changed. */
function lockPanel() {
    const body = dom.panel.querySelector('.sc-panel-body');
    if (body && panel) body.inert = subOff() && panel.id !== MODULE.SUB_GAIN && !!dom.blocks.get(panel.id)?.classList.contains('sc-lane-sub');
}

/** What the bar between the drawing and the panel changes: they are side by side, on a phone one above the other. */
function panelSize() {
    const [p, d] = [dom.panel, dom.view.parentElement];
    return getComputedStyle(dom.main).display === 'grid'
        ? { name: '--panel-w', side: 'left', size: p.offsetWidth, min: PANEL_MIN[0], max: p.offsetWidth + d.offsetWidth - DRAWING_MIN[0] }
        : { name: '--panel-h', side: 'top', size: p.offsetHeight, min: PANEL_MIN[1], max: p.offsetHeight + d.offsetHeight - DRAWING_MIN[1] };
}

// ─── Pointer ─────────────────────────────────────────────────────────────────

/** Place on the drawing in pixels at 100 %. */
function toStage(e) {
    const r = dom.stage.getBoundingClientRect();
    return { x: (e.clientX - r.left) / zoom, y: (e.clientY - r.top) / zoom };
}

const under = (e, what) => document.elementFromPoint(e.clientX, e.clientY)?.closest?.(what);
const inView = (e) => { const r = dom.view.getBoundingClientRect(); return e.clientX >= r.left && e.clientX <= r.right && e.clientY >= r.top && e.clientY <= r.bottom; };

/** The wire next to a point, see keyOf(); not one of the block `except`. */
function wireNear(p, except) {
    let best, min = ON_WIRE;
    for (const w of graph().wires) {
        if (w.src === except || w.dst === except) continue;
        const l = schemCore.distance(dom.wires.get(keyOf(w)).route.way, p.x, p.y);
        if (l < min) { min = l; best = keyOf(w); }
    }
    return best;
}

/** A wire that is laid: from its pin over the corners so far, and on to the points `more`. null: not possible. */
function wayOf({ from, out, side, corners }, ...more) {
    return [...corners, ...more].reduce((way, p) => way && schemCore.onward(way, side, p), [schemCore.pinAt(outputOf(from, out), side)]);
}

/** The wire that is laid, on to the pointer, or as it will be if it ends at the block there. */
function showLaying(e) {
    const { from, out, side, corners } = mode, end = nodeOf(Number(under(e, '.sc-target')?.dataset.id)), a = outputOf(from, out), b = end && schemCore.rect(end);
    const course = b && corners.length ? schemCore.finish(wayOf(mode), side, b) : undefined;
    const way = b ? (course && schemCore.laid(a, b, course) || schemCore.route(a, b)).way : wayOf(mode, toStage(e)) ?? wayOf(mode);
    if (!dom.laying?.isConnected) dom.laying = shape(dom.svg, 'path', { class: 'sc-wire-new' });
    dom.laying.setAttribute('d', way.length > 1 ? schemCore.rounded(way) : '');
}

/** The piece of a wire that is dragged goes to the pointer, as far as there is room. */
function pullWire(p) {
    const w = wireAt(drag.wire), k = drag.flat ? 'y' : 'x', a = outputOf(w.src, w.out), b = schemCore.rect(nodeOf(w.dst));
    const course = schemCore.pull(drag.route, drag.piece, drag.route.way[drag.piece][k] + p[k] - drag.from[k]), r = course ? schemCore.laid(a, b, course) : schemCore.route(a, b);
    if (!r) return;
    drag.pulled = true;
    drag.course = course;
    showWire(drag.wire, r);
}

/** Nothing is dragged: what a wire under the pointer can do, and the one that is being laid. */
function onHover(e) {
    if (mode?.corners) { showLaying(e); return; }
    const hit = e.target.closest?.('.sc-wire-hit');
    if (!hit) return;
    const p = toStage(e), way = dom.wires.get(Number(hit.parentNode.dataset.wire)).route.way;
    hit.style.cursor = mode || !graph().canLay ? '' : schemCore.pieceAt(way, p.x, p.y).flat ? 'ns-resize' : 'ew-resize';
}

/** The output of a block that is meant at a place on it: the nearest one that there is. */
function outputAt(id, e) {
    if (!isSplit(nodeOf(id))) return 0;
    const p = toStage(e), r = outputOf(id), far = (out) => { const q = schemCore.pinAt(outputOf(id, out), r.out[0]); return Math.hypot(q.x - p.x, q.y - p.y); };
    return [0, 1, 2].filter(out => out !== 1 || !dom.blocks.get(id).classList.contains('sc-two')).sort((a, b) => far(a) - far(b))[0];
}

const corner = (p) => ({ x: Math.max(0, Math.min(255, Math.round((p.x - WIDTH / 2) / UNIT))), y: Math.max(0, Math.min(255, Math.round((p.y - HEIGHT / 2) / UNIT))) });

let noClick = false;                                    // something has ended that was more than a tap
/** The click that follows it is no tap either. It can come late, so this holds until the next press. */
const isTap = (e) => !noClick || !e.detail;             // 0: Enter, not a pointer

/** Every press on the page. */
function onDown(e) {
    if (drag) { if (!e.isPrimary) return; onCancel({ pointerId: drag.pointer }); }     // the end of that one was not reported
    noClick = false;
    if (!graph()) return;
    if (glide) { dom.at = null; placeAll(); }           // what is taken is at its place
    const pin = e.target.closest('.sc-pin'), block = e.target.closest('.sc-block'), type = e.target.closest('.sc-palette button')?.dataset.type;
    const id = block && Number(block.dataset.id), wire = Number(e.target.closest('.sc-wire')?.dataset.wire), start = { x: e.clientX, y: e.clientY, pointer: e.pointerId };
    const v = dom.view.getBoundingClientRect(), free = e.target.closest('.sc-view') &&       // not on its scroll bars
        e.clientX < v.left + dom.view.clientWidth && e.clientY < v.top + dom.view.clientHeight;
    if (e.button === 2) { if (free) drag = { ...start, pan: toStage(e) }; return; }
    if (e.button !== 0 || e.target.closest('.acc-toggle')) return;
    if (type) drag = { ...start, type };
    else if (pin) {
        const n = nodeOf(id);
        drag = { ...start, pin: id, out: pin.dataset.out && Number(pin.dataset.out), side: pin.dataset.side };        // out: undefined at an input
        if (hasInput(n) && hasOutput(n) && !mode) { drag.hold = setTimeout(onHold, HOLD_MS); pin.classList.add('sc-hold'); }
        e.preventDefault();                             // no text selection, no focus change
    } else if (block) {
        // a finger scrolls the drawing; it moves the block that is selected
        if (e.pointerType === 'touch' && !isSelected(id)) return;
        drag = { ...start, block: id, ids: isSelected(id) ? selected.blocks : [id], from: toStage(e) };
    } else if (!Number.isNaN(wire)) {
        // a finger scrolls here too: it pulls the wire that is selected
        if (mode || !graph().canLay || e.pointerType === 'touch' && selected?.wire !== wire) return;
        const p = toStage(e), route = dom.wires.get(wire).route;
        drag = { ...start, wire, route, from: p, ...schemCore.pieceAt(route.way, p.x, p.y) };
    } else if (free && !mode && e.pointerType !== 'touch') drag = { ...start, box: toStage(e) };
}

/** The pin was held: its block is turned. The button is still down. */
function onHold() {
    const { pin, side, out } = drag, here = isSplit(nodeOf(pin)) && out !== undefined ? `[data-out="${2 - out}"]` : '';       // the one that is there now
    drag.on = drag.held = true;
    edit(g => schemCore.turn(g.nodes.find(n => n.id === pin), side));
    dom.blocks.get(pin).querySelector(`.sc-${side}${here}`).classList.add('sc-held');
}

function onMove(e) {
    if (!drag && graph()) onHover(e);
    if (!drag || e.pointerId !== drag.pointer) return;
    if (e.pointerType === 'mouse' && !e.buttons) { onCancel(e); return; }      // let go where nobody saw it
    if (!drag.on) {
        if (Math.hypot(e.clientX - drag.x, e.clientY - drag.y) < DRAG_FROM) return;
        drag.on = true;
        clearTimeout(drag.hold);
        document.body.classList.add('sc-dragging');
        if (drag.type) { drag.ghost = el(document.body, 'div', 'sc-ghost', PALETTE.find(p => p[0] === drag.type)[1]); select(null); }
        if (drag.pin !== undefined) { mode = drag.out !== undefined ? { from: drag.pin, out: drag.out } : { to: drag.pin }; showSelection(); drag.line = shape(dom.svg, 'path', { class: 'sc-wire-new' }); }
        if (drag.box) { drag.lasso = el(dom.stage, 'div', 'sc-lasso'); document.body.classList.add('sc-boxing'); }
        drag.ids?.forEach(id => dom.blocks.get(id).classList.add('sc-moving'));
        if (drag.wire !== undefined) { select({ wire: drag.wire }); document.body.classList.add(drag.flat ? 'sc-pull-y' : 'sc-pull-x'); }
    }
    e.preventDefault();
    const p = toStage(e);
    if (drag.held) return;
    if (drag.pan) { bring(drag.pan, e); return; }
    if (drag.box) { drawBox(p); return; }
    if (drag.wire !== undefined) { pullWire(p); return; }
    if (drag.line) {
        const s = schemCore.pinAt(outputOf(drag.pin, drag.out), drag.side);
        drag.line.setAttribute('d', `M${s.x},${s.y} L${p.x},${p.y}`);
        const over = Number(under(e, '.sc-target')?.dataset.id);
        dom.blocks.forEach((b, id) => b.classList.toggle('sc-over', id === over));
        return;
    }
    let into;
    if (drag.type) {
        drag.ghost.style.transform = `translate(${e.clientX}px, ${e.clientY}px)`;
        into = intoWire(drag.type) && inView(e) && !under(e, '.sc-block') ? wireNear(p) : undefined;
    } else {
        const all = drag.ids.map(nodeOf), n = nodeOf(drag.block);
        const by = (k) => Math.max(-Math.min(...all.map(b => b[k])) * UNIT, p[k] - drag.from[k]);       // none leaves the drawing
        drag.by = { x: by('x'), y: by('y') };
        if (all.length === 1 && !graphCore.isFixed(n) && hasInput(n) && wiresTo(n.id).length < 2) into = wireNear({ x: n.x * UNIT + drag.by.x + WIDTH / 2, y: n.y * UNIT + drag.by.y + HEIGHT / 2 }, n.id);
        placeAll({ ids: drag.ids, ...drag.by });
    }
    drag.into = into;
    dom.wires.forEach((w, key) => w.group.classList.toggle('sc-over', key === into));
}

/** The box from where the button went down to p, and the blocks it touches. */
function drawBox(p) {
    const a = drag.box, x = Math.min(a.x, p.x), y = Math.min(a.y, p.y), w = Math.abs(a.x - p.x), h = Math.abs(a.y - p.y);
    Object.assign(drag.lasso.style, { left: `${x}px`, top: `${y}px`, width: `${w}px`, height: `${h}px` });
    drag.inside = graph().nodes.filter(n => { const r = schemCore.rect(n); return r.x < x + w && x < r.x + r.w && r.y < y + h && y < r.y + r.h; }).map(n => n.id);
    dom.blocks.forEach((b, id) => b.classList.toggle('sc-selected', drag.inside.includes(id)));
}

function onUp(e) {
    if (!drag || e.pointerId !== drag.pointer) return;
    const d = drag, p = toStage(e), target = Number(under(e, '.sc-target')?.dataset.id), inside = inView(e) && !!under(e, '.sc-view');
    stopDrag();
    if (!d.on || d.held || d.pan) return;               // not on: a tap, onClick() does it
    if (d.box) select(d.inside.length ? { blocks: d.inside } : null);
    else if (d.pin !== undefined) {
        setMode(null);
        if (!Number.isNaN(target)) { if (d.out !== undefined) connect(d.pin, d.out, target); else connect(target, outputAt(target, e), d.pin); }
    } else if (d.type) {
        if (inside) add(d.type, d.into, corner(p));
    } else if (d.wire !== undefined) {
        if (d.pulled) edit(g => graphCore.lay(g, wireAt(d.wire, g), d.course));
        placeAll();                                     // the device may not have room for it
    } else {
        edit(g => {
            if (d.into !== undefined) graphCore.move(g, graphCore.nameOf(g, d.block), graphCore.inputName(g, wireAt(d.into, g)));
            else schemCore.shift(g, d.ids, Math.round(d.by.x / UNIT), Math.round(d.by.y / UNIT));
        });
        placeAll();                                     // also back to its place if nothing has changed
    }
}

function stopDrag() {
    const d = drag;
    drag = null;
    clearTimeout(d.hold);
    noClick = !!d.on;
    document.body.classList.remove('sc-dragging', 'sc-boxing', 'sc-pull-x', 'sc-pull-y');
    d.ghost?.remove();
    d.line?.remove();
    d.lasso?.remove();
    if (d.line) mode = null;
    dom.wires.forEach(w => w.group.classList.remove('sc-over'));
    dom.blocks.forEach(b => b.classList.remove('sc-over', 'sc-moving'));
    dom.stage.querySelectorAll('.sc-hold, .sc-held').forEach(p => p.classList.remove('sc-hold', 'sc-held'));
}

function onCancel(e) {
    if (!drag || e.pointerId !== drag.pointer) return;
    stopDrag();
    if (graph()) placeAll();
    showSelection();
}

/** Taps, and Enter or Space on a pin. */
function onClick(e) {
    if (!isTap(e) || !graph() || e.target.closest('.acc-toggle')) return;
    const pin = e.target.closest('.sc-pin'), id = Number(e.target.closest('.sc-block')?.dataset.id), wire = Number(e.target.closest('.sc-wire')?.dataset.wire);
    const n = nodeOf(id);
    if (mode?.from !== undefined || mode?.to !== undefined) {
        const m = mode;
        if (!n && m.corners) {                          // a corner, if the wire can go there
            const p = toStage(e);
            if (wayOf(m, p)) { m.corners.push(p); showLaying(e); }
            return;
        }
        setMode(null);
        if (!n) return;
        if (m.from !== undefined && hasInput(n)) connect(m.from, m.out, id, m.corners?.length ? m : undefined);
        else if (m.to !== undefined && hasOutput(n)) connect(id, pin?.dataset.out ? Number(pin.dataset.out) : outputAt(id, e), m.to);
    } else if (mode?.place) {
        const type = mode.place, p = toStage(e), near = Number.isNaN(wire) && !n ? wireNear(p) : wire;
        if (n) select({ blocks: [id] });                // changed their mind
        else add(type, Number.isNaN(near) ? undefined : near, corner(p));
    } else if (pin) {
        const wires = wiresTo(id);
        if (pin.dataset.out) setMode({ from: id, out: Number(pin.dataset.out), ...(graph().canLay ? { side: pin.dataset.side, corners: [] } : {}) });
        else if (wires.length < (isMixer(n) ? graphCore.MIX_INPUTS : 1)) setMode({ to: id });
        else select(isMixer(n) ? { blocks: [id] } : { wire: keyOf(wires[0]) });
    } else if (n) select({ blocks: [id] });
    else select(Number.isNaN(wire) ? null : { wire });
}

function onKey(e) {
    if (!shown() || !graph() || dom.root.inert || !document.getElementById('scan-overlay').classList.contains('hidden')) return;
    const typing = e.target.closest?.('input:not([type="checkbox"]), textarea, select');
    const k = e.key.toLowerCase();
    if (k === 'escape') { if (drag) onCancel({ pointerId: drag.pointer }); else if (mode) setMode(null); else select(null); return; }
    if (typing) return;
    if ((e.ctrlKey || e.metaKey) && (k === 'z' || k === 'y')) { e.preventDefault(); step(k === 'z' && !e.shiftKey); return; }
    if (k === 'f2') { e.preventDefault(); rename(); return; }
    if (k === 'delete' || k === 'backspace') { if (selected) { e.preventDefault(); removeSelected(); } return; }
    if ((k === 'enter' || k === ' ') && e.target.classList?.contains('sc-block')) {
        e.preventDefault();
        e.target.click();
    }
}

// ─── The tab ─────────────────────────────────────────────────────────────────

/**
 * @param io.sendFrame(frame)
 * @param io.status(text, type)     line at the bottom of the app; type: ok | error | info
 * @param io.connected()
 */
function init(io) {
    api = io;
    const root = dom.root = el(null, 'div');
    root.id = 'schem';
    const bar = el(root, 'div', 'sc-bar');
    dom.apply = button(bar, 'btn btn-primary btn-sm', 'Apply', apply);
    dom.pending = el(bar, 'span', 'sc-pending', 'Not applied');
    el(bar, 'span', 'sc-gap');
    dom.undo = button(bar, 'btn btn-outline btn-sm', 'Undo', () => step(true));
    dom.redo = button(bar, 'btn btn-outline btn-sm', 'Redo', () => step(false));
    dom.remove = button(bar, 'btn btn-outline btn-sm', 'Delete', removeSelected);
    dom.auto = button(bar, 'btn btn-outline btn-sm', 'Auto wire', unlay);
    el(bar, 'span', 'sc-gap');
    dom.arrange = button(bar, 'btn btn-outline btn-sm', 'Arrange', () => edit(schemCore.arrange));
    dom.factory = button(bar, 'btn btn-outline btn-sm', 'Factory', () => edit(g => Object.assign(g, schemCore.factory(g.nodes.some(n => n.kind === KIND.OUT_SUB)))));
    el(bar, 'span', 'sc-gap');
    dom.exp = button(bar, 'btn btn-outline btn-sm', 'Export', exportFile);
    dom.imp = button(bar, 'btn btn-outline btn-sm', 'Import', () => dom.file.click());
    dom.file = el(bar, 'input');
    dom.file.type = 'file';
    dom.file.accept = '.json,application/json';
    dom.file.hidden = true;
    dom.file.addEventListener('change', () => { const f = dom.file.files[0]; dom.file.value = ''; if (f && draft.base && !applying) importFile(f); });
    dom.compare = el(bar, 'span', 'sc-compare');
    dom.compareOn = button(dom.compare, 'btn btn-outline btn-sm', 'Compare', () => inComparison(() => ab.on ? ab.stop() : ab.start()));
    const picks = el(dom.compare, 'span', 'sc-picks');
    dom.picks = ['A', 'B'].map((name, i) => { const b = button(picks, '', name, () => pick(i)); el(b, 'span', '', ''); return b; });
    dom.copy = button(dom.compare, 'btn btn-outline btn-sm', '', () => { ab.copy(); api.status(dom.copy.textContent.replace(/^Copy (.) to (.)$/, '$2 is the same as $1 now'), 'ok'); });
    const z = el(bar, 'span', 'sc-zoom');
    dom.listen = el(bar, 'label', 'sc-listen');
    el(dom.listen, 'span', '', 'Source');
    dom.listenTo = el(dom.listen, 'select', 'drc-select');
    ['Bluetooth', 'AUX', 'Both'].forEach((name, i) => { const o = el(dom.listenTo, 'option', '', name); o.value = i; o.hidden = i === 2; });      // both: only shown here, the CLI sets it
    dom.listenTo.addEventListener('change', () => api.sendFrame(buildFrame(CMD.SYS_SET, MODULE.SYSTEM, [SYS_SOURCE, ...floatToLE(Number(dom.listenTo.value))])));
    dom.cores = el(bar, 'span', 'sc-cores');
    dom.notes = el(root, 'div', 'sc-notes');
    dom.notes.setAttribute('role', 'status');

    dom.main = el(root, 'div', 'sc-main');
    dom.palette = el(dom.main, 'div', 'sc-palette');
    el(dom.palette, 'span', 'sc-palette-title', 'Add block');
    for (const [type, label] of PALETTE) button(dom.palette, 'sc-item', label, (e) => { if (isTap(e)) setMode(mode?.place === type ? null : { place: type }); }).dataset.type = type;
    const frame = el(dom.main, 'div', 'sc-frame');
    dom.view = el(frame, 'div', 'sc-view');
    dom.sizer = el(dom.view, 'div', 'sc-sizer');
    dom.stage = el(dom.sizer, 'div', 'sc-stage');
    dom.svg = shape(dom.stage, 'svg', { class: 'sc-wires' });
    dom.empty = el(frame, 'div', 'sc-empty');
    el(dom.empty, 'span', '', '');
    button(z, '', '−', () => setZoom(zoom - 0.1), 'Zoom out');
    dom.zoom = button(z, '', '100 %', () => { zoomByHand = false; if (graph()) { fit(); dom.view.scrollTo(pad.x, pad.y); } }, 'Fit');
    button(z, '', '+', () => setZoom(zoom + 0.1), 'Zoom in');
    stretch.bar(dom.main, 'sc-stretch-panel', 'Size of the panel', panelSize, () => { if (selected?.blocks?.length === 1) reveal(selected.blocks[0]); });
    dom.panel = el(dom.main, 'div', 'sc-panel');

    window.addEventListener('pointerdown', onDown);
    window.addEventListener('pointermove', onMove, { passive: false });
    window.addEventListener('pointerup', onUp);
    window.addEventListener('pointercancel', onCancel);
    // the right button moves the drawing: no menu there, nor where that ends
    window.addEventListener('contextmenu', (e) => { if (noClick && e.button === 2 || e.target.closest?.('.sc-view')) e.preventDefault(); });
    dom.view.addEventListener('click', onClick);
    dom.view.addEventListener('dblclick', (e) => { if (e.target.closest('.sc-block') && !e.target.closest('.sc-pin, .acc-toggle')) rename(); else if (e.target.closest('.sc-wire') && !mode) unlay(); });
    dom.view.addEventListener('wheel', onWheel, { passive: false });
    // a finger pulls the wire that is selected, it does not scroll. touch-action has no effect on parts of an SVG
    dom.view.addEventListener('touchstart', (e) => { if (!mode && graph()?.canLay && e.target.closest('.sc-wire.sc-selected')) e.preventDefault(); }, { passive: false });
    document.addEventListener('keydown', onKey);
    new ResizeObserver(() => { if (graph() && !drag) fit(); }).observe(frame);

    document.getElementById('main-content').appendChild(root);
    registerOutTab('schem', 'Schematic', root, () => { if (graph() && !drag) placeAll(); });
    draw();

    setInterval(() => { const f = api.connected() && !working && changing === null && ab.beat(); if (f) api.sendFrame(f); }, 1000);
    setInterval(() => { if (panel?.poll && !applying && !working && changing === null && shown() && api.connected() && device.model.blocks[panel.id]?.runs) api.sendFrame(panel.poll); }, 100);
    setInterval(() => {
        if (!shown() || !api.connected() || !device.model.graph || applying || working || changing !== null) return;
        api.sendFrame(buildFrame(CMD.GET_BLOCKS, MODULE.SYSTEM));
        api.sendFrame(buildFrame(CMD.GET_CORE_LOAD, MODULE.SYSTEM));
    }, 1000);
}

/** busy(): a file or the other one of two settings goes to the device, a preset that is saved now would have half of it. */
return { init, onFrame, connection, overrides, task, model: () => device.model, pending: () => draft.changed, busy: () => working || changing !== null || !!applying?.settings };
})();

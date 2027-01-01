/**
 * @file block-settings.js
 * @brief The settings of a block as one object, and the frames that bring a device from its settings to others. No DOM.
 *
 *   eq1:  { enable, pregain, b1: { enabled, type, freq, gain, q, slope, ripple }, ... b10 }        lreq: { enable, left: { pregain, b1... }, right }
 *   comp: { enable, threshold, ..., k1: { gain, width }, k2: { enabled, level, gain, width }, k3 to k5 }                drc:  { enable, mode, ..., full: { ... }, band1, band2, band3 }
 *   xover1: { enable, ways, link, f1, type1, ..., low: { gain, invert }, mid, high }
 *   isf1: { enable, rms, slew, lookahead, p1: { threshold, pregain, b1... }, ... }  as many presets as are used
 *   Blocks with filters also have `filter`, the form in which those are calculated, and some have hidden parameters in `adv`.
 *
 * Names and ranges are those of the CLI, its tables are the only list of parameters. Values are real units, on/off is 1/0, a choice its
 * index; all of them rounded to what the device keeps, so that equal settings are equal numbers.
 * Not in it, as in a preset: anything of MM Gain, the mute of Pre Gain and Post Gain, the override of an ISF.
 */

import {
    MODULE, buildSetParam, buildSetEqBand, buildSetDynEqBand, buildSetDynEqThresholds, buildSetIsfPreset, buildSetIsfBandParams, buildSetIsfConfig,
    buildEnableModule, buildDisableModule
} from './protocol.js';
import { graphCore } from './graph-core.js';
import { blockModel } from './block-model.js';
import { eqTypes } from './eq-types.js';
import { cliTables } from './cli-core.js';

export const blockSettings = (() => {
const { GROUPS, TYPE_GROUPS, EQ_BAND_PARAMS, FLAT_BAND_PARAMS, EQ_PREGAIN, DYNEQ_PARAMS, DRC_PARAMS, DRC_BAND_PARAMS, ISF_PARAMS, ISF_PRESET_PARAMS, FILTER_PARAM, NUM_BANDS, NUM_PRESETS } = cliTables;
const { emptyBand, emptyEq } = blockModel;
const TYPE = graphCore.TYPE;
const UNUSED_PRESET = { threshold: -30, pregain: 0, bands: [] };        // of an ISF, as the firmware creates it; it is not reported

const each = (name, count, what) => Object.fromEntries(Array.from({ length: count }, (_, i) => [name + (i + 1), what(i)]));
const isPreset = (key) => /^p\d+$/.test(key);

// ─── What there is ───────────────────────────────────────────────────────────

const eqTree = (bands = NUM_BANDS, band = EQ_BAND_PARAMS) => ({ pregain: EQ_PREGAIN, ...each('b', bands, () => band) });
const TREES = {
    flat:  (g) => g.params,
    eq:    (g) => eqTree(g.bands),
    lr:    () => ({ left: eqTree(), right: eqTree() }),
    dyneq: () => ({ ...DYNEQ_PARAMS, low: eqTree(NUM_BANDS, FLAT_BAND_PARAMS), high: eqTree(NUM_BANDS, FLAT_BAND_PARAMS) }),
    drc:   () => ({ ...DRC_PARAMS, full: DRC_BAND_PARAMS, ...each('band', 3, () => DRC_BAND_PARAMS) }),
    isf:   () => ({ rms: ISF_PARAMS.rms, slew: ISF_PARAMS.slew, lookahead: ISF_PARAMS.lookahead,
                    ...each('p', NUM_PRESETS, () => ({ ...ISF_PRESET_PARAMS, ...each('b', NUM_BANDS, () => FLAT_BAND_PARAMS) })) })
};

const groupOf = (n) => graphCore.isAdded(n.id) ? TYPE_GROUPS[n.kind] : Object.values(GROUPS).find(g => g.mod === n.id);

/** The settings a block can have, with the parameter table of the CLI at every end. undefined: a block without settings. */
function treeOf(n) {
    const g = groupOf(n);
    if (!g) return undefined;
    const own = { ...(cliTables.hasFilters(g) && { filter: FILTER_PARAM }), ...TREES[g.kind](g), ...(g.adv && { adv: g.adv }) };
    if (!g.locked) return { enable: cliTables.flag(), ...own };
    const { mute, ...rest } = own;
    return rest;
}
const isParameter = (spec) => typeof spec.kind === 'string';

// ─── Numbers ─────────────────────────────────────────────────────────────────

const gridOf = (spec) => spec.grid ?? spec.scale ?? (spec.kind === 'num' ? 0 : 1);

/** The value that the device has after it was given v. */
function kept(spec, v) {
    const grid = gridOf(spec);
    return grid ? Math.round(v * grid) / grid : Math.fround(v);
}

/** What is sent for it: the device cuts off what is behind a step, so a quarter of one is added. */
function wire(spec, v) {
    const steps = Math.round(v * gridOf(spec));
    return spec.scale ? steps : spec.grid ? (steps + 0.25 * Math.sign(steps)) / spec.grid : v;
}

// ─── From the reports ────────────────────────────────────────────────────────

/** Only what is in the tree and was reported, in the order of the tree, as the device keeps it. */
function clean(tree, values) {
    const out = {};
    for (const [k, spec] of Object.entries(tree)) {
        const v = values[k];
        if (v === undefined || Number.isNaN(v)) continue;
        if (isParameter(spec)) { out[k] = kept(spec, v); continue; }
        const part = clean(spec, v);
        if (Object.keys(part).length) out[k] = part;
    }
    return out;
}

/** A band that was never set can have no frequency: that is an untouched one. */
const bandsOf = (list) => each('b', NUM_BANDS, i => { const b = list[i]; return b && (b.enabled || b.freq >= 20 && b.q >= 0.1) ? b : emptyBand(); });

/** Plain parameters of a block; they can have parts with parameters of their own. */
const flatOf = (params, flat) => Object.fromEntries(Object.entries(params).map(([k, spec]) => [k, isParameter(spec) ? flat?.[spec.id] / (spec.scale ?? 1) : flatOf(spec, flat)]));

/** The settings of a block that is on the device. */
function of(model, n) {
    const tree = treeOf(n);
    if (!tree) return undefined;
    const g = groupOf(n), id = n.id;
    const eq = (side) => { const e = model.eq[`${id}:${side}`] ?? emptyEq(); return { pregain: e.pregain, ...bandsOf(e.bands) }; };
    const values = {
        flat:  () => flatOf(g.params, model.flat[id]),
        eq:    () => eq('m'),
        lr:    () => ({ left: eq('m'), right: eq('r') }),
        dyneq: () => ({ ...model.dyneq[id], low: eq('lo'), high: eq('hi') }),
        drc:   () => { const [full, band1, band2, band3] = model.drcB[id] ?? []; return { ...model.drcG[id], full, band1, band2, band3 }; },
        isf:   () => {
            const s = model.isf[id] ?? { presets: [] };
            return { ...s, ...each('p', s.presetsCount ?? 1, i => { const p = s.presets[i] ?? UNUSED_PRESET; return { ...p, ...bandsOf(p.bands) }; }) };
        }
    }[g.kind]();
    return clean(tree, { ...values, ...(g.adv && { adv: flatOf(g.adv, model.flat[id]) }), enable: model.blocks[id]?.on, filter: model.flat[id]?.[FILTER_PARAM.id] });
}

/** `now` with the settings of a file over it. What those do not mention stays; presets of an ISF are a list, there are as many as the file has.
 *  With `link` the device keeps both ends of a point of a crossover alike. */
function merged(now, file) {
    const out = { ...now };
    if (file?.p1) Object.keys(out).filter(isPreset).forEach(k => { delete out[k]; });
    for (const k in file) out[k] = typeof file[k] === 'object' ? merged(out[k], file[k]) : file[k];
    if (out.link) for (const k of ['f1', 'type1', 'f2', 'type2']) if (out[k] !== undefined) out[`${k}_hi`] = out[k];
    return out;
}

/** The settings of every block of a drawing, by ID: as the device has them, and over them those of a file that is not applied yet. */
function ofGraph(model, g, file = {}) {
    const out = {};
    for (const n of g.nodes) {
        const s = merged(model.graph?.nodes.some(b => b.id === n.id && b.kind === n.kind) ? of(model, n) : undefined, file[n.id]);
        if (Object.keys(s).length) out[n.id] = s;
    }
    return out;
}

/** Do they take the highs away: an EQ that is on, with a low-pass that is on, or a crossover? out: the output of it that is meant. */
function hasLowPass(settings, out = 0) {
    if (settings?.ways !== undefined) return settings.enable !== 0 && graphCore.OUTS[out] !== 'high';
    if (settings?.slope !== undefined) return settings.enable !== 0 && settings.type === 0;
    const sides = settings?.left ? [settings.left, settings.right ?? {}] : [settings ?? {}];
    return settings?.enable !== 0 && sides.every(e => Object.values(e).some(b => b.enabled && eqTypes.isLowPass(b.type)));
}

/** Do they change the phase of what goes through? An Exciter only adds to a signal that it leaves as it is,
 *  and the corner of a DC Blocker is so low that it does not matter in the music. */
function shiftsPhase(n, settings) {
    if (!settings?.enable) return false;
    if (n.kind === TYPE.EQ || n.kind === TYPE.LEFTRIGHT_EQ) return [settings, settings.left, settings.right].some(bandOn);
    return n.kind === TYPE.DRC ? settings.mode > 0 : n.kind === TYPE.STEREO_WIDTH ? settings.mono_bass > 0 || settings['3d'] > 0 : [TYPE.DYNAMIC_EQ, TYPE.ISF, TYPE.DYNAMIC_BASS, TYPE.BASS_ENHANCER, TYPE.CROSSOVER, TYPE.OLD_CROSSOVER, TYPE.LOUDNESS].includes(n.kind);
}
const bandOn = (eq) => Object.values(eq ?? {}).some(b => b?.enabled);

// ─── To the device ───────────────────────────────────────────────────────────

/** Every setting of a block in the order in which it is sent: { at: its name, is: what it is, frame }. */
function items(n, s, override) {
    const id = n.id, kind = groupOf(n).kind, out = [];
    const put = (at, is, frame) => out.push({ at, is: String(is), frame });
    const params = (table, values, at, base = 0) => {
        for (const [k, spec] of Object.entries(table)) {
            if (!isParameter(spec)) params(spec, values?.[k], `${at}${k}.`, base);
            else if (values?.[k] !== undefined) put(at + k, values[k], buildSetParam(id, base + spec.id, wire(spec, values[k])));
        }
    };
    const onWire = (b) => [b.enabled, eqTypes.byteOf(b), b.freq, Math.round(b.gain * 256), Math.round(eqTypes.qOf(b) * 1024)];
    const eq = (at, e, build) => {
        for (let i = 0; i < NUM_BANDS && e?.[`b${i + 1}`]; i++) {
            const b = onWire(e[`b${i + 1}`]), frame = build(i, wire(EQ_PREGAIN, e.pregain ?? 0), ...b);
            if (!i) put(`${at}pregain`, e.pregain, frame);          // it travels with a band
            put(`${at}b${i + 1}`, b, frame);
        }
    };
    if (s.filter !== undefined) put('filter', s.filter, buildSetParam(id, FILTER_PARAM.id, s.filter));
    if (kind === 'flat') { const { enable, filter, adv, ...own } = treeOf(n); params(own, s, ''); }
    if (kind === 'eq') eq('', s, (i, ...v) => buildSetEqBand(id, i, ...v));
    if (kind === 'lr') { eq('left.', s.left, (i, ...v) => buildSetEqBand(id, i, ...v)); eq('right.', s.right, (i, ...v) => buildSetEqBand(id, i | 0x80, ...v)); }
    if (kind === 'dyneq') {
        const all = Object.keys(DYNEQ_PARAMS);
        put('thresholds', all.map(k => s[k]), buildSetDynEqThresholds(...all.map(k => wire(DYNEQ_PARAMS[k], s[k])), id));
        eq('low.', s.low, (i, ...v) => buildSetDynEqBand(false, i, ...v, id));
        eq('high.', s.high, (i, ...v) => buildSetDynEqBand(true, i, ...v, id));
    }
    if (kind === 'drc') { params(DRC_PARAMS, s, ''); ['full', 'band1', 'band2', 'band3'].forEach((k, i) => params(DRC_BAND_PARAMS, s[k], `${k}.`, 0x20 + 8 * i)); }
    if (kind === 'isf') {
        const presets = Object.keys(s).filter(isPreset);
        presets.forEach((k, i) => {
            const p = s[k], { threshold, pregain } = ISF_PRESET_PARAMS;
            put(k, [p.threshold, p.pregain], buildSetIsfPreset(id, i, { thresholdDb: wire(threshold, p.threshold), pregainDb: wire(pregain, p.pregain) }));
            for (let b = 0; b < NUM_BANDS; b++) { const band = p[`b${b + 1}`]; put(`${k}.b${b + 1}`, onWire(band), buildSetIsfBandParams(id, i, b, { bands: { [b]: band } })); }
        });
        put('config', [presets.length, s.rms, s.slew, s.lookahead], buildSetIsfConfig(id, presets.length, s.rms, s.slew, override, s.lookahead));      // the last one: it says how many presets count
    }
    if (s.adv) params(groupOf(n).adv, s.adv, 'adv.');
    if (s.enable !== undefined) put('enable', s.enable, s.enable ? buildEnableModule(id) : buildDisableModule(id));
    return out;
}

/** What a block that has the settings `now` lacks of `file`: { count: how many settings, frames: in the order in which they are sent }. */
function changes(n, now, file, override = null) {
    const want = merged(now, file), has = new Map(items(n, now, override).map(i => [i.at, i.is]));
    const list = items(n, want, override).filter(i => has.get(i.at) !== i.is), frames = (l) => [...new Set(l.map(i => i.frame))];
    if (groupOf(n).kind !== 'drc') return { count: list.length, frames: frames(list) };
    // DRC: in mode full the device writes every band into the first one
    const mode = (m) => buildSetParam(n.id, DRC_PARAMS.mode.id, m), during = want.mode || (list.some(i => i.at.startsWith('band')) ? now.mode || 2 : 0);
    return { count: list.length, frames: [...(during !== now.mode ? [mode(during)] : []), ...frames(list.filter(i => i.at !== 'mode')), ...(during !== want.mode ? [mode(want.mode)] : [])] };
}

return { treeOf, isParameter, kept, of, ofGraph, merged, hasLowPass, shiftsPhase, changes };
})();

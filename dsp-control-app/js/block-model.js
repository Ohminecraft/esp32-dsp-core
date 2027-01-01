/**
 * @file block-model.js
 * @brief What the device reported about its blocks, by block ID and in real units. Built-in and added blocks alike.
 *        No DOM. The CLI and the Schematic tab each keep a model of their own.
 *
 *   model.flat[id][param]      plain parameters, the form of the filters (PARAM_FILTER_FORM) and the hidden ones (from PARAM_HIDDEN on) of any block
 *                                      model.eq[`${id}:${side}`] = { pregain, bands[] }, a band as in eq-types.js
 *   model.dyneq[id]            Dynamic EQ thresholds      model.drcG[id], model.drcB[id][band]     DRC
 *   model.isf[id]              { presets[], rms, ... }    model.graph, model.blocks[id]            graph, state and load
 *   side of an EQ: m = the only one or left, r = right, lo / hi = low and high of a Dynamic EQ
 */

import { CMD, MODULE, PARAM_FILTER_FORM, leToFloat, leToInt32 } from './protocol.js';
import { graphCore } from './graph-core.js';
import { eqTypes } from './eq-types.js';

export const blockModel = (() => {
const TYPE = graphCore.TYPE;
const DRC_GLOBAL = ['mode', 'xover', 'fc1', 'q_lp', 'fc2', 'q_hp'];                              // order of the report
const DRC_BAND = ['threshold', 'ratio', 'attack', 'release', 'pregain', 'lookahead'];

const emptyBand = eqTypes.empty;
const emptyKnee = () => ({ enabled: 0, level: -40, gain: 0, width: 0 });                         // point of the curve of a Compander
const emptyEq = () => ({ pregain: 0, bands: [] });

function empty() {
    return {
        flat: {},           // flat[mod][paramId] = value (as reported)
        eq: {},             // eq[key] = { pregain, bands[] }      key: `${mod}:${'m'|'r'|'lo'|'hi'}`
        dyneq: {},          // dyneq[mod] = { low_thr, ... }
        drcG: {},           // drc globals, per module
        drcB: {},           // drcB[mod][band] = { threshold, ... }
        isf: { [MODULE.ISF_1]: { presets: [] }, [MODULE.ISF_2]: { presets: [] } },
        mask: null, subMask: null, preset: null,
        graph: null, graphRx: graphCore.createReceiver(),
        blocks: {},         // blocks[mod] = { on, runs, load in % of one core }: every effect of the graph
        blocksRx: {},       // the list while its frames come in
        cores: null,        // load of core 0 and 1 in %, null = it does no audio
        sys: {}, sysText: {},       // system settings by key
        crash: '', crashRx: '',     // what the chip recorded when the firmware crashed, see utils/crash_record.h
        firmware: null,     // { dataFormat, build, version, variant }, null = firmware that does not say it
        access: undefined,  // password for apps over WiFi: 0 = none, 2 = there is one; undefined = no WiFi, or older firmware
        update: undefined,  // { state, error, room = bytes it can take over WiFi, 0 = needs USB once }
        sounds: undefined,  // sounds[slot] = { channels, frames }: what is stored; undefined = the device cannot store sounds
        test: undefined     // { kind, out, behind, level, from, to, ms = what is left }: the test signal, kind 0 = none; undefined = older firmware
    };
}

/** The firmware has a second input (USING_AUX_IN): it reports its level, sys.aux_level. */
const hasAux = (model) => model.sys[0x8A] !== undefined;

const isDrc = (model, mod) => mod === MODULE.DRC || mod === MODULE.SUB_DRC ||
    !!model.graph?.nodes.some(n => n.id === mod && n.kind === TYPE.DRC);        // added: the graph comes first

function update(model, frame) {
    const d = frame.data, mod = frame.moduleId;
    const f = (o) => leToFloat(d, o);
    const isf = (id) => (model.isf[id] ||= { presets: [] });
    switch (frame.cmd) {
        case CMD.SET_PARAM: {
            if (d.length < 5) return;
            const p = d[0], v = f(1);
            if (p < PARAM_FILTER_FORM && isDrc(model, mod)) {
                // report layout: 0 mode, 1 xover, 2 fc1, 3 Q(LP) Q6.10, 4 fc2, 5 Q(HP) Q6.10, 0x20.. bands
                if (p >= 0x20 && p <= 0x3F) {
                    const bands = (model.drcB[mod] ||= []);
                    const band = (bands[(p - 0x20) >> 3] ||= {});
                    const key = DRC_BAND[(p - 0x20) & 7];
                    if (key) band[key] = v;         // reported in real units (ratio too)
                } else {
                    const g = (model.drcG[mod] ||= {});
                    const key = DRC_GLOBAL[p];
                    if (key) g[key] = (p === 3 || p === 5) ? v / 1024 : v;
                }
            } else {
                (model.flat[mod] ||= {})[p] = v;
            }
            return;
        }
        case CMD.SET_EQ_BAND:
        case CMD.SET_DYNEQ_LOW_BAND:
        case CMD.SET_DYNEQ_HIGH_BAND: {
            if (d.length < 19) return;
            let idx = d[4], side = 'm';
            if (frame.cmd === CMD.SET_DYNEQ_LOW_BAND) side = 'lo';
            else if (frame.cmd === CMD.SET_DYNEQ_HIGH_BAND) side = 'hi';
            else if (idx & 0x80) { side = 'r'; idx &= 0x7F; }
            const eq = (model.eq[`${mod}:${side}`] ||= emptyEq());
            eq.pregain = f(0);
            eq.bands[idx] = { enabled: d[5] ? 1 : 0, freq: f(7), gain: f(11), ...eqTypes.read(d[6], f(15)) };
            return;
        }
        case CMD.SET_DYNEQ_THRESH:
            if (d.length >= 24) model.dyneq[mod] = { low_thr: f(0), normal_thr: f(4), high_thr: f(8),
                                                     attack: f(12), release: f(16), lookahead: f(20) };
            return;
        case CMD.REPORT_ISF_CONFIG:
            if (d.length >= 13) Object.assign(isf(mod), { rms: f(1), slew: f(5), lookahead: f(9) });
            return;
        case CMD.REPORT_ISF:
            if (d.length >= 16) Object.assign(isf([MODULE.ISF_1, MODULE.ISF_2][d[0]] ?? d[0]), { presetsCount: d[15], lookahead: f(9) });
            return;
        case CMD.REPORT_ISF_PRESET:
            if (d.length >= 9) Object.assign(isf(mod).presets[d[0]] ||= { bands: [] }, { threshold: f(1), pregain: f(5) });
            return;
        case CMD.REPORT_ISF_BAND_PER_PRESET:
            if (d.length >= 16)
                (isf(mod).presets[d[0]] ||= { bands: [] }).bands[d[1]] = { enabled: d[2] ? 1 : 0, freq: f(4), gain: f(8), ...eqTypes.read(d[3], f(12)) };
            return;
        case CMD.REPORT_ENABLE_MASK:
            if (mod === MODULE.SUB_GAIN && d.length === 1) model.subMask = d[0];
            else if (d.length >= 2) model.mask = d[0] | (d[1] << 8);
            return;
        case CMD.CURRENT_PRESET_INDEX:
            if (d.length >= 1) model.preset = d[0];
            return;
        case CMD.REPORT_GRAPH:
            model.graph = model.graphRx.push(d) || model.graph;
            return;
        case CMD.REPORT_BLOCKS:
            if (d[0] === 0) model.blocksRx = {};
            for (let o = 2; o + 5 <= d.length; o += 5)
                model.blocksRx[d[o]] = { on: d[o + 2] & 1, runs: (d[o + 2] >> 1) & 1, load: (d[o + 3] | (d[o + 4] << 8)) / 10 };
            if (d[0] + 1 === d[1]) model.blocks = model.blocksRx;
            return;
        case CMD.REPORT_CORE_LOAD:
            if (d.length >= 4) model.cores = [0, 2].map(o => { const v = d[o] | (d[o + 1] << 8); return v === 0xFFFF ? null : v / 10; });
            return;
        case CMD.SYS_REPORT:
            if (d.length >= 5) model.sys[d[0]] = f(1);
            return;
        case CMD.SYS_TEXT_REPORT:
            model.sysText[d[0]] = new TextDecoder().decode(Uint8Array.from(d.slice(1)));
            return;
        case CMD.CRASH_REPORT:
            model.crashRx = (d[0] ? model.crashRx : '') + new TextDecoder().decode(Uint8Array.from(d.slice(2)));
            if (d[0] + 1 >= d[1]) model.crash = model.crashRx;
            return;
        case CMD.FIRMWARE_REPORT: {
            if (d.length < 7) return;
            const [version, variant = ''] = new TextDecoder().decode(Uint8Array.from(d.slice(6))).split('\0');
            model.firmware = { dataFormat: d[0] | (d[1] << 8), build: leToInt32(d, 2) >>> 0, version, variant };
            return;
        }
        case CMD.ACCESS_REPORT:
            if (d[0] !== 1) model.access = d[0];
            return;
        case CMD.UPDATE_REPORT:
            if (d.length >= 12) model.update = { state: d[0], error: d[1], room: leToInt32(d, 8) >>> 0 };
            return;
        case CMD.SOUND_REPORT:
            if (d[0] === 0) (model.sounds ||= [])[d[1]] = { channels: d[2], frames: leToInt32(d, 3) >>> 0 };
            return;
        case CMD.TEST_REPORT:
            if (d.length >= 20) model.test = { kind: d[0], out: d[1], behind: d[2], level: f(4), from: f(8), to: f(12), ms: leToInt32(d, 16) >>> 0 };
            return;
        case CMD.COMPARE_REPORT:
            if (d.length >= 16) model.compare = { slot: d[0], known: d[1], adds: [f(4), f(8)], trim: f(12) };
            return;
        default:
            return;
    }
}

/**
 * The model of a connected device. Reports change it at once. A complete state dump replaces it, so that nothing stays of a
 * block or preset that the dump does not mention any more.
 */
function createDevice() {
    const dev = {
        model: empty(),
        /** 'graph' or 'blocks': a complete one has come in. 'state': end of a state dump, dev.model is a new object. */
        onFrame(frame) {
            const sys = frame.moduleId === MODULE.SYSTEM;
            if (frame.cmd === CMD.REPORT_ISF_CONFIG && frame.moduleId === MODULE.ISF_1) { next = empty(); sawPreset = false; }   // a dump starts with it
            const { graph, blocks } = dev.model;
            update(dev.model, frame);
            if (next) update(next, frame);
            if (frame.cmd === CMD.CURRENT_PRESET_INDEX) sawPreset = true;
            if (next && sawPreset && sys && frame.cmd === CMD.ACK_RESPONSE && frame.data[0] === 0) {
                next.cores = dev.model.cores;
                dev.model = next;
                next = null;
                return 'state';
            }
            if (next && sawPreset) return undefined;            // both are part of the dump
            return dev.model.graph !== graph ? 'graph' : dev.model.blocks !== blocks ? 'blocks' : undefined;
        }
    };
    let next = null, sawPreset = false;             // the dump that is coming in
    return dev;
}

return { empty, update, createDevice, hasAux, emptyBand, emptyKnee, emptyEq };
})();

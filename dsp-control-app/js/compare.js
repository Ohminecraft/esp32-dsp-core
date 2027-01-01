/**
 * @file compare.js
 * @brief Two settings of the device side by side, A and B: graph and settings of all blocks. No DOM.
 *
 * Both begin as what runs then. An edit, a preset or a file changes the one that runs; the other one is kept here and nowhere else. The device
 * lowers the louder one (audio/compare.h in the firmware) as long as it gets a sign of life.
 */

import { CMD, MODULE, buildFrame } from './protocol.js';
import { graphCore } from './graph-core.js';
import { blockSettings } from './block-settings.js';

export const compare = (() => {
const LOWER_MAX = 24;                                   // dB, as in the firmware

/**
 * @param io.device      blockModel.createDevice()
 * @param io.transfer    graphTransfer.create()
 */
function create({ device, transfer }) {
    let on = false, slot = 0, kept = [], fresh = [];
    const now = () => ({ graph: graphCore.clone(device.model.graph), settings: blockSettings.ofGraph(device.model, device.model.graph) });
    const lost = () => { on = false; slot = 0; kept = []; };

    return {
        get on() { return on; },
        /** 0: A runs, 1: B, null: neither, a change from one to the other has failed. */
        get slot() { return slot; },

        async start() {
            await transfer.tell(1, true);
            on = true;
            slot = 0;
            kept = [now(), now()];
            fresh = [false, true];
        },
        async pick(i) {
            if (!on || i === slot) return;
            if (slot !== null) kept[slot] = now();
            slot = null;                                // what runs until all of it is there is neither of them
            await transfer.swap(i + 1, kept[i].graph, kept[i].settings, fresh[i]);
            if (!on) return;
            slot = i;
            fresh[i] = false;
        },
        /** The other one becomes what runs now. */
        copy() {
            if (!on || slot === null) return;
            kept[1 - slot] = now();
            fresh[1 - slot] = true;
        },
        /** What runs stays. */
        async stop() {
            lost();
            await transfer.tell(0);
        },
        lost,
        /** To be sent every second, null: nothing. */
        beat() {
            if (!on || slot === null) return null;
            return buildFrame(CMD.COMPARE, MODULE.SYSTEM, device.model.compare?.slot === 0 ? [slot + 1, 0] : []);
        },
        /** How much the device lowers each of them, in dB. null: not known yet. */
        trims() {
            const c = device.model.compare;
            return on && c?.known === 3 ? c.adds.map(v => Math.max(-LOWER_MAX, Math.min(...c.adds) - v)) : null;
        }
    };
}

return { create };
})();

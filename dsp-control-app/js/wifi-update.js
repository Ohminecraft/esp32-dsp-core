/**
 * @file wifi-update.js
 * @brief Sends a firmware to the device over WiFi, see src/control/wifi/fw_update.h. A browser on a phone can do it, too. No page in here; the
 *        screen is update-ui.js. Over USB, with the bootloader: firmware/index.js.
 *
 * The files come from the GitHub Pages of the project (scripts/pages.py): a page may not read those of the releases.
 */
import { CMD, MODULE, buildFrame } from './protocol.js';
import { accessCore } from './access.js';

export const updateCore = (() => {
const FILES = 'https://ohminecraft.github.io/esp32-dsp-core/firmware/';
const BLOCK = 4096, APP = 0x10000, INFO = 0x120, OVER_WIFI = 2;
const CHIPS = { 0: 'ESP32', 9: 'ESP32-S3' };
const ERRORS = ['', 'the device needs one installation over USB first', 'the firmware is too large for it', 'this is no firmware of the DSP Core', 'this firmware is for another chip',
                'this version stores presets and settings in another way, install it over USB', 'the device has no memory for it now', 'its flash could not be written', 'the firmware arrived damaged',
                'the device stopped it'];

const u16 = (b, o) => b[o] | b[o + 1] << 8, u32 = (b, o) => (u16(b, o) | u16(b, o + 2) << 16) >>> 0;
const le32 = (v) => [v & 255, v >>> 8 & 255, v >>> 16 & 255, v >>> 24];
const text = (b, o, max) => { let s = ''; for (let i = o; i < o + max && b[i]; i++) s += String.fromCharCode(b[i]); return s; };

/** What is in an _update.bin or an _install.bin: { chip, info, data }. An Error with a readable text: neither of them */
function read(bytes) {
    const at = [0, APP].find(o => bytes[o] === 0xE9 && text(bytes, o + INFO, 8) === 'DSPCORE');
    if (at === undefined) throw new Error('This is no firmware of the DSP Core');
    const b = bytes.subarray(at), i = INFO;
    return { chip: CHIPS[u16(b, 12)], data: b, info: { dataFormat: u16(b, i + 10), build: u32(b, i + 12), version: text(b, i + 16, 16), variant: text(b, i + 32, 32), overWifi: !!(b[i + 64] & OVER_WIFI) } };
}

/** Why this firmware cannot go to the device that way, '' = it can. device: what it reported, { firmware, update } */
function refused(file, device) {
    const mine = /^esp32s3/.test(device.firmware?.variant ?? '') ? CHIPS[9] : CHIPS[0];
    if (!device.update?.room) return 'This device needs one installation over USB first, then it takes the next ones over WiFi';
    if (file.chip !== mine) return `This firmware is for the ${file.chip ?? 'another chip'}, the device is an ${mine}`;
    if (!file.info.overWifi) return 'With this firmware the device would take no other one over WiFi: install it over USB';
    if (file.info.dataFormat !== device.firmware.dataFormat) return 'This version stores presets and settings in another way: install it over USB';
    return file.data.length > device.update.room ? 'This firmware is too large to be installed over WiFi' : '';
}

/** The versions that can be had: [{ tag, version, build, pre, date, variants, files }], the newest first */
async function list(get = fetch) {
    const r = await get(`${FILES}index.json`, { cache: 'no-cache' });
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    return (await r.json()).versions.map(v => ({ ...v, variants: Object.keys(v.files) }));
}

async function download(version, variant, get = fetch) {
    const f = version.files[variant], r = await get(FILES + f.name);
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    const bytes = new Uint8Array(await r.arrayBuffer());
    if (accessCore.hex(accessCore.sha256(bytes)) !== f.sha256) throw new Error('The file arrived damaged, try again');
    return bytes;
}

return { list, download, read, refused, le32, BLOCK, ERRORS };
})();

export class WifiUpdate {
    ANSWER_MS = 5000;       // to the order
    BLOCK_MS = 12000;       // to a block: the device gives up after 15 s
    #waits = null; #run = 0;

    /** @param io.send(frame)   a promise */
    constructor(io) { this.io = io; }

    get active() { return this.#run > 0; }

    onFrame(frame) {
        if (frame.cmd !== CMD.UPDATE_REPORT || frame.data.length < 12) return;
        const d = frame.data, v = (o) => (d[o] | d[o + 1] << 8 | d[o + 2] << 16 | d[o + 3] << 24) >>> 0;
        this.#waits?.({ state: d[0], error: d[1], ahead: d[2], written: v(4) });
    }
    /** The connection is gone, or the user does not want it any more. */
    stop(why = 'Cancelled') { this.#waits?.({ stopped: why }); }

    /** Resolved: the device has all of it and restarts. Rejected: it goes on with the firmware that it has. progress(part 0..1) */
    async send(data, progress = () => {}) {
        if (this.active) throw new Error('A firmware is on its way already');
        this.#run = 1;
        const reports = [];
        let wake = null, begun = false;
        this.#waits = (r) => { reports.push(r); wake?.(); };
        const next = async (ms) => {
            if (!reports.length) await new Promise(r => { const t = setTimeout(r, ms); wake = () => { clearTimeout(t); r(); }; });
            wake = null;
            const r = reports.shift();
            if (r?.state === 0 && !r.error && !begun) return next(ms);          // from before the order
            if (!r) throw new Error('The device does not answer');
            if (r.stopped) throw new Error(r.stopped);
            if (r.state === 0) throw new Error(`Not installed: ${updateCore.ERRORS[r.error] || 'the device refused it'}`);
            return r;
        };
        const order = (bytes) => this.io.send(buildFrame(CMD.UPDATE, MODULE.SYSTEM, bytes));
        try {
            await order([1, ...updateCore.le32(data.length)]);
            let r = await next(this.ANSWER_MS), sent = 0;
            begun = true;
            for (;;) {
                while (sent < data.length && sent - r.written < r.ahead * updateCore.BLOCK) {
                    const block = data.subarray(sent, sent + updateCore.BLOCK);
                    await this.io.send(buildFrame(CMD.UPDATE_DATA, MODULE.SYSTEM, [...updateCore.le32(sent), ...block]));
                    sent += block.length;
                }
                r = await next(this.BLOCK_MS);
                progress(r.written / data.length);
                if (r.state === 2) return;
            }
        } catch (e) {
            if (begun) await order([2]).catch(() => {});
            throw e;
        } finally { this.#run = 0; this.#waits = null; }
    }
}

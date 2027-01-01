/**
 * @file image.js
 * @brief What is in an install file (<variant>_install.bin) and on a device, and what the device would lose. Only bytes: no port, no network.
 *
 * An install file is the flash from address 0 on: bootloader, partition table, otadata, firmware, and 0xFF between them. The firmware says what
 * it is at a fixed place, see src/utils/firmware_info.h.
 */
const TABLE = 0x8000, TABLE_SIZE = 0x1000, INFO = 0x120;         // INFO: from the start of the firmware on
const CHIPS = { 0: { name: 'ESP32', boot: 0x1000 }, 9: { name: 'ESP32-S3', boot: 0 } };        // by the ID in the header of an image
const IMAGE_MAGIC = 0xE9;

const u16 = (b, o) => b[o] | b[o + 1] << 8;
const u32 = (b, o) => (b[o] | b[o + 1] << 8 | b[o + 2] << 16 | b[o + 3] << 24) >>> 0;
const text = (b, o, max) => { const e = b.indexOf(0, o); return Buffer.from(b.subarray(o, Math.min(e < 0 ? b.length : e, o + max))).toString('latin1'); };

/** [{ name, type, subtype, offset, size }], null: there is none */
function parseTable(b) {
    const list = [];
    for (let o = 0; o + 32 <= b.length && u16(b, o) === 0x50AA; o += 32)
        list.push({ name: text(b, o + 12, 16), type: b[o + 2], subtype: b[o + 3], offset: u32(b, o + 4), size: u32(b, o + 8) });
    return list.length ? list : null;
}

/** Like crc32() of zlib, but it starts with 0: what ESP-IDF has in otadata. */
function crcOf(b) {
    let c = 0;
    for (const v of b) { c ^= v; for (let i = 0; i < 8; i++) c = c >>> 1 ^ (c & 1 ? 0xEDB88320 : 0); }
    return ~c >>> 0;
}

/**
 * The partition whose firmware runs: there are two since 2.1, and an update over WiFi goes into the other one. entries: the first 32 bytes of
 * both sectors of otadata, each [number u32][20][state u32][checksum of the number u32]; the higher number counts.
 */
function runningApp(table, entries = []) {
    const apps = table?.filter(p => p.type === 0) ?? [], slots = apps.filter(p => p.subtype >= 0x10 && p.subtype < 0x20).sort((a, b) => a.subtype - b.subtype);
    const last = Math.max(0, ...entries.filter(b => u32(b, 0) !== 0xFFFFFFFF && u32(b, 28) === crcOf(b.subarray(0, 4)) && ![3, 4].includes(u32(b, 24))).map(b => u32(b, 0)));
    return last && slots.length ? slots[(last - 1) % slots.length] : apps[0];
}

/** What a firmware says about itself, b = its first 0x200 bytes at least. null: it is another one, or from before it did */
function parseInfo(b) {
    if (b.length < INFO + 68 || text(b, INFO, 8) !== 'DSPCORE') return null;
    return { dataFormat: u16(b, INFO + 10), build: u32(b, INFO + 12), version: text(b, INFO + 16, 16), variant: text(b, INFO + 32, 32),
             freesPins: u16(b, INFO + 8) >= 68 && (b[INFO + 64] & 1) === 1 };      // see quiet.js
}

const find = (table, name) => table?.find(p => p.name === name);
const same = (a, b) => !!a && !!b && a.offset === b.offset && a.size === b.size;

/** without the 0xFF at its end, up to a whole sector: writing erases whole ones. Not for otadata: its second sector may say that the other firmware runs */
function trimmed(b) {
    let n = b.length;
    while (n && b[n - 1] === 0xFF) n--;
    return b.subarray(0, Math.min(b.length, Math.ceil(n / 0x1000) * 0x1000));
}

/** { chip, flash = size it is made for, table, info, parts: [{ name, address, data }] }. An Error with a readable text: it cannot be used */
function readInstall(b) {
    const chip = Object.values(CHIPS).find(c => b[c.boot] === IMAGE_MAGIC && CHIPS[u16(b, c.boot + 12)] === c);
    const table = parseTable(b.subarray(TABLE, TABLE + TABLE_SIZE)), app = table?.find(p => p.type === 0);
    if (!chip || !app || b[app.offset] !== IMAGE_MAGIC || CHIPS[u16(b, app.offset + 12)] !== chip) throw new Error('This is not an install file of the DSP Core');
    if (b.length > app.offset + app.size) throw new Error('The firmware does not fit into its partition');
    const parts = [{ name: 'bootloader', address: chip.boot, end: TABLE }, { name: 'partition table', address: TABLE, end: TABLE + TABLE_SIZE }];
    const ota = table.find(p => p.type === 1 && p.subtype === 0);
    if (ota) parts.push({ name: 'boot data', address: ota.offset, end: ota.offset + ota.size });
    parts.push({ name: 'firmware', address: app.offset, end: b.length });
    return { chip: chip.name, flash: 1 << 20 + (b[chip.boot + 3] >> 4), table, info: parseInfo(b.subarray(app.offset)),
             parts: parts.map(({ name, address, end }) => ({ name, address, data: ['firmware', 'boot data'].includes(name) ? b.subarray(address, end) : trimmed(b.subarray(address, end)) })).filter(p => p.data.length) };
}

/** What runs on a device: 'dsp', 'other' = some other firmware, 'empty' */
function kindOf(device) {
    if (device.info || find(device.table, 'nvs2')) return 'dsp';
    return device.table ? 'other' : 'empty';
}

/**
 * device: { chip, flash, table, info } as it was read from the flash. Returns
 *   refused    a text: this file is not for this device
 *   kind       see kindOf()
 *   upgrade    what gets lost although the rest stays: [] or ['sounds']; null = the flash has to be erased
 *   why        ... because of 'format' (stored data) or 'partitions'
 *   fresh      what gets lost when everything is erased
 */
function plan(install, device) {
    const kind = kindOf(device), MB = 1 << 20;
    if (device.chip !== install.chip) return { kind, refused: `This is an ${device.chip}, the firmware is for the ${install.chip}` };
    if (device.flash && device.flash < install.flash) return { kind, refused: `The flash has ${device.flash / MB} MB, the firmware needs ${install.flash / MB} MB` };
    if (kind !== 'dsp') return { kind, upgrade: null, why: kind, fresh: kind === 'other' ? ['firmware'] : [] };
    const sounds = find(device.table, 'sounds'), fresh = ['presets', 'settings', ...(sounds ? ['sounds'] : [])];
    const format = (info) => info?.dataFormat ?? 1;                             // firmware that does not say it
    const why = format(device.info) !== format(install.info) ? 'format'
        : ['nvs', 'nvs2'].every(name => same(find(device.table, name), find(install.table, name))) ? '' : 'partitions';
    return { kind, why, fresh, upgrade: why ? null : sounds && !same(sounds, find(install.table, 'sounds')) ? ['sounds'] : [] };
}

module.exports = { TABLE, TABLE_SIZE, parseTable, runningApp, parseInfo, readInstall, kindOf, plan };

/**
 * @file firmware-core.js
 * @brief What the app says about a firmware, and what it offers to install. No page: the screen is firmware-ui.js, the work is done in
 *        the main process (firmware/index.js).
 *
 *   info      what a device reports: { dataFormat, build, version, variant }     null = firmware that does not say it
 *   release   { tag, pre, version, build, date, variants }                       as firmwareAPI.list() gives them, the newest first
 */
export const firmwareCore = (() => {
const VARIANTS = { full: 'Full: WiFi, display', encoder: 'WiFi, encoder', pots: 'WiFi, potentiometers', serial: 'USB only', serial_encoder: 'USB only, encoder', serial_pots: 'USB only, potentiometers' };
const CHIPS = { esp32s3: 'ESP32-S3', esp32: 'ESP32' };
const LOST = { presets: 'the presets', settings: 'the settings and the WiFi network', sounds: 'the sounds', firmware: 'the firmware that is on it' };

const parts = (variant) => { const [, chip, kind] = /^(esp32s3|esp32)(?:_(\w+))?$/.exec(variant ?? '') ?? []; return { chip: CHIPS[chip], kind }; };

/** '2.0, build 67' */
const version = (v) => v.build ? `${v.version}, build ${v.build}` : v.version;
/** The same with what it was built for: '2.0, build 67, esp32s3_full'. */
const text = (info) => [version(info) + (info.build ? '' : ', own build'), info.variant].filter(Boolean).join(', ');
const variantName = (variant) => VARIANTS[parts(variant).kind] ?? variant;

/** 'the presets, the settings and the WiFi network and the sounds' is hard to read: a list */
const lost = (what) => what.map(w => LOST[w]);

/** The variants of a release for a chip ('ESP32-S3'; undefined: for all of them): [{ chip, list: [{ variant, name }] }]. */
function variants(release, chip) {
    const order = Object.keys(VARIANTS), groups = [];
    for (const c of Object.values(CHIPS)) {
        if (chip && chip !== c) continue;
        const list = (release?.variants ?? []).filter(v => parts(v).chip === c).sort((a, b) => order.indexOf(parts(a).kind) - order.indexOf(parts(b).kind));
        if (list.length) groups.push({ chip: c, list: list.map(variant => ({ variant, name: variantName(variant) })) });
    }
    return groups;
}

/** The one that is offered first: that of the device. undefined: the user has to choose. */
const variantFor = (release, info, chosen) => [chosen, info?.variant].find(v => v && release?.variants.includes(v));

/** A device that is not known yet can have any chip. */
const chipOf = (info) => parts(info?.variant).chip;

return { text, version, variantName, variants, variantFor, chipOf, lost };
})();

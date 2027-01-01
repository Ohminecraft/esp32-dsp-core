/**
 * @file eq-types.js
 * @brief The filters that a band of an EQ can be, and how a band travels. No DOM.
 *
 * A band is { enabled, type, freq, gain, q, slope, ripple }. type is the number in the firmware (EQFilterType), slope 0 to 3 for 12 to 48 dB per
 * octave, ripple in dB. On the wire type and slope share a byte, bits 0-4 and 5-7, and the ripple is where others have their Q.
 * Butterworth, Bessel, Chebyshev and the all-pass are there since January 2027: graphCore says whether a device has them, canSlope.
 */

export const eqTypes = (() => {
// Name in the CLI and in files, name in the app, what it has besides a frequency
const LIST = [
    ['pk', 'PK', 'gain q'], ['ls', 'LS', 'gain q'], ['hs', 'HS', 'gain q'], ['lp', 'LP', 'q'], ['hp', 'HP', 'q'], ['bp', 'BP', 'q'], ['notch', 'Notch', 'q'],
    ['lp1', 'LP1', ''], ['hp1', 'HP1', ''],
    ['lp_bw', 'LP Butterworth', 'slope'], ['hp_bw', 'HP Butterworth', 'slope'], ['lp_bessel', 'LP Bessel', 'slope'], ['hp_bessel', 'HP Bessel', 'slope'],
    ['lp_cheb', 'LP Chebyshev', 'slope ripple'], ['hp_cheb', 'HP Chebyshev', 'slope ripple'], ['ap', 'All-pass', 'q']
];
const NAMES = LIST.map(t => t[0]), TITLES = LIST.map(t => t[1]), FIELDS = LIST.map(t => t[2].split(' '));
const SLOPES = ['12', '24', '36', '48'];
const FIRST_NEW = NAMES.indexOf('lp_bw');

const empty = () => ({ enabled: 0, type: 0, freq: 1000, gain: 0, q: 0.707, slope: 0, ripple: 0.5 });
/** field: gain, q, slope or ripple */
const has = (type, field) => !!FIELDS[type]?.includes(field);
const isNew = (type) => type >= FIRST_NEW;
const isLowPass = (type) => !!NAMES[type]?.startsWith('lp');

/** From the byte with the type, and the number that is a Q or a ripple. */
function read(byte, value) {
    const type = byte & 31, usual = empty();
    return { type, slope: byte >> 5, ...(has(type, 'ripple') ? { q: usual.q, ripple: value } : { q: value, ripple: usual.ripple }) };
}
const byteOf = (b) => b.type | (has(b.type, 'slope') ? b.slope << 5 : 0);
const qOf = (b) => has(b.type, 'ripple') ? b.ripple : b.q;

return { NAMES, TITLES, SLOPES, empty, has, isNew, isLowPass, read, byteOf, qOf };
})();

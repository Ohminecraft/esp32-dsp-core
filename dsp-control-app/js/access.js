/**
 * @file access.js
 * @brief The password of a device for apps that come over WiFi: logging in, setting one, remembering it. No page in here; the protocol is in
 *        src/control/wifi/access.h.
 *
 * The password itself goes nowhere and is not stored. A key is made out of it, with the salt of the device, and that is what this browser keeps.
 * SHA-256 is written out because a page that does not come over https has no crypto.subtle.
 */
import { CMD, MODULE, buildFrame } from './protocol.js';

export const accessCore = (() => {
const ROUNDS = 20000;                           // PBKDF2; part of the key, so never change it
const PASSWORD_MIN = 4, PASSWORD_MAX = 64;

const primes = (n) => { const list = []; for (let i = 2; list.length < n; i++) if (list.every(p => i % p)) list.push(i); return list; };
const part = (x) => Math.floor((x - Math.floor(x)) * 2 ** 32) | 0;
const K = Int32Array.from(primes(64), p => part(Math.cbrt(p))), START = Int32Array.from(primes(8), p => part(Math.sqrt(p)));
const W = new Int32Array(64);

/** One block of 64 bytes at `o`, into h. */
function mix(h, b, o) {
    for (let i = 0; i < 16; i++) W[i] = b[o + 4 * i] << 24 | b[o + 4 * i + 1] << 16 | b[o + 4 * i + 2] << 8 | b[o + 4 * i + 3];
    for (let i = 16; i < 64; i++) {
        const x = W[i - 15], y = W[i - 2];
        W[i] = W[i - 16] + W[i - 7] + ((x >>> 7 | x << 25) ^ (x >>> 18 | x << 14) ^ x >>> 3) + ((y >>> 17 | y << 15) ^ (y >>> 19 | y << 13) ^ y >>> 10) | 0;
    }
    let [a, c, d, e, f, g, i, j] = h;
    for (let n = 0; n < 64; n++) {
        const t = j + ((f >>> 6 | f << 26) ^ (f >>> 11 | f << 21) ^ (f >>> 25 | f << 7)) + (f & g ^ ~f & i) + K[n] + W[n] | 0;
        const u = ((a >>> 2 | a << 30) ^ (a >>> 13 | a << 19) ^ (a >>> 22 | a << 10)) + (a & c ^ a & d ^ c & d) | 0;
        j = i; i = g; g = f; f = e + t | 0; e = d; d = c; c = a; a = t + u | 0;
    }
    h[0] += a; h[1] += c; h[2] += d; h[3] += e; h[4] += f; h[5] += g; h[6] += i; h[7] += j;
}

/** Goes on from the state h, which has taken `before` bytes, a whole number of blocks. */
function finish(h, before, data) {
    const whole = data.length & ~63, rest = data.length - whole, tail = new Uint8Array(rest < 56 ? 64 : 128), bits = (before + data.length) * 8;
    for (let o = 0; o < whole; o += 64) mix(h, data, o);
    tail.set(data.subarray(whole));
    tail[rest] = 0x80;
    new DataView(tail.buffer).setUint32(tail.length - 4, bits >>> 0);
    new DataView(tail.buffer).setUint32(tail.length - 8, Math.floor(bits / 2 ** 32));
    for (let o = 0; o < tail.length; o += 64) mix(h, tail, o);
    const out = new Uint8Array(32);
    for (let i = 0; i < 32; i++) out[i] = h[i >> 2] >>> 24 - 8 * (i & 3);
    return out;
}
const sha256 = (data) => finish(START.slice(), 0, data);

/** data -> HMAC-SHA256 with this key. The key is worked in only once. */
function hmac(key) {
    const k = new Uint8Array(64), pad = (x) => { const h = START.slice(); mix(h, k.map(b => b ^ x), 0); return h; };
    k.set(key.length > 64 ? sha256(key) : key);
    const inner = pad(0x36), outer = pad(0x5C);
    return (data) => finish(outer.slice(), 64, finish(inner.slice(), 64, data));
}

/** PBKDF2-HMAC-SHA256, 32 bytes */
function keyOf(password, salt, rounds = ROUNDS) {
    const f = hmac(new TextEncoder().encode(password.normalize('NFC')));
    let u = f(Uint8Array.from([...salt, 0, 0, 0, 1]));
    const key = u.slice();
    for (let n = 1; n < rounds; n++) { u = f(u); for (let i = 0; i < 32; i++) key[i] ^= u[i]; }
    return key;
}
const proof = (key, random) => hmac(key)(Uint8Array.from(random));

const hex = (bytes) => [...bytes].map(b => b.toString(16).padStart(2, '0')).join('');
const unhex = (text) => Uint8Array.from(text.match(/../g) ?? [], h => parseInt(h, 16));

/** Why this cannot be a password, '' = it can. */
const wrong = (password) => password.length < PASSWORD_MIN ? `A password has ${PASSWORD_MIN} characters at least` : password.length > PASSWORD_MAX ? `A password has ${PASSWORD_MAX} characters at most` : '';

/** Keys that logged in before, by the salt of the password: a new password has another one. storage: localStorage */
function keys(storage) {
    const NAME = 'dsp_access', MAX = 10;
    const all = () => { try { return Object.entries(JSON.parse(storage.getItem(NAME)) ?? {}); } catch { return []; } };
    return {
        get: (salt) => { const k = all().find(([s]) => s === salt)?.[1]; return typeof k === 'string' && k.length === 64 ? k : null; },
        set: (salt, key) => { try { storage.setItem(NAME, JSON.stringify(Object.fromEntries([[salt, key], ...all().filter(([s]) => s !== salt)].slice(0, MAX)))); } catch { /* the browser keeps nothing */ } }
    };
}

return { sha256, hmac, keyOf, proof, hex, unhex, wrong, keys, PASSWORD_MAX };
})();

/**
 * @param io.send(frame)
 * @param io.keys               see accessCore.keys()
 * @param io.ask({ wrong, wait })   the user has to type it; wrong: the last one was; wait: not before so many seconds
 * @param io.opened()           logged in: the device answers now
 * @param io.later(then, ms)
 */
export class AccessClient {
    locked = false;
    #salt = null; #random = ''; #wait = 0; #sent = null; #run = 0;

    constructor(io) { this.io = io; }

    /** Connected or disconnected */
    connection() { this.locked = false; this.#salt = this.#sent = null; this.#random = ''; this.#run++; }

    onFrame(frame) {
        if (frame.cmd !== CMD.ACCESS_REPORT) return;
        const [state, wait] = frame.data;
        if (state !== 1) {
            if (this.#sent) this.io.keys.set(accessCore.hex(this.#salt), this.#sent);
            this.#sent = null;
            if (this.locked) { this.locked = false; this.io.opened(); }
            return;
        }
        if (frame.data.length < 26) return;
        const random = accessCore.hex(frame.data.slice(10, 26)), again = random === this.#random, first = !this.locked, had = this.#sent;
        if (again && !(had && wait) && !first) return;                  // the answer to something that was sent before
        this.locked = true;
        this.#salt = frame.data.slice(2, 10);
        this.#random = random;
        this.#wait = wait;
        this.#sent = null;
        const kept = this.io.keys.get(accessCore.hex(this.#salt)), wrong = !!had && !again;
        if (!kept || wrong) { this.io.ask({ wrong, wait }); return; }
        if (!wait) { this.#prove(kept); return; }
        const run = this.#run;
        this.io.later(() => { if (run === this.#run && this.locked && !this.#sent) this.#prove(kept); }, wait * 1000);      // somebody else typed a wrong one
    }

    #prove(key) {
        this.#sent = key;
        this.io.send(buildFrame(CMD.ACCESS, MODULE.SYSTEM, [1, ...accessCore.proof(accessCore.unhex(key), accessCore.unhex(this.#random))]));
    }

    login(password) { if (this.locked) this.#prove(accessCore.hex(accessCore.keyOf(password, this.#salt))); }

    /** The frame that sets a password, null = none any more. This app goes on without being asked. */
    change(password, salt = crypto.getRandomValues(new Uint8Array(8))) {
        if (password === null) return buildFrame(CMD.ACCESS, MODULE.SYSTEM, [3]);
        const key = accessCore.keyOf(password, salt);
        this.io.keys.set(accessCore.hex(salt), accessCore.hex(key));
        return buildFrame(CMD.ACCESS, MODULE.SYSTEM, [2, ...salt, ...key]);
    }
}

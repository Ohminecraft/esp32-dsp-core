/**
 * @file quiet.js
 * @brief Before the chip restarts into its bootloader: asks the firmware to be silent and to hold its output pins, see src/control/quiet_pins.h.
 */
const { WebPort } = require('./port');

const INSTALL = 0x6E, READY = 0x6F, SYSTEM = 0xF0;      // src/control/sys_cmd.h
const ANSWER_MS = 800;                                  // it fades out first, 50 to 150 ms

const sum = (b) => b.reduce((x, y) => x ^ y, 0);
const ASK = Buffer.from([0xAA, 0x55, INSTALL, SYSTEM, 0, 0, INSTALL ^ SYSTEM]);

/** The pins in the answer among everything that came, null: not there (yet) */
function pinsIn(b) {
    for (let o = b.indexOf(0xAA); o >= 0 && o + 7 <= b.length; o = b.indexOf(0xAA, o + 1)) {
        const end = o + 6 + b.readUInt16LE(o + 4);
        if (b[o + 1] === 0x55 && b[o + 2] === READY && b[o + 3] === SYSTEM && end < b.length && sum(b.subarray(o + 2, end)) === b[end]) return [...b.subarray(o + 6, end)];
    }
    return null;
}

/** The GPIOs that are held now. null: no answer, from older firmware, another one or an empty chip */
async function quiet(SerialPort, path, ids, answerMs = ANSWER_MS) {
    const port = new WebPort(SerialPort, path, ids);
    try { await port.open({ baudRate: 115200 }); } catch (e) { return null; }       // the bootloader finds the same, and says it
    let timer;
    const ask = async () => {
        const reader = port.readable.getReader();
        await port.writable.getWriter().write(ASK);
        for (let got = Buffer.alloc(0); ;) {
            const { value, done } = await reader.read();
            if (done) return null;
            got = Buffer.concat([got, value]);
            const pins = pinsIn(got);
            if (pins) return pins;
        }
    };
    try { return await Promise.race([ask().catch(() => null), new Promise(r => { timer = setTimeout(r, answerMs, null); })]); }
    finally { clearTimeout(timer); await port.close(); }
}

module.exports = { quiet };

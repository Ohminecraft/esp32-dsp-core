/**
 * @file flasher.js
 * @brief Reads and writes the flash of an ESP32 over its USB port, with the bootloader in its ROM: works without any firmware on it.
 *        The protocol is that of esptool-js by Espressif.
 */
const { createHash } = require('crypto');
const { WebPort } = require('./port');
const image = require('./image');

const BAUD = 460800;                                    // of a USB-UART chip; the USB port of the S3 itself has no baud rate
const S3_BOOT_MODE = 0x6000812C;                        // RTC_CNTL_OPTION1_REG, bit 0: stay in the bootloader after the next reset
const S3_HOLD = [0x600080D8, 0x600080DC];              // RTC_CNTL_PAD_HOLD_REG: GPIO 0 to 21, RTC_CNTL_DIG_PAD_HOLD_REG: from 22 on, bit 1 is GPIO 22
const MB = 1 << 20;

const tidy = (e) => String(e?.message ?? e);

class Flasher {
    /** @param load   gives esptool-js. The bundle: the version of Node in older Electrons cannot load the parts */
    constructor(SerialPort, load = () => import('esptool-js/bundle.js').catch(() => { throw new Error('A part of the app is missing, run npm install in its folder'); })) {
        Object.assign(this, { SerialPort, load, loader: null });
    }

    /** Puts the chip into its bootloader. mode 'no_reset': somebody else did */
    async open(path, ids, mode = 'default_reset') {
        const { ESPLoader, Transport } = await this.load();
        const device = new WebPort(this.SerialPort, path, ids);
        this.transport = new Transport(device);
        this.transport.trace = () => {};                // it goes to the console also when nobody has asked for it
        this.said = [];
        const say = (t) => { this.said.push(String(t).trim()); };
        this.loader = new ESPLoader({ transport: this.transport, baudrate: BAUD, romBaudrate: 115200, terminal: { clean() {}, writeLine: say, write: say } });
        const { loader } = this, detect = loader.detectChip.bind(loader);
        loader.detectChip = async (m) => {
            await detect(m);                            // 0.8.1 asks an S3 for its revision at an address that only the ESP32 has
            if (loader.chip.CHIP_NAME === 'ESP32-S3') loader.chip.getChipRevision = null;
        };
        try { await loader.main(mode); }
        catch (e) {
            await this.close(false);
            if (/in use|does not open|unplugged/.test(tidy(e))) throw e;
            throw Object.assign(new Error(`The chip at ${path} does not answer`), { bootButton: true, cause: e });
        }
        const size = await loader.detectFlashSize();
        this.chip = { chip: loader.chip.CHIP_NAME, flash: size ? parseInt(size) * (/KB/.test(size) ? 1024 : MB) : 0 };
        return this.chip;
    }

    /** What is on the chip, for image.plan() */
    async look() {
        const table = image.parseTable(await this.loader.readFlash(image.TABLE, image.TABLE_SIZE));
        const ota = table?.find(p => p.type === 1 && p.subtype === 0), entries = [];
        if (ota) for (const at of [0, ota.size / 2]) entries.push(await this.loader.readFlash(ota.offset + at, 32));
        const app = image.runningApp(table, entries);
        return { ...this.chip, table, info: app ? image.parseInfo(await this.loader.readFlash(app.offset, 0x200)) : null };
    }

    /**
     * Writes the parts that are not on the chip yet, each checked afterwards. progress(step, done, total): 'erase', 'compare', 'write'.
     * Returns the names of the parts written.
     */
    async write(parts, erase, progress = () => {}) {
        let todo = parts;
        if (erase) { progress('erase'); await this.loader.eraseFlash(); }
        else {
            progress('compare');
            todo = [];
            for (const p of parts) if (await this.loader.flashMd5sum(p.address, p.data.length) !== createHash('md5').update(p.data).digest('hex')) todo.push(p);
        }
        const total = todo.reduce((n, p) => n + p.data.length, 0);
        let before = 0;
        for (const p of todo) {
            await this.loader.writeFlash({
                fileArray: [{ data: new Uint8Array(p.data), address: p.address }], flashMode: 'keep', flashFreq: 'keep', flashSize: 'keep',
                eraseAll: false, compress: true, reportProgress: (_, done) => progress('write', before + done, total)
            });
            before += p.data.length;
        }
        return todo.map(p => p.name);
    }

    /** restart: start the firmware. held: pins that it does not take the hold off itself, see quiet.js */
    async close(restart = true, held = []) {
        const { loader, transport } = this;
        this.loader = this.transport = null;
        if (!transport) return;
        try {
            if (restart) {
                if (loader.chip.CHIP_NAME === 'ESP32-S3') {
                    await loader.writeReg(S3_BOOT_MODE, 0, 1).catch(() => {});
                    const bits = [0, 0];
                    for (const pin of held) pin < 22 ? bits[0] |= 1 << pin : bits[1] |= 1 << pin - 21;
                    for (const i of [0, 1]) if (bits[i]) await loader.writeReg(S3_HOLD[i], 0, bits[i] >>> 0).catch(() => {});
                }
                await loader.after('hard_reset');
            }
        } catch (e) { /* the port went away with the reset */ }
        try { await transport.disconnect(); } catch (e) { /* it is gone */ }
    }
}

module.exports = { Flasher };

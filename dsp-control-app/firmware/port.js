/**
 * @file port.js
 * @brief A port of `serialport` in the shape of a Web Serial port, which is what esptool-js talks to.
 */
const CLOSE_MS = 1500, WRITE_MS = 10000;        // a port of a device that hangs may never come back from either

class WebPort {
    /** ids: { vendorId, productId } as hex texts, from the list of ports */
    constructor(SerialPort, path, ids = {}) {
        Object.assign(this, { SerialPort, path, port: null, readable: null, writable: null });
        this.info = { usbVendorId: parseInt(ids.vendorId, 16) || undefined, usbProductId: parseInt(ids.productId, 16) || undefined };
        this.lines = { dtr: true, rts: false };         // as Windows leaves them after opening
    }

    getInfo() { return this.info; }

    async open({ baudRate }) {
        const port = this.port = new this.SerialPort({ path: this.path, baudRate, dataBits: 8, stopBits: 1, parity: 'none', autoOpen: false });
        await new Promise((resolve, reject) => port.open(e => e ? reject(new Error(/access denied|busy|lock/i.test(e.message) ? `${this.path} is in use by another program` : `${this.path} does not open`)) : resolve()));
        let open = true;
        this.readable = new ReadableStream({
            start: (to) => {
                const end = (e) => { if (!open) return; open = false; e ? to.error(e) : to.close(); this.readable = this.writable = null; };
                port.on('data', b => { if (open) to.enqueue(new Uint8Array(b)); });
                port.on('error', end);
                port.on('close', () => end(new Error('The device was unplugged')));
            },
            cancel: () => { open = false; }
        });
        this.writable = new WritableStream({
            write: (b) => new Promise((resolve, reject) => {
                const t = setTimeout(() => reject(new Error('The device does not read from its port')), WRITE_MS);
                port.write(Buffer.from(b), e => { clearTimeout(t); e ? reject(e) : resolve(); });
            })
        });
    }

    /** Both lines each time: the driver sets both, and a missing one would go back to its default */
    async setSignals({ dataTerminalReady: dtr = this.lines.dtr, requestToSend: rts = this.lines.rts }) {
        this.lines = { dtr, rts };
        await new Promise((resolve, reject) => this.port.set({ dtr, rts, brk: false }, e => e ? reject(e) : resolve()));
    }

    /** Without closing it: that would change DTR and RTS, and with them reset the chip */
    async setBaudRate(baudRate) {
        await new Promise((resolve, reject) => this.port.update({ baudRate }, e => e ? reject(e) : resolve()));
    }

    async close() {
        const port = this.port;
        this.readable = this.writable = this.port = null;
        if (port?.isOpen) await new Promise(resolve => { const t = setTimeout(resolve, CLOSE_MS); port.close(() => { clearTimeout(t); resolve(); }); });
    }
}

module.exports = { WebPort };

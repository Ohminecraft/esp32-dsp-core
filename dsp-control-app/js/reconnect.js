/**
 * @file reconnect.js
 * @brief Gets a lost WiFi connection back: tries the addresses again and again, and looks for the device if its router gave it another one.
 *        No page and no clock in here.
 *
 *   io.open(address)     a promise: resolved = connected
 *   io.close()           what was opened is not wanted any more
 *   io.find(addresses)   optional, a promise of [address] of the devices that answer now
 *   io.wait(ms), io.now()
 */
export class Reconnect {
    EVERY_MS = 2000;
    #run = null;

    constructor(io) { this.io = io; }

    get active() { return this.#run !== null; }
    stop() { this.#run = null; }

    /**
     * Returns the address where the device was found and is connected now, null = stopped, or not there within `ms`.
     * @param addresses   where it was and where it may be, the most likely first
     * @param others      addresses of other devices: none of them is the one that was lost
     * @param search      false: it can only be at one of the addresses
     */
    async start(addresses, { ms = 60000, others = [], search = true } = {}) {
        const run = this.#run = {}, { io } = this, wanted = () => this.#run === run, until = io.now() + ms, tried = [...new Set(addresses)];
        const open = async (address) => {
            const ok = await io.open(address).then(() => true, () => false);
            if (ok && !wanted()) io.close();
            return ok && wanted();
        };
        while (wanted() && io.now() < until) {
            const from = io.now();
            for (const address of tried) {
                if (!wanted()) return null;
                if (await open(address)) return this.#done(address);
            }
            if (search && io.find && wanted()) {
                const found = (await io.find(tried).catch(() => [])).filter(a => !others.includes(a));
                if (!wanted()) return null;
                if (found.length === 1) {                           // several: which of them it is nobody can tell
                    if (await open(found[0])) return this.#done(found[0]);
                    if (!tried.includes(found[0])) tried.unshift(found[0]);
                }
            }
            if (wanted()) await io.wait(Math.max(0, this.EVERY_MS - (io.now() - from)));
        }
        if (wanted()) this.#run = null;
        return null;
    }

    #done(address) { this.#run = null; return address; }
}

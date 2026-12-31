/**
 * @file index.js
 * @brief Firmware updates in the main process: looks at a device, loads a release and installs it. One thing at a time.
 */
const image = require('./image');
const releases = require('./releases');
const { Flasher } = require('./flasher');
const { quiet } = require('./quiet');

/**
 * @param fetch
 * @param serial()         the class SerialPort of `serialport`
 * @param release()        closes the port that the app has open
 * @param progress(p)      { step: 'download' | 'connect' | 'erase' | 'compare' | 'write' | 'restart', done, total }
 */
function create({ fetch, serial, load, release, progress, quietMs }) {
    const github = releases.create(fetch);
    let busy = false, stop = null;
    let held = [];              // pins that a firmware left held for its successor

    async function alone(job) {
        if (busy) throw new Error('The firmware is being installed');
        busy = true;
        stop = new AbortController();
        try { return await job(stop.signal); } finally { busy = false; stop = null; }
    }

    async function withDevice(port, job) {
        const SerialPort = serial(), list = await SerialPort.list(), ids = list.find(p => p.path === port);
        if (!ids) throw new Error(`${port} is gone, plug the device in again`);
        await release();
        progress({ step: 'connect' });
        held = await quiet(SerialPort, port, ids, quietMs) ?? held;
        const f = new Flasher(SerialPort, load);
        await f.open(port, ids);
        let stuck = [];         // what runs next does not know of them
        try { return await job(f, () => { stuck = held; }); } finally { progress({ step: 'restart' }); await f.close(true, stuck); }
    }

    /** channel: 'release' | 'pre'. installed: what the device reports, null = it does not, undefined = no device */
    async function list(channel, installed, again) {
        const all = releases.channel(await github.load(again), channel);
        return { list: all.map(({ files, ...r }) => ({ ...r, variants: Object.keys(files) })), update: installed === undefined ? null : releases.update(all, channel, installed)?.tag ?? null };
    }

    /** What is on the device: { chip, flash, info, kind }. It restarts */
    const look = (port) => alone(() => withDevice(port, async (f) => {
        const device = await f.look();
        return { chip: device.chip, flash: device.flash, info: device.info, kind: image.kindOf(device) };
    }));

    /**
     * erase: a fresh install. accepted: what the user knows to be lost, as in image.plan(). If there is more nothing is changed, and
     * { plan } comes back. Else { written: [names of the parts] }.
     */
    const install = ({ port, tag, variant, erase, accepted = [] }) => alone(async (signal) => {
        const file = (await github.load()).find(r => r.tag === tag)?.files[variant];
        if (!file) throw new Error('This release is not there any more');
        const pack = image.readInstall(await github.download(file, (done, total) => progress({ step: 'download', done, total }), signal));
        return withDevice(port, async (f, freePins) => {
            const plan = image.plan(pack, await f.look());
            if (plan.refused) throw new Error(plan.refused);
            const lost = erase ? plan.fresh : plan.upgrade;
            if (!lost || lost.some(l => !accepted.includes(l))) return { plan, info: pack.info };
            if (signal.aborted) throw new Error('Cancelled');
            stop = null;                                // from here on it goes to the end
            const written = await f.write(pack.parts, erase, (step, done, total) => progress({ step, done, total }));
            if (!pack.info?.freesPins) freePins();
            return { written, info: pack.info };
        });
    });

    /** The address of the page about a release. */
    const page = async (tag) => (await github.load()).find(r => r.tag === tag)?.page;

    return { list, look, install, page, cancel: () => stop?.abort(), busy: () => busy, writing: () => busy && !stop };
}

module.exports = { create };

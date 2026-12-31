/**
 * @file releases.js
 * @brief The releases on GitHub that can be installed: which there are, which is newer than what runs, and their files.
 *
 * .github/workflows/build.yml makes them: tag v2.0-pre+67 (pre-release) or v2.0, "(build 67)" in the name, and for each variant
 * <variant>_install.bin. Releases without such files, up to version 1.5, are left out.
 */
const { createHash } = require('crypto');

const API = 'https://api.github.com/repos/Ohminecraft/esp32-dsp-core/releases';
const KEEP_MS = 60 * 60 * 1000;             // GitHub answers 60 questions per hour
const ANSWER_MS = 15000, STALL_MS = 20000;  // without an answer, without another byte

const numbers = (version) => version.split('.').map(n => parseInt(n) || 0);

/** > 0: a is newer. Both { version, build }; build 0 = built elsewhere, only its version counts */
function compare(a, b) {
    const x = numbers(a.version), y = numbers(b.version);
    for (let i = 0; i < Math.max(x.length, y.length); i++) if ((x[i] ?? 0) !== (y[i] ?? 0)) return (x[i] ?? 0) - (y[i] ?? 0);
    return a.build && b.build ? a.build - b.build : 0;
}

/** From the answer of GitHub: [{ tag, pre, version, build, date, page, files: { variant: { url, size, sha256 } } }], the newest first */
function parse(answer) {
    const list = [];
    for (const r of answer) {
        const m = !r.draft && /^v(\d+(?:\.\d+)*)(?:-pre\+(\d+))?$/.exec(r.tag_name);
        if (!m) continue;
        const files = {};
        for (const a of r.assets ?? []) {
            const variant = /^(esp32\w*)_install\.bin$/.exec(a.name)?.[1];
            if (variant && a.state !== 'starter') files[variant] = { url: a.browser_download_url, size: a.size, sha256: /^sha256:([0-9a-f]{64})$/.exec(a.digest)?.[1] };
        }
        if (Object.keys(files).length) list.push({ tag: r.tag_name, pre: !!r.prerelease, version: m[1], build: Number(m[2] ?? /\(build (\d+)\)/.exec(r.name)?.[1] ?? 0), date: r.published_at, page: /^https:\/\/github\.com\//.test(r.html_url) ? r.html_url : null, files });
    }
    return list.sort((a, b) => compare(b, a) || a.pre - b.pre || (a.date < b.date ? 1 : -1));
}

/** Those of a channel: 'release' only has the finished ones, 'pre' all. */
const channel = (list, name) => name === 'pre' ? list : list.filter(r => !r.pre);

/** The newest one of a channel if it is newer than what is installed. installed: { version, build, variant }, null = older firmware that does not say it */
function update(list, name, installed) {
    const r = channel(list, name).find(r => !installed || !/_/.test(installed.variant) || r.files[installed.variant]);
    return r && (!installed || compare(r, installed) > 0) ? r : null;
}

/** @param fetch   that of Electron, which knows the proxy of the system */
function create(fetch, { answerMs = ANSWER_MS, stallMs = STALL_MS, api = API } = {}) {
    let list = null, at = 0, file = null;

    async function get(url, signal) {
        const stop = new AbortController(), t = setTimeout(() => stop.abort(), answerMs), cancel = () => stop.abort();
        signal?.addEventListener('abort', cancel);
        try {
            const res = await fetch(url, { signal: stop.signal, headers: { Accept: url.startsWith(api) ? 'application/vnd.github+json' : '*/*' } });
            return { res, stop };
        } catch (e) {
            throw new Error(signal?.aborted ? 'Cancelled' : 'GitHub cannot be reached');
        } finally { clearTimeout(t); }
    }
    async function ask(path) {
        const { res } = await get(api + path);
        if (res.status === 404) return null;
        if (res.status === 403 || res.status === 429) throw new Error('GitHub answers no more questions for now, try again in an hour');
        if (!res.ok) throw new Error(`GitHub answers with error ${res.status}`);
        return res.json();
    }

    /** The newest 20, and the newest finished one: it may be older than all of them */
    async function load(again = false) {
        if (list && !again && Date.now() - at < KEEP_MS) return list;
        const [some, latest] = await Promise.all([ask('?per_page=20'), ask('/latest')]);
        list = parse([...(some ?? []), ...(latest && !some?.some(r => r.tag_name === latest.tag_name) ? [latest] : [])]);
        at = Date.now();
        return list;
    }

    /** The bytes of a file, checked. progress(done, total) */
    async function download({ url, size, sha256 }, progress = () => {}, signal) {
        if (file?.url === url && file.sha256 === sha256) return file.data;
        const { res, stop } = await get(url, signal);
        if (!res.ok) throw new Error(`The file cannot be loaded, error ${res.status}`);
        const data = Buffer.alloc(size), reader = res.body.getReader();
        let n = 0, timer = null;
        const cancel = () => stop.abort();
        signal?.addEventListener('abort', cancel);
        try {
            for (;;) {
                clearTimeout(timer);
                timer = setTimeout(() => stop.abort(), stallMs);
                const { value, done } = await reader.read();
                if (done) break;
                if (n + value.length > size) throw new RangeError();
                data.set(value, n);
                progress(n += value.length, size);
            }
        } catch (e) {
            stop.abort();
            throw new Error(signal?.aborted ? 'Cancelled' : e instanceof RangeError ? 'The file is damaged, load it again' : 'The connection to GitHub was lost');
        } finally { clearTimeout(timer); signal?.removeEventListener('abort', cancel); }
        if (n !== size || sha256 && createHash('sha256').update(data).digest('hex') !== sha256) throw new Error('The file is damaged, load it again');
        file = { url, sha256, data };
        return data;
    }

    return { load, download };
}

module.exports = { create, parse, compare, channel, update };

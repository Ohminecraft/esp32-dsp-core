/**
 * @file wifi-lobby.js
 * @brief Two screens in front of the app: the devices in the network, and waiting for a device whose connection was lost.
 *
 * Only Electron can search, see discover.js. The page that comes from a device goes back to where it came from, for as long as it is open.
 */

import { Reconnect } from './reconnect.js';

export const wifiLobby = (() => {
const STORED = 'dsp_known', STORED_BEFORE = 'dsp_last_ip', KNOWN_MAX = 5;
const ACCESS_POINT = '192.168.4.1', NAME = 'esp32-dsp.local';
const WAIT_MS = 60000;
const BLINK_MS = 400;           // a connection that is back within this time covers nothing

let api, again;
let devices = [];               // of the last search
let step = 0;                   // counts searches and attempts: what an older one still says does not matter

const byId = (id) => document.getElementById(id);
const canSearch = () => !!window.netAPI;

// ─── Addresses that worked before ────────────────────────────────────────────

function known() {
    try { return [...new Set([...JSON.parse(localStorage.getItem(STORED) ?? '[]'), localStorage.getItem(STORED_BEFORE)])].filter(a => a && typeof a === 'string'); }
    catch { return []; }        // the browser keeps nothing, or something else
}
function remember(address) {
    if (address === ACCESS_POINT || !/^[\d.]+$/.test(address)) return;          // found anyway
    try { localStorage.setItem(STORED, JSON.stringify([address, ...known().filter(a => a !== address)].slice(0, KNOWN_MAX))); } catch { /* the browser keeps nothing */ }
}

// ─── Devices in the network ──────────────────────────────────────────────────

const say = (text, busy = false) => { byId('wifi-search-status').textContent = text; byId('wifi-search-spinner').hidden = !busy; };
const problem = (text = '') => { byId('wifi-search-error').textContent = text; };

function row(device) {
    const b = document.createElement('button'), add = (cls, text) => { const s = document.createElement('span'); s.className = cls; s.textContent = text; b.appendChild(s); };
    b.type = 'button';
    b.className = 'lobby-item';
    add('lobby-item-name', device.ip);
    add('lobby-item-more', [device.network ? device.network : device.network === '' ? 'its own network' : '', device.version ? api.versionOf(device) : '', device.locked ? 'password' : ''].filter(Boolean).join(', '));
    b.addEventListener('click', () => connect(device.ip));
    return b;
}
const drawDevices = () => byId('wifi-device-list').replaceChildren(...devices.map(row));

/** auto: connect at once if there is just one. all: every address, not only what is found quickly. */
async function search({ auto = true, all = false } = {}) {
    const mine = ++step;
    again.stop();
    devices = [];
    api.show('lobby-wifi-searching');
    drawDevices();
    problem();
    say('Searching', true);
    byId('btn-wifi-search-again').disabled = true;
    const found = await window.netAPI.find({ known: known(), all });
    if (mine !== step) return;
    byId('btn-wifi-search-again').disabled = false;
    if (auto && found.length === 1) { connect(found[0].ip); return; }
    say(found.length ? `${found.length} ${found.length === 1 ? 'device' : 'devices'} found` : 'No device found. One that is in no network opens its own, ESP32-DSP: connect this computer to it and search again');
}

function leave() {
    step++;
    window.netAPI?.stop();
    byId('btn-wifi-search-again').disabled = false;
}

async function connect(address) {
    leave();
    const mine = step;
    problem();
    say(`Connecting to ${address}`, true);
    const ok = await api.open(address).then(() => true, () => false);
    if (mine !== step) { if (ok) api.close(); return; }
    say(devices.length ? 'Choose a device' : '');
    if (ok) api.opened(address); else problem(`No DSP Core answers at ${address}`);
}

/** What was typed: also a whole address out of a browser. '' = no address */
const addressIn = (text) => /^(?:\w+:\/\/)?([\w.-]+(?::\d+)?)(?:\/\S*)?$/.exec(text.trim())?.[1] ?? '';

// ─── Waiting for a device ────────────────────────────────────────────────────

/**
 * Waits until the device is there again and connects to it.
 * @param addresses   where it was, or will be
 * @param o.title, o.text, o.ms
 * @param o.sure      it can only be at one of the addresses: no search
 * @param o.named     a browser, which cannot search, may try its name
 */
async function back(addresses, { title = 'Connection lost', text = '', ms = WAIT_MS, sure = false, named = false } = {}) {
    leave();
    const mine = step, list = [...addresses, ...(named && !canSearch() ? [NAME] : [])];
    const covered = !byId('scan-overlay').classList.contains('hidden'), show = setTimeout(() => { if (mine === step) api.show('lobby-reconnect'); }, covered ? 0 : BLINK_MS);
    byId('reconnect-title').textContent = title;
    byId('reconnect-text').textContent = text || `Looking for the device at ${addresses[0]}`;
    byId('btn-reconnect-stop').hidden = !canSearch();
    const address = await again.start(list, { ms: canSearch() ? ms : Infinity, search: !sure, others: devices.map(d => d.ip).filter(ip => !addresses.includes(ip)) });
    clearTimeout(show);
    if (mine !== step) return;
    if (address) api.opened(address);
    else api.lobby('The device did not come back');
}

/**
 * @param io.open(address)      a promise: connects, throws if nothing answers.   io.close()
 * @param io.opened(address)    the connection is there: use it
 * @param io.show(id)           shows a screen of the lobby.   io.lobby(error)  shows the first one
 * @param io.versionOf(device)  text of its firmware
 */
function init(io) {
    api = io;
    again = new Reconnect({
        open: (address) => api.open(address), close: () => api.close(), now: () => Date.now(), wait: (ms) => new Promise(r => setTimeout(r, ms)),
        ...(canSearch() && { find: async (addresses) => (await window.netAPI.find({ known: addresses, quick: true })).map(d => d.ip) })
    });
    byId('btn-wifi-search-back').addEventListener('click', () => { leave(); api.lobby(); });
    byId('btn-wifi-search-again').addEventListener('click', () => search({ auto: false, all: true }));
    byId('btn-reconnect-stop').addEventListener('click', () => { leave(); again.stop(); api.lobby(); });
    byId('wifi-address-form').addEventListener('submit', (e) => {
        e.preventDefault();
        const address = addressIn(byId('wifi-manual-ip').value);
        if (address) connect(address); else problem('Type an address like 192.168.1.100');
    });
    if (!canSearch()) return;
    window.netAPI.onFound((d) => { if (!again.active && !devices.some(x => x.ip === d.ip)) { devices.push(d); drawDevices(); } });
    window.netAPI.onTrying((addresses) => { if (!again.active) say(`Searching ${addresses}`, true); });
}

return { init, search, back, remember, addressIn };
})();

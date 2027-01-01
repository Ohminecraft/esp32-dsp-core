/**
 * @file app.js
 * @brief Main application — connection, frames of the device, WiFi, battery and presets. The tabs have files of their own:
 *        schematic.js, debug-log.js
 */

import { store } from './store.js';
import {
    MODULE, CMD, FrameParser, buildFrame, buildSavePreset, buildLoadPreset, buildGetAllState,
    buildWifiScan, buildWifiSetSTA, buildWifiGetStatus, buildWifiGetConfig, buildWifiSetApConfig, buildWifiClearSta,
    buildGetBatteryStatus, leToFloat
} from './protocol.js';
import { schematic } from './schematic.js';
import { systemTab } from './system-tab.js';
import { LinkWatch } from './link-watch.js';
import { initDebugLog, handleDebugFrame, resetDebugLog, watchCliFrame, runCliLine } from './debug-log.js';
import { chooseSound } from './sound-file.js';
import { wifiLobby } from './wifi-lobby.js';
import { firmwareCore } from './firmware-core.js';
import { accessCore, AccessClient } from './access.js';
import { updateUi } from './update-ui.js';

let parser = new FrameParser();
const link = new LinkWatch();

// ─── Browser Polyfill for Web UI ──────────────────────────────────────
const isBrowser = !window.serialAPI && !window.wsAPI;

if (isBrowser) {
    let webSocket = null;
    let wsDataCb = null;
    let wsDisconnectCb = null;

    window.serialAPI = {
        listPorts: async () => [],
        connect: async () => { throw new Error("Serial API not available in browser."); },
        disconnect: async () => {},
        send: async () => {},
        onData: () => {},
        onDisconnected: () => {}
    };

    window.wsAPI = {
        connect: (url) => {
            return new Promise((resolve, reject) => {
                try {
                    if (webSocket) webSocket.close();
                    const ws = webSocket = new WebSocket(url);      // as in ws-transport.js: an older socket does not speak for this one
                    const late = setTimeout(() => ws.close(), 4000);
                    let open = false;
                    ws.binaryType = 'arraybuffer';
                    ws.onopen = () => { clearTimeout(late); open = true; resolve(); };
                    ws.onmessage = (e) => {
                        if (webSocket === ws && wsDataCb) wsDataCb(new Uint8Array(e.data));
                    };
                    ws.onclose = () => {
                        clearTimeout(late);
                        reject(new Error('No answer'));             // if it was not open yet
                        if (webSocket !== ws) return;
                        webSocket = null;
                        if (open && wsDisconnectCb) wsDisconnectCb();
                    };
                } catch (e) { reject(e); }
            });
        },
        disconnect: async () => {
            const ws = webSocket;
            webSocket = null;
            ws?.close();
        },
        send: async (data) => {
            if (webSocket && webSocket.readyState === WebSocket.OPEN) {
                webSocket.send(new Uint8Array(data));
            }
        },
        onData: (cb) => { wsDataCb = cb; },
        onDisconnected: (cb) => { wsDisconnectCb = cb; }
    };
}

let autoScanInterval = null;
let manualMode = false;
let shownRate = 0;          // last sample rate the device reported
let presetJob = null;       // { what: 'saved' | 'loaded', idx } that the device has not answered yet
let scanAsked = false;              // a WiFi scan was asked for and the device has not answered yet
let isProbing = false;       // true while a single port probe is in-flight
let probeResolver = null;
let probeAborted = false;    // set true to cancel an in-flight probe immediately
let reopening = 0;           // counts the attempts of reopenSerial(): a newer one, or a click of the user, ends it
let restartUntil = 0;        // the device was told to restart: its port may go away until then
let leftByHand = false;      // the user ended a WiFi connection: the next search does not connect by itself
let probeStuck = false;      // the last probed port did not open or took nothing: a device that hangs, not one of another kind

// Ports that failed recently — skip until cooldown expires
// Map<portPath, timestamp_ms>
const failedPortCooldown = new Map();
const PORT_COOLDOWN_MS = 12000;  // access-denied ports skip for 12 s
const NO_RESP_COOLDOWN_MS = 6000; // no-response ports skip for 6 s

// ─── Serial ──────────────────────────────────────────────────────────

async function refreshPorts() {
    const ports = await window.serialAPI.listPorts();
    ['port-select', 'lobby-port-select'].forEach(id => {
        const select = document.getElementById(id);
        if (!select) return;
        select.innerHTML = '<option value="">Select Port...</option>';
        ports.forEach(p => {
            const opt = document.createElement('option');
            opt.value = p.path;
            const desc = p.manufacturer ? `(${p.manufacturer})` : '(Unknown)';
            opt.textContent = `${p.path} ${desc}`;
            select.appendChild(opt);
        });
    });
    return ports;
}

async function connectSerial() {
    const port = document.getElementById('port-select').value;
    if (!port) return;
    await abortScanAndWait();   // release any port held by probe before connecting
    try {
        if (await probePort(port)) {
            await window.serialAPI.connect(port, 115200);
            onConnected(port, 'serial');
        } else showStatus(probeFailure(port), 'error');
    } catch (e) { showStatus(`Error: ${e}`, 'error'); }
}

/** After a restart: the port can be gone for a moment, and the firmware needs some seconds. true = connected again */
async function reopenSerial(port, ms) {
    const mine = ++reopening;
    for (const until = Date.now() + ms; mine === reopening && Date.now() < until; await new Promise(r => setTimeout(r, 500))) {
        if (!await probePort(port) || mine !== reopening) continue;
        try { await window.serialAPI.connect(port, 115200); } catch (e) { continue; }
        onConnected(port, 'serial');
        return true;
    }
    return false;
}

/** Everything that the app shows at first. A device with a password answers to none of it before the login. */
function askAll() {
    sendFrame(buildGetAllState());
    sendFrame(buildWifiGetStatus());
    sendFrame(buildWifiGetConfig());
    sendFrame(buildGetBatteryStatus());
    showStatus('Connected — Fetching DSP State...', 'ok');
}

/** where: a port, or the address of a device in the network */
function onConnected(where, transport) {
    if (isBrowser && updateUi.pageIsOld()) { window.location.reload(); return; }
    shownRate = 0;
    parser.reset();
    leftByHand = false;
    store.system.transport = transport;
    store.setConnected(true, where);
    stopAutoScan();
    hideScanOverlay();
    updateStatusUI();
    resetDebugLog();
    askAll();
}

// ─── Password, see access.js ─────────────────────────────────────────

let passwordLimit = null;
const access = new AccessClient({
    send: (frame) => sendFrame(frame), keys: accessCore.keys(window.localStorage), later: (then, ms) => setTimeout(then, ms),
    ask({ wrong, wait }) {
        const text = document.getElementById('password-text'), login = document.getElementById('btn-password-login');
        switchLobbyScreen('lobby-password');
        document.getElementById('password-where').textContent = store.system.portPath;
        document.getElementById('password-error').textContent = [wrong && 'Wrong password', wait && `Try again in ${wait} s`].filter(Boolean).join('. ');
        login.disabled = !!wait;
        clearTimeout(passwordLimit);
        passwordLimit = setTimeout(() => { login.disabled = false; }, wait * 1000);
        text.select();
        text.focus();
    },
    opened() {
        document.getElementById('password-text').value = '';
        hideScanOverlay();
        askAll();
    }
});

function initPassword() {
    document.getElementById('password-form').addEventListener('submit', (e) => {
        e.preventDefault();
        const text = document.getElementById('password-text').value, login = document.getElementById('btn-password-login');
        if (!text || login.disabled) return;
        document.getElementById('password-error').textContent = '';
        login.disabled = true;                          // until the device answers
        clearTimeout(passwordLimit);
        passwordLimit = setTimeout(() => { login.disabled = false; }, 3000);
        access.login(text);
    });
    const back = document.getElementById('btn-password-back');
    back.hidden = isBrowser;                            // its page knows only this device
    back.addEventListener('click', async () => { leftByHand = true; await disconnectWebSocket(); showConnectionLobby(); });
}

async function disconnectSerial() {
    store.setConnected(false);
    updateStatusUI();
    await window.serialAPI.disconnect();
}

/** Stop the scan interval and abort any in-flight probe, waiting until the port is released. */
async function abortScanAndWait() {
    stopAutoScan();
    reopening++;
    probeAborted = true;
    if (probeResolver) { probeResolver(false); probeResolver = null; }
    // Poll until probePort() fully exits and releases the serial port
    const deadline = Date.now() + 2000;
    while (isProbing && Date.now() < deadline) {
        await new Promise(r => setTimeout(r, 50));
    }
    probeAborted = false;
}

async function sendFrame(frameArray) {
    if (!store.system.connected) return;
    try {
        if (store.system.transport === 'serial') {
            await window.serialAPI.send(frameArray);
        } else {
            await window.wsAPI.send(frameArray);
        }
    }
    catch (e) { console.error('Send error:', e); }
}

/** A device that hangs or lost its power while the port stays open: give the connection up, or the app would wait for ever */
async function watchLink() {
    const state = link.check(Date.now()), leaves = moving && Date.now() < moving.until && store.system.transport === 'websocket';
    if (state === 'quiet' && !leaves) showStatus('The device does not answer...', 'error');
    if (state !== 'lost' && !(state && leaves)) return;
    link.stop();
    showStatus('Connection given up: no answer from the device', 'error');
    if (store.system.transport === 'serial') {
        await disconnectSerial();
        showConnectionLobby('The device stopped answering. It hangs, restarts or is switched off.');
    } else {
        await window.wsAPI.disconnect();
        wifiLost();
    }
}

// ─── WiFi ────────────────────────────────────────────────────────────

/** Throws if nothing answers there. */
async function openWifi(address) {
    await abortScanAndWait();
    await window.wsAPI.connect(`ws://${address}/ws`);
}

/** The connection to this address is open. One over USB ends only now. */
async function wifiOpened(address) {
    if (store.system.connected && store.system.transport === 'serial') {
        store.system.transport = 'websocket';       // its port may close
        store.setConnected(false);
        await window.serialAPI.disconnect();
    }
    wifiLobby.remember(address);
    onConnected(address, 'websocket');
}

/** The device moves to another network because the app asked for it: { addresses, title, text, sure, ms, until }. See wifiLobby.back() */
let moving = null;

/** The connection is gone, the app waits for the device. What was drawn and not applied stays. */
function wifiLost() {
    const address = store.system.portPath, m = moving && Date.now() < moving.until ? moving : null;
    moving = null;
    store.setConnected(false);
    updateStatusUI();
    clearTimeout(joining?.limit);                   // it goes on when the device is there again
    showStatus(m ? m.title : 'WiFi connection lost', m ? 'info' : 'error');
    wifiLobby.back(m ? [...m.addresses, address] : [address], m ?? {});
}

async function disconnectWebSocket() {
    await window.wsAPI.disconnect();
    store.setConnected(false);
    store.system.transport = 'serial';
    updateStatusUI();
}

function switchLobbyScreen(screenId) {
    document.getElementById('scan-overlay').classList.remove('hidden');
    for (const el of document.querySelector('#scan-overlay .scan-card').children) el.style.display = el.id === screenId ? 'block' : 'none';

    // The shared .scan-card is sized for the simple single-column lobby
    // screens (400px) — the WiFi config screen needs real room for its
    // two-column layout.
    const el = document.getElementById(screenId);
    el?.closest('.scan-card')?.classList.toggle('scan-card-wide', screenId === 'scan-wifi-content');
}

/** The first screen. error: why there is no connection any more */
function showConnectionLobby(error = '') {
    if (!store.system.connected) { store.system.transport = 'serial'; endJoin(); moving = null; }
    switchLobbyScreen('lobby-choice-content');
    const el = document.getElementById('lobby-choice-error');
    el.textContent = error;
    el.style.display = error ? '' : 'none';
}

async function startAutoScan() {
    showConnectionLobby();
}

// ─── Auto-Scan ───────────────────────────────────────────────────────

const probeFailure = (port) => probeStuck
    ? `The device at ${port} does not react. It hangs or is still starting: press its reset button or unplug it, then connect again.`
    : `Device at ${port} is not recognized as a DSP Core.`;

async function probePort(path, portsLabel) {
    isProbing = true;
    probeAborted = probeStuck = false;
    if (portsLabel) portsLabel.textContent = `Probing ${path}...`;
    try {
        await window.serialAPI.connect(path, 115200);

        if (probeAborted) { await window.serialAPI.disconnect(); return false; }

        // Short settle then send probe packet
        await new Promise(r => setTimeout(r, 150));
        await window.serialAPI.send(buildGetAllState());

        // Wait up to 800 ms for any valid frame back
        const success = await new Promise(resolve => {
            probeResolver = resolve;
            setTimeout(() => {
                if (probeResolver === resolve) { probeResolver = null; resolve(false); }
            }, 800);
        });

        if (!success || probeAborted) {
            await window.serialAPI.disconnect();
            // No-response: shorter cooldown so we retry sooner than access-denied ports
            if (!failedPortCooldown.has(path)) {
                failedPortCooldown.set(path, Date.now() - (PORT_COOLDOWN_MS - NO_RESP_COOLDOWN_MS));
            }
            return false;
        }
        await window.serialAPI.disconnect();
        return true;
    } catch (e) {
        // Access denied or port busy — add full cooldown
        if (/access denied|busy/i.test(e?.message || '')) {
            failedPortCooldown.set(path, Date.now());
        }
        if (/does not (read|open)/.test(e?.message ?? e)) probeStuck = true;
        try { await window.serialAPI.disconnect(); } catch (_) { }
        return false;
    } finally {
        isProbing = false;
    }
}

function stopAutoScan() { if (autoScanInterval) { clearInterval(autoScanInterval); autoScanInterval = null; } }
function hideScanOverlay() { document.getElementById('scan-overlay').classList.add('hidden'); }

async function enterManualLobby() {
    manualMode = true;
    await abortScanAndWait();   // wait for probe to release port before user connects
    document.getElementById('scan-overlay').classList.remove('hidden');
    switchLobbyScreen('scan-manual-content');
    refreshPorts();
}

function showManualConnect() {
    enterManualLobby();
    // Also ensure top bar controls are visible for later
    ['port-select', 'btn-refresh', 'btn-connect'].forEach(id => document.getElementById(id).style.display = '');
}

// ─── Response ────────────────────────────────────────────────────────

const readInt32 = (d, o) => { const v = d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | (d[o + 3] << 24); return v; };

parser.onFrame((frame) => {
    if (isProbing && probeResolver) {
        probeResolver(true);
        probeResolver = null;
        return;
    }

    // It was silent for some seconds: perhaps it started again, with other settings than the app shows
    if (link.heard(Date.now()) && store.system.connected) { showStatus('The device answers again', 'ok'); sendFrame(buildGetAllState()); }
    access.onFrame(frame);
    if (access.locked) return;
    watchCliFrame(frame);       // the CLI and the System tab only watch; the handlers below still process the frame
    systemTab.onFrame(frame);
    const taken = schematic.onFrame(frame);
    updateUi.onFrame(frame);
    if (taken) return;
    if (handleDebugFrame(frame)) return;

    if (frame.cmd === CMD.ACK_RESPONSE && frame.data[0] <= 1) {
        if (presetJob && frame.moduleId === MODULE.SYSTEM) {
            const { what, idx } = presetJob, ok = frame.data[0] === 0;
            presetJob = null;
            if (!ok) showStatus(`Preset ${idx + 1} could not be ${what}`, 'error');
            else if (what === 'saved') showStatus(`Saved to preset ${idx + 1}${schematic.pending() ? ', without the drawing that is not applied' : ''}`, 'ok');
        } else if (scanAsked && frame.moduleId === MODULE.SYSTEM && frame.data[0] === 0) {      // done, and no network came before it
            scanAsked = false;
            store.wifi.scanResults = [];
            renderWifiList();
        }
        return;
    }
    if (frame.cmd === CMD.ACK_RESPONSE && frame.data[0] === 0xFF) {
        // Scanning in progress — poll again in 1.5 seconds if UI is still open
        scanAsked = false;
        if (document.getElementById('scan-wifi-content').style.display !== 'none') {
            setTimeout(askWifiScan, 1500);
        }
    }
    else if (frame.cmd === CMD.ERROR) {
        const errCode = frame.data[0];
        // 0x10 = the device has no WiFi manager (WiFi switched off in its settings): the WiFi queries sent on connect are refused, not a fault
        if (errCode === 0x10) showStatus('WiFi is off on the device: WiFi settings are unavailable', 'info');
        else showStatus(`Error: 0x${errCode?.toString(16)}`, 'error');
    }
    else if (frame.cmd === CMD.SEND_REPORT_CPU_USAGE && frame.data.length >= 7) {
        const cpu10 = frame.data[0] | (frame.data[1] << 8);
        const heapPct = frame.data[2];
        const fs = readInt32(frame.data, 3);
        updateCpuUI(cpu10 / 10.0, 100 - heapPct, fs);
        // Another sample rate: the device has started its blocks again. It keeps their settings; without memory for that it has loaded its preset
        if (fs > 0 && shownRate > 0 && fs !== shownRate) setTimeout(() => sendFrame(buildGetAllState()), 1500);
        if (fs > 0) shownRate = fs;
    }
    else if (frame.cmd == CMD.CURRENT_PRESET_INDEX && frame.data.length >= 1) {
        store.setActivePreset(frame.data[0]);
    }
    else if (frame.cmd === CMD.WIFI_GET_STATUS && frame.data.length >= 2) {
        const modeByte = frame.data[0];
        const ip = `${frame.data[1]}.${frame.data[2]}.${frame.data[3]}.${frame.data[4]}`;
        const rssiRaw = frame.data[5];
        const rssi = (rssiRaw > 127) ? rssiRaw - 256 : rssiRaw;
        const ssidLen = frame.data[6] || 0;
        let ssid = '';
        if (ssidLen > 0) {
            ssid = new TextDecoder().decode(new Uint8Array(frame.data.slice(7, 7 + ssidLen)));
        }
        store.wifi.mode = modeByte === 1 ? 'STA' : modeByte === 2 ? 'AP' : 'Unknown';
        store.wifi.ip = ip;
        store.wifi.rssi = rssi;
        store.wifi.ssid = ssid;
        updateWifiUI();
    }
    else if (frame.cmd === CMD.WIFI_GET_CONFIG && frame.data.length >= 3) {
        const d = frame.data;
        let off = 0;
        const apSsidLen = d[off]; off += 1;
        const apSsid = apSsidLen ? new TextDecoder().decode(new Uint8Array(d.slice(off, off + apSsidLen))) : '';
        off += apSsidLen;
        const apPassLen = d[off]; off += 1;
        const apPass = apPassLen ? new TextDecoder().decode(new Uint8Array(d.slice(off, off + apPassLen))) : '';
        off += apPassLen;
        const hasSta = d[off] === 1; off += 1;
        const staSsidLen = d[off] || 0; off += 1;
        const staSsid = staSsidLen ? new TextDecoder().decode(new Uint8Array(d.slice(off, off + staSsidLen))) : '';
        off += staSsidLen;
        const staPassLen = d[off] || 0; off += 1;
        const staPass = staPassLen ? new TextDecoder().decode(new Uint8Array(d.slice(off, off + staPassLen))) : '';

        store.updateWifiConfig({ apSsid, apPass, hasSavedSta: hasSta, staSsid, staPass });
        renderWifiConfigPanel();
    }
    else if (frame.cmd === CMD.REPORT_BATTERY && frame.data.length >= 22) {
        const d = frame.data;
        const present = d[0] === 1;
        const stateNames = ['normal', 'warning', 'critical', 'charging'];
        const state = stateNames[d[1]] || 'unknown';
        store.updateBattery({
            present,
            state,
            soc: leToFloat(d, 2),
            busVoltage: leToFloat(d, 6),
            currentMa: leToFloat(d, 10),
            consumedMah: leToFloat(d, 14),
            totalMah: leToFloat(d, 18)
        });
        updateBatteryUI();
    }
    else if (frame.cmd === CMD.WIFI_SCAN) {
        scanAsked = false;
        if (frame.data.length >= 4) {
            const idx = frame.data[0];
            const total = frame.data[1];
            const rssiRaw = frame.data[2];
            const rssi = (rssiRaw > 127) ? rssiRaw - 256 : rssiRaw;
            const enc = frame.data[3];
            const ssid = new TextDecoder().decode(new Uint8Array(frame.data.slice(4)));
            if (idx === 0) store.wifi.scanResults = [];
            store.wifi.scanResults.push({ ssid, rssi, encrypted: enc === 1 });
            if (idx === total - 1) {
                renderWifiList();
            }
        }
    }
    else {
        console.warn(
            `[CMD] Unhandled cmd=0x${frame.cmd.toString(16).padStart(2, "0")} module=${frame.moduleId} len=${frame.data.length}`,
            frame
        );
    }
});

// ─── UI Helpers ──────────────────────────────────────────────────────

function showStatus(msg, type = 'info') {
    const el = document.getElementById('status-text');
    el.textContent = msg;
    el.className = 'status-' + type;
}

function updateCpuUI(usage, heapPct, fs) {
    const cpuContainer = document.getElementById('cpu-container');
    const cpuBar = document.getElementById('cpu-bar-fill');
    const cpuText = document.getElementById('cpu-value');
    const heapContainer = document.getElementById('heap-container');
    const heapBar = document.getElementById('heap-bar-fill');
    const heapText = document.getElementById('heap-value');
    const fsContainer = document.getElementById('fs-container');
    const fsText = document.getElementById('fs-value');

    if (!cpuContainer || !cpuBar || !cpuText) return;

    // Show containers if they were hidden
    if (store.system.connected) {
        if (cpuContainer.style.display === 'none') cpuContainer.style.display = 'flex';
        if (heapContainer && heapContainer.style.display === 'none') heapContainer.style.display = 'flex';
        if (fsContainer && fsContainer.style.display === 'none') fsContainer.style.display = 'flex';
    }

    cpuText.textContent = `${usage.toFixed(1)}%`;
    cpuBar.style.width = `${usage}%`;

    // Dynamic color for CPU
    if (usage > 90) cpuBar.style.background = 'var(--accent-red)';
    else if (usage > 75) cpuBar.style.background = 'var(--accent-orange)';
    else cpuBar.style.background = 'var(--accent-green)';

    // Update Heap
    if (heapContainer && heapBar && heapText) {
        heapText.textContent = `${heapPct}%`;
        heapBar.style.width = `${heapPct}%`;
        // Reverse color logic for heap (low heap = red)
        if (heapPct > 85) heapBar.style.background = 'var(--accent-red)';
        else if (heapPct > 70) heapBar.style.background = 'var(--accent-orange)';
        else heapBar.style.background = 'var(--accent-purple)';
    }

    // Update Sample Rate
    if (fsContainer && fsText) {
        if (fs > 0) {
            fsText.textContent = `${(fs / 1000).toFixed(1)} kHz`;
            fsText.style.color = 'var(--accent-green)';
        } else {
            fsText.textContent = 'Clock Absent';
            fsText.style.color = 'var(--accent-red)';
        }
    }
}

function updateStatusUI() {
    const badge = document.getElementById('connection-status');
    const label = document.getElementById('connection-label');
    const btnDis = document.getElementById('btn-disconnect');
    const cpuContainer = document.getElementById('cpu-container');
    const heapContainer = document.getElementById('heap-container');
    if (store.system.connected) {
        badge.className = 'connected'; badge.id = 'connection-status';
        label.textContent = `Connected — ${store.system.portPath}`;
        btnDis.style.display = isBrowser ? 'none' : '';
        if (cpuContainer) cpuContainer.style.display = 'flex';
        if (heapContainer) heapContainer.style.display = 'flex';
        ['port-select', 'btn-refresh', 'btn-connect'].forEach(id => document.getElementById(id).style.display = 'none');
        document.getElementById('btn-wifi-config').style.display = 'inline-block';
    } else {
        badge.className = 'disconnected'; badge.id = 'connection-status';
        label.textContent = 'Disconnected';
        btnDis.style.display = 'none';
        if (cpuContainer) cpuContainer.style.display = 'none';
        if (heapContainer) heapContainer.style.display = 'none';
        if (manualMode) ['port-select', 'btn-refresh', 'btn-connect'].forEach(id => document.getElementById(id).style.display = '');
        document.getElementById('btn-wifi-config').style.display = 'none';
        const battContainer = document.getElementById('battery-container');
        if (battContainer) battContainer.style.display = 'none';
        const wifiBadge = document.getElementById('wifi-status-badge');
        if (wifiBadge) wifiBadge.style.display = 'none';
    }
}

// ─── WiFi UI Handlers ────────────────────────────────────────────────

function askWifiScan() {
    scanAsked = true;
    sendFrame(buildWifiScan());
}

/** For innerHTML: the name of a WiFi network is whatever its owner typed. */
const escapeHtml = (s) => String(s).replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);

function updateWifiUI() {
    updateWifiStatusBadge();

    const modeEl = document.getElementById('wifi-current-mode');
    if (modeEl) {
        modeEl.textContent = `Current: ${store.wifi.mode} (${store.wifi.ip})`;
    }
    
    // Only show wifi config button if connected and mode is known
    if (store.system.connected && store.wifi.mode !== 'Unknown') {
        document.getElementById('btn-wifi-config').style.display = 'inline-block';
    } else {
        document.getElementById('btn-wifi-config').style.display = 'none';
    }
    
    if (joining) {
        if (store.wifi.mode === 'AP') joinFailed();
        else if (inNetwork() && store.wifi.ssid === joining.ssid) joined();
    }

    renderStaSection();
}

// ─── Battery UI ─────────────────────────────────────────────────────

let batteryAlertState = null; // edge-triggers the low-battery alert

function initBatteryUI() {
    if (document.getElementById('battery-container')) return; // already built
    const cpuContainer = document.getElementById('cpu-container');
    if (!cpuContainer || !cpuContainer.parentElement) return; // no anchor on this layout

    const container = document.createElement('div');
    container.id = 'battery-container';
    container.className = 'battery-container';
    container.style.display = 'none';
    container.title = 'Click for battery details';

    const icon = document.createElement('span');
    icon.id = 'battery-icon';
    icon.className = 'battery-icon';
    icon.textContent = '🔋';

    const text = document.createElement('span');
    text.id = 'battery-value';
    text.className = 'battery-value';
    text.textContent = '--%';

    container.appendChild(icon);
    container.appendChild(text);
    cpuContainer.parentElement.appendChild(container);

    const detail = document.createElement('div');
    detail.id = 'battery-detail-panel';
    detail.className = 'battery-detail-panel hidden'; // .hidden is scoped to this class in style.css
    detail.innerHTML = `
        <div id="battery-detail-state" class="bd-title"></div>
        <div id="battery-detail-mah" class="bd-row"></div>
        <div id="battery-detail-va" class="bd-row"></div>
    `;
    document.body.appendChild(detail);

    container.addEventListener('click', () => {
        if (!store.battery.present) return; // nothing to show when absent — disabled
        // Position just under the widget, right-aligned to it
        const rect = container.getBoundingClientRect();
        detail.style.top = `${rect.bottom + 6}px`;
        detail.style.right = `${window.innerWidth - rect.right}px`;
        detail.classList.toggle('hidden');
    });
    document.addEventListener('click', (e) => {
        if (!detail.classList.contains('hidden') && !detail.contains(e.target) && !container.contains(e.target)) {
            detail.classList.add('hidden');
        }
    });
}

function updateBatteryUI() {
    const container = document.getElementById('battery-container');
    if (!container) return;
    const bat = store.battery;

    if (!store.system.connected || !bat.checked) {
        // Not connected, or haven't heard from firmware yet — nothing to show.
        container.style.display = 'none';
        return;
    }
    container.style.display = 'flex';

    const text = document.getElementById('battery-value');
    text.classList.remove('state-normal', 'state-warning', 'state-critical', 'state-charging', 'state-na');

    if (!bat.present) {
        // Confirmed: no battery monitor on this device — show disabled state
        // rather than hiding, so it's clear the feature exists but isn't wired up.
        container.classList.add('disabled');
        container.title = 'No battery monitor detected on this device';
        document.getElementById('battery-icon').textContent = '🔋';
        text.textContent = 'N/A';
        text.classList.add('state-na');
        return;
    }

    container.classList.remove('disabled');
    container.title = 'Click for battery details';

    const pct = Math.round(bat.soc * 100);
    const stateIcons  = { normal: '🔋', warning: '🪫', critical: '🪫', charging: '⚡' };
    const stateClass  = { normal: 'state-normal', warning: 'state-warning', critical: 'state-critical', charging: 'state-charging' };
    const stateLabels = { normal: 'Normal', warning: 'Low', critical: 'LOW — Charge now', charging: 'Charging' };

    document.getElementById('battery-icon').textContent = stateIcons[bat.state] || '🔋';
    text.textContent = `${pct}%`;
    text.classList.add(stateClass[bat.state] || 'state-normal');

    const detailState = document.getElementById('battery-detail-state');
    if (detailState) detailState.textContent = `Battery: ${pct}% — ${stateLabels[bat.state] || bat.state}`;
    const detailMah = document.getElementById('battery-detail-mah');
    if (detailMah) detailMah.textContent = `Used: ${bat.consumedMah.toFixed(0)} / ${bat.totalMah.toFixed(0)} mAh`;
    const detailVa = document.getElementById('battery-detail-va');
    if (detailVa) detailVa.textContent = `${bat.busVoltage.toFixed(2)} V, ${(bat.currentMa / 1000).toFixed(2)} A`;

    // Edge-triggered low-battery alert — fires once per state transition, not every poll
    if ((bat.state === 'critical' || bat.state === 'warning') && batteryAlertState !== bat.state) {
        showStatus(bat.state === 'critical' ? 'Battery low — charge now!' : 'Battery getting low', 'error');
    }
    batteryAlertState = bat.state;
}

// ─── WiFi status badge (topbar) — shows whether WiFi is currently on ──
// Note: firmware's WIFI_GET_STATUS only ever reports AP or STA mode; there's
// no explicit "radio off" bit on the wire today. So "on" here means "we have
// a confirmed, current status from the device" (mode !== 'Unknown'); until
// that first reply arrives (or if it's stale), it reads as "Off/Unknown".
function initWifiStatusBadge() {
    if (document.getElementById('wifi-status-badge')) return; // already built
    const wifiBtn = document.getElementById('btn-wifi-config');
    if (!wifiBtn || !wifiBtn.parentElement) return; // no anchor on this layout

    const badge = document.createElement('div');
    badge.id = 'wifi-status-badge';
    badge.className = 'wifi-status-badge off';
    badge.style.display = 'none';
    badge.innerHTML = `<span class="status-dot"></span><span id="wifi-status-badge-text">WiFi: Off</span>`;
    wifiBtn.parentElement.insertBefore(badge, wifiBtn);
}

function updateWifiStatusBadge() {
    const badge = document.getElementById('wifi-status-badge');
    if (!badge) return;

    if (!store.system.connected) {
        badge.style.display = 'none';
        return;
    }
    badge.style.display = 'flex';

    const textEl = document.getElementById('wifi-status-badge-text');
    const isOn = store.wifi.mode === 'AP' || store.wifi.mode === 'STA';
    badge.classList.toggle('on', isOn);
    badge.classList.toggle('off', !isOn);
    if (textEl) {
        textEl.textContent = store.wifi.mode === 'AP' ? 'WiFi: AP Mode'
                            : store.wifi.mode === 'STA' ? `WiFi: Connected (${store.wifi.ssid || 'STA'})`
                            : 'WiFi: Off';
    }
}

// ─── WiFi Advanced Settings (view/change AP, forget saved STA) ─────────

function initWifiScanColumns() {
    const container = document.getElementById('scan-wifi-content');
    if (!container || container.dataset.restructured) return; // already built
    container.dataset.restructured = '1';

    // The back button moves out of the scan list and down to the bottom of
    // the right column instead (see below), so pull it out first.
    const backBtn = document.getElementById('btn-wifi-back');
    if (backBtn) backBtn.remove();

    // Move everything else already in this screen (scan list, connect form,
    // rescan button, etc.) into a left column, untouched.
    const leftCol = document.createElement('div');
    leftCol.className = 'wifi-scan-col';
    while (container.firstChild) {
        leftCol.appendChild(container.firstChild);
    }

    // Right column: root AP config, live/saved STA info, then Forget + Back
    // at the bottom. This replaces both the old separate "⚙️ WiFi Settings"
    // popup AND the old separate "scan-wifi-connected" read-only screen —
    // one WiFi screen now, not three.
    const rightCol = document.createElement('div');
    rightCol.className = 'wifi-scan-col wifi-scan-col-right';
    rightCol.innerHTML = `
        <div id="wifi-adv-status" class="wifi-scan-status"></div>

        <div style="margin-bottom:18px;">
            <div class="wifi-scan-section-label">Root Access Point (phone connects here)</div>
            <input id="wifi-adv-ap-ssid" class="wifi-scan-input" placeholder="AP name">
            <div class="wifi-scan-input-wrap">
                <input id="wifi-adv-ap-pass" class="wifi-scan-input" type="password" placeholder="AP password (8+ characters)">
                <button id="wifi-adv-ap-toggle" class="wifi-scan-eye" type="button">👁</button>
            </div>
            <button id="wifi-adv-ap-save" class="btn btn-primary btn-sm">Save AP</button>
        </div>

        <div style="margin-bottom:18px;">
            <div class="wifi-scan-section-label">WiFi Network (STA)</div>
            <div id="wifi-scan-sta-status" class="wifi-scan-info-text">No network saved</div>
            <button id="btn-wifi-ws-connect" class="btn btn-primary btn-sm" style="margin-top:6px;" hidden>Connect over WiFi</button>
        </div>

        <div class="wifi-scan-col-spacer"></div>

        <button id="wifi-adv-sta-forget" class="btn btn-danger btn-sm" style="display:none; width:100%; margin-bottom:8px;">Forget this network</button>
    `;
    if (backBtn) rightCol.appendChild(backBtn);

    const row = document.createElement('div');
    row.className = 'wifi-scan-columns';
    row.appendChild(leftCol);
    row.appendChild(rightCol);
    container.appendChild(row);

    const ssidInp = rightCol.querySelector('#wifi-adv-ap-ssid');
    const passInp = rightCol.querySelector('#wifi-adv-ap-pass');
    ssidInp.addEventListener('input', () => { ssidInp.dataset.userEdited = '1'; });
    passInp.addEventListener('input', () => { passInp.dataset.userEdited = '1'; });

    rightCol.querySelector('#wifi-adv-ap-toggle').addEventListener('click', () => {
        passInp.type = passInp.type === 'password' ? 'text' : 'password';
    });
    rightCol.querySelector('#wifi-adv-ap-save').addEventListener('click', () => {
        if (!store.wifi.configLoaded) return; // disabled state — ignore stray clicks
        const ssid = ssidInp.value.trim();
        const pass = passInp.value;
        const wrong = !ssid ? 'The access point needs a name' : wifiProblem(ssid, pass);
        apNote(wrong);
        if (wrong) return;
        if (store.wifi.mode === 'AP') expectAccessPoint(ssid);
        sendFrame(buildWifiSetApConfig(ssid, pass));
        showStatus('New AP config sent', 'ok');
    });
    rightCol.querySelector('#wifi-adv-sta-forget').addEventListener('click', () => {
        if (!store.wifi.configLoaded) return; // disabled state — ignore stray clicks
        if (!confirm(`Forget network "${store.wifi.staSsid}"? The device will switch back to AP mode.`)) return;
        expectAccessPoint(store.wifi.apSsid);
        sendFrame(buildWifiClearSta());
        showStatus('Saved WiFi network forgotten', 'ok');
    });

    rightCol.querySelector('#btn-wifi-ws-connect').addEventListener('click', connectOverWifi);

    setWifiConfigButtonsEnabled(false); // until the first WIFI_GET_CONFIG reply arrives
    renderStaSection();
}

/** The line above the settings of the access point. */
function apNote(text) {
    const el = document.getElementById('wifi-adv-status');
    el.className = text ? 'wifi-scan-status unavailable' : 'wifi-scan-status';
    el.textContent = text;
}

/** Why the device cannot take a network, '' = it can. A command has 64 bytes for both. */
function wifiProblem(ssid, pass) {
    const bytes = (s) => new TextEncoder().encode(s).length;
    if (bytes(ssid) > 32) return 'The name is too long: 32 characters at most';
    if (pass && pass.length < 8) return 'A WiFi password has at least 8 characters';
    if (bytes(ssid) + bytes(pass) > 62) return 'Name and password are too long for the device: 62 characters together at most';
    return '';
}

/** From USB to WiFi. The USB connection stays until the other one is open. */
async function connectOverWifi() {
    const b = document.getElementById('btn-wifi-ws-connect'), address = store.wifi.ip;
    b.disabled = true;
    b.textContent = 'Connecting...';
    const ok = await openWifi(address).then(() => true, () => false);
    b.disabled = false;
    b.textContent = 'Connect over WiFi';
    apNote(ok ? '' : `No connection to ${address}. Is this computer in the network "${store.wifi.ssid}"?`);
    if (ok) wifiOpened(address);
}

/** Renders the combined "WiFi Network (STA)" info box: live connection
 *  details (from WIFI_GET_STATUS) if currently joined, else the saved
 *  credentials (from WIFI_GET_CONFIG) if one exists, else a placeholder.
 *  Also toggles the "Forget this network" button. Called whenever either
 *  status or config data updates, so it's correct regardless of which
 *  arrives first. */
function renderStaSection() {
    const el = document.getElementById('wifi-scan-sta-status');
    const forgetBtn = document.getElementById('wifi-adv-sta-forget');
    if (!el) return;

    const w = store.wifi;
    const direct = document.getElementById('btn-wifi-ws-connect');
    if (direct) direct.hidden = isBrowser || !inNetwork() || store.system.transport !== 'serial';

    if (inNetwork()) {
        el.innerHTML = `
            <div>SSID: <strong style="color:white;">${escapeHtml(w.ssid)}</strong></div>
            <div>IP: ${w.ip}</div>
            <div>RSSI: ${w.rssi} dBm</div>
            <div>mDNS: esp32-dsp.local</div>
        `;
    } else if (w.hasSavedSta) {
        el.innerHTML = `
            <div>SSID: ${escapeHtml(w.staSsid)} <span style="color:#94a3b8;">(saved, not connected)</span></div>
            <div>Password: ${escapeHtml(w.staPass)}</div>
        `;
    } else {
        el.textContent = 'No network saved';
    }

    if (forgetBtn) forgetBtn.style.display = w.hasSavedSta ? 'block' : 'none';
}

/** Requests the AP/STA config and shows a loading/unavailable state until it arrives. Call whenever the WiFi screen is opened. */
function requestWifiConfig() {
    setWifiConfigButtonsEnabled(false);
    const statusEl = document.getElementById('wifi-adv-status');
    if (statusEl) {
        statusEl.className = 'wifi-scan-status loading';
        statusEl.textContent = 'Loading configuration...';
    }

    sendFrame(buildWifiGetConfig());

    clearTimeout(wifiConfigTimeoutHandle);
    wifiConfigTimeoutHandle = setTimeout(() => {
        if (!store.wifi.configLoaded && statusEl) {
            statusEl.className = 'wifi-scan-status unavailable';
            statusEl.textContent = 'WiFi config not available on this device/firmware.';
        }
    }, 3000);
}

let wifiConfigTimeoutHandle = null;

function setWifiConfigButtonsEnabled(enabled) {
    const saveBtn = document.getElementById('wifi-adv-ap-save');
    const forgetBtn = document.getElementById('wifi-adv-sta-forget');
    [saveBtn, forgetBtn].forEach(btn => {
        if (!btn) return;
        btn.disabled = !enabled;
        btn.style.opacity = enabled ? '1' : '0.5';
        btn.style.cursor = enabled ? 'pointer' : 'not-allowed';
    });
}

function renderWifiConfigPanel() {
    clearTimeout(wifiConfigTimeoutHandle);
    const statusEl = document.getElementById('wifi-adv-status');
    if (statusEl) statusEl.className = 'wifi-scan-status';
    setWifiConfigButtonsEnabled(true);

    const ssidInp = document.getElementById('wifi-adv-ap-ssid');
    const passInp = document.getElementById('wifi-adv-ap-pass');
    if (ssidInp && !ssidInp.dataset.userEdited) {
        ssidInp.value = store.wifi.apSsid || '';
        ssidInp.placeholder = store.wifi.apSsid ? '' : '(firmware default)';
    }
    if (passInp && !passInp.dataset.userEdited) {
        passInp.value = store.wifi.apPass || '';
        passInp.placeholder = store.wifi.apPass ? '' : '(firmware default)';
    }

    renderStaSection();
}

// ─── A new network for the device ────────────────────────────────────
// It joins the network while its own access point stays open, reports how that went, and restarts 5 s after it is in. If it cannot join
// within 10 s it goes on with its access point.

const JOIN_MS = 25000;
const HERE = isBrowser ? 'this phone or computer' : 'this computer';
let joining = null;                 // { ssid, limit, poll }: the device has not said yet how it went

const inNetwork = () => store.wifi.mode === 'STA' && !!store.wifi.ip && store.wifi.ip !== '0.0.0.0';

/** The connection may end in the next moment because the device opens its own network. */
function expectAccessPoint(name) {
    if (store.system.transport !== 'websocket') return;
    moving = { addresses: ['192.168.4.1'], sure: true, ms: 180000, until: Date.now() + 30000, title: 'The device opens its own network', text: `Connect ${HERE} to the network "${name}".` };
}

function joinStatusEl() {
    let el = document.getElementById('wifi-connect-status');
    if (el) return el;
    el = document.createElement('div');
    el.id = 'wifi-connect-status';
    el.style.cssText = 'display:none; text-align:center; padding:14px 4px 4px;';
    document.getElementById('wifi-connect-box').appendChild(el);
    return el;
}

/** The form for name and password, or what became of it. */
function showJoinForm(visible) {
    ['wifi-pass', 'wifi-pass-eye-toggle', 'btn-wifi-connect-submit', 'btn-wifi-connect-cancel'].forEach(id => {
        const el = document.getElementById(id);
        if (el) el.style.display = visible ? '' : 'none';
    });
    document.getElementById('wifi-join-error').textContent = '';
    joinStatusEl().style.display = visible ? 'none' : 'block';
}

function joinNetwork(ssid, pass) {
    endJoin();
    showJoinForm(false);
    joinStatusEl().innerHTML = `<div class="scan-spinner" style="width:30px; height:30px; margin:0 auto 10px;"></div><div style="font-weight:600;">Joining "${escapeHtml(ssid)}"...</div>`;
    showStatus(`Joining ${ssid}...`, 'info');
    joining = { ssid, limit: setTimeout(joinFailed, JOIN_MS) };
    if (store.system.transport === 'serial') joining.poll = setInterval(() => sendFrame(buildWifiGetStatus()), 2000);
    else moving = {     // out of the network it is in now it goes at once, without a word
        addresses: [], named: true, ms: 180000, until: Date.now() + JOIN_MS, title: `The device joins "${ssid}"`,
        text: `Connect ${HERE} to "${ssid}" as well. If the DSP cannot join it, it opens its own network again: "${store.wifi.apSsid || 'ESP32-DSP'}".`
    };
    sendFrame(buildWifiSetSTA(ssid, pass));
}

function endJoin() {
    clearTimeout(joining?.limit);
    clearInterval(joining?.poll);
    joining = null;
}

function joined() {
    const { ssid } = joining, { ip } = store.wifi;
    endJoin();
    showStatus(`The device is in ${ssid}, at ${ip}`, 'ok');
    joinStatusEl().innerHTML = `<div style="font-weight:700; margin-bottom:8px;">The device is in "${escapeHtml(ssid)}" and restarts</div><div class="scan-subtitle" style="font-size:13px; margin:0;">Its address: <strong style="color:white;">${ip}</strong></div>`;
    if (store.system.transport === 'serial') { link.restarts(Date.now() + 5000); restartUntil = Date.now() + 15000; }
    else if (store.system.portPath !== ip) moving = {
        addresses: [ip], sure: true, ms: 180000, until: Date.now() + 30000, title: `The device is in "${ssid}"`,
        text: `Connect ${HERE} to "${ssid}" as well. The address of the DSP is ${ip}.`
    };
}

function joinFailed() {
    const { ssid } = joining;
    endJoin();
    moving = null;
    showStatus(`The device could not join ${ssid}`, 'error');
    if (!store.system.connected) return;
    switchLobbyScreen('scan-wifi-content');         // also after the connection was lost in between
    document.getElementById('wifi-connect-box').style.display = 'block';
    showJoinForm(false);
    joinStatusEl().innerHTML = `<div style="color:#fca5a5; font-weight:700; margin-bottom:8px;">The device could not join "${escapeHtml(ssid)}"</div><div class="scan-subtitle" style="font-size:13px; margin-bottom:14px;">Check the password, and whether the network is in reach of the device.</div><button id="wifi-connect-retry" class="btn btn-primary btn-sm">Try again</button>`;
    document.getElementById('wifi-connect-retry').addEventListener('click', () => {
        showJoinForm(true);
        document.getElementById('wifi-pass').focus();
    });
}

/** Wraps a password input so a 👁 toggle sits inside it, matching the AP
 *  password field's style (rather than a separate button off to the side). */
function addPasswordEyeToggle(inputId) {
    const input = document.getElementById(inputId);
    if (!input || input.dataset.eyeAdded) return;
    input.dataset.eyeAdded = '1';

    const wrap = document.createElement('div');
    wrap.className = 'wifi-scan-input-wrap';
    input.parentNode.insertBefore(wrap, input);
    wrap.appendChild(input);
    // Leave room so typed text doesn't run under the eye button.
    input.style.paddingRight = '34px';

    const eyeBtn = document.createElement('button');
    eyeBtn.type = 'button';
    eyeBtn.id = inputId + '-eye-toggle';
    eyeBtn.className = 'wifi-scan-eye';
    eyeBtn.textContent = '👁';
    eyeBtn.title = 'Show/hide password';
    wrap.appendChild(eyeBtn);

    eyeBtn.addEventListener('click', () => {
        input.type = input.type === 'password' ? 'text' : 'password';
    });
}

function renderWifiList() {
    const list = document.getElementById('wifi-network-list');
    if (!list) return;
    document.getElementById('wifi-scanning-text').style.display = 'none';
    list.innerHTML = '';
    
    const best = new Map();                         // a network with several stations is there several times
    for (const net of store.wifi.scanResults) if (net.ssid && !(best.get(net.ssid)?.rssi >= net.rssi)) best.set(net.ssid, net);
    const add = (name, more, then) => {
        const li = document.createElement('li'), b = document.createElement('button');
        b.type = 'button';
        b.className = 'lobby-item';
        b.innerHTML = `<span class="lobby-item-name">${escapeHtml(name)}</span><span class="lobby-item-more">${more}</span>`;
        b.addEventListener('click', then);
        li.appendChild(b);
        list.appendChild(li);
    };
    if (!best.size) list.innerHTML = '<li style="text-align:center; padding: 10px; color: var(--text-dim);">No networks found</li>';
    for (const net of [...best.values()].sort((a, b) => b.rssi - a.rssi)) add(net.ssid, `${net.rssi} dBm ${net.encrypted ? '🔒' : ''}`, () => chooseNetwork(net));
    add('Other network...', '', () => chooseNetwork(null));
}

/** null: one that does not show its name */
function chooseNetwork(net) {
    endJoin();
    showJoinForm(true);
    document.getElementById('wifi-connect-box').style.display = 'block';
    document.getElementById('wifi-selected-ssid-label').textContent = net ? `Connect to ${net.ssid}` : 'Connect to another network';
    const name = document.getElementById('wifi-selected-ssid'), pass = document.getElementById('wifi-pass');
    name.value = net?.ssid ?? '';
    name.hidden = !!net;
    pass.value = '';
    pass.dataset.needed = net?.encrypted ? '1' : '';
    (net ? pass : name).focus();
}


/** A file is on its way to the device: a preset would be saved with half of it, or replace half of it. */
function presetsWait() {
    if (schematic.busy()) showStatus('Wait until the file is applied', 'error');
    return schematic.busy();
}

function buildPresetLoad(idx) {
    if (presetsWait()) return;
    store.setActivePreset(idx);
    presetJob = { what: 'loaded', idx };
    sendFrame(buildLoadPreset(idx));
    showStatus(`Synchronizing Preset ${idx + 1}...`, 'info');
}

function buildPresetSave(event, idx) {
    event.preventDefault();
    if (presetsWait()) return;
    store.setActivePreset(idx);
    savePreset(idx);
}

function savePreset(idx) {
    presetJob = { what: 'saved', idx };
    sendFrame(buildSavePreset(idx));
}


// ─── Init ────────────────────────────────────────────────────────────

document.addEventListener('DOMContentLoaded', () => {
    document.getElementById('btn-refresh').addEventListener('click', refreshPorts);
    document.getElementById('btn-connect').addEventListener('click', connectSerial);
    document.getElementById('btn-disconnect').addEventListener('click', async () => {
        if (store.system.transport === 'serial') await disconnectSerial();
        else { leftByHand = true; await disconnectWebSocket(); }
        showConnectionLobby();
    });

    document.getElementById('btn-wifi-config').addEventListener('click', () => {
        switchLobbyScreen('scan-wifi-content');
        document.getElementById('wifi-network-list').innerHTML = '';
        endJoin();
        showJoinForm(true);
        document.getElementById('wifi-connect-box').style.display = 'none';

        sendFrame(buildWifiGetStatus());
        requestWifiConfig();
        document.getElementById('wifi-scanning-text').style.display = inNetwork() ? 'none' : 'block';
        if (!inNetwork()) askWifiScan();
    });

    // Connection Choice Buttons
    if (isBrowser) {
        const btnSerial = document.getElementById('btn-choice-serial');
        if (btnSerial) btnSerial.style.display = 'none';
    }

    document.getElementById('btn-choice-serial')?.addEventListener('click', () => {
        switchLobbyScreen('scan-manual-content');
        refreshPorts();
    });

    document.getElementById('btn-lobby-manual-back')?.addEventListener('click', () => showConnectionLobby());

    document.getElementById('btn-choice-wifi')?.addEventListener('click', () => wifiLobby.search({ auto: !leftByHand }));
    wifiLobby.init({ show: switchLobbyScreen, lobby: showConnectionLobby, open: openWifi, opened: wifiOpened, close: () => window.wsAPI.disconnect(), versionOf: firmwareCore.text });

    // Lobby buttons
    const lobbyManual = document.getElementById('btn-lobby-manual');
    if (lobbyManual) lobbyManual.addEventListener('click', () => {
        document.getElementById('scan-auto-content').style.display = 'none';
        document.getElementById('scan-manual-content').style.display = 'block';
    });

    const lobbyRefresh = document.getElementById('btn-lobby-refresh');
    if (lobbyRefresh) lobbyRefresh.addEventListener('click', refreshPorts);

    const lobbyConnect = document.getElementById('btn-lobby-connect');
    if (lobbyConnect) {
        lobbyConnect.addEventListener('click', async () => {
            const port = document.getElementById('lobby-port-select').value;
            if (!port) return;
            await abortScanAndWait();
            const error = document.getElementById('lobby-manual-error');
            error.textContent = '';
            lobbyConnect.disabled = true;
            lobbyConnect.textContent = 'Verifying...';
            try {
                if (await probePort(port)) {
                    await window.serialAPI.connect(port, 115200);
                    onConnected(port, 'serial');
                } else error.textContent = probeFailure(port);
            } catch (e) {
                error.textContent = `Connect failed: ${e?.message ?? e}`;
            } finally {
                lobbyConnect.disabled = false;
                lobbyConnect.textContent = 'Connect';
            }
        });
    }

    // While the app changes from one to the other, only the one in use counts: two devices, or one twice, would mix their bytes
    window.serialAPI.onData((bytes) => { if (store.system.transport === 'serial') parser.feed(bytes); });
    window.serialAPI.onDisconnected(() => {
        if (store.system.transport !== 'serial' || !store.system.connected) return;        // closed by the app itself
        const port = store.system.portPath;
        store.setConnected(false); updateStatusUI();
        manualMode = false;
        startAutoScan();
        if (Date.now() > restartUntil) { showStatus('Serial Disconnected', 'error'); return; }
        showStatus('Device restarting...', 'info');
        reopenSerial(port, 15000);
    });

    window.wsAPI.onData((bytes) => { if (store.system.transport === 'websocket') parser.feed(bytes); });
    window.wsAPI.onDisconnected(() => { if (store.system.transport === 'websocket' && store.system.connected) wifiLost(); });

    // WiFi Lobby UI bindings
    document.getElementById('btn-wifi-rescan')?.addEventListener('click', () => {
        document.getElementById('wifi-network-list').innerHTML = '';
        document.getElementById('wifi-scanning-text').style.display = 'block';
        askWifiScan();
    });

    document.getElementById('btn-wifi-back')?.addEventListener('click', () => {
        if (store.system.connected) hideScanOverlay();
        else showConnectionLobby();
    });

    document.getElementById('btn-wifi-connect-cancel')?.addEventListener('click', () => {
        document.getElementById('wifi-connect-box').style.display = 'none';
    });

    document.getElementById('btn-wifi-connect-submit')?.addEventListener('click', () => {
        const ssid = document.getElementById('wifi-selected-ssid').value, pass = document.getElementById('wifi-pass');
        const wrong = !ssid ? 'Type the name of the network' : pass.dataset.needed && !pass.value ? 'This network has a password' : wifiProblem(ssid, pass.value);
        document.getElementById('wifi-join-error').textContent = wrong;
        if (!wrong) joinNetwork(ssid, pass.value);
    });

    addPasswordEyeToggle('wifi-pass');

    // Build UI
    schematic.init({ sendFrame, status: showStatus, connected: () => store.system.connected, synced: () => store.emit('device:synced') });
    systemTab.init({
        sendFrame, status: showStatus, connected: () => store.system.connected, transport: () => store.system.transport,
        busy: () => schematic.busy(), run: runCliLine, chooseSound, task: schematic.task, where: () => store.system.portPath,
        firmware: (model) => store.system.transport === 'websocket' && model.update ? updateUi.open : window.firmwareAPI && (() => store.emit('firmware:open'))
    });
    initPassword();
    updateUi.init({
        show: switchLobbyScreen, hide: hideScanOverlay, model: schematic.model, sendFrame, status: showStatus,
        restarting: () => { moving = { addresses: [], title: 'Restarting the device', text: 'The new firmware starts', ms: 90000, sure: true, until: Date.now() + 60000 }; }
    });
    if (window.firmwareAPI) import('./firmware-ui.js').then(({ firmwareUi }) => firmwareUi.init({         // not in the page of a device, which installs over WiFi: update-ui.js
        show: switchLobbyScreen, lobby: showConnectionLobby, hide: hideScanOverlay, status: showStatus,
        connected: () => store.system.connected, usbPort: () => store.system.connected && store.system.transport === 'serial' ? store.system.portPath : '',
        firmware: () => schematic.model().firmware, busy: () => schematic.busy(), task: schematic.task,
        leave: () => store.system.transport === 'serial' ? disconnectSerial() : disconnectWebSocket(), open: reopenSerial,
        on: (event, then) => store.on(event, then)
    }));
    store.on('connection:changed', () => { schematic.connection(); systemTab.connection(); access.connection(); updateUi.connection(); });
    initDebugLog({
        sendFrame,
        loadPreset: (idx) => buildPresetLoad(idx),
        requestSync: () => sendFrame(buildGetAllState()),       // the Schematic tab follows every state dump
        restarts: () => { link.restarts(Date.now()); restartUntil = Date.now() + 10000; },
        isfOverrides: schematic.overrides,
        password: (text) => access.change(text),
        busy: () => schematic.busy()
    });
    updateStatusUI();

    for (let btnIdx = 0; btnIdx < 5; btnIdx++) {
        const btn = document.getElementById(`preset-${btnIdx}`);
        btn.addEventListener('click', () => { buildPresetLoad(btnIdx); });
        btn.addEventListener('contextmenu', (e) => { buildPresetSave(e, btnIdx); });
    }

    document.getElementById('btn-save-preset').addEventListener('click', () => {
        if (!presetsWait()) savePreset(store.system.activePreset);
    });

    store.on('preset:active-changed', (idx) => {
        for (let i = 0; i < 5; i++) {
            const btn = document.getElementById(`preset-${i}`);
            if (btn) btn.classList.toggle('active', i === idx);
        }
    });

    initBatteryUI();
    initWifiStatusBadge();
    initWifiScanColumns();

    setInterval(() => {
        if (!store.system.connected) return;
        sendFrame(buildFrame(CMD.GET_REPORT_CPU_USAGE, MODULE.SYSTEM));
    }, 2000);

    setInterval(() => {
        if (!store.system.connected) return;
        sendFrame(buildGetBatteryStatus());
    }, 3000);
    store.on('connection:changed', () => { if (store.system.connected) link.start(Date.now()); else link.stop(); });
    setInterval(watchLink, 1000);

    if (isBrowser) {
        // Running in mobile browser, connect directly via WebSocket
        wifiLobby.back([window.location.hostname || '192.168.4.1'], { title: 'ESP32 DSP Control', text: 'Connecting...' });
    } else {
        // Show choice lobby instead of auto-scan
        showConnectionLobby();
    }
});
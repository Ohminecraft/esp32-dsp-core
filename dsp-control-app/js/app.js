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
                    ws.binaryType = 'arraybuffer';
                    ws.onopen = () => resolve();
                    ws.onmessage = (e) => {
                        if (webSocket === ws && wsDataCb) wsDataCb(new Uint8Array(e.data));
                    };
                    ws.onclose = () => {
                        if (webSocket !== ws) return;
                        webSocket = null;
                        if (wsDisconnectCb) wsDisconnectCb();
                    };
                    ws.onerror = (err) => reject(err);
                } catch (e) { reject(e); }
            });
        },
        disconnect: async () => {
            if (webSocket) webSocket.close();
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
let staConnectPollHandle = null;    // polls WIFI_GET_STATUS while waiting to see if the new STA config worked
let staConnectTimeoutHandle = null; // gives up and shows a failure message if it takes too long
let awaitingStaReboot = false;      // true from submit until we confirm success/failure/disconnect
let awaitingStaSsid = '';
let scanAsked = false;              // a WiFi scan was asked for and the device has not answered yet
let isProbing = false;       // true while a single port probe is in-flight
let probeResolver = null;
let probeAborted = false;    // set true to cancel an in-flight probe immediately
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
        const isValid = await probePort(port);
        if (isValid) {
            await window.serialAPI.connect(port, 115200);
            document.getElementById('btn-wifi-config').style.display = '';
            onConnected(port);
        } else {
            showStatus(`Error: ${probeFailure(port)}`, 'error');
            alert(probeFailure(port));
        }
    } catch (e) { showStatus(`Error: ${e}`, 'error'); }
}

function onConnected(port) {
    shownRate = 0;
    store.setConnected(true, port);
    stopAutoScan();
    hideScanOverlay();
    updateStatusUI();
    resetDebugLog();
    sendFrame(buildGetAllState());
    sendFrame(buildWifiGetStatus());
    sendFrame(buildWifiGetConfig());
    sendFrame(buildGetBatteryStatus());
    showStatus('Connected — Fetching DSP State...', 'ok');
}

async function disconnectSerial() {
    await window.serialAPI.disconnect();
    store.setConnected(false);
    updateStatusUI();
}

/** Stop the scan interval and abort any in-flight probe, waiting until the port is released. */
async function abortScanAndWait() {
    stopAutoScan();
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
    const state = link.check(Date.now());
    if (state === 'quiet') showStatus('The device does not answer...', 'error');
    if (state !== 'lost') return;
    if (store.system.transport === 'serial') await disconnectSerial();
    else {
        const url = store.system.portPath;
        await disconnectWebSocket();
        if (isBrowser) { store.system.transport = 'websocket'; connectWebSocket(url, true).catch(() => {}); return; }
    }
    showConnectionLobby();
    const el = document.getElementById('lobby-choice-error');
    el.textContent = 'The device stopped answering. It hangs, restarts or is switched off.';
    el.style.display = '';
    showStatus('Connection given up: no answer from the device', 'error');
}

async function probeWebSocket(url, timeoutMs = 2000) {
    return new Promise((resolve) => {
        let ws;
        const timer = setTimeout(() => {
            if (ws) ws.close();
            resolve(false);
        }, timeoutMs);
        
        try {
            ws = new WebSocket(url);
            ws.onopen = () => {
                clearTimeout(timer);
                ws.close();
                resolve(true);
            };
            ws.onerror = () => {
                clearTimeout(timer);
                ws.close();
                resolve(false);
            };
        } catch (e) {
            clearTimeout(timer);
            resolve(false);
        }
    });
}

async function connectWebSocket(url, silent = false) {
    await abortScanAndWait();
    try {
        await window.wsAPI.connect(url);
        
        // Save successfully connected IP/Hostname to localStorage
        if (url.startsWith('ws://')) {
            const host = url.replace('ws://', '').replace('/ws', '');
            if (!host.includes('.local') && host !== '192.168.4.1') {
                try { localStorage.setItem('dsp_last_ip', host); } catch (e) { /* the browser keeps nothing */ }
            }
        }
        
        onConnectedWS(url);
    } catch (e) {
        if (!silent) {
            showStatus(`WS Error: ${e}`, 'error');
            alert(`WebSocket connect failed: ${e}`);
        }
        throw e;
    }
}

function onConnectedWS(url) {
    shownRate = 0;
    store.setConnected(true, url);
    store.system.transport = 'websocket';
    stopAutoScan();
    hideScanOverlay();
    updateStatusUI();
    resetDebugLog();
    sendFrame(buildGetAllState());
    sendFrame(buildWifiGetStatus());
    sendFrame(buildWifiGetConfig());
    sendFrame(buildGetBatteryStatus());
    showStatus(`Connected via WiFi (${url}) — Fetching DSP State...`, 'ok');
    switchLobbyScreen('scan-wifi-content');
}

async function disconnectWebSocket() {
    await window.wsAPI.disconnect();
    store.setConnected(false);
    store.system.transport = 'serial';
    updateStatusUI();
}

function switchLobbyScreen(screenId) {
    const screens = [
        'scan-auto-content', 
        'scan-manual-content', 
        'scan-wifi-content', 
        'scan-wifi-connected', 
        'lobby-choice-content', 
        'lobby-wifi-searching'
    ];
    screens.forEach(id => {
        const el = document.getElementById(id);
        if (el) el.style.display = (id === screenId) ? 'block' : 'none';
    });

    // The shared .scan-card is sized for the simple single-column lobby
    // screens (400px) — the WiFi config screen needs real room for its
    // two-column layout.
    const el = document.getElementById(screenId);
    el?.closest('.scan-card')?.classList.toggle('scan-card-wide', screenId === 'scan-wifi-content');
}

function showConnectionLobby() {
    document.getElementById('scan-overlay').classList.remove('hidden');
    switchLobbyScreen('lobby-choice-content');
    document.getElementById('lobby-choice-error').style.display = 'none';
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
    watchCliFrame(frame);       // the CLI and the System tab only watch; the handlers below still process the frame
    systemTab.onFrame(frame);
    if (schematic.onFrame(frame)) return;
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
        if (document.getElementById('btn-lobby-wifi')) {
            document.getElementById('btn-lobby-wifi').style.display = 'inline-block';
        }
    } else {
        document.getElementById('btn-wifi-config').style.display = 'none';
        if (document.getElementById('btn-lobby-wifi')) {
            document.getElementById('btn-lobby-wifi').style.display = 'none';
        }
    }
    
    if (store.wifi.mode === 'STA' && store.wifi.ip && store.wifi.ip !== '0.0.0.0') {
        // If we were in the middle of a connect attempt, this is success —
        // stop polling/waiting and clear the "Connecting..." UI. Firmware
        // pushes this unsolicited once WiFiManager resolves the async
        // WiFi.begin() (see ParamController::pollWifiStatus in firmware).
        if (awaitingStaReboot || staConnectPollHandle || staConnectTimeoutHandle) {
            clearStaConnectWait();
            showStatus(`Connected to ${store.wifi.ssid}`, 'ok');
        }
    } else if (store.wifi.mode === 'AP' && awaitingStaReboot) {
        // Firmware fell back to AP after its own STA connect timeout —
        // that's a definitive failure, no need to wait for our client-side
        // 20s timeout to fire.
        showStaConnectFailed(awaitingStaSsid);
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
        if (!ssid) { alert('Please enter an AP name'); return; }
        if (pass && pass.length < 8) { alert('AP password must be at least 8 characters (or leave blank for an open network)'); return; }
        sendFrame(buildWifiSetApConfig(ssid, pass));
        showStatus('New AP config sent', 'ok');
    });
    rightCol.querySelector('#wifi-adv-sta-forget').addEventListener('click', () => {
        if (!store.wifi.configLoaded) return; // disabled state — ignore stray clicks
        if (!confirm(`Forget network "${store.wifi.staSsid}"? The device will switch back to AP mode.`)) return;
        sendFrame(buildWifiClearSta());
        showStatus('Saved WiFi network forgotten', 'ok');
    });

    setWifiConfigButtonsEnabled(false); // until the first WIFI_GET_CONFIG reply arrives
    renderStaSection();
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
    const liveConnected = w.mode === 'STA' && w.ip && w.ip !== '0.0.0.0';

    if (liveConnected) {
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

// ─── STA connect flow: real "connecting..." feedback + failure detection ──
// Firmware now pushes an unsolicited CMD_WIFI_GET_STATUS frame the moment
// the async STA connect attempt actually resolves (success, or timed-out
// and fell back to AP — see ParamController::pollWifiStatus() in firmware),
// so updateWifiUI() picks the result up as soon as it arrives. The polling
// below (serial transport only) and the 20s timeout are just a safety net
// in case that push is ever missed/delayed.

function ensureWifiConnectStatusEl() {
    let el = document.getElementById('wifi-connect-status');
    if (el) return el;
    const box = document.getElementById('wifi-connect-box');
    if (!box) return null;
    el = document.createElement('div');
    el.id = 'wifi-connect-status';
    el.style.display = 'none';
    el.style.textAlign = 'center';
    el.style.padding = '14px 4px 4px';
    box.appendChild(el);
    return el;
}

function setWifiConnectFormVisible(visible) {
    ['wifi-pass', 'btn-wifi-connect-submit', 'wifi-pass-eye-toggle'].forEach(id => {
        const el = document.getElementById(id);
        if (el) el.style.display = visible ? '' : 'none';
    });
    const statusEl = document.getElementById('wifi-connect-status');
    if (statusEl && visible) statusEl.style.display = 'none';
}

function startStaConnectWait(ssid) {
    setWifiConnectFormVisible(false);
    awaitingStaReboot = true;
    awaitingStaSsid = ssid;

    const statusEl = ensureWifiConnectStatusEl();
    if (statusEl) {
        statusEl.innerHTML = `
            <div class="scan-spinner" style="width:30px; height:30px; margin:0 auto 10px;"></div>
            <div style="font-weight:600;">Saving config — restarting to join "${escapeHtml(ssid)}"...</div>
            <div class="scan-subtitle" style="margin:4px 0 0; font-size:12px;">The device restarts to apply new WiFi settings — this can take up to 15 seconds.</div>
        `;
        statusEl.style.display = 'block';
    }
    showStatus(`Restarting to join ${ssid}...`, 'info');

    clearInterval(staConnectPollHandle);
    clearTimeout(staConnectTimeoutHandle);

    // Over Serial the COM port typically stays enumerated through the
    // restart, so keep polling — it'll just go quiet for a few seconds
    // while the board boots. Over WebSocket there's nothing to poll: the
    // device's own AP/IP disappears the moment it restarts into STA mode,
    // so we rely on the onDisconnected hook (see wsAPI.onDisconnected below)
    // instead of polling a socket that's about to die.
    if (store.system.transport === 'serial') {
        staConnectPollHandle = setInterval(() => sendFrame(buildWifiGetStatus()), 2000);
    }

    // Reboot (~2-3s) + firmware's own 10s STA connect timeout + margin.
    staConnectTimeoutHandle = setTimeout(() => {
        if (awaitingStaReboot) showStaConnectFailed(ssid);
    }, 20000);
}

function showStaConnectFailed(ssid) {
    clearInterval(staConnectPollHandle);
    staConnectPollHandle = null;
    staConnectTimeoutHandle = null;
    awaitingStaReboot = false;

    const statusEl = ensureWifiConnectStatusEl();
    if (statusEl) {
        statusEl.innerHTML = `
            <div style="color:var(--accent-red); font-weight:700; margin-bottom:8px;">Couldn't connect to "${escapeHtml(ssid)}"</div>
            <div class="scan-subtitle" style="font-size:13px; margin-bottom:14px;">
                Double-check the password, or move closer to the router and try again.
            </div>
            <button id="wifi-connect-retry" class="btn btn-primary btn-sm">Try Again</button>
        `;
        statusEl.style.display = 'block';
        document.getElementById('wifi-connect-retry')?.addEventListener('click', () => {
            setWifiConnectFormVisible(true);
            const passInp = document.getElementById('wifi-pass');
            if (passInp) { passInp.value = ''; passInp.focus(); }
        });
    }
    showStatus(`Couldn't connect to ${ssid}`, 'error');
}

/** Shown when the WebSocket connection drops right after submitting new STA
 *  credentials — expected, since the device's own AP disappears once it
 *  restarts and joins the new network. We can't poll a dead socket, so this
 *  is the best guidance available: tell the user where to look next. */
function showStaRebootReconnectMessage(ssid) {
    awaitingStaReboot = false;
    clearInterval(staConnectPollHandle);
    clearTimeout(staConnectTimeoutHandle);
    staConnectPollHandle = null;
    staConnectTimeoutHandle = null;

    const statusEl = ensureWifiConnectStatusEl();
    if (statusEl) {
        statusEl.innerHTML = `
            <div style="font-weight:700; margin-bottom:8px;">Device is restarting</div>
            <div class="scan-subtitle" style="font-size:13px; line-height:1.6;">
                It's switching to join <strong style="color:white;">${escapeHtml(ssid)}</strong>.
                Reconnect this device to that WiFi network, then open:<br/>
                <strong style="color: var(--accent-green);">http://esp32-dsp.local</strong>
            </div>
        `;
        statusEl.style.display = 'block';
    }
    showStatus('Device restarting — reconnect to your WiFi network', 'info');
}

function clearStaConnectWait() {
    clearInterval(staConnectPollHandle);
    clearTimeout(staConnectTimeoutHandle);
    staConnectPollHandle = null;
    staConnectTimeoutHandle = null;
    awaitingStaReboot = false;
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
    
    if (store.wifi.scanResults.length === 0) {
        list.innerHTML = '<li style="text-align:center; padding: 10px; color: var(--text-dim);">No networks found</li>';
        return;
    }
    
    store.wifi.scanResults.forEach(net => {
        const li = document.createElement('li');
        li.style.padding = '8px';
        li.style.borderBottom = '1px solid var(--border)';
        li.style.cursor = 'pointer';
        li.style.display = 'flex';
        li.style.justifyContent = 'space-between';
        li.innerHTML = `<span>${escapeHtml(net.ssid)}</span> <span style="color:var(--text-dim); font-size:12px;">${net.rssi} dBm ${net.encrypted ? '🔒' : ''}</span>`;
        
        li.addEventListener('click', () => {
            clearStaConnectWait();
            setWifiConnectFormVisible(true);
            document.getElementById('wifi-connect-box').style.display = 'block';
            document.getElementById('wifi-selected-ssid-label').textContent = `Connect to ${net.ssid}`;
            document.getElementById('wifi-selected-ssid').value = net.ssid;
            document.getElementById('wifi-pass').value = '';
            document.getElementById('wifi-pass').focus();
        });
        
        list.appendChild(li);
    });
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
        else await disconnectWebSocket();
        showConnectionLobby();
    });

    document.getElementById('btn-wifi-config').addEventListener('click', () => {
        document.getElementById('scan-overlay').classList.remove('hidden');
        switchLobbyScreen('scan-wifi-content');
        document.getElementById('wifi-network-list').innerHTML = '';

        // Clear any stale "Connecting.../Couldn't connect" UI left over from
        // a previous attempt — without this, reopening the screen after a
        // connect had already succeeded (or failed) elsewhere kept showing
        // the old state forever, since nothing here used to reset it.
        clearStaConnectWait();
        setWifiConnectFormVisible(true);
        const connectBox = document.getElementById('wifi-connect-box');
        if (connectBox) connectBox.style.display = 'none';
        const connectStatusEl = document.getElementById('wifi-connect-status');
        if (connectStatusEl) connectStatusEl.style.display = 'none';

        sendFrame(buildWifiGetStatus());
        requestWifiConfig();
        
        if (store.wifi.mode === 'STA' && store.wifi.ip !== '0.0.0.0') {
            document.getElementById('wifi-scanning-text').style.display = 'none';
        } else {
            document.getElementById('wifi-scanning-text').style.display = 'block';
            askWifiScan();
        }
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

    document.getElementById('btn-lobby-manual-back')?.addEventListener('click', showConnectionLobby);

    document.getElementById('btn-choice-wifi')?.addEventListener('click', async () => {
        switchLobbyScreen('lobby-wifi-searching');
        document.getElementById('wifi-search-spinner').style.display = 'block';
        document.getElementById('wifi-search-title').textContent = 'Searching Network';
        document.getElementById('wifi-search-status').textContent = 'Looking for esp32-dsp.local...';
        document.getElementById('wifi-search-fallback').style.display = 'none';
        document.getElementById('wifi-search-cancel-box').style.display = 'block';

        const tasks = [probeWebSocket('ws://esp32-dsp.local/ws', 3000)];
        let lastIp = null;
        try { lastIp = localStorage.getItem('dsp_last_ip'); } catch (e) { /* the browser keeps nothing */ }
        if (lastIp) {
            document.getElementById('wifi-search-status').textContent = `Checking mDNS and last known IP (${lastIp})...`;
            tasks.push(probeWebSocket(`ws://${lastIp}/ws`, 3000));
        }
        
        const results = await Promise.all(tasks);
        
        if (results[0]) {
            await connectWebSocket('ws://esp32-dsp.local/ws', true);
        } else if (lastIp && results[1]) {
            await connectWebSocket(`ws://${lastIp}/ws`, true);
        } else {
            document.getElementById('wifi-search-spinner').style.display = 'none';
            document.getElementById('wifi-search-title').textContent = 'Device Not Found';
            document.getElementById('wifi-search-status').textContent = 'mDNS resolution failed or timed out.';
            document.getElementById('wifi-search-fallback').style.display = 'block';
            document.getElementById('wifi-search-cancel-box').style.display = 'none';
        }
    });

    document.getElementById('btn-wifi-auto-scan')?.addEventListener('click', async () => {
        const btn = document.getElementById('btn-wifi-auto-scan');
        const icon = document.getElementById('wifi-auto-scan-icon');
        const text = document.getElementById('wifi-auto-scan-text');
        const progress = document.getElementById('wifi-auto-scan-progress');
        
        btn.disabled = true;
        icon.innerHTML = '<div class="scan-spinner" style="width:14px;height:14px;border-width:2px;border-top-color:var(--accent-purple);"></div>';
        text.textContent = 'Scanning...';
        progress.style.display = 'block';
        progress.style.color = 'var(--accent-purple)';

        const subnets = ['192.168.1', '192.168.0', '10.0.0', '192.168.4'];
        let foundIp = null;

        for (const sub of subnets) {
            if (foundIp) break;
            progress.textContent = `Sweeping: ${sub}.x...`;
            
            // Batch requests to avoid overwhelming the browser
            for (let i = 1; i <= 254; i += 30) {
                if (foundIp) break;
                const batch = [];
                for (let j = 0; j < 30 && (i + j) <= 254; j++) {
                    const ip = `${sub}.${i + j}`;
                    batch.push(
                        probeWebSocket(`ws://${ip}/ws`, 1200).then(res => {
                            if (res && !foundIp) foundIp = ip;
                        })
                    );
                }
                await Promise.all(batch);
            }
        }

        if (foundIp) {
            progress.textContent = `Found DSP at ${foundIp}! Connecting...`;
            progress.style.color = 'var(--accent-green)';
            await connectWebSocket(`ws://${foundIp}/ws`);
        } else {
            progress.textContent = 'Sweep completed. No DSP Core found.';
            progress.style.color = 'var(--accent-red)';
            btn.disabled = false;
            icon.innerHTML = '🔍';
            text.textContent = 'Auto Scan Subnets';
        }
    });

    document.getElementById('btn-wifi-search-back')?.addEventListener('click', showConnectionLobby);
    document.getElementById('btn-wifi-search-cancel')?.addEventListener('click', showConnectionLobby);

    document.getElementById('btn-wifi-manual-connect')?.addEventListener('click', () => {
        const ip = document.getElementById('wifi-manual-ip').value.trim();
        if (ip) connectWebSocket(`ws://${ip}/ws`);
    });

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
            
            lobbyConnect.disabled = true;
            lobbyConnect.textContent = 'Verifying...';
            try {
                const isValid = await probePort(port);
                if (isValid) {
                    await window.serialAPI.connect(port, 115200);
                    onConnected(port);
                } else {
                    alert(probeFailure(port));
                }
            } catch (e) {
                showStatus(`Connect failed: ${e}`, 'error');
                alert(`Connect failed: ${e}`);
            } finally {
                lobbyConnect.disabled = false;
                lobbyConnect.textContent = 'Connect';
            }
        });
    }

    window.serialAPI.onData((bytes) => parser.feed(bytes));
    window.serialAPI.onDisconnected(() => {
        if (store.system.transport !== 'serial') return; // Ignore if we switched transports
        store.setConnected(false); updateStatusUI();
        if (awaitingStaReboot) {
            // Expected — device is restarting to apply the new WiFi config.
            // Keep the "Saving config..." UI up; startAutoScan() below will
            // pick it back up once the COM port re-enumerates, and the
            // connect-wait timeout/poll (already running) takes it from there.
            showStatus('Device restarting...', 'info');
        } else {
            showStatus('Serial Disconnected', 'error');
        }
        manualMode = false; startAutoScan();
    });

    // WebSocket events
    if (window.wsAPI) {
        window.wsAPI.onData((bytes) => parser.feed(bytes));
        window.wsAPI.onDisconnected(() => {
            if (store.system.transport !== 'websocket') return;
            store.setConnected(false); updateStatusUI();

            if (awaitingStaReboot) {
                // Expected — the device's own AP just disappeared because it
                // restarted into STA mode. There's no old address left to
                // reconnect to, so don't auto-reconnect; tell the user where
                // to look instead.
                showStaRebootReconnectMessage(awaitingStaSsid);
                return;
            }

            showStatus('WiFi Disconnected', 'error');
            
            if (isBrowser) {
                // Auto-reconnect on browser/mobile
                showStatus('Reconnecting to WiFi...', 'info');
                const host = window.location.hostname || '192.168.4.1';
                setTimeout(() => connectWebSocket(`ws://${host}/ws`, true), 1000);
            } else {
                manualMode = false; showConnectionLobby();
            }
        });
    }

    // WiFi Lobby UI bindings
    document.getElementById('btn-lobby-wifi')?.addEventListener('click', () => {
        document.getElementById('scan-auto-content').style.display = 'none';
        document.getElementById('scan-wifi-content').style.display = 'block';
        document.getElementById('wifi-network-list').innerHTML = '';
        document.getElementById('wifi-scanning-text').style.display = 'block';

        clearStaConnectWait();
        setWifiConnectFormVisible(true);
        const connectBox = document.getElementById('wifi-connect-box');
        if (connectBox) connectBox.style.display = 'none';
        const connectStatusEl = document.getElementById('wifi-connect-status');
        if (connectStatusEl) connectStatusEl.style.display = 'none';

        sendFrame(buildWifiGetStatus());
        askWifiScan();
    });
    
    document.getElementById('btn-wifi-rescan')?.addEventListener('click', () => {
        document.getElementById('wifi-network-list').innerHTML = '';
        document.getElementById('wifi-scanning-text').style.display = 'block';
        askWifiScan();
    });

    document.getElementById('btn-wifi-back')?.addEventListener('click', () => {
        clearStaConnectWait();
        if (store.system.connected) {
            document.getElementById('scan-overlay').classList.add('hidden');
        } else {
            showConnectionLobby();
        }
    });

    document.getElementById('btn-wifi-connect-cancel')?.addEventListener('click', () => {
        clearStaConnectWait();
        setWifiConnectFormVisible(true);
        document.getElementById('wifi-connect-box').style.display = 'none';
    });

    document.getElementById('btn-wifi-connect-submit')?.addEventListener('click', () => {
        const ssid = document.getElementById('wifi-selected-ssid').value;
        const pass = document.getElementById('wifi-pass').value;
        sendFrame(buildWifiSetSTA(ssid, pass));
        startStaConnectWait(ssid);
    });

    // "Switch to AP mode" buttons removed — forgetting the saved network
    // (Advanced WiFi Settings → "Forget this network") already does this,
    // and is clearer about what it actually does.
    document.getElementById('btn-wifi-set-ap')?.remove();
    document.getElementById('btn-wifi-connected-ap')?.remove();

    addPasswordEyeToggle('wifi-pass');

    document.getElementById('btn-wifi-ws-connect')?.addEventListener('click', () => {
        if (store.wifi.ip && store.wifi.ip !== '0.0.0.0') {
            connectWebSocket(`ws://${store.wifi.ip}/ws`);
        }
    });

    document.getElementById('btn-wifi-ws-back')?.addEventListener('click', () => {
        if (store.system.connected) {
            document.getElementById('scan-overlay').classList.add('hidden');
        } else {
            showConnectionLobby();
        }
    });

    // Build UI
    schematic.init({ sendFrame, status: showStatus, connected: () => store.system.connected });
    systemTab.init({
        sendFrame, status: showStatus, connected: () => store.system.connected, transport: () => store.system.transport,
        busy: () => schematic.busy(), run: runCliLine, chooseSound
    });
    store.on('connection:changed', () => { schematic.connection(); systemTab.connection(); });
    initDebugLog({
        sendFrame,
        loadPreset: (idx) => buildPresetLoad(idx),
        requestSync: () => sendFrame(buildGetAllState()),       // the Schematic tab follows every state dump
        restarts: () => link.restarts(Date.now()),
        isfOverrides: schematic.overrides,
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
        const host = window.location.hostname || '192.168.4.1';
        connectWebSocket(`ws://${host}/ws`);
    } else {
        // Show choice lobby instead of auto-scan
        showConnectionLobby();
    }
});
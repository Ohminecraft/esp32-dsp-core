/**
 * @file store.js
 * @brief Centralized state management with event-driven updates
 *
 * Connection, active preset, WiFi and battery. The state of the effects is in block-model.js.
 */

class EventEmitter {
    constructor() { this._listeners = {}; }
    on(event, fn) { (this._listeners[event] ||= []).push(fn); }
    off(event, fn) { this._listeners[event] = (this._listeners[event] || []).filter(f => f !== fn); }
    emit(event, ...args) { (this._listeners[event] || []).forEach(fn => fn(...args)); }
}

class Store extends EventEmitter {
    constructor() {
        super();

        // System
        this.system = {
            connected: false,
            portPath: '',
            activePreset: 0,
            transport: 'serial' // 'serial' | 'websocket'
        };

        // WiFi
        this.wifi = {
            mode: 'unknown',
            ssid: '',
            ip: '',
            rssi: 0,
            scanResults: [],
            // Saved credentials (populated by WIFI_GET_CONFIG) — for "view SSID/password" UI
            apSsid: '',
            apPass: '',
            hasSavedSta: false,
            staSsid: '',
            staPass: '',
            configLoaded: false // true once a WIFI_GET_CONFIG reply has actually arrived
        };

        // Battery (populated by REPORT_BATTERY)
        this.battery = {
            present: false,
            checked: false,  // true once any REPORT_BATTERY has arrived (present or not)
            state: 'unknown', // 'normal' | 'warning' | 'critical' | 'charging'
            soc: 0,           // 0..1
            busVoltage: 0,
            currentMa: 0,
            consumedMah: 0,
            totalMah: 0
        };

    }

    // ─── Presets ─────────────────────────────────────────────────

    setActivePreset(index) {
        this.system.activePreset = index;
        this.emit('preset:active-changed', index);
    }

    // ─── Connection ──────────────────────────────────────────────

    setConnected(connected, portPath = '') {
        this.system.connected = connected;
        this.system.portPath = portPath;
        if (!connected) {
            this.wifi.configLoaded = false;
            this.battery.present = false;
            this.battery.checked = false;
        }
        this.emit('connection:changed', connected);
    }

    // ─── WiFi Config (AP/STA credentials) ─────────────────────────

    updateWifiConfig({ apSsid, apPass, hasSavedSta, staSsid, staPass }) {
        this.wifi.apSsid = apSsid ?? this.wifi.apSsid;
        this.wifi.apPass = apPass ?? this.wifi.apPass;
        this.wifi.hasSavedSta = !!hasSavedSta;
        this.wifi.staSsid = staSsid ?? '';
        this.wifi.staPass = staPass ?? '';
        this.wifi.configLoaded = true;
        this.emit('wifi:config-updated');
    }

    clearStaConfig() {
        this.wifi.hasSavedSta = false;
        this.wifi.staSsid = '';
        this.wifi.staPass = '';
        this.emit('wifi:config-updated');
    }

    // ─── Battery ────────────────────────────────────────────────────

    updateBattery(data) {
        Object.assign(this.battery, data);
        this.battery.checked = true;
        this.emit('battery:updated');
    }
}

export const store = new Store();
/**
 * @file protocol.js
 * @brief UART protocol — frame builder/parser matching ESP32 firmware exactly
 *
 * Frame: | 0xAA | 0x55 | CMD(1B) | MODULE(1B) | LEN_LO | LEN_HI | DATA(NB) | CRC8(1B) |
 * CRC8:  XOR of CMD + MODULE + LEN bytes + DATA bytes
 *
 * ── Unified value encoding (protocol v2) ────────────────────────────────
 * Every *measured* parameter (dB, ms, Hz, ratio, Q, %, ...) is transmitted
 * as a 4-byte IEEE-754 float32, little-endian — always the real-world
 * value (e.g. -20.0 for -20 dB, 4.0 for a 4:1 ratio, 5.0 for 5 ms).
 *
 * There is no more Q8.8 / Q4.12 / Q6.10 / ×100 / ×1000 / ×10 scaling table
 * to keep in sync between app.js and the firmware — both sides read/write
 * the exact same real number. The firmware converts to whatever internal
 * fixed-point representation a given DSP module needs *at the boundary*
 * (param_controller.cpp), so this file and the JS UI never have to know
 * about those internal formats.
 *
 * Only structural/selector bytes — module id, param id, band index,
 * enabled flag, filter type, preset index — stay plain uint8, since they
 * are indices/flags, not measurements, and don't benefit from a shared
 * numeric format.
 */

import { eqTypes } from './eq-types.js';

// ─── Constants (match firmware config.h / uart_protocol.h) ─────────────

export const SYNC1 = 0xAA;
export const SYNC2 = 0x55;

export const CMD = {
    SET_PARAM: 0x01,
    ENABLE_MODULE: 0x02,
    DISABLE_MODULE: 0x03,
    SET_EQ_BAND: 0x04,
    SET_DYNEQ_LOW_BAND: 0x05,
    SET_DYNEQ_HIGH_BAND: 0x06,
    SET_DYNEQ_THRESH: 0x07,
    SAVE_PRESET: 0x08,
    LOAD_PRESET: 0x09,
    GET_ALL_STATE: 0x0A,
    SET_ISF_PRESET: 0x0B,   // Set one ISF preset slot
    SET_ISF_BAND_PARAMS: 0x0C,
    GET_ISF_STATE: 0x0D,    // Request ISF state report
    SET_ISF_CONFIG: 0x0E,   // Set RMS/slew config
    WIFI_SCAN: 0x10,
    WIFI_SET_STA: 0x11,
    WIFI_SET_AP: 0x12,
    WIFI_GET_STATUS: 0x13,
    WIFI_GET_CONFIG: 0x14,      // Request saved AP + STA credentials (view SSID/pass)
    WIFI_SET_AP_CONFIG: 0x15,   // Change the root/base AP's SSID + password
    WIFI_CLEAR_STA: 0x16,       // Forget previously-connected STA network
    GET_REPORT_CPU_USAGE: 0x39, // Request CPU usage report
    SEND_REPORT_CPU_USAGE: 0x40,
    REPORT_ISF: 0x41,       // Push ISF state
    REPORT_ISF_CONFIG: 0x42, // Push ISF config
    REPORT_ISF_PRESET: 0x43, // Push ISF preset data
    REPORT_ISF_BAND_PER_PRESET: 0x44,
    REPORT_ENABLE_MASK: 0x4B,
    CURRENT_PRESET_INDEX: 0x4A,
    // Live meter reports — sent by firmware when UI polls GET_MODULE_METER
    REPORT_DYNBASS:   0x45, // energyDb(f32) + alpha(f32)
    REPORT_DYNEQ:     0x46, // energyDb(f32) + alphaLow(f32) + alphaHigh(f32)
    REPORT_COMPANDER: 0x47, // envLinear(f32, 0..1) + gainDb(f32)
    REPORT_DRC:       0x48, // gainDb(f32) × 4 bands
    REPORT_BASSENH:   0x62, // Bass Enhancer: levelDb(f32) + boostDb(f32)
    REPORT_LOUDNESS:  0x64, // Loudness: momentary, short-term, integrated LUFS (f32) + boostDb(f32)
    REPORT_LEVELER:   0x72, // Leveler: loudness of the music LUFS(f32) + gainDb(f32)
    REPORT_LIMITER:   0x63, // Limiter: true peak at its input dB(f32) + gainDb(f32)
    GET_MODULE_METER: 0x49, // Request one meter report; data[0]=moduleId
    GET_BATTERY_STATUS: 0x4C, // Request battery status report
    REPORT_BATTERY: 0x4D,      // Push battery status (SoC, mAh, voltage, current, state)
    // Bluetooth AT passthrough (firmware built with USING_AT_COMMAND_FOR_BT), MODULE.SYSTEM
    BT_AT_SEND:   0x50,     // app -> device: raw bytes for the BT module's UART (<=64 B); empty = ask capability
    BT_AT_RX:     0x51,     // device -> app: [direction(0 = from BT module)] + bytes
    REPORT_BT_AT: 0x52,     // device -> app: [1][baud u32 LE] = passthrough present, [0] = absent
    // Effects-chain order. Module SYSTEM = main chain, module SUB_GAIN (0x10) = sub chain. Payloads are module IDs, one byte each.
    SET_CHAIN_ORDER:    0x53, // app -> device: IDs of the movable slots (all of them, each exactly once); ACK 0 = applied, 1 = refused
    GET_CHAIN_ORDER:    0x54, // app -> device: no payload, answer is REPORT_CHAIN_ORDER
    REPORT_CHAIN_ORDER: 0x55, // device -> app: [headLocked][tailLocked][IDs of the whole chain, in order]; no IDs: the graph is not two plain chains
    // Firmware log + CPU profile (CLI tab), MODULE.SYSTEM
    LOG_CONTROL: 0x56,         // app -> device: [stream][profile]; expires after 10 s
    LOG_DATA:    0x57,         // device -> app: log text (<=64 B per frame); empty = log supported
    // System settings (CLI tab), MODULE.SYSTEM — see control/sys_cmd.h
    SYS_SET:     0x58,         // app -> device: [key][value f32]; ACK 0 = accepted
    SYS_GET:     0x59,         // app -> device: no payload
    SYS_REPORT:  0x5A,         // device -> app: [key][value f32]
    SYS_TEXT_SET:    0x68,     // app -> device: [key][text, 48 bytes at most]; ACK 0 = accepted
    SYS_TEXT_REPORT: 0x69,     // device -> app: [key][text]
    // Effect graph, MODULE.SYSTEM — see control/graph_cmd.h and graph-core.js. Frame: [index][count][up to 60 bytes]
    SET_GRAPH:    0x5B,        // app -> device: one frame, empty = factory graph; ACK 0 = accepted, [1][error][block] = refused
    GET_GRAPH:    0x5C,        // app -> device: no payload
    REPORT_GRAPH: 0x5D,        // device -> app: one frame
    GET_BLOCKS:    0x5E,       // app -> device: no payload
    REPORT_BLOCKS: 0x5F,       // device -> app: [index][count] and up to 12 x [ID][type][flags: 1 = on, 2 = running][load u16, 0.1 % of one core]
    GET_CORE_LOAD:    0x60,    // app -> device: no payload
    REPORT_CORE_LOAD: 0x61,    // device -> app: [core 0 u16][core 1 u16], 0.1 % of the time for one audio block; 0xFFFF = does no audio
    // Sounds for switching on and off, MODULE.SYSTEM. See audio/sound_player.h
    SOUND:        0x65,        // app -> device: [0 list | 1 new | 2 store | 3 play | 4 remove][slot]...; ACK 0 = accepted
    SOUND_DATA:   0x66,        // app -> device: [offset u32][up to 60 bytes]
    SOUND_REPORT: 0x67,        // device -> app: [0][slot][channels][frames u32] | [1][bytes received u32] | [2][result]
    // What the chip recorded when the firmware crashed, MODULE.SYSTEM. See utils/crash_record.h
    CRASH:        0x6A,        // app -> device: [0 get | 1 forget]
    CRASH_REPORT: 0x6B,        // device -> app: [index][count][up to 60 bytes of text]; [0][0] = nothing recorded
    // What this firmware is, MODULE.SYSTEM. See utils/firmware_info.h
    FIRMWARE_GET:    0x6C,     // app -> device: no payload
    FIRMWARE_REPORT: 0x6D,     // device -> app: [data format u16][build u32][version][0][variant]
    // 0x6E, 0x6F: silent before the chip is restarted for a new firmware, used by firmware/quiet.js
    // Test signals, MODULE.SYSTEM. See audio/test_signal.h. Kind: 0 none, 1 sine, 2 pink noise, 3 sweep
    TEST:         0x70,        // app -> device: [0] stop | [kind][output][behind the effects][0][level dB f32][from Hz f32][to Hz f32][time ms u32]; ACK 0 = started
    TEST_REPORT:  0x71,        // device -> app: the same, time = what is left
    // 0x72: REPORT_LEVELER, see above
    // Two settings at the same loudness, MODULE.SYSTEM. See audio/compare.h
    COMPARE:        0x73,      // app -> device: [slot: 0 end, 1 A, 2 B][flags: 1 silence, 2 new settings]; ACK | no payload: report, and a sign of life
    COMPARE_REPORT: 0x74,      // device -> app: [slot][known: bit 0 A, bit 1 B][0][0][A adds dB f32][B adds dB f32][lowered by dB f32]
    // Password for apps that come over WiFi, MODULE.SYSTEM. See control/wifi/access.h and access.js
    ACCESS:         0x75,      // app -> device: [0] ask | [1][proof 32] | [2][salt 8][key 32] set | [3] none
    ACCESS_REPORT:  0x76,      // device -> app: [0] there is none | [1][wait s][salt 8][random 16] log in first | [2] logged in
    // A firmware over WiFi, MODULE.SYSTEM. See control/wifi/fw_update.h and wifi-update.js
    UPDATE:         0x77,      // app -> device: [0] ask | [1][bytes u32] begin | [2] stop; ACK 0 = accepted
    UPDATE_REPORT:  0x78,      // device -> app: [state: 0 idle, 1 running, 2 done][error][blocks ahead][0][written u32][room u32]
    UPDATE_DATA:    0x79,      // app -> device: [offset u32][up to 4096 bytes], WebSocket only
    ACK_RESPONSE: 0xFE,
    ERROR: 0xFF
};

// SET_PARAM: the same for every type of block that has filters. 0 = biquad, 1 = state-variable filter
export const PARAM_FILTER_FORM = 0x40;
// The first of the hidden parameters of a block, which only the CLI has: <block>.adv
export const PARAM_HIDDEN = 0x50;

export const MODULE = {
    PRE_GAIN: 0x01,
    COMPANDER: 0x02,
    EXCITER: 0x03,
    DYNAMIC_BASS: 0x04,
    DYNAMIC_EQ: 0x05,
    EQ_DSP_1: 0x06,
    EQ_DSP_2: 0x07,
    DRC: 0x08,
    POST_GAIN: 0x09,
    LEFTRIGHT_EQ: 0x0A,
    ISF_1: 0x0B,   // Index Selectable Filter instance 1 (replaces AUTO_EQ)
    ISF_2: 0x0C,   // Index Selectable Filter instance 2
    PRE_EQ: 0x0D,  // Pre EQ (3-band tone control: Bass/Mid/Treble)
    MMPARAMGAIN: 0x0E,
    // 0x0F and 0x15 were Virtual Bass
    // Sub-out chain (firmware built with USING_SUB_OUT)
    SUB_GAIN: 0x10,
    SUB_DYNAMIC_BASS: 0x11,
    SUB_EQ: 0x12,
    SUB_DYNAMIC_EQ: 0x13,
    SUB_DRC: 0x14,
    SYSTEM: 0xF0
};

export const EQ_FILTER_TYPES = [
    'Peaking', 'Low Shelf', 'High Shelf', 'Low Pass',
    'High Pass', 'Band Pass', 'Notch',
    'Low Pass 1st', 'High Pass 1st'
];

// Sentinel for "ISF override disabled — use RMS detector".
// Must match IndexSelectableFilter::ISF_OVERRIDE_AUTO in isf.h exactly,
// since it's now sent through as a plain float value (no more int16
// 0x8000 special-case on the wire).
export const ISF_OVERRIDE_AUTO = -9999.0;

// ─── CRC8 (XOR) ───────────────────────────────────────────────────────

function calcCRC8(bytes) {
    let crc = 0;
    for (const b of bytes) crc ^= b;
    return crc;
}

// ─── Frame Builder ─────────────────────────────────────────────────────

export function buildFrame(cmd, moduleId, data = []) {
    const len = data.length;
    const lenLo = len & 0xFF;
    const lenHi = (len >> 8) & 0xFF;

    const frame = [SYNC1, SYNC2, cmd, moduleId, lenLo, lenHi, ...data];
    const crcBytes = [cmd, moduleId, lenLo, lenHi, ...data];
    frame.push(calcCRC8(crcBytes));

    return frame;
}

// ─── Float32 <-> bytes (the ONE numeric wire format) ───────────────────

const _f32buf  = new ArrayBuffer(4);
const _f32view = new DataView(_f32buf);

/** Real-world number → 4 bytes, IEEE-754 float32, little-endian. */
export function floatToLE(value) {
    _f32view.setFloat32(0, value, true);
    return [
        _f32view.getUint8(0), _f32view.getUint8(1),
        _f32view.getUint8(2), _f32view.getUint8(3)
    ];
}

/** 4 bytes, IEEE-754 float32 little-endian → real-world number. */
export function leToFloat(b, offset = 0) {
    _f32view.setUint8(0, b[offset]);
    _f32view.setUint8(1, b[offset + 1]);
    _f32view.setUint8(2, b[offset + 2]);
    _f32view.setUint8(3, b[offset + 3]);
    return _f32view.getFloat32(0, true);
}

// ─── Convenience Builders ──────────────────────────────────────────────

export function buildEnableModule(moduleId) { return buildFrame(CMD.ENABLE_MODULE, moduleId); }
export function buildDisableModule(moduleId) { return buildFrame(CMD.DISABLE_MODULE, moduleId); }
export function buildGetModuleStatus(moduleId) { return buildFrame(CMD.GET_MODULE_STATUS, moduleId); }

/**
 * Set one parameter. `value` is always the real-world number: a boolean
 * flag is 0/1, an enum (DRC mode, crossover type) is its plain index,
 * everything else (dB, ms, Hz, ratio, Q...) is the actual measurement.
 * No pre-scaling — ever — is required from the caller.
 */
export function buildSetParam(moduleId, paramId, value) {
    // Data: paramId(1B) + value(f32 LE, 4B) = 5 bytes
    const data = [paramId, ...floatToLE(value)];
    return buildFrame(CMD.SET_PARAM, moduleId, data);
}

export function buildSetEqBand(moduleId, band, pregainDb, enabled, type, freq, gainDb, q) {
    // Data: pregain(f32) + band(1B) + enabled(1B) + type(1B)
    //       + freq(f32) + gain(f32) + Q(f32) = 19 bytes
    const data = [
        ...floatToLE(pregainDb),
        band,
        enabled ? 1 : 0,
        type,
        ...floatToLE(freq),
        ...floatToLE(gainDb),
        ...floatToLE(q)
    ];
    return buildFrame(CMD.SET_EQ_BAND, moduleId, data);
}

export function buildSetDynEqBand(isHigh, band, pregainDb, enabled, type, freq, gainDb, q, moduleId = MODULE.DYNAMIC_EQ) {
    const cmd = isHigh ? CMD.SET_DYNEQ_HIGH_BAND : CMD.SET_DYNEQ_LOW_BAND;
    const data = [
        ...floatToLE(pregainDb),
        band, enabled ? 1 : 0, type,
        ...floatToLE(freq),
        ...floatToLE(gainDb),
        ...floatToLE(q)
    ];
    return buildFrame(cmd, moduleId, data);
}

export function buildSetDynEqThresholds(lowDb, normalDb, highDb, attackMs, releaseMs, lookaheadMs = 0, moduleId = MODULE.DYNAMIC_EQ) {
    // Data: low, normal, high, attack, release, lookahead — 6 × f32 = 24 bytes
    const data = [
        ...floatToLE(lowDb), ...floatToLE(normalDb), ...floatToLE(highDb),
        ...floatToLE(attackMs), ...floatToLE(releaseMs), ...floatToLE(lookaheadMs)
    ];
    return buildFrame(CMD.SET_DYNEQ_THRESH, moduleId, data);
}

export function buildSavePreset(slot) { return buildFrame(CMD.SAVE_PRESET, MODULE.SYSTEM, [slot]); }
export function buildLoadPreset(slot) { return buildFrame(CMD.LOAD_PRESET, MODULE.SYSTEM, [slot]); }
export function buildSetInputSource(src) { return buildFrame(CMD.SET_INPUT_SOURCE, MODULE.SYSTEM, [src]); }
export function buildSetOutputSource(src) { return buildFrame(CMD.SET_OUTPUT_SOURCE, MODULE.SYSTEM, [src]); }

export function buildGetAllState() {
    return buildFrame(CMD.GET_ALL_STATE, MODULE.SYSTEM);
}

/** Bytes to write to the Bluetooth module's UART (1..64 bytes, terminator included by the caller). */
export function buildBtAtSend(bytes) {
    return buildFrame(CMD.BT_AT_SEND, MODULE.SYSTEM, Array.from(bytes));
}

/** Start/stop the firmware log stream; profile adds the per-module CPU report every 2 s. */
export function buildLogControl(stream, profile) {
    return buildFrame(CMD.LOG_CONTROL, MODULE.SYSTEM, [stream ? 1 : 0, profile ? 1 : 0]);
}

/** Ask whether the firmware has the BT passthrough (answer: REPORT_BT_AT). */
export function buildBtAtProbe() {
    return buildFrame(CMD.BT_AT_SEND, MODULE.SYSTEM, []);
}

/** Request a live meter snapshot for one dynamic module. */
export function buildGetModuleMeter(moduleId) {
    return buildFrame(CMD.GET_MODULE_METER, MODULE.SYSTEM, [moduleId]);
}

/**
 * Set lookahead time for Compander / DRC band / Dynamic Bass / Dynamic EQ.
 * `ms` is the real lookahead time in milliseconds (e.g. 5.0 = 5 ms).
 * Just a plain SET_PARAM now — kept as a named helper for call-site clarity.
 */
export function buildSetLookahead(moduleId, paramId, ms) {
    const clamped = Math.max(0, Math.min(10, ms)); // matches firmware's ~10ms max buffers
    return buildSetParam(moduleId, paramId, clamped);
}

// ─── ISF Builders ──────────────────────────────────────────────────────

/**
 * Set one ISF preset slot.
 * @param {number} moduleId  MODULE.ISF_1 or MODULE.ISF_2
 * @param {number} presetIdx 0..9
 * @param {object} preset    { thresholdDb, pregainDb }  — real dB values
 */
export function buildSetIsfPreset(moduleId, presetIdx, preset) {
    // Data: preset_idx(1B) + threshold(f32) + pregain(f32) = 9 bytes
    const data = [
        presetIdx & 0xFF,
        ...floatToLE(preset.thresholdDb || 0),
        ...floatToLE(preset.pregainDb || 0),
    ];
    return buildFrame(CMD.SET_ISF_PRESET, moduleId, data);
}

export function buildSetIsfBandParams(moduleId, presetIdx, bandIdx, presetObj) {
    if (!presetObj || !presetObj.bands || !presetObj.bands[bandIdx]) {
        return null;
    }

    const band = presetObj.bands[bandIdx];

    // Data: presetIdx(1B) + bandIdx(1B) + enabled(1B) + type(1B)
    //       + freq(f32) + gain(f32) + Q(f32) = 16 bytes
    const data = [
        presetIdx,
        bandIdx,
        band.enabled ? 1 : 0,
        eqTypes.byteOf(band),
        ...floatToLE(band.freq),
        ...floatToLE(dbToQ88(band.gain)),
        ...floatToLE(qToQ610(eqTypes.qOf(band)))
    ];

    return buildFrame(CMD.SET_ISF_BAND_PARAMS, moduleId, data);
}

/**
 * Set ISF config (RMS window, slew time, num presets, level override).
 * @param {number} moduleId   MODULE.ISF_1 or MODULE.ISF_2
 * @param {number} numPresets 1..10
 * @param {number} rmsMs      RMS window ms
 * @param {number} slewMs     Slew time per index step ms
 * @param {number|null} overrideDb  null = auto (use RMS), number = override level (dB)
 * @param {number} lookaheadMs
 */
export function buildSetIsfConfig(moduleId, numPresets, rmsMs, slewMs, overrideDb = null, lookaheadMs = 0) {
    const overrideVal = (overrideDb === null) ? ISF_OVERRIDE_AUTO : overrideDb;
    // Data: numPresets(1B) + rmsMs(f32) + slewMs(f32) + override(f32) + lookahead(f32) = 17 bytes
    const data = [
        numPresets & 0xFF,
        ...floatToLE(rmsMs),
        ...floatToLE(slewMs),
        ...floatToLE(overrideVal),
        ...floatToLE(lookaheadMs)
    ];
    return buildFrame(CMD.SET_ISF_CONFIG, moduleId, data);
}

// ─── WiFi Builders ──────────────────────────────────────────────────────
// (Unaffected by the numeric-value unification — SSIDs/passwords are text,
//  IP/RSSI/enc flags are already plain single-purpose bytes.)
//
// WIFI_GET_CONFIG response payload (firmware → app), MODULE.SYSTEM:
//   apSsidLen(1B)  + apSsid(NB)
//   apPassLen(1B)  + apPass(MB)
//   hasSta(1B)     — 0 = no STA network saved, 1 = saved
//   staSsidLen(1B) + staSsid(NB)   (only meaningful if hasSta === 1)
//   staPassLen(1B) + staPass(MB)   (only meaningful if hasSta === 1)
//
// REPORT_BATTERY payload (firmware → app), MODULE.SYSTEM, 22 bytes:
//   present(1B) + state(1B) + soc(f32, 0..1) + busVoltage(f32)
//   + currentMa(f32) + consumedMah(f32) + totalMah(f32)
//   state: 0=NORMAL, 1=WARNING, 2=CRITICAL, 3=CHARGING

export function buildWifiScan() { return buildFrame(CMD.WIFI_SCAN, MODULE.SYSTEM); }

export function buildWifiSetSTA(ssid, pass, staticIpStr = "") {
    const enc = new TextEncoder();
    const ssidBytes = enc.encode(ssid);
    const passBytes = enc.encode(pass);
    const data = [
        Math.min(ssidBytes.length, 32), ...ssidBytes.slice(0, 32),
        Math.min(passBytes.length, 64), ...passBytes.slice(0, 64)
    ];
    if (staticIpStr) {
        const parts = staticIpStr.split('.').map(p => parseInt(p));
        if (parts.length === 4) {
            data.push(...parts);
        }
    }
    return buildFrame(CMD.WIFI_SET_STA, MODULE.SYSTEM, data);
}

export function buildWifiSetAP() { return buildFrame(CMD.WIFI_SET_AP, MODULE.SYSTEM); }
export function buildWifiGetStatus() { return buildFrame(CMD.WIFI_GET_STATUS, MODULE.SYSTEM); }

/** Request the saved AP (root) + STA credentials, for "view SSID/password" UI. */
export function buildWifiGetConfig() { return buildFrame(CMD.WIFI_GET_CONFIG, MODULE.SYSTEM); }

/**
 * Change the root/base AP's SSID + password (the network the phone connects
 * to directly). Firmware persists this and applies it immediately if
 * currently in AP mode.
 */
export function buildWifiSetApConfig(ssid, pass) {
    const enc = new TextEncoder();
    const ssidBytes = enc.encode(ssid);
    const passBytes = enc.encode(pass);
    const data = [
        Math.min(ssidBytes.length, 32), ...ssidBytes.slice(0, 32),
        Math.min(passBytes.length, 64), ...passBytes.slice(0, 64)
    ];
    return buildFrame(CMD.WIFI_SET_AP_CONFIG, MODULE.SYSTEM, data);
}

/** Forget the previously-connected STA network and fall back to AP mode. */
export function buildWifiClearSta() { return buildFrame(CMD.WIFI_CLEAR_STA, MODULE.SYSTEM); }

/** Request a one-off battery status report (soc/mAh/voltage/current/state). */
export function buildGetBatteryStatus() { return buildFrame(CMD.GET_BATTERY_STATUS, MODULE.SYSTEM); }

// ─── Legacy integer helpers ─────────────────────────────────────────────
// Still used for genuinely integer wire fields that aren't "measured
// values" (enable-mask bitfield, WiFi IP octets, RSSI, preset index...).
// NOT used anymore to encode DSP parameter values — see floatToLE/leToFloat.

export function leToInt32(b, offset = 0) {
    let val = b[offset] | (b[offset + 1] << 8) | (b[offset + 2] << 16) | (b[offset + 3] << 24);
    return val;
}

export function leToInt16(b, offset = 0) {
    let val = b[offset] | (b[offset + 1] << 8);
    if (val >= 0x8000) val -= 0x10000;
    return val;
}

// ─── Deprecated Q-format converters ─────────────────────────────────────
// Kept only for any legacy display/graph code that might still import
// them (e.g. curve-drawing helpers). They are NOT used anywhere in the
// wire protocol anymore — do not reintroduce them into builders/parsers.

/** @deprecated wire format is float32 now; kept for legacy callers only. */
export function dbToQ88(db) { return Math.round(db * 256); }
/** @deprecated */
export function dbToQ31(db) { return Math.round(Math.pow(10, db / 20) * 2147483647); }
/** @deprecated */
export function q88ToDb(q88) { return q88 / 256; }
/** @deprecated */
export function qToQ610(q) { return Math.round(q * 1024); }
/** @deprecated */
export function q610ToQ(q610) { return q610 / 1024; }

// ─── Response Parser ──────────────────────────────────────────────────

export class FrameParser {
    constructor() {
        this._state = 'SYNC1';
        this._cmd = 0;
        this._moduleId = 0;
        this._dataLen = 0;
        this._data = [];
        this._dataIdx = 0;
        this._calcCrc = 0;
        this._callback = null;
    }

    onFrame(cb) { this._callback = cb; }

    /** Another connection: half a frame of the one before is worth nothing */
    reset() { this._state = 'SYNC1'; }

    feed(bytes) {
        for (const byte of bytes) {
            this._processByte(byte);
        }
    }

    _processByte(b) {
        switch (this._state) {
            case 'SYNC1':
                if (b === SYNC1) this._state = 'SYNC2';
                break;
            case 'SYNC2':
                this._state = (b === SYNC2) ? 'CMD' : 'SYNC1';
                this._calcCrc = 0;
                break;
            case 'CMD':
                this._cmd = b; this._calcCrc ^= b; this._state = 'MODULE';
                break;
            case 'MODULE':
                this._moduleId = b; this._calcCrc ^= b; this._state = 'LEN_LO';
                break;
            case 'LEN_LO':
                this._dataLen = b; this._calcCrc ^= b; this._state = 'LEN_HI';
                break;
            case 'LEN_HI':
                this._dataLen |= (b << 8); this._calcCrc ^= b;
                if (this._dataLen > 256) { this._state = 'SYNC1'; break; }
                this._data = []; this._dataIdx = 0;
                this._state = this._dataLen > 0 ? 'DATA' : 'CRC';
                break;
            case 'DATA':
                this._data.push(b); this._calcCrc ^= b;
                if (++this._dataIdx >= this._dataLen) this._state = 'CRC';
                break;
            case 'CRC':
                if (b === this._calcCrc && this._callback) {
                    this._callback({
                        cmd: this._cmd,
                        moduleId: this._moduleId,
                        data: this._data
                    });
                }
                this._state = 'SYNC1';
                break;
        }
    }
}
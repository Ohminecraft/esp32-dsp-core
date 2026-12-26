/**
 * @file param_controller.cpp
 * @brief Parameter dispatcher implementation
 *
 * ISF command additions:
 *   CMD_SET_ISF_PRESET  (0x0B) → handleSetIsfPreset()
 *   CMD_SET_ISF_CONFIG  (0x0E) → handleSetIsfConfig()
 *   CMD_GET_ISF_STATE   (0x0D) → handleGetIsfState()
 *
 * REPORT_ISF (0x41) is pushed by sendIsfState().
 */

#include "param_controller.h"
#include "../bt_at.h"
#include "../chain_cmd.h"
#include "../log_stream.h"
#include "../sys_cmd.h"
#include "../system_control.h"
#include "../../utils/debug_log.h"
#include <string.h>

#define TAG "PARAM"

// ─────────────────────────────────────────────────────────────────────────────
// init
// ─────────────────────────────────────────────────────────────────────────────

extern volatile bool g_usingWifi;

void ParamController::init(
    DspPipeline* pipeline, UartProtocol* uart, PresetManager* presetMgr, WiFiManager* wifiMgr)
{
    _pipeline  = pipeline;
    _uart      = uart;
    _presetMgr = presetMgr;
    _wifiMgr   = wifiMgr;
}

// ─────────────────────────────────────────────────────────────────────────────
// Core 0 -> audio task plumbing
// ─────────────────────────────────────────────────────────────────────────────

// Output from handlers that may run on the audio task must be suppressed there.
#define QLOG_INFO(...)  do { if (!onAudio()) { LOG_INFO(__VA_ARGS__); } } while (0)
#define QLOG_WARN(...)  do { if (!onAudio()) { LOG_WARN(__VA_ARGS__); } } while (0)

static_assert(sizeof(UartCommand) <= AudioCmdQueue::PAYLOAD_MAX, "UartCommand must fit one queue slot");

void ParamController::dispatchQueued(const UartCommand& cmd) {
    if (!_aq) { applyQueued(cmd); return; }                       // no queue wired: old behaviour
    if (!_aq->post(&ParamController::applyThunk, this, &cmd, sizeof(UartCommand))) {
        LOG_WARN(TAG, "Command queue full, cmd 0x%02X dropped", cmd.cmd);
        _uart->sendAck(cmd.moduleId, 1);
    }
}

void ParamController::applyThunk(void* ctx, const uint8_t* payload, uint16_t len) {
    (void)len;
    UartCommand cmd;
    memcpy(&cmd, payload, sizeof(UartCommand));
    static_cast<ParamController*>(ctx)->applyQueued(cmd);
}

void ParamController::applyQueued(const UartCommand& cmd) {
    switch (cmd.cmd) {
        case CMD_ENABLE_MODULE:          handleEnableDisable(cmd, true);          break;
        case CMD_DISABLE_MODULE:         handleEnableDisable(cmd, false);         break;
        case CMD_SET_PARAM:              handleSetParam(cmd);                     break;
        case CMD_SET_EQ_BAND:
        case CMD_SET_DYNEQ_LOW_BAND:
        case CMD_SET_DYNEQ_HIGH_BAND:    handleSetEqBand(cmd);                    break;
        case CMD_SET_DYNEQ_THRESH:       handleSetDynEqThresholds(cmd);           break;
        case CMD_SET_ISF_PRESET:         handleSetIsfCommonPresetParams(cmd);     break;
        case CMD_SET_ISF_BAND_PARAMS:    handleSetIsfBandParams(cmd);             break;
        case CMD_SET_ISF_CONFIG:         handleSetIsfConfig(cmd);                 break;
        case CMD_SET_CHAIN_ORDER:        handleSetChainOrder(cmd);                break;
        default: break;
    }
}

void ParamController::ack(uint8_t moduleId, uint8_t status) {
    if (onAudio()) pushResult(moduleId, status, 0);
    else           _uart->sendAck(moduleId, status);
}

void ParamController::err(uint8_t errorCode) {
    if (onAudio()) pushResult(0, errorCode, 1);
    else           _uart->sendError(errorCode);
}

void ParamController::pushResult(uint8_t moduleId, uint8_t code, uint8_t isError) {
    const uint32_t t = _resTail.load(std::memory_order_relaxed);
    const uint32_t h = _resHead.load(std::memory_order_acquire);
    if ((uint32_t)(t - h) >= RES_N) { _resDropped = _resDropped + 1; return; }
    _res[t % RES_N] = { moduleId, code, isError };
    _resTail.store(t + 1, std::memory_order_release);
}

void ParamController::flushResults() {
    if (_flushing.exchange(true, std::memory_order_acquire)) return;
    uint32_t h = _resHead.load(std::memory_order_relaxed);
    while (h != _resTail.load(std::memory_order_acquire)) {
        const Result r = _res[h % RES_N];
        h++;
        _resHead.store(h, std::memory_order_release);
        if (r.isError) _uart->sendError(r.code);
        else           _uart->sendAck(r.moduleId, r.code);
    }
    _flushing.store(0, std::memory_order_release);
}

// Tone / volume override that CMD_LOAD_PRESET applies after the preset (same job, audio task).
void ParamController::applyMenuTone(void* ctx, DspPipeline& pl) {
    const MainMenuParam& mm = static_cast<MenuToneCtx*>(ctx)->mm;
    VolumeControl& pre = pl.getPreGain();
    float db = -32.0f + mm.vol * 32.0f / 32.0f;
    pre.setGainDb(FLOAT_TO_DB_Q8(db));
    pre.setMute(mm.vol <= 0);
    ParametricEQ& preEq = pl.getPreEq();
    const int8_t toneParams[3] = { mm.bass, mm.mid, mm.treble };
    for (uint8_t i = 0; i < 3; i++) {
        EQFilterParams p = preEq.getBandParams(i);
        float gainDb = ((float)toneParams[i] / 100.0f) * (16.0f * 2.0f) - 16.0f;
        p.gain = FLOAT_TO_DB_Q8(gainDb);
        preEq.setBand(i, p);
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// handleCommand — main dispatch
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleCommand(const UartCommand& cmd) {
    switch (cmd.cmd) {
        case CMD_ENABLE_MODULE:
            dispatchQueued(cmd);
            break;
        case CMD_DISABLE_MODULE:
            dispatchQueued(cmd);
            break;
        case CMD_SET_PARAM:
            dispatchQueued(cmd);
            break;
        case CMD_SET_EQ_BAND:
            dispatchQueued(cmd);
            break;
        case CMD_SET_DYNEQ_LOW_BAND:
            dispatchQueued(cmd);
            break;
        case CMD_SET_DYNEQ_HIGH_BAND:
            dispatchQueued(cmd);
            break;
        case CMD_SET_DYNEQ_THRESH:
            dispatchQueued(cmd);
            break;

        // ── ISF commands ──────────────────────────────────────────────────────
        case CMD_SET_ISF_PRESET:
            dispatchQueued(cmd);
            break;
        case CMD_SET_ISF_BAND_PARAMS:
            dispatchQueued(cmd);
            break;
        case CMD_SET_ISF_CONFIG:
            dispatchQueued(cmd);
            break;
        case CMD_GET_ISF_STATE:
            handleGetIsfState(cmd);
            break;
        case CMD_LOG_CONTROL:                       // flags only, no DSP state
            logStreamControl(cmd.data, cmd.dataLen);
            break;
        case CMD_SET_CHAIN_ORDER:
            dispatchQueued(cmd);
            break;
        case CMD_GET_CHAIN_ORDER:
            if (_aq) _aq->fence();          // a SET sent just before must be applied first
            flushResults();
            sendChainOrder(cmd.moduleId);
            break;
        case CMD_GET_MODULE_METER: {
            if (cmd.dataLen < 1) break;
            const uint8_t modId = cmd.data[0];

            if (modId == MODULE_ID_DYNAMIC_BASS && _pipeline->getDynamicBass().isEnabled()) {
                // REPORT_DYNBASS: energyDb(f32) + alpha(f32) = 8 bytes
                uint8_t d[8];
                packFloat(&d[0], _pipeline->getDynamicBass().getEnergyDb());
                packFloat(&d[4], _pipeline->getDynamicBass().getAlpha());
                _uart->sendFrame(CMD_REPORT_DYNBASS, MODULE_ID_DYNAMIC_BASS, d, sizeof(d));
            }

            else if (modId == MODULE_ID_DYNAMIC_EQ && _pipeline->getDynamicEq().isEnabled()) {
                // REPORT_DYNEQ: energyDb(f32) + alphaLow(f32) + alphaHigh(f32) = 12 bytes
                const DynamicEQ& deq = _pipeline->getDynamicEq();
                uint8_t d[12];
                packFloat(&d[0], deq.getEnergyDb());
                packFloat(&d[4], deq.getAlphaLow());
                packFloat(&d[8], deq.getAlphaHigh());
                _uart->sendFrame(CMD_REPORT_DYNEQ, MODULE_ID_DYNAMIC_EQ, d, sizeof(d));
            }

#ifdef USING_SUB_OUT
            else if (modId == MODULE_ID_SUB_DYNAMIC_BASS && _pipeline->getSubDynamicBass().isEnabled() && _pipeline->getSubGain().isEnabled()) {
                uint8_t d[8];
                packFloat(&d[0], _pipeline->getSubDynamicBass().getEnergyDb());
                packFloat(&d[4], _pipeline->getSubDynamicBass().getAlpha());
                _uart->sendFrame(CMD_REPORT_DYNBASS, MODULE_ID_SUB_DYNAMIC_BASS, d, sizeof(d));
            }
            else if (modId == MODULE_ID_SUB_DYNAMIC_EQ && _pipeline->getSubDynamicEq().isEnabled() && _pipeline->getSubGain().isEnabled()) {
                const DynamicEQ& deq = _pipeline->getSubDynamicEq();
                uint8_t d[12];
                packFloat(&d[0], deq.getEnergyDb());
                packFloat(&d[4], deq.getAlphaLow());
                packFloat(&d[8], deq.getAlphaHigh());
                _uart->sendFrame(CMD_REPORT_DYNEQ, MODULE_ID_SUB_DYNAMIC_EQ, d, sizeof(d));
            }
            else if (modId == MODULE_ID_SUB_DRC && _pipeline->getSubDrc().isEnabled() && _pipeline->getSubGain().isEnabled()) {
                const DRC& drc = _pipeline->getSubDrc();
                uint8_t d[16];
                for (int b = 0; b < 4; b++) packFloat(&d[b * 4], drc.getBandGainDb((uint8_t)b));
                _uart->sendFrame(CMD_REPORT_DRC, MODULE_ID_SUB_DRC, d, sizeof(d));
            }
#endif

            else if (modId == MODULE_ID_COMPANDER && _pipeline->getCompander().isEnabled()) {
                // REPORT_COMPANDER: envLinear(f32) + gainDb(f32) = 8 bytes
                const Compander& comp = _pipeline->getCompander();
                uint8_t d[8];
                packFloat(&d[0], comp.getEnvLinear());
                packFloat(&d[4], comp.getGainDb());
                _uart->sendFrame(CMD_REPORT_COMPANDER, MODULE_ID_COMPANDER, d, sizeof(d));
            }

            else if (modId == MODULE_ID_DRC && _pipeline->getDrc().isEnabled()) {
                // REPORT_DRC: 4 × gainDb(f32) — bands 0(Low), 1(Mid), 2(High), 3(Full) = 16 bytes
                const DRC& drc = _pipeline->getDrc();
                uint8_t d[16];
                for (int b = 0; b < 4; b++) {
                    packFloat(&d[b * 4], drc.getBandGainDb((uint8_t)b));
                }
                _uart->sendFrame(CMD_REPORT_DRC, MODULE_ID_DRC, d, sizeof(d));
            }
            break;
        }

        case CMD_SAVE_PRESET:
            if (cmd.dataLen >= 1) {
                bool ok = _presetMgr->savePreset(cmd.data[0], *_pipeline);
                _uart->sendAck(cmd.moduleId, ok ? 0 : 1);
            }
            break;
        case CMD_LOAD_PRESET:
            if (cmd.dataLen >= 1) {
                // Menu params are read on Core 0 (NVS); the preset and the tone/volume override
                // are then applied together, in ONE job on the audio task.
                MenuToneCtx tone;
                _presetMgr->loadMainMenuParam(&tone.mm);
                bool ok = _presetMgr->loadPreset(cmd.data[0], *_pipeline, &ParamController::applyMenuTone, &tone);
                _presetMgr->saveCurrentSlotIndex(cmd.data[0]);
                if (ok) {
                    // Thay vì sendAck, gửi toàn bộ state ngay (bao gồm ACK ở cuối)
                    handleGetAllState(cmd);
                } else {
                    _uart->sendAck(cmd.moduleId, 1);
                }
            }
            break;
        case CMD_GET_ALL_STATE:
            handleGetAllState(cmd);
            break;

        // ── System settings (CLI tab). Not DSP state: handled on the receiving task ──
        case CMD_SYS_SET: {
            const bool ok = cmd.dataLen >= 5 && g_system.set(cmd.data[0], extractFloat(&cmd.data[1]));
            _uart->sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
            g_system.report(*_uart);
            break;
        }
        case CMD_SYS_GET:
            g_system.report(*_uart);
            break;

        // ── Bluetooth AT passthrough (app tab "BT Passthrough") ─────────────────
        case CMD_BT_AT_SEND:
#ifdef USING_AT_COMMAND_FOR_BT
            if (cmd.dataLen >= 1) BtAt::write(cmd.data, cmd.dataLen);   // raw bytes, no ACK (the BT module's reply is the answer)
            else BtAt::reportCapability(*_uart);                        // empty payload = "is the passthrough there?"
#else
            { const uint8_t none = 0; _uart->sendFrame(CMD_REPORT_BT_AT, MODULE_ID_SYSTEM, &none, 1); }
#endif
            break;

        case CMD_GET_REPORT_CPU_USAGE: {
            uint8_t data[7] = {
                (uint8_t)(s_cpu_usage & 0xFF),
                (uint8_t)((s_cpu_usage >> 8) & 0xFF),
                s_heapPct,
                (uint8_t)(s_fs & 0xFF),
                (uint8_t)((s_fs >> 8) & 0xFF),
                (uint8_t)((s_fs >> 16) & 0xFF),
                (uint8_t)((s_fs >> 24) & 0xFF)
            };
            _uart->sendFrame(CMD_SEND_REPORT_CPU_USAGE, MODULE_ID_SYSTEM, data, sizeof(data));
            break;
        }

        case CMD_GET_BATTERY_STATUS:
            handleGetBatteryStatus(cmd);
            break;

        // NOTE: pre-existing pattern — case labels inside this `if` are jump
        // targets for the switch regardless of g_usingWifi (the condition
        // doesn't actually gate them); each handler already null-checks
        // _wifiMgr itself, so this stays behaviorally safe.
        if (g_usingWifi) {
            case CMD_WIFI_SCAN:   handleWifiScan(cmd);      break;
            case CMD_WIFI_SET_STA: handleWifiSetSTA(cmd);   break;
            case CMD_WIFI_SET_AP:  handleWifiSetAP(cmd);    break;
            case CMD_WIFI_GET_STATUS: handleWifiGetStatus(cmd); break;
            case CMD_WIFI_GET_CONFIG: handleWifiGetConfig(cmd); break;
            case CMD_WIFI_SET_AP_CONFIG: handleWifiSetApConfig(cmd); break;
            case CMD_WIFI_CLEAR_STA: handleWifiClearSta(cmd); break;
        }
        default:
            LOG_WARN(TAG, "Unknown command: 0x%02X", cmd.cmd);
            break;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// resolveIsf — helper to get ISF instance from module ID
// ─────────────────────────────────────────────────────────────────────────────

IndexSelectableFilter* ParamController::resolveIsf(uint8_t moduleId) {
    if (moduleId == MODULE_ID_ISF_1) return &_pipeline->getIsf1();
    if (moduleId == MODULE_ID_ISF_2) return &_pipeline->getIsf2();
    return nullptr;
}

// ─────────────────────────────────────────────────────────────────────────────
// handleSetIsfCommonPresetParams
//
// Parses one ISF preset from UART and writes it to the ISF instance.
// Data layout: preset_idx(1) + thresholdDb(f32) + pregainDb(f32) = 9 bytes
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleSetIsfCommonPresetParams(const UartCommand& cmd) {
    IndexSelectableFilter* isf = resolveIsf(cmd.moduleId);
    if (!isf) {
        QLOG_WARN(TAG, "SET_ISF_PRESET: unknown moduleId 0x%02X", cmd.moduleId);
        return;
    }

    // preset_idx(1) + thresholdDb(f32) + pregainDb(f32) = 9 bytes
    if (cmd.dataLen < 9) {
        QLOG_WARN(TAG, "SET_ISF_PRESET: frame too short (%d)", cmd.dataLen);
        ack(cmd.moduleId, 1);
        return;
    }

    uint8_t presetIdx = cmd.data[0];
    if (presetIdx >= ISF_MAX_PRESETS) {
        QLOG_WARN(TAG, "SET_ISF_PRESET: index %d out of range", presetIdx);
        ack(cmd.moduleId, 1);
        return;
    }

    float thresholdDb = extractFloat(&cmd.data[1]);
    float pregainDb   = extractFloat(&cmd.data[5]);

    ISFPreset preset;
    preset.thresholdDb = (int16_t)(thresholdDb * 256.0f);  // Internal Q8.8
    preset.filters.setPregain((int16_t)(pregainDb * 256.0f));

    isf->setPreset(presetIdx, preset, ISF_SET_COMMON);

    QLOG_INFO(TAG, "ISF%d preset[%d] threshold=%.1f dB pregain=%.1f dB",
        (cmd.moduleId == MODULE_ID_ISF_1) ? 1 : 2,
        presetIdx, thresholdDb, pregainDb);

    ack(cmd.moduleId, 0);
}

void ParamController::handleSetIsfBandParams(const UartCommand& cmd) {
    IndexSelectableFilter* isf = resolveIsf(cmd.moduleId);
    if (!isf) {
        QLOG_WARN(TAG, "SET_ISF_BAND: unknown moduleId 0x%02X", cmd.moduleId);
        ack(cmd.moduleId, 1);
        return;
    }
    // Layout: presetIdx(1) + bandIdx(1) + enabled(1) + type(1) + freq(f32) + gain(f32) + Q(f32) = 16 bytes
    if (cmd.dataLen < 16) {
        QLOG_WARN(TAG, "SET_ISF_BAND: data frame too short (%d)", cmd.dataLen);
        ack(cmd.moduleId, 1);
        return;
    }

    uint8_t presetIdx = cmd.data[0];
    if (presetIdx >= ISF_MAX_PRESETS) {
        QLOG_WARN(TAG, "SET_ISF_BAND: preset index %d out of range", presetIdx);
        ack(cmd.moduleId, 1);
        return;
    }

    uint8_t bandIdx = cmd.data[1];
    if (bandIdx >= MAX_EQ_BANDS) {
        QLOG_WARN(TAG, "SET_ISF_BAND: band index %d out of range", bandIdx);
        ack(cmd.moduleId, 1);
        return;
    }

    float freq = extractFloat(&cmd.data[4]);
    float gain = extractFloat(&cmd.data[8]);
    float q    = extractFloat(&cmd.data[12]);

    ISFPreset preset;
    EQFilterParams params;
    params.enabled = cmd.data[2] != 0;
    params.type = cmd.data[3];
    params.f0 = (uint16_t)freq;
    params.gain = (int16_t)(gain);
    params.Q = (uint16_t)(q);
    preset.filters.setBand(bandIdx, params);

    isf->setPreset(presetIdx, preset, ISF_SET_BAND, bandIdx);

    QLOG_INFO(TAG, "SET_ISF_BANDS: ISF%d, presetIdx:%d, bandIdx:%d, f0:%.0f, gain:%.1f, Q:%.3f", 
        (cmd.moduleId == MODULE_ID_ISF_1) ? 1 : 2,
        presetIdx, bandIdx, freq, gain, q);

    ack(cmd.moduleId, 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// handleSetIsfConfig
//
// Data layout: numPresets(1) + rmsMs(f32) + slewMs(f32) + overrideDb(f32) + lookaheadMs(f32) = 17 bytes
// overrideDb == ISF_OVERRIDE_AUTO (-9999.0) → use RMS detector
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleSetIsfConfig(const UartCommand& cmd) {
    IndexSelectableFilter* isf = resolveIsf(cmd.moduleId);
    if (!isf) {
        QLOG_WARN(TAG, "SET_ISF_CONFIG: unknown moduleId 0x%02X", cmd.moduleId);
        return;
    }

    if (cmd.dataLen < 17) {
        QLOG_WARN(TAG, "SET_ISF_CONFIG: frame too short (%d)", cmd.dataLen);
        ack(cmd.moduleId, 1);
        return;
    }

    uint8_t numPresets   = cmd.data[0];
    float   rmsMs        = extractFloat(&cmd.data[1]);
    float   slewMs       = extractFloat(&cmd.data[5]);
    float   overrideDb   = extractFloat(&cmd.data[9]);
    float   lookaheadMs  = extractFloat(&cmd.data[13]);

    if (numPresets > 0)  isf->setNumPresets(numPresets);
    if (rmsMs > 0)       isf->setRmsWindowMs((int16_t)rmsMs);
    if (slewMs > 0)      isf->setSlewMs((int16_t)slewMs);
    if (lookaheadMs >= 0 && lookaheadMs != isf->getLookaheadMs()) isf->setLookahead(lookaheadMs);   // 0 = off
    isf->setOverrideDb(overrideDb);

    QLOG_INFO(TAG, "ISF%d config: presets=%d rms=%.1fms slew=%.1fms override=%.1fdB lookahead=%.1fms",
        (cmd.moduleId == MODULE_ID_ISF_1) ? 1 : 2,
        numPresets, rmsMs, slewMs, overrideDb, lookaheadMs);

    ack(cmd.moduleId, 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// Chain order (see chain_cmd.h)
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleSetChainOrder(const UartCommand& cmd) {
#ifdef USING_SUB_OUT
    if (cmd.moduleId == MODULE_ID_SUB_GAIN) {                // module 0x10 = the sub chain
        const bool okSub = _pipeline->setSubChainOrder(cmd.data, cmd.dataLen);
        if (!okSub) QLOG_WARN(TAG, "SET_CHAIN_ORDER (sub) rejected (%d ids)", cmd.dataLen);
        ack(MODULE_ID_SYSTEM, okSub ? 0 : 1);   // SYSTEM ack: the app treats module 0x10 frames as sub-chain state
        return;
    }
#endif
    const bool ok = _pipeline->setChainOrder(cmd.data, cmd.dataLen);
    if (!ok) QLOG_WARN(TAG, "SET_CHAIN_ORDER rejected (%d ids)", cmd.dataLen);
    ack(MODULE_ID_SYSTEM, ok ? 0 : 1);
}

void ParamController::sendChainOrder(uint8_t moduleId) {
#ifdef USING_SUB_OUT
    if (moduleId == MODULE_ID_SUB_GAIN) {
        uint8_t q[2 + 8];
        q[0] = 0; q[1] = 1;                                 // nothing locked at the head, SubGain locked at the tail
        size_t m = 0;
        DspModule** sc = _pipeline->getSubChain();
        for (size_t i = 0; i < _pipeline->getSubChainLength() && m < 8; i++) q[2 + m++] = sc[i]->getModuleId();
        _uart->sendFrame(CMD_REPORT_CHAIN_ORDER, MODULE_ID_SUB_GAIN, q, (uint16_t)(2 + m));
        return;
    }
#endif
    uint8_t p[2 + 20];
    p[0] = (uint8_t)DspPipeline::CHAIN_FIXED_HEAD;
    p[1] = 1;                                       // Post Gain, last slot
    size_t n = 0;
    DspModule** chain = _pipeline->getChain();
    for (size_t i = 0; i < _pipeline->getChainLength() && n < 20; i++) p[2 + n++] = chain[i]->getModuleId();
    _uart->sendFrame(CMD_REPORT_CHAIN_ORDER, MODULE_ID_SYSTEM, p, (uint16_t)(2 + n));
}

// ─────────────────────────────────────────────────────────────────────────────
// handleGetIsfState
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleGetIsfState(const UartCommand& cmd) {
    sendIsfState(0);
    sendIsfState(1);
}

// ─────────────────────────────────────────────────────────────────────────────
// sendIsfState — push REPORT_ISF for one instance
//
// Data layout (18 bytes, all numeric values are float32):
//   [0]     instance     uint8   0=ISF1, 1=ISF2
//   [1..4]  levelDb      float32 current RMS level dB
//   [5..8]  slewIndex    float32 fractional preset index
//   [9..12] lookaheadMs  float32 lookahead time in ms
//   [13]    active_a     uint8   floor(slewIndex)
//   [14]    active_b     uint8   ceil(slewIndex)
//   [15]    num_presets  uint8
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::sendIsfState(uint8_t instanceIdx) {
    IndexSelectableFilter& isf = (instanceIdx == 0)
        ? _pipeline->getIsf1()
        : _pipeline->getIsf2();

    float levelDb     = isf.getCurrentLevelDb();
    float slewIdx     = isf.getSlewIndex();
    float lookaheadMs = isf.getLookaheadMs();

    uint8_t pkt[16];
    pkt[0] = instanceIdx;
    packFloat(&pkt[1], levelDb);
    packFloat(&pkt[5], slewIdx);
    packFloat(&pkt[9], lookaheadMs);
    pkt[13] = (uint8_t)isf.getActiveA();
    pkt[14] = (uint8_t)isf.getActiveB();
    pkt[15] = isf.getNumPresets();

    _uart->sendFrame(CMD_REPORT_ISF, MODULE_ID_ISF_1, pkt, sizeof(pkt));
}

// ─────────────────────────────────────────────────────────────────────────────
// handleGetAllState — send full DSP state snapshot to UI
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleGetAllState(const UartCommand& cmd) {
    // Report what the modules really hold: wait until queued changes were applied,
    // and send their acks first so the app sees them before the state dump.
    if (_aq) _aq->fence();
    flushResults();

    _uart->startBatch();
    uint8_t pkt[20];

    // --- Send ISF presets for both instances (float32 format) ---
    for (uint8_t inst = 0; inst < 2; inst++) {
        IndexSelectableFilter& isf = (inst == 0) ? _pipeline->getIsf1() : _pipeline->getIsf2();
        uint8_t modId = (inst == 0) ? MODULE_ID_ISF_1 : MODULE_ID_ISF_2;

        uint8_t buf[13];
        buf[0] = inst;
        packFloat(&buf[1], (float)isf.getRmsWindowMs());
        packFloat(&buf[5], (float)isf.getSlewMs());
        packFloat(&buf[9], (float)isf.getLookaheadMs());
        _uart->sendFrame(CMD_REPORT_ISF_CONFIG, modId, buf, sizeof(buf));

        for (uint8_t p = 0; p < isf.getNumPresets(); p++) {
            const ISFPreset& preset = isf.getPreset(p);
            if (!preset.valid) continue;

            // Preset report: preset(1) + thresholdDb(f32) + pregainDb(f32) = 9 bytes
            uint8_t report_pkt[9];
            report_pkt[0] = p;
            packFloat(&report_pkt[1], (float)preset.thresholdDb / 256.0f);
            packFloat(&report_pkt[5], (float)preset.filters.getPregain() / 256.0f);
            _uart->sendFrame(CMD_REPORT_ISF_PRESET, modId, report_pkt, sizeof(report_pkt));

            // Band report: presetIdx(1) + bandIdx(1) + enable(1) + type(1) + freq(f32) + gain(f32) + Q(f32) = 16 bytes
            for (int b = 0; b < MAX_EQ_BANDS; b++) {
                uint8_t band_buf[16];
                EQFilterParams band = preset.filters.getBandParams(b);
                band_buf[0] = p;
                band_buf[1] = b;
                band_buf[2] = band.enabled ? 1 : 0;
                band_buf[3] = band.type;
                packFloat(&band_buf[4], (float)band.f0);
                packFloat(&band_buf[8], (float)band.gain / 256.0f);
                packFloat(&band_buf[12], (float)band.Q / 1024.0f);
                _uart->sendFrame(CMD_REPORT_ISF_BAND_PER_PRESET, modId, band_buf, sizeof(band_buf));
            }
        }
    }

    // --- ISF state for both instances ---
    sendIsfState(0);
    sendIsfState(1);

    // Helper: send param with float32 value
    auto sendParamF32 = [&](uint8_t mid, uint8_t pIndex, float val) {
        pkt[0] = pIndex;
        packFloat(&pkt[1], val);
        _uart->sendFrame(CMD_SET_PARAM, mid, pkt, 5);
    };

    // Helper: send param with int32 value (for enums/flags)
    auto sendParamI32 = [&](uint8_t mid, uint8_t pIndex, int32_t val) {
        pkt[0] = pIndex;
        packFloat(&pkt[1], (float)val);
        _uart->sendFrame(CMD_SET_PARAM, mid, pkt, 5);
    };

    // --- Volume (dB as float32) ---
    sendParamF32(MODULE_ID_POST_GAIN, 0, (float)_pipeline->getPostGain().getGainDb() / 256.0f);
    sendParamI32(MODULE_ID_POST_GAIN, 1, _pipeline->getPostGain().isMuted() ? 1 : 0);
    sendParamI32(MODULE_ID_POST_GAIN, 2, _pipeline->getPostGain().isMono() ? 1 : 0);
    sendParamF32(MODULE_ID_PRE_GAIN, 0, (float)_pipeline->getPreGain().getGainDb() / 256.0f);
    sendParamI32(MODULE_ID_PRE_GAIN, 1, _pipeline->getPreGain().isMuted() ? 1 : 0);
    sendParamI32(MODULE_ID_PRE_GAIN, 2, _pipeline->getPreGain().isMono() ? 1 : 0);

    // --- Compander (float32) ---
    sendParamF32(MODULE_ID_COMPANDER, 0, (float)_pipeline->getCompander()._thresholdDb);
    sendParamF32(MODULE_ID_COMPANDER, 1, (float)_pipeline->getCompander()._ratioBelowQ88);
    sendParamF32(MODULE_ID_COMPANDER, 2, (float)_pipeline->getCompander()._ratioAboveQ88);
    sendParamF32(MODULE_ID_COMPANDER, 3, (float)_pipeline->getCompander()._attackMs);
    sendParamF32(MODULE_ID_COMPANDER, 4, (float)_pipeline->getCompander()._releaseMs);
    sendParamF32(MODULE_ID_COMPANDER, 5, (float)_pipeline->getCompander()._pregainQ412 / 4096.0f);
    sendParamF32(MODULE_ID_COMPANDER, 6, _pipeline->getCompander()._lookaheadMs);

    // --- Exciter (int values, still sent as float32) ---
    sendParamF32(MODULE_ID_EXCITER, 0, (float)_pipeline->getExciter()._fCut);
    sendParamF32(MODULE_ID_EXCITER, 1, (float)_pipeline->getExciter()._dry);
    sendParamF32(MODULE_ID_EXCITER, 2, (float)_pipeline->getExciter()._wet);

    // --- Dynamic Bass (float32) --- (lambda: reused for the sub-out instance)
    auto sendDynBass = [&](uint8_t mid, DynamicBass& dbs) {
        sendParamF32(mid, 0, (float)dbs.getCutoffFreq());
        sendParamF32(mid, 1, (float)dbs.getGainBoost() / 100.0f);
        sendParamI32(mid, 2, dbs.getEnhanced());
        sendParamF32(mid, 3, (float)dbs.getBoostFullThresh() / 100.0f);
        sendParamF32(mid, 4, (float)dbs.getNeutralThresh() / 100.0f);
        sendParamF32(mid, 5, (float)dbs.getClipFullThresh() / 100.0f);
        sendParamF32(mid, 6, (float)dbs.getClipAttack());
        sendParamF32(mid, 7, (float)dbs.getClipRelease());
        sendParamF32(mid, 8, dbs._lookaheadMs);
    };
    sendDynBass(MODULE_ID_DYNAMIC_BASS, _pipeline->getDynamicBass());

    // --- Virtual Bass --- (lambda: reused for the sub-out instance)
    auto sendVBass = [&](uint8_t mid, VirtualBass& vb) {
        sendParamF32(mid, 0, (float)vb.getCrossoverFreq());
        sendParamF32(mid, 1, (float)vb.getIntensity());
        sendParamF32(mid, 2, (float)vb.getHarmonicGain() / 100.0f);
        sendParamF32(mid, 3, (float)vb.getEvenMix());
        sendParamF32(mid, 4, (float)vb.getFundamentalCut());
    };
    sendVBass(MODULE_ID_VIRTUAL_BASS, _pipeline->getVirtualBass());

    // --- DRC (float32) --- (lambda: reused for the sub-out instance)
    auto sendDrc = [&](uint8_t mid, DRC& drc) {
        sendParamI32(mid, 0, drc._mode);
        sendParamI32(mid, 1, drc._cfType);
        sendParamF32(mid, 2, drc._fc[0]);
        sendParamF32(mid, 3, drc._qLp);
        sendParamF32(mid, 4, drc._fc[1]);
        sendParamF32(mid, 5, drc._qHp);
        const uint8_t idxbandBase[4] = {0x20, 0x28, 0x30, 0x38};
        for (int p = 0; p < DRC_MAX_BANDS; p++) {
            sendParamF32(mid, idxbandBase[p] + 0, (float)drc._bands[p].thresholdDb);
            sendParamF32(mid, idxbandBase[p] + 1, (float)drc._bands[p].ratioX100 / 100.0f);
            sendParamF32(mid, idxbandBase[p] + 2, (float)drc._bands[p].attackMs);
            sendParamF32(mid, idxbandBase[p] + 3, (float)drc._bands[p].releaseMs);
            sendParamF32(mid, idxbandBase[p] + 4, (float)drc._bands[p].pregainIn);
            sendParamF32(mid, idxbandBase[p] + 5, drc._bands[p].lookaheadMs);
        }
    };
    sendDrc(MODULE_ID_DRC, _pipeline->getDrc());
    // --- EQ bands (float32 format) ---
    auto sendEq = [&](uint8_t cmdEq, uint8_t mid, ParametricEQ& eq, bool isRight = false) {
        float pregainDb = (float)eq.getPregain() / 256.0f;
        for (uint8_t i = 0; i < MAX_EQ_BANDS; i++) {
            // Layout: pregainDb(f32) + band(1) + enabled(1) + type(1) + freq(f32) + gainDb(f32) + Q(f32) = 19 bytes
            uint8_t eqPkt[19];
            packFloat(&eqPkt[0], pregainDb);
            eqPkt[4] = isRight ? (i | 0x80) : i;
            eqPkt[5] = eq._params[i].enabled ? 1 : 0;
            eqPkt[6] = eq._params[i].type;
            packFloat(&eqPkt[7], (float)eq._params[i].f0);
            packFloat(&eqPkt[11], (float)eq._params[i].gain / 256.0f);
            packFloat(&eqPkt[15], (float)eq._params[i].Q / 1024.0f);
            _uart->sendFrame(cmdEq, mid, eqPkt, sizeof(eqPkt));
        }
    };
    sendEq(CMD_SET_EQ_BAND, MODULE_ID_PRE_EQ, _pipeline->getPreEq());
    sendEq(CMD_SET_EQ_BAND, MODULE_ID_EQ_DSP_1, _pipeline->getEqDsp_1());
    sendEq(CMD_SET_EQ_BAND, MODULE_ID_EQ_DSP_2, _pipeline->getEqDsp_2());
    sendEq(CMD_SET_EQ_BAND, MODULE_ID_LEFTRIGHT_EQ, _pipeline->getLeftRightEq().getEqLeft(), false);
    sendEq(CMD_SET_EQ_BAND, MODULE_ID_LEFTRIGHT_EQ, _pipeline->getLeftRightEq().getEqRight(), true);

    // --- DynEQ thresholds + bands (float32 format) --- (lambda: reused for the sub-out instance)
    auto sendDynEq = [&](uint8_t mid, DynamicEQ& deq) {
        uint8_t deqPkt[24];
        packFloat(&deqPkt[0], (float)deq._lowThreshDb / 100.0f);
        packFloat(&deqPkt[4], (float)deq._normalThreshDb / 100.0f);
        packFloat(&deqPkt[8], (float)deq._highThreshDb / 100.0f);
        packFloat(&deqPkt[12], (float)deq._attackMs);
        packFloat(&deqPkt[16], (float)deq._releaseMs);
        packFloat(&deqPkt[20], deq._lookaheadMs);
        _uart->sendFrame(CMD_SET_DYNEQ_THRESH, mid, deqPkt, 24);

        sendEq(CMD_SET_DYNEQ_LOW_BAND, mid, deq._eqLow);
        sendEq(CMD_SET_DYNEQ_HIGH_BAND, mid, deq._eqHigh);
    };
    sendDynEq(MODULE_ID_DYNAMIC_EQ, _pipeline->getDynamicEq());

#ifdef USING_SUB_OUT
    // --- Sub-out chain: the app shows the "Sub Out" tab once it receives these frames ---
    sendDynBass(MODULE_ID_SUB_DYNAMIC_BASS, _pipeline->getSubDynamicBass());
    sendVBass(MODULE_ID_SUB_VIRTUAL_BASS, _pipeline->getSubVirtualBass());
    sendEq(CMD_SET_EQ_BAND, MODULE_ID_SUB_EQ, _pipeline->getSubEq());
    sendDynEq(MODULE_ID_SUB_DYNAMIC_EQ, _pipeline->getSubDynamicEq());
    sendDrc(MODULE_ID_SUB_DRC, _pipeline->getSubDrc());
    sendParamF32(MODULE_ID_SUB_GAIN, 0, (float)_pipeline->getSubGain().getGainDb() / 256.0f);
    sendParamI32(MODULE_ID_SUB_GAIN, 1, _pipeline->getSubGain().isMuted() ? 1 : 0);
    sendParamI32(MODULE_ID_SUB_GAIN, 2, _pipeline->getSubGain().isInverted() ? 1 : 0);
    {
        // Sub enable mask (1 byte): bit0 = sub output (SubGain), bit1 = DynBass, bit2 = EQ, bit3 = DynEQ, bit4 = DRC, bit5 = VirtualBass, bit6 = ISF 2 (module ID 0x0C, its ISF frames are sent with the other ISF reports above).
        // 1-byte payload on purpose: older apps only accept the 2-byte main mask and ignore this.
        uint8_t subMask = _pipeline->getSubEnableMask();
        _uart->sendFrame(CMD_REPORT_ENABLE_MASK, MODULE_ID_SUB_GAIN, &subMask, 1);
    }
#endif

    // --- Module enable mask (stable bit layout, see DspPipeline::getEnableMask) ---
    uint16_t mask = _pipeline->getEnableMask();
    uint8_t maskPkt[2] = { (uint8_t)(mask & 0xFF), (uint8_t)(mask >> 8) };
    _uart->sendFrame(CMD_REPORT_ENABLE_MASK, MODULE_ID_SYSTEM, maskPkt, 2);

    // --- Current preset index ---
    pkt[0] = _presetMgr->getCurrentPresetIndex();
    _uart->sendFrame(CMD_GET_CURRENT_PRESET_INDEX, MODULE_ID_SYSTEM, pkt, 1);

    logStreamReportCapability(*_uart);      // the app shows the "CLI" tab only when it sees this
    g_system.report(*_uart);

    sendChainOrder();
#ifdef USING_SUB_OUT
    sendChainOrder(MODULE_ID_SUB_GAIN);
#endif

#ifdef USING_AT_COMMAND_FOR_BT
    BtAt::reportCapability(*_uart);   // the app shows the "BT Passthrough" tab only when it sees this
#endif

    _uart->sendAck(MODULE_ID_SYSTEM, 0);
    _uart->endBatch();
}

// ─────────────────────────────────────────────────────────────────────────────
// Utilities
// ─────────────────────────────────────────────────────────────────────────────

int32_t ParamController::extractInt32(const uint8_t* data) {
    return (int32_t)(data[0] | (data[1] << 8) | (data[2] << 16) | (data[3] << 24));
}

int16_t ParamController::extractInt16(const uint8_t* data) {
    int16_t v = (int16_t)(data[0] | (data[1] << 8));
    return v;
}

uint16_t ParamController::extractUint16(const uint8_t* data) {
    uint16_t v = (uint16_t)(data[0] | data[1] << 8);
    return v;
}

/** Extract IEEE-754 float32 from 4 bytes, little-endian. */
float ParamController::extractFloat(const uint8_t* data) {
    union { uint32_t u; float f; } cvt;
    cvt.u = data[0] | ((uint32_t)data[1] << 8) | ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
    return cvt.f;
}

/** Pack IEEE-754 float32 into 4 bytes, little-endian. */
void ParamController::packFloat(uint8_t* dest, float value) {
    union { uint32_t u; float f; } cvt;
    cvt.f = value;
    dest[0] = (uint8_t)(cvt.u & 0xFF);
    dest[1] = (uint8_t)((cvt.u >> 8) & 0xFF);
    dest[2] = (uint8_t)((cvt.u >> 16) & 0xFF);
    dest[3] = (uint8_t)((cvt.u >> 24) & 0xFF);
}

// ─────────────────────────────────────────────────────────────────────────────
// Existing handlers — kept unchanged
// (handleEnableDisable, handleSetParam, handleSetEqBand, etc.)
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleEnableDisable(const UartCommand& cmd, bool enable) {
    DspModule* mod = _pipeline->getModuleById(cmd.moduleId);
    if (!mod) {
        QLOG_WARN(TAG, "Enable/Disable: unknown module 0x%02X", cmd.moduleId);
        ack(cmd.moduleId, 1);
        return;
    }
    mod->setEnabled(enable);
    QLOG_INFO(TAG, "Module 0x%02X %s", cmd.moduleId, enable ? "enabled" : "disabled");
    ack(cmd.moduleId, 0);
}

void ParamController::handleSetEqBand(const UartCommand& cmd) {
    // Layout: pregainDb(f32) + band(1) + enabled(1) + type(1) + freq(f32) + gainDb(f32) + Q(f32) = 19 bytes
    if (cmd.dataLen < 19) { ack(cmd.moduleId, 1); return; }

    float pregainDb   = extractFloat(&cmd.data[0]);
    uint8_t bandIdx   = cmd.data[4];
    uint8_t enabled   = cmd.data[5];
    uint8_t type      = cmd.data[6];
    float freq        = extractFloat(&cmd.data[7]);
    float gainDb      = extractFloat(&cmd.data[11]);
    float q           = extractFloat(&cmd.data[15]);

    EQFilterParams params;
    params.enabled = (enabled != 0);
    params.type    = type;
    params.f0      = (uint16_t)freq;
    params.gain    = (int16_t)(gainDb);
    params.Q       = (uint16_t)(q);

    ParametricEQ *eq = nullptr;
    uint8_t realBand = bandIdx;
    if (cmd.moduleId == MODULE_ID_EQ_DSP_1) {
        eq = &_pipeline->getEqDsp_1();
        eq->setPregain((int16_t)(pregainDb * 256.0f));
    } else if (cmd.moduleId == MODULE_ID_EQ_DSP_2) {
        eq = &_pipeline->getEqDsp_2();
        eq->setPregain((int16_t)(pregainDb * 256.0f));
    } else if (cmd.moduleId == MODULE_ID_LEFTRIGHT_EQ) {
        if (bandIdx & 0x80) {
            eq = &_pipeline->getLeftRightEq().getEqRight();
            realBand = bandIdx & 0x7F;
        } else {
            eq = &_pipeline->getLeftRightEq().getEqLeft();
        }
        eq->setPregain((int16_t)(pregainDb * 256.0f));
    } else if (cmd.moduleId == MODULE_ID_DYNAMIC_EQ) {
        if (cmd.cmd == CMD_SET_DYNEQ_LOW_BAND) {
            eq = &_pipeline->getDynamicEq().getEqLow();
        } else if (cmd.cmd == CMD_SET_DYNEQ_HIGH_BAND) {
            eq = &_pipeline->getDynamicEq().getEqHigh();
        }
        if (!eq) { ack(cmd.moduleId, 1); return; }   // was a null dereference for CMD_SET_EQ_BAND on DYNAMIC_EQ
        eq->setPregain((int16_t)(pregainDb * 256.0f));
    } else if (cmd.moduleId == MODULE_ID_PRE_EQ) {
        eq = &_pipeline->getPreEq();
        eq->setPregain((int16_t)(pregainDb * 256.0f));
#ifdef USING_SUB_OUT
    } else if (cmd.moduleId == MODULE_ID_SUB_EQ) {
        eq = &_pipeline->getSubEq();
        eq->setPregain((int16_t)(pregainDb * 256.0f));
    } else if (cmd.moduleId == MODULE_ID_SUB_DYNAMIC_EQ) {
        if (cmd.cmd == CMD_SET_DYNEQ_LOW_BAND) {
            eq = &_pipeline->getSubDynamicEq().getEqLow();
        } else if (cmd.cmd == CMD_SET_DYNEQ_HIGH_BAND) {
            eq = &_pipeline->getSubDynamicEq().getEqHigh();
        }
        if (!eq) { ack(cmd.moduleId, 1); return; }
        eq->setPregain((int16_t)(pregainDb * 256.0f));
#endif
    } else {
        ack(cmd.moduleId, 1); return;
    }
    if (eq && realBand < MAX_EQ_BANDS) {
        eq->setBand(realBand, params);
    } else {
        ack(cmd.moduleId, 1); return;
    }
    QLOG_INFO(TAG, "PARAMETRIC_EQ: eq:%s pregain:%.1f dB, bandIdx:%d, type:%d, freq:%.0f Hz, gain:%.1f dB, Q:%.3f",
        (cmd.moduleId == MODULE_ID_LEFTRIGHT_EQ) ? "Left/Right" :
        (cmd.moduleId == MODULE_ID_DYNAMIC_EQ && cmd.cmd == CMD_SET_DYNEQ_LOW_BAND) ? "DynamicEQ LOW" :
        (cmd.moduleId == MODULE_ID_DYNAMIC_EQ && cmd.cmd == CMD_SET_DYNEQ_HIGH_BAND) ? "DynamicEQ HIGH" :
        (cmd.moduleId == MODULE_ID_PRE_EQ) ? "Pre" :
        (cmd.moduleId == MODULE_ID_EQ_DSP_1) ? "1" : "2",
        pregainDb, bandIdx, params.type, freq, DB_Q8_TO_FLOAT(gainDb), Q_Q610_TO_FLOAT(q));
    ack(cmd.moduleId, 0);
}

void ParamController::handleSetDynEqThresholds(const UartCommand& cmd) {
    // Layout: lowDb(f32) + normalDb(f32) + highDb(f32) + attackMs(f32) + releaseMs(f32) + lookaheadMs(f32) = 24 bytes
    if (cmd.dataLen < 24) { ack(cmd.moduleId, 1); return; }
    
    float lowDb        = extractFloat(&cmd.data[0]);
    float normalDb     = extractFloat(&cmd.data[4]);
    float highDb       = extractFloat(&cmd.data[8]);
    float attackMs     = extractFloat(&cmd.data[12]);
    float releaseMs    = extractFloat(&cmd.data[16]);
    float lookaheadMs  = extractFloat(&cmd.data[20]);
    
    DynamicEQ* deqp = &_pipeline->getDynamicEq();
#ifdef USING_SUB_OUT
    if (cmd.moduleId == MODULE_ID_SUB_DYNAMIC_EQ) deqp = &_pipeline->getSubDynamicEq();
#endif
    DynamicEQ& deq = *deqp;
    deq.setLowEnergyThreshold((int32_t)(lowDb * 100.0f));  // dB → ×100
    deq.setNormalEnergyThreshold((int32_t)(normalDb * 100.0f)); // dB → ×100
    deq.setHighEnergyThreshold((int32_t)(highDb * 100.0f)); // dB → ×100
    deq.setAttackTime((int32_t)attackMs);
    deq.setReleaseTime((int32_t)releaseMs);
    deq.setLookahead(lookaheadMs);
    
    QLOG_INFO(TAG, "DynEQ thresh: low=%.1f normal=%.1f high=%.1f attack=%.1f release=%.1f lookahead=%.1f",
        lowDb, normalDb, highDb, attackMs, releaseMs, lookaheadMs);
    ack(cmd.moduleId, 0);
}

void ParamController::handleSetParam(const UartCommand& cmd) {
    // Layout: paramId(1) + value(f32) = 5 bytes
    if (cmd.dataLen < 5) { ack(cmd.moduleId, 1); return; }
    
    uint8_t paramId = cmd.data[0];
    float   fValue  = extractFloat(&cmd.data[1]);
    
    // For flags/enums, convert to int; for numeric values, use as-is or convert to internal format
    int32_t iValue = (int32_t)fValue;

    // Main-chain or sub-out instance, selected by module ID (same parameter layout for both).
    DynamicBass* dbp  = &_pipeline->getDynamicBass();
    DRC*         drcp = &_pipeline->getDrc();
    VirtualBass* vbp  = &_pipeline->getVirtualBass();
#ifdef USING_SUB_OUT
    if (cmd.moduleId == MODULE_ID_SUB_DYNAMIC_BASS) dbp  = &_pipeline->getSubDynamicBass();
    if (cmd.moduleId == MODULE_ID_SUB_DRC)          drcp = &_pipeline->getSubDrc();
    if (cmd.moduleId == MODULE_ID_SUB_VIRTUAL_BASS) vbp  = &_pipeline->getSubVirtualBass();
#endif

    switch (cmd.moduleId) {
        case MODULE_ID_PRE_GAIN:
            if (paramId == 0) _pipeline->getPreGain().setGainDb((int16_t)(fValue * 256.0f)); // dB → Q8.8
            else if (paramId == 1) _pipeline->getPreGain().setMute(iValue != 0);
            else if (paramId == 2) _pipeline->getPreGain().setMono(iValue != 0);
            break;
        case MODULE_ID_POST_GAIN:
            if (paramId == 0) _pipeline->getPostGain().setGainDb((int16_t)(fValue * 256.0f)); // dB → Q8.8
            else if (paramId == 1) _pipeline->getPostGain().setMute(iValue != 0);
            else if (paramId == 2) _pipeline->getPostGain().setMono(iValue != 0);
            break;
        case MODULE_ID_COMPANDER:
            switch (paramId) {
                case 0: _pipeline->getCompander().setThreshold(fValue); break; // dB
                case 1: _pipeline->getCompander().setRatioBelow((int16_t)(fValue)); break;
                case 2: _pipeline->getCompander().setRatioAbove((int16_t)(fValue)); break;
                case 3: _pipeline->getCompander().setAttackTime(iValue);  break;
                case 4: _pipeline->getCompander().setReleaseTime(iValue); break;
                case 5: _pipeline->getCompander().setPregain((int16_t)(fValue * 4096.0f)); break; // dB → Q4.12
                case 6: _pipeline->getCompander().setLookahead(fValue); break; // ms direct
            }
            break;
        case MODULE_ID_EXCITER:
            switch (paramId) {
                case 0: _pipeline->getExciter().setCutoffFreq(iValue); break;
                case 1: _pipeline->getExciter().setDry(iValue);        break;
                case 2: _pipeline->getExciter().setWet(iValue);        break;
            }
            break;
        case MODULE_ID_DYNAMIC_BASS:
#ifdef USING_SUB_OUT
        case MODULE_ID_SUB_DYNAMIC_BASS:
#endif
            switch (paramId) {
                case 0: dbp->setCutoffFreq(iValue);         break;
                case 1: dbp->setGainBoost((int32_t)(fValue * 100.0f)); break; // dB → ×100
                case 2: dbp->setEnhanced(iValue);           break;
                case 3: dbp->setBoostFullThreshold((int32_t)(fValue * 100.0f)); break; // dB → ×100
                case 4: dbp->setNeutralThreshold((int32_t)(fValue * 100.0f));   break; // dB → ×100
                case 5: dbp->setClipFullThreshold((int32_t)(fValue * 100.0f));  break; // dB → ×100
                case 6: dbp->setClipAttack(iValue);          break;
                case 7: dbp->setClipRelease(iValue);         break;
                case 8: dbp->setLookahead(fValue); break; // ms direct
            }
            break;
        case MODULE_ID_VIRTUAL_BASS:
#ifdef USING_SUB_OUT
        case MODULE_ID_SUB_VIRTUAL_BASS:
#endif
            switch (paramId) {
                case 0: vbp->setCrossoverFreq(iValue);                    break; // Hz
                case 1: vbp->setIntensity(iValue);                        break; // %
                case 2: vbp->setHarmonicGain((int32_t)(fValue * 100.0f)); break; // dB -> x100
                case 3: vbp->setEvenMix(iValue);                          break; // %
                case 4: vbp->setFundamentalCut(iValue);                   break; // Hz, 0=off
            }
            break;
        case MODULE_ID_DRC:
#ifdef USING_SUB_OUT
        case MODULE_ID_SUB_DRC:
#endif
        {
            DRC &drc = *drcp;

            // ── Global params (paramId 0 - 5) ────────────────────────
            switch (paramId) {
                case 0: drc.setMode((DRCMode)iValue); break;
                case 1: drc.setCrossoverType((DRCCrossoverType)iValue); break;
                case 2: drc.setCrossoverFreq(0, iValue); break;
                case 3: drc.setCrossoverFreq(1, iValue); break;
                case 4: drc.setCrossoverQ(0, (int16_t)(fValue * 1024.0f)); break;
                case 5: drc.setCrossoverQ(1, (int16_t)(fValue * 1024.0f)); break;
            }

            // ── Per-band params (paramId 0x20 - 0x3F) ──────────────────────
            if (paramId >= 0x20 && paramId <= 0x3F) {
                uint8_t band  = (paramId - 0x20) >> 3;  // 0-3
                uint8_t param = (paramId - 0x20) & 0x07;
                switch (param) {
                    case 0: drc.setThreshold(band, fValue);    break; // dB → ×100
                    case 1: drc.setRatio(band, (int32_t)(fValue));        break; // ratio → ×100
                    case 2: drc.setAttackTime(band, iValue);   break;
                    case 3: drc.setReleaseTime(band, iValue);  break;
                    case 4: drc.setPregain(band, fValue);     break;
                    case 5: drc.setLookahead(band, fValue); break; // ms direct
                    default: err(0x04); return;
                }
            }
            break;
        }
#ifdef USING_SUB_OUT
        case MODULE_ID_SUB_GAIN:
            if (paramId == 0) _pipeline->getSubGain().setGainDb((int16_t)(fValue * 256.0f)); // dB → Q8.8
            else if (paramId == 1) _pipeline->getSubGain().setMute(iValue != 0);
            else if (paramId == 2) _pipeline->getSubGain().setInvert(iValue != 0);
            break;
#endif
        default:
            QLOG_WARN(TAG, "SET_PARAM: unhandled moduleId 0x%02X", cmd.moduleId);
            ack(cmd.moduleId, 1);
            return;
    }
    ack(cmd.moduleId, 0);
}

// WiFi handlers — unchanged, just dispatch
#include <WiFi.h>

void ParamController::setWifiManager(WiFiManager* wifiMgr) {
  _wifiMgr = wifiMgr;
}

void ParamController::handleWifiScan(const UartCommand &cmd) {
  if (!_wifiMgr) { _uart->sendError(0x10); return; }

  int n = WiFi.scanComplete();

  if (n == WIFI_SCAN_RUNNING) {
    // Already scanning, tell JS to keep polling
    _uart->sendAck(MODULE_ID_SYSTEM, 0xFF);
    return;
  }

  if (n == WIFI_SCAN_FAILED) {
    // Not started yet, or previous scan deleted. Start a new one.
    _wifiMgr->startScan();
    _uart->sendAck(MODULE_ID_SYSTEM, 0xFF);
    LOG_INFO(TAG, "WiFi scan started");
    return;
  }

  // Scan complete (n >= 0)
  int count = (n > WIFI_MAX_SCAN_RESULTS) ? WIFI_MAX_SCAN_RESULTS : n;
  
  if (count == 0) {
    _uart->sendAck(MODULE_ID_SYSTEM, 0);
    LOG_INFO(TAG, "WiFi scan results sent: 0 networks");
    WiFi.scanDelete(); // Reset state for next time
    return;
  }

  // Send each scan result as a separate frame, but use batching for efficiency
  _uart->startBatch();
  for (int i = 0; i < count && i < WIFI_MAX_SCAN_RESULTS; i++) {
    String entry = _wifiMgr->getScanEntry(i); // "SSID\tRSSI\tencrypted"
    int tab1 = entry.indexOf('\t');
    int tab2 = entry.lastIndexOf('\t');
    if (tab1 < 0) continue;

    String ssid  = entry.substring(0, tab1);
    int8_t rssi  = (int8_t)entry.substring(tab1 + 1, tab2).toInt();
    uint8_t enc  = (entry.substring(tab2 + 1) == "1") ? 1 : 0;
    uint8_t ssidLen = (uint8_t)min((int)ssid.length(), 32);

    uint8_t pkt[36];
    pkt[0] = (uint8_t)i;
    pkt[1] = (uint8_t)count;
    pkt[2] = (uint8_t)rssi;
    pkt[3] = enc;
    memcpy(pkt + 4, ssid.c_str(), ssidLen);
    _uart->sendFrame(CMD_WIFI_SCAN, MODULE_ID_SYSTEM, pkt, 4 + ssidLen);
  }

  _uart->sendAck(MODULE_ID_SYSTEM, 0);
  _uart->endBatch();
  
  LOG_INFO(TAG, "WiFi scan results sent: %d networks", count);
  
  // Clear scan results so the next request forces a fresh scan
  WiFi.scanDelete();
}

void ParamController::handleWifiSetSTA(const UartCommand &cmd) {
  // Payload: ssid_len(1B) + ssid(NB) + pass_len(1B) + pass(MB) + ip(4B, 0=DHCP)
  if (!_wifiMgr || cmd.dataLen < 2) { _uart->sendError(0x03); return; }

  uint8_t ssidLen = cmd.data[0];
  if (cmd.dataLen < (uint16_t)(1 + ssidLen + 1)) { _uart->sendError(0x03); return; }

  char ssid[33] = {};
  memcpy(ssid, &cmd.data[1], min((int)ssidLen, 32));

  uint8_t passLen = cmd.data[1 + ssidLen];
  uint16_t offset = 2 + ssidLen;
  if (cmd.dataLen < offset + passLen) { _uart->sendError(0x03); return; }

  char pass[65] = {};
  memcpy(pass, &cmd.data[offset], min((int)passLen, 64));

  // Optional static IP (4 bytes, 0 = DHCP)
  IPAddress staticIP = INADDR_NONE;
  offset += passLen;
  if (cmd.dataLen >= offset + 4) {
    uint32_t ip = cmd.data[offset] | ((uint32_t)cmd.data[offset+1] << 8)
                | ((uint32_t)cmd.data[offset+2] << 16) | ((uint32_t)cmd.data[offset+3] << 24);
    if (ip != 0) staticIP = IPAddress(ip);
  }

  // ACK first, then switch (WiFi restart may briefly interrupt Serial2)
  _uart->sendAck(MODULE_ID_SYSTEM, 0);
  LOG_INFO(TAG, "WiFi STA requested — SSID: %s", ssid);
  _wifiMgr->setSTAMode(ssid, pass, staticIP);

  // NOTE: setSTAMode() only *starts* an async WiFi.begin() — it has not
  // actually connected yet at this point, so this reply is just an
  // immediate best-effort ack (still shows the OLD mode/IP). The real
  // outcome (connected, or timed-out-and-fell-back-to-AP) arrives later
  // via pollWifiStatus() below, once WiFiManager::loop() resolves it.
  uint8_t statusBuf[40];
  uint16_t statusLen = 0;
  _wifiMgr->buildStatusPayload(statusBuf, statusLen);
  _uart->sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, statusBuf, statusLen);
}

void ParamController::handleWifiSetAP(const UartCommand &cmd) {
  if (!_wifiMgr) { _uart->sendError(0x10); return; }
  _uart->sendAck(MODULE_ID_SYSTEM, 0);
  LOG_INFO(TAG, "WiFi AP mode requested");
  _wifiMgr->setAPMode();

  // Send new status
  uint8_t statusBuf[40];
  uint16_t statusLen = 0;
  _wifiMgr->buildStatusPayload(statusBuf, statusLen);
  _uart->sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, statusBuf, statusLen);
}

void ParamController::handleWifiGetStatus(const UartCommand &cmd) {
  if (!_wifiMgr) {
    // WiFi not initialised — send placeholder
    uint8_t noWifi[2] = { 0x00, 0x00 }; // mode=unknown, ip=0
    _uart->sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, noWifi, 2);
    return;
  }

  uint8_t statusBuf[40];
  uint16_t statusLen = 0;
  _wifiMgr->buildStatusPayload(statusBuf, statusLen);
  _uart->sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, statusBuf, statusLen);
  LOG_INFO(TAG, "WiFi status sent — mode=%s IP=%s",
           _wifiMgr->isAPMode() ? "AP" : "STA",
           _wifiMgr->getIP().toString().c_str());
}

// Call once per main loop() (alongside _wifiMgr->loop()). Pushes an
// unsolicited CMD_WIFI_GET_STATUS frame the moment a pending STA connect
// attempt actually resolves (connected, or timed-out-and-fell-back-to-AP),
// instead of leaving the app waiting on a stale reply forever — this is
// what was missing, causing the UI to never learn the real connect result.
void ParamController::pollWifiStatus() {
  if (!_wifiMgr) return;
  if (!_wifiMgr->consumeStatusChanged()) return;

  uint8_t statusBuf[40];
  uint16_t statusLen = 0;
  _wifiMgr->buildStatusPayload(statusBuf, statusLen);
  _uart->sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, statusBuf, statusLen);
  LOG_INFO(TAG, "WiFi status changed — pushed update — mode=%s IP=%s",
           _wifiMgr->isAPMode() ? "AP" : "STA",
           _wifiMgr->getIP().toString().c_str());
}

// ─────────────────────────────────────────────────────────────────────────────
// WiFi config — view saved AP/STA credentials, change root AP, forget STA
// All state lives in WiFiManager's own NVS storage — no SettingsManager needed.
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleWifiGetConfig(const UartCommand &cmd) {
  if (!_wifiMgr) { _uart->sendError(0x10); return; }

  char apSsid[33] = {}, apPass[65] = {};
  char staSsid[33] = {}, staPass[65] = {};
  _wifiMgr->getApCredentials(apSsid, sizeof(apSsid), apPass, sizeof(apPass));
  bool hasSta = _wifiMgr->hasStaCredentials();
  if (hasSta) {
    _wifiMgr->getStaCredentials(staSsid, sizeof(staSsid), staPass, sizeof(staPass));
  }
  // apSsid/apPass are always non-empty here — getApCredentials() already
  // falls back to the compiled-in WIFI_AP_SSID/WIFI_AP_PASS defaults when no
  // override has been saved, so this always reflects what's really broadcasting.

  uint8_t pkt[1 + 32 + 1 + 64 + 1 + 1 + 32 + 1 + 64];
  uint16_t len = 0;

  uint8_t apSsidLen = (uint8_t)min((int)strlen(apSsid), 32);
  pkt[len++] = apSsidLen;
  memcpy(&pkt[len], apSsid, apSsidLen); len += apSsidLen;

  uint8_t apPassLen = (uint8_t)min((int)strlen(apPass), 64);
  pkt[len++] = apPassLen;
  memcpy(&pkt[len], apPass, apPassLen); len += apPassLen;

  pkt[len++] = hasSta ? 1 : 0;

  uint8_t staSsidLen = hasSta ? (uint8_t)min((int)strlen(staSsid), 32) : 0;
  pkt[len++] = staSsidLen;
  if (staSsidLen) { memcpy(&pkt[len], staSsid, staSsidLen); len += staSsidLen; }

  uint8_t staPassLen = hasSta ? (uint8_t)min((int)strlen(staPass), 64) : 0;
  pkt[len++] = staPassLen;
  if (staPassLen) { memcpy(&pkt[len], staPass, staPassLen); len += staPassLen; }

  _uart->sendFrame(CMD_WIFI_GET_CONFIG, MODULE_ID_SYSTEM, pkt, len);
}

void ParamController::handleWifiSetApConfig(const UartCommand &cmd) {
  // Payload: ssid_len(1B) + ssid(NB) + pass_len(1B) + pass(MB) — same shape as WIFI_SET_STA
  if (!_wifiMgr || cmd.dataLen < 2) { _uart->sendError(0x03); return; }

  uint8_t ssidLen = cmd.data[0];
  if (ssidLen == 0 || cmd.dataLen < (uint16_t)(1 + ssidLen + 1)) { _uart->sendError(0x03); return; }

  char ssid[33] = {};
  memcpy(ssid, &cmd.data[1], min((int)ssidLen, 32));

  uint8_t passLen = cmd.data[1 + ssidLen];
  uint16_t offset = 2 + ssidLen;
  if (cmd.dataLen < offset + passLen) { _uart->sendError(0x03); return; }
  if (passLen > 0 && passLen < 8) { _uart->sendError(0x03); return; } // WPA2 needs 8+ chars

  char pass[65] = {};
  memcpy(pass, &cmd.data[offset], min((int)passLen, 64));

  // Persists to NVS and applies immediately if currently in AP mode
  // (WiFiManager::setAPMode(ssid, pass) overload).
  _wifiMgr->setAPMode(ssid, pass);

  _uart->sendAck(MODULE_ID_SYSTEM, 0);
  handleWifiGetConfig(cmd); // push updated config back so the UI refreshes
}

void ParamController::handleWifiClearSta(const UartCommand &cmd) {
  if (!_wifiMgr) { _uart->sendError(0x10); return; }

  // WiFiManager::setAPMode() (no args) already does exactly "forget saved
  // STA network + switch to AP" — it clears NVS STA config and starts AP
  // with whatever root AP credentials are currently in effect.
  _wifiMgr->setAPMode();
  LOG_INFO(TAG, "Saved STA network forgotten");

  _uart->sendAck(MODULE_ID_SYSTEM, 0);
  handleWifiGetConfig(cmd);

  uint8_t statusBuf[40];
  uint16_t statusLen = 0;
  _wifiMgr->buildStatusPayload(statusBuf, statusLen);
  _uart->sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, statusBuf, statusLen);
}

// ─────────────────────────────────────────────────────────────────────────────
// Battery status report — requires ParamController::_batteryMgr
// (BatteryMonitor*), see setup note.
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::setBatteryMonitor(BatteryMonitor* batteryMgr) {
  _batteryMgr = batteryMgr;
}

void ParamController::handleGetBatteryStatus(const UartCommand &cmd) {
  // Payload: present(1) + state(1) + soc(f32) + busVoltage(f32)
  //        + currentMa(f32) + consumedMah(f32) + totalMah(f32) = 22 bytes
  uint8_t pkt[22] = {};

  if (!_batteryMgr || !_batteryMgr->isPresent()) {
    pkt[0] = 0; // present = false — rest left zeroed
    _uart->sendFrame(CMD_REPORT_BATTERY, MODULE_ID_SYSTEM, pkt, sizeof(pkt));
    return;
  }

  const BatteryStatus& bat = _batteryMgr->getStatus();
  uint8_t stateByte;
  switch (bat.state) {
    case BatteryState::WARNING:  stateByte = 1; break;
    case BatteryState::CRITICAL: stateByte = 2; break;
    case BatteryState::CHARGING: stateByte = 3; break;
    default:                     stateByte = 0; break; // NORMAL
  }

  pkt[0] = 1;
  pkt[1] = stateByte;
  packFloat(&pkt[2],  bat.soc);
  packFloat(&pkt[6],  bat.busVoltage);
  packFloat(&pkt[10], bat.currentMa);
  packFloat(&pkt[14], bat.consumedMah);
  packFloat(&pkt[18], (float)_batteryMgr->getConfig().cellMah);

  _uart->sendFrame(CMD_REPORT_BATTERY, MODULE_ID_SYSTEM, pkt, sizeof(pkt));
}
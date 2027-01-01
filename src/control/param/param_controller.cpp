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
#include "../bt_link.h"
#include "../log_stream.h"
#include "../panel.h"
#include "../sys_cmd.h"
#include "../system_control.h"
#ifndef ONLY_SERIAL
#include "../wifi/access.h"
#include "../wifi/fw_update.h"
#endif
#include "../../effects/dsp_blocks.h"
#include "../../utils/crash_record.h"
#include "../../utils/firmware_info.h"
#include "../../utils/debug_log.h"
#include <math.h>
#include <string.h>

#define TAG "PARAM"

// ─────────────────────────────────────────────────────────────────────────────
// init
// ─────────────────────────────────────────────────────────────────────────────

extern volatile bool g_usingWifi;

typedef std::lock_guard<std::recursive_mutex> Hold;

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

// ─────────────────────────────────────────────────────────────────────────────
// handleCommand — main dispatch
// ─────────────────────────────────────────────────────────────────────────────

/** Does it change how the effects sound? The volume does not count. */
static bool changesSound(const UartCommand& cmd) {
    switch (cmd.cmd) {
        case CMD_SET_PARAM: case CMD_ENABLE_MODULE: case CMD_DISABLE_MODULE:
        case CMD_SET_EQ_BAND: case CMD_SET_DYNEQ_LOW_BAND: case CMD_SET_DYNEQ_HIGH_BAND: case CMD_SET_DYNEQ_THRESH:
        case CMD_SET_ISF_PRESET: case CMD_SET_ISF_BAND_PARAMS: case CMD_SET_ISF_CONFIG:
        case CMD_SET_CHAIN_ORDER: case CMD_SET_GRAPH: case CMD_LOAD_PRESET: return cmd.moduleId != MODULE_ID_MMPARAM_GAIN;
        default: return false;
    }
}

void ParamController::handleCommand(const UartCommand& cmd) {
    if (changesSound(cmd)) g_compare.touched();
    switch (cmd.cmd) {
        case CMD_ENABLE_MODULE:
            dispatchQueued(cmd);
            break;
        case CMD_DISABLE_MODULE:
            dispatchQueued(cmd);
            break;
        case CMD_SET_PARAM:
#ifdef HAS_PANEL
            if (cmd.moduleId == MODULE_ID_SUB_GAIN && cmd.dataLen && cmd.data[0] == 0) g_panel.forgetSub();
#endif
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
        // ── Effect graph and chain order: compiled here, taken over by the audio task ──
        case CMD_SET_CHAIN_ORDER:
        case CMD_GET_CHAIN_ORDER:
        case CMD_SET_GRAPH:
        case CMD_GET_GRAPH:
        case CMD_GET_BLOCKS: {
            if (_aq) _aq->fence();          // commands sent before this one: apply and acknowledge them first
            flushResults();
            const bool sub = cmd.moduleId == MODULE_ID_SUB_GAIN;     // chain order: module 0x10 = the sub chain
            if      (cmd.cmd == CMD_SET_CHAIN_ORDER) _graph.setOrder(sub, cmd.data, cmd.dataLen, *_uart);
            else if (cmd.cmd == CMD_GET_CHAIN_ORDER) _graph.reportOrder(sub, *_uart);
            else if (cmd.cmd == CMD_GET_GRAPH)       _graph.report(*_uart);
            else if (cmd.cmd == CMD_GET_BLOCKS)      _graph.reportBlocks(*_uart);
            else {
                uint8_t fresh[GRAPH_MAX_MODULES];
                const int n = _graph.setGraph(cmd.data, cmd.dataLen, *_uart, fresh);
                if (n < 0) break;
                _uart->startBatch();
                for (int i = 0; i < n; i++) sendBlock(fresh[i]);
                _graph.reportBlocks(*_uart);
                _uart->endBatch();
            }
            break;
        }
        case CMD_GET_MODULE_METER:
            if (cmd.dataLen >= 1) sendMeter(cmd.data[0]);
            break;

        case CMD_SAVE_PRESET:
            if (cmd.dataLen >= 1) {
                bool ok = _presetMgr->savePreset(cmd.data[0], *_pipeline);
                _uart->sendAck(cmd.moduleId, ok ? 0 : 1);
            }
            break;
        case CMD_LOAD_PRESET:
            if (cmd.dataLen >= 1) {
#ifdef HAS_PANEL
                bool ok = _presetMgr->loadPreset(cmd.data[0], *_pipeline, &Panel::overlay, &g_panel);
#else
                bool ok = _presetMgr->loadPreset(cmd.data[0], *_pipeline, _overlay, _overlayCtx);
#endif
                if (ok) {
                    _presetMgr->saveCurrentSlotIndex(cmd.data[0]);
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
            const uint8_t key = cmd.data[0];
            const float   v   = cmd.dataLen >= 5 ? extractFloat(&cmd.data[1]) : NAN;
            const bool battery = (key >= SYS_KEY_BATT_CELLS && key <= SYS_KEY_BATT_SHUNT) || key == SYS_KEY_BATT_LIMIT_V;
#ifdef HAS_PANEL
            if (key >= SYS_KEY_ENC_TURN && key <= SYS_KEY_TONE_DB) {
                _uart->sendAck(MODULE_ID_SYSTEM, cmd.dataLen >= 5 && g_panel.set(key, v) ? 0 : 1);
                reportSystem();
                break;
            }
#endif
            const bool ok = cmd.dataLen >= 5 && (battery ? setBattery(key, v) : g_system.set(key, v));
            if (ok && key == SYS_KEY_DEFAULTS) {
                g_btLink.defaults();
#ifdef HAS_PANEL
                g_panel.defaults();
#endif
            }
            _uart->sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
            reportSystem();
            break;
        }
        case CMD_SYS_GET:
            reportSystem();
            break;
        case CMD_SYS_TEXT_SET: {
            bool ok = cmd.dataLen >= 2 && hasBtLink() && g_btLink.setText(cmd.data[0], &cmd.data[1], cmd.dataLen - 1);
#ifdef HAS_PANEL
            ok = ok || (cmd.dataLen >= 2 && g_panel.setText(cmd.data[0], &cmd.data[1], cmd.dataLen - 1));
#endif
            _uart->sendAck(MODULE_ID_SYSTEM, ok ? 0 : 1);
            reportSystem();
            break;
        }

        case CMD_CRASH:                             // `crash` in the CLI of the app
            if (cmd.dataLen >= 1 && cmd.data[0] == 1) _uart->sendAck(MODULE_ID_SYSTEM, CrashRecord::forget() ? 0 : 1);
            CrashRecord::report(*_uart);
            break;

        case CMD_FIRMWARE_GET:
            FirmwareInfo::report(*_uart);
            break;
#ifndef ONLY_SERIAL                                 // over USB. An app at the WebSocket: DspWebServer::_processWsFrame()
        case CMD_ACCESS:
            g_access.command(Access::USB, cmd.data, cmd.dataLen, *_uart);
            break;
        case CMD_UPDATE:
            g_update.command(Access::USB, cmd.data, cmd.dataLen, *_uart);
            break;
#endif
        case CMD_INSTALL:                           // answered by SystemControl::serviceInstall()
            g_system.prepareInstall();
            break;

        // ── Sounds for switching on and off (`sound` in the CLI of the app) ──
        case CMD_SOUND:
        case CMD_SOUND_DATA:
            if (_sounds) _sounds->command(cmd, *_uart);
            else if (cmd.cmd == CMD_SOUND) _uart->sendAck(MODULE_ID_SYSTEM, 1);
            break;

        case CMD_TEST:                              // `test` in the CLI of the app
#ifdef USING_SUB_OUT
            g_test.command(cmd, *_uart, _aq, _pipeline->getSubGain().isEnabled());
#else
            g_test.command(cmd, *_uart, _aq, false);
#endif
            break;
        case CMD_COMPARE:                           // A and B in the Schematic tab of the app
            g_compare.command(cmd, *_uart, _aq, _pipeline->getSampleRate());
            break;

        // ── Bluetooth AT passthrough (`atcmd` in the CLI of the app) ────────────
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

        case CMD_GET_CORE_LOAD: {
            const uint16_t a = s_coreLoad[0], b = s_coreLoad[1];
            const uint8_t  data[4] = { (uint8_t)a, (uint8_t)(a >> 8), (uint8_t)b, (uint8_t)(b >> 8) };
            _uart->sendFrame(CMD_REPORT_CORE_LOAD, MODULE_ID_SYSTEM, data, sizeof(data));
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
// handleSetIsfCommonPresetParams
//
// Parses one ISF preset from UART and writes it to the ISF instance.
// Data layout: preset_idx(1) + thresholdDb(f32) + pregainDb(f32) = 9 bytes
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleSetIsfCommonPresetParams(const UartCommand& cmd) {
    IndexSelectableFilter* isf = block<IndexSelectableFilter>(cmd.moduleId);
    if (!isf) {
        QLOG_WARN(TAG, "SET_ISF_PRESET: unknown moduleId 0x%02X", cmd.moduleId);
        ack(cmd.moduleId, 1);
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

    QLOG_INFO(TAG, "ISF 0x%02X preset[%d] threshold=%.1f dB pregain=%.1f dB",
        cmd.moduleId, presetIdx, thresholdDb, pregainDb);

    ack(cmd.moduleId, 0);
}

void ParamController::handleSetIsfBandParams(const UartCommand& cmd) {
    IndexSelectableFilter* isf = block<IndexSelectableFilter>(cmd.moduleId);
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
    if (!eqTypeValid(cmd.data[3]) || cmd.data[3] >> 5) { ack(cmd.moduleId, 1); return; }        // no slopes in here
    params.enabled = cmd.data[2] != 0;
    eqTypeFrom(params, cmd.data[3]);
    params.f0 = (uint16_t)freq;
    params.gain = (int16_t)(gain);
    params.Q = (uint16_t)(q);
    preset.filters.setBand(bandIdx, params);

    isf->setPreset(presetIdx, preset, ISF_SET_BAND, bandIdx);

    QLOG_INFO(TAG, "SET_ISF_BANDS: ISF 0x%02X, presetIdx:%d, bandIdx:%d, f0:%.0f, gain:%.1f, Q:%.3f",
        cmd.moduleId, presetIdx, bandIdx, freq, gain, q);

    ack(cmd.moduleId, 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// handleSetIsfConfig
//
// Data layout: numPresets(1) + rmsMs(f32) + slewMs(f32) + overrideDb(f32) + lookaheadMs(f32) = 17 bytes
// overrideDb == ISF_OVERRIDE_AUTO (-9999.0) → use RMS detector
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleSetIsfConfig(const UartCommand& cmd) {
    IndexSelectableFilter* isf = block<IndexSelectableFilter>(cmd.moduleId);
    if (!isf) {
        QLOG_WARN(TAG, "SET_ISF_CONFIG: unknown moduleId 0x%02X", cmd.moduleId);
        ack(cmd.moduleId, 1);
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

    QLOG_INFO(TAG, "ISF 0x%02X config: presets=%d rms=%.1fms slew=%.1fms override=%.1fdB lookahead=%.1fms",
        cmd.moduleId, numPresets, rmsMs, slewMs, overrideDb, lookaheadMs);

    ack(cmd.moduleId, 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// handleGetIsfState
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::handleGetIsfState(const UartCommand& cmd) {
    _uart->startBatch();
    {
        Hold lock(_pipeline->graphLock());
        const IndexSelectableFilter* added = cmd.moduleId >= BLOCK_ID_ADDED ? block<IndexSelectableFilter>(cmd.moduleId) : nullptr;
        if (added) sendIsfState(*added);
        else {
            sendIsfState(_pipeline->getIsf1());
            sendIsfState(_pipeline->getIsf2());
        }
    }
    _uart->endBatch();
}

// ─────────────────────────────────────────────────────────────────────────────
// sendIsfState — push REPORT_ISF for one instance
//
// Data layout (18 bytes, all numeric values are float32):
//   [0]     instance     uint8   0=ISF1, 1=ISF2, both with module ISF_1; an added block: its ID, as in the module byte
//   [1..4]  levelDb      float32 current RMS level dB
//   [5..8]  slewIndex    float32 fractional preset index
//   [9..12] lookaheadMs  float32 lookahead time in ms
//   [13]    active_a     uint8   floor(slewIndex)
//   [14]    active_b     uint8   ceil(slewIndex)
//   [15]    num_presets  uint8
// ─────────────────────────────────────────────────────────────────────────────

static uint8_t isfInstance(uint8_t id) { return id == MODULE_ID_ISF_1 ? 0 : id == MODULE_ID_ISF_2 ? 1 : id; }

void ParamController::sendIsfState(const IndexSelectableFilter& isf) {
    const uint8_t id = isf.getModuleId();
    float levelDb     = isf.getCurrentLevelDb();
    float slewIdx     = isf.getSlewIndex();
    float lookaheadMs = isf.getLookaheadMs();

    uint8_t pkt[16];
    pkt[0] = isfInstance(id);
    packFloat(&pkt[1], levelDb);
    packFloat(&pkt[5], slewIdx);
    packFloat(&pkt[9], lookaheadMs);
    pkt[13] = (uint8_t)isf.getActiveA();
    pkt[14] = (uint8_t)isf.getActiveB();
    pkt[15] = isf.getNumPresets();

    _uart->sendFrame(CMD_REPORT_ISF, id >= BLOCK_ID_ADDED ? id : MODULE_ID_ISF_1, pkt, sizeof(pkt));
}

// ─────────────────────────────────────────────────────────────────────────────
// Reports of single blocks, built-in or added. In a batch: the wire first, then graphLock(). The other way round two tasks
// could wait for each other.
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::sendParam(uint8_t id, uint8_t param, float value) {
    uint8_t pkt[5] = { param };
    packFloat(&pkt[1], value);
    _uart->sendFrame(CMD_SET_PARAM, id, pkt, sizeof(pkt));
}

void ParamController::sendHidden(DspModule& m) {
    float v;
    for (int i = 0; getHidden(m, i, v); i++) sendParam(m.getModuleId(), (uint8_t)(PARAM_HIDDEN + i), v);
}

void ParamController::sendFilterForm(const DspModule& m) {
    if (m.hasFilters()) sendParam(m.getModuleId(), PARAM_FILTER_FORM, m.filterForm());
}

void ParamController::sendEq(uint8_t cmd, uint8_t id, const ParametricEQ& eq, uint8_t flag) {
    for (uint8_t i = 0; i < MAX_EQ_BANDS; i++) {
        // Layout: pregainDb(f32) + band(1) + enabled(1) + type(1) + freq(f32) + gainDb(f32) + Q(f32) = 19 bytes
        const EQFilterParams& b = eq.getBandParams(i);
        uint8_t pkt[19];
        packFloat(&pkt[0], (float)eq.getPregain() / 256.0f);
        pkt[4] = i | flag;
        pkt[5] = b.enabled ? 1 : 0;
        pkt[6] = eqTypeByte(b);
        packFloat(&pkt[7], (float)b.f0);
        packFloat(&pkt[11], (float)b.gain / 256.0f);
        packFloat(&pkt[15], (float)b.Q / 1024.0f);
        _uart->sendFrame(cmd, id, pkt, sizeof(pkt));
    }
}

void ParamController::sendIsfPresets(const IndexSelectableFilter& isf) {
    const uint8_t id = isf.getModuleId();
    uint8_t buf[13];
    buf[0] = isfInstance(id);
    packFloat(&buf[1], (float)isf.getRmsWindowMs());
    packFloat(&buf[5], (float)isf.getSlewMs());
    packFloat(&buf[9], (float)isf.getLookaheadMs());
    _uart->sendFrame(CMD_REPORT_ISF_CONFIG, id, buf, sizeof(buf));

    for (uint8_t p = 0; p < isf.getNumPresets(); p++) {
        const ISFPreset& preset = isf.getPreset(p);
        if (!preset.valid) continue;

        // Preset report: preset(1) + thresholdDb(f32) + pregainDb(f32) = 9 bytes
        uint8_t report_pkt[9];
        report_pkt[0] = p;
        packFloat(&report_pkt[1], (float)preset.thresholdDb / 256.0f);
        packFloat(&report_pkt[5], (float)preset.filters.getPregain() / 256.0f);
        _uart->sendFrame(CMD_REPORT_ISF_PRESET, id, report_pkt, sizeof(report_pkt));

        // Band report: presetIdx(1) + bandIdx(1) + enable(1) + type(1) + freq(f32) + gain(f32) + Q(f32) = 16 bytes
        for (int b = 0; b < MAX_EQ_BANDS; b++) {
            uint8_t band_buf[16];
            const EQFilterParams& band = preset.filters.getBandParams(b);
            band_buf[0] = p;
            band_buf[1] = b;
            band_buf[2] = band.enabled ? 1 : 0;
            band_buf[3] = eqTypeByte(band);
            packFloat(&band_buf[4], (float)band.f0);
            packFloat(&band_buf[8], (float)band.gain / 256.0f);
            packFloat(&band_buf[12], (float)band.Q / 1024.0f);
            _uart->sendFrame(CMD_REPORT_ISF_BAND_PER_PRESET, id, band_buf, sizeof(band_buf));
        }
    }
}

void ParamController::sendBlock(uint8_t id) {
    Hold lock(_pipeline->graphLock());
    DspModule* m = _pipeline->getModuleById(id);
    if (!m) return;
    switch (m->getBlockType()) {
        case BLOCK_VOLUME: {
            if (id == MODULE_ID_MMPARAM_GAIN) break;                    // belongs to the TFT menu or the encoder
            const VolumeControl& v = static_cast<const VolumeControl&>(*m);
            sendParam(id, 0, (float)v.getGainDb() / 256.0f);
            sendParam(id, 1, v.isMuted());
            sendParam(id, 2, id == MODULE_ID_SUB_GAIN ? v.isInverted() : v.isMono());
            if (id >= BLOCK_ID_ADDED) sendParam(id, 3, v.isInverted());
            break;
        }
        case BLOCK_EQ:
            sendEq(CMD_SET_EQ_BAND, id, static_cast<const ParametricEQ&>(*m));
            break;
        case BLOCK_COMPANDER: {
            const Compander& c = static_cast<const Compander&>(*m);
            sendParam(id, 0, c._knees[0].level);
            sendParam(id, 1, (float)c._ratioBelowQ88);
            sendParam(id, 2, (float)c._ratioAboveQ88);
            sendParam(id, 3, c._attackMs);
            sendParam(id, 4, c._releaseMs);
            sendParam(id, 5, (float)c._pregainQ412 / 4096.0f);
            sendParam(id, 6, c._lookaheadMs);
            sendParam(id, PARAM_COMP_RMS, c._rms);
            sendParam(id, PARAM_COMP_AVERAGE, c._averageMs);
            sendParam(id, PARAM_COMP_GAIN_ATTACK, c._gainAttackMs);
            sendParam(id, PARAM_COMP_GAIN_RELEASE, c._gainReleaseMs);
            sendParam(id, PARAM_COMP_MAKEUP, c._makeupDb);
            for (uint8_t i = 0; i < COMP_KNEES; i++) {
                const CompanderKnee& k = c._knees[i];
                const uint8_t base = (uint8_t)(PARAM_COMP_KNEE + 4 * i);
                if (i) { sendParam(id, base, k.enabled); sendParam(id, base + 1, k.level); }
                sendParam(id, base + 2, k.gain);
                sendParam(id, base + 3, k.width);
            }
            break;
        }
        case BLOCK_EXCITER: {
            const Exciter& e = static_cast<const Exciter&>(*m);
            sendParam(id, 0, (float)e._fCut);
            sendParam(id, 1, (float)e._dry);
            sendParam(id, 2, (float)e._wet);
            sendParam(id, 3, e.getOversampling() ? 1.0f : 0.0f);
            break;
        }
        case BLOCK_DYNAMIC_BASS: {
            const DynamicBass& b = static_cast<const DynamicBass&>(*m);
            sendParam(id, 0, (float)b.getCutoffFreq());
            sendParam(id, 1, (float)b.getGainBoost() / 100.0f);
            sendParam(id, 2, b.getEnhanced());
            sendParam(id, 3, (float)b.getBoostFullThresh() / 100.0f);
            sendParam(id, 4, (float)b.getNeutralThresh() / 100.0f);
            sendParam(id, 5, (float)b.getClipFullThresh() / 100.0f);
            sendParam(id, 6, (float)b.getClipAttack());
            sendParam(id, 7, (float)b.getClipRelease());
            sendParam(id, 8, b._lookaheadMs);
            break;
        }
        case BLOCK_BASS_ENHANCER: {
            const BassEnhancer& b = static_cast<const BassEnhancer&>(*m);
            sendParam(id, 0, (float)b.getStrength());
            sendParam(id, 1, (float)b.getLowPass());
            sendParam(id, 2, (float)b.getHighPass());
            sendParam(id, 3, (float)b.getHarmonics());
            sendParam(id, 4, (float)b.getCrossover());
            sendParam(id, 5, (float)b.getBalance());
            sendParam(id, 6, b.getLookahead());
            break;
        }
        case BLOCK_DC_BLOCKER:
            sendParam(id, 0, static_cast<const DcBlocker&>(*m).getFreq());
            break;
        case BLOCK_LIMITER: {
            const Limiter& l = static_cast<const Limiter&>(*m);
            sendParam(id, 0, l.getCeiling());
            sendParam(id, 1, l.getRelease());
            sendParam(id, 2, l.getLookahead());
            sendParam(id, 3, l.getBatteryCut());
            break;
        }
        case BLOCK_DELAY:
            for (uint8_t ch = 0; ch < 2; ch++) sendParam(id, ch, static_cast<const Delay&>(*m).getDelay(ch));
            break;
        case BLOCK_CROSSOVER: {
            const Crossover& c = static_cast<const Crossover&>(*m);
            sendParam(id, 0, (float)c.getWays());
            sendParam(id, 1, (float)c.getLink());
            for (uint8_t e = 0; e < XOVER_EDGES; e++) { sendParam(id, 2 + e, (float)c.getFreq(e)); sendParam(id, 6 + e, (float)c.getFilter(e)); }
            for (uint8_t b = 0; b < XOVER_BANDS; b++) { sendParam(id, 10 + b, c.getGain(b)); sendParam(id, 13 + b, (float)c.getInvert(b)); }
            break;
        }
        case BLOCK_LOUDNESS: {
            const Loudness& l = static_cast<const Loudness&>(*m);
            sendParam(id, 0, (float)l.getStrength());
            sendParam(id, 1, l.getFullScale());
            sendParam(id, 2, l.getReference());
            sendParam(id, 3, l.getMaxBoost());
            break;
        }
        case BLOCK_LEVELER: {
            const Leveler& l = static_cast<const Leveler&>(*m);
            sendParam(id, 0, l.getTarget());
            sendParam(id, 1, l.getMaxBoost());
            sendParam(id, 2, l.getMaxCut());
            sendParam(id, 3, l.getTime());
            break;
        }
        case BLOCK_STEREO_WIDTH: {
            const StereoWidth& w = static_cast<const StereoWidth&>(*m);
            sendParam(id, 0, (float)w.getWidth());
            sendParam(id, 1, (float)w.getMonoBass());
            sendParam(id, 2, (float)w.getStrength());
            sendParam(id, 3, (float)w.getSpacing());
            sendParam(id, 4, (float)w.getDistance());
            break;
        }
        case BLOCK_DRC: {
            const DRC& d = static_cast<const DRC&>(*m);
            sendParam(id, 0, (float)d._mode);
            sendParam(id, 1, (float)d._cfType);
            sendParam(id, 2, (float)d._fc[0]);
            sendParam(id, 3, (float)d._qLp);
            sendParam(id, 4, (float)d._fc[1]);
            sendParam(id, 5, (float)d._qHp);
            for (uint8_t b = 0; b < DRC_MAX_BANDS; b++) {
                const uint8_t base = (uint8_t)(0x20 + 8 * b);
                sendParam(id, base + 0, d._bands[b].thresholdDb);
                sendParam(id, base + 1, (float)d._bands[b].ratioX100 / 100.0f);
                sendParam(id, base + 2, (float)d._bands[b].attackMs);
                sendParam(id, base + 3, (float)d._bands[b].releaseMs);
                sendParam(id, base + 4, d._bands[b].pregainIn);
                sendParam(id, base + 5, d._bands[b].lookaheadMs);
            }
            break;
        }
        case BLOCK_LEFTRIGHT_EQ: {
            LeftRightEQ& e = *block<LeftRightEQ>(id);
            sendEq(CMD_SET_EQ_BAND, id, e.getEqLeft());
            sendEq(CMD_SET_EQ_BAND, id, e.getEqRight(), 0x80);
            break;
        }
        case BLOCK_DYNAMIC_EQ: {
            const DynamicEQ& d = static_cast<const DynamicEQ&>(*m);
            uint8_t pkt[24];
            packFloat(&pkt[0], (float)d._lowThreshDb / 100.0f);
            packFloat(&pkt[4], (float)d._normalThreshDb / 100.0f);
            packFloat(&pkt[8], (float)d._highThreshDb / 100.0f);
            packFloat(&pkt[12], (float)d._attackMs);
            packFloat(&pkt[16], (float)d._releaseMs);
            packFloat(&pkt[20], d._lookaheadMs);
            _uart->sendFrame(CMD_SET_DYNEQ_THRESH, id, pkt, sizeof(pkt));
            sendEq(CMD_SET_DYNEQ_LOW_BAND, id, d._eqLow);
            sendEq(CMD_SET_DYNEQ_HIGH_BAND, id, d._eqHigh);
            break;
        }
        case BLOCK_ISF:
            sendIsfPresets(static_cast<const IndexSelectableFilter&>(*m));
            sendIsfState(static_cast<const IndexSelectableFilter&>(*m));
            break;
    }
    sendHidden(*m);
    sendFilterForm(*m);
}

/** Live values of a block that runs; no answer for one that does not. */
void ParamController::sendMeter(uint8_t id) {
    uint8_t  d[16], cmd = 0;
    uint16_t n = 0;
    auto put = [&](float v) { packFloat(&d[n], v); n += 4; };
    {
        Hold lock(_pipeline->graphLock());
        const DspModule* m = _pipeline->getModuleById(id);
        if (!m || !_pipeline->runs(*m)) return;
        switch (m->getBlockType()) {
            case BLOCK_DYNAMIC_BASS: {
                const DynamicBass& b = static_cast<const DynamicBass&>(*m);
                cmd = CMD_REPORT_DYNBASS;
                put(b.getEnergyDb());
                put(b.getAlpha());
                break;
            }
            case BLOCK_DYNAMIC_EQ: {
                const DynamicEQ& e = static_cast<const DynamicEQ&>(*m);
                cmd = CMD_REPORT_DYNEQ;
                put(e.getEnergyDb());
                put(e.getAlphaLow());
                put(e.getAlphaHigh());
                break;
            }
            case BLOCK_COMPANDER: {
                const Compander& c = static_cast<const Compander&>(*m);
                cmd = CMD_REPORT_COMPANDER;
                put(c.getEnvLinear());
                put(c.getGainDb());
                break;
            }
            case BLOCK_BASS_ENHANCER: {
                const BassEnhancer& b = static_cast<const BassEnhancer&>(*m);
                cmd = CMD_REPORT_BASSENH;
                put(b.getLevelDb());
                put(b.getBoostDb());
                break;
            }
            case BLOCK_LIMITER: {
                const Limiter& l = static_cast<const Limiter&>(*m);
                cmd = CMD_REPORT_LIMITER;
                put(l.getLevelDb());
                put(l.getGainDb());
                break;
            }
            case BLOCK_LOUDNESS: {
                const Loudness& l = static_cast<const Loudness&>(*m);
                cmd = CMD_REPORT_LOUDNESS;
                put(l.getMomentary());
                put(l.getShortTerm());
                put(l.getIntegrated());
                put(l.getBoostDb());
                break;
            }
            case BLOCK_LEVELER: {
                const Leveler& l = static_cast<const Leveler&>(*m);
                cmd = CMD_REPORT_LEVELER;
                put(l.getLevel());
                put(l.getGainDb());
                break;
            }
            case BLOCK_DRC:             // bands 0 (low), 1 (mid), 2 (high), 3
                cmd = CMD_REPORT_DRC;
                for (uint8_t b = 0; b < 4; b++) put(static_cast<const DRC&>(*m).getBandGainDb(b));
                break;
            default: return;
        }
    }
    _uart->sendFrame(cmd, id, d, n);
}

// ─────────────────────────────────────────────────────────────────────────────
// handleGetAllState — send full DSP state snapshot to UI
// ─────────────────────────────────────────────────────────────────────────────

void ParamController::tellBlock(uint8_t id) {
    _uart->startBatch();
    sendBlock(id);
    _uart->endBatch();
}

void ParamController::tellState() {
    UartCommand c = {};
    c.cmd = CMD_GET_ALL_STATE;
    handleGetAllState(c);
}

void ParamController::handleGetAllState(const UartCommand& cmd) {
    // Report what the modules really hold: wait until queued changes were applied,
    // and send their acks first so the app sees them before the state dump.
    if (_aq) _aq->fence();
    flushResults();

    _uart->startBatch();
    uint8_t pkt[20];

    // Built-in blocks, whether they are in the graph or not
    IndexSelectableFilter* isf[2] = { &_pipeline->getIsf1(), &_pipeline->getIsf2() };
    for (const IndexSelectableFilter* f : isf) sendIsfPresets(*f);
    for (IndexSelectableFilter* f : isf) { sendIsfState(*f); sendHidden(*f); sendFilterForm(*f); }
    static const uint8_t BUILT_IN[] = {
        MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN, MODULE_ID_COMPANDER, MODULE_ID_EXCITER, MODULE_ID_DYNAMIC_BASS,
        MODULE_ID_DRC, MODULE_ID_PRE_EQ, MODULE_ID_EQ_DSP_1, MODULE_ID_EQ_DSP_2, MODULE_ID_LEFTRIGHT_EQ, MODULE_ID_DYNAMIC_EQ,
#ifdef USING_SUB_OUT
        // The app shows the "Sub Out" tab once it receives these frames
        MODULE_ID_SUB_DYNAMIC_BASS, MODULE_ID_SUB_EQ, MODULE_ID_SUB_DYNAMIC_EQ, MODULE_ID_SUB_DRC, MODULE_ID_SUB_GAIN,
#endif
    };
    for (uint8_t id : BUILT_IN) sendBlock(id);

#ifdef USING_SUB_OUT
    {
        // Sub enable mask (1 byte): bit0 = sub output (SubGain), bit1 = DynBass, bit2 = EQ, bit3 = DynEQ, bit4 = DRC, bit6 = ISF 2 (module ID 0x0C, its ISF frames are sent with the other ISF reports above).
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
    reportSystem();
    if (_sounds) _sounds->report(*_uart);
    g_test.report(*_uart);
    g_compare.report(*_uart);
    if (CrashRecord::text()[0]) CrashRecord::report(*_uart);
    FirmwareInfo::report(*_uart);
#ifndef ONLY_SERIAL
    g_access.report(*_uart);
    g_update.report(*_uart);
#endif

    _graph.report(*_uart);
    _graph.reportOrder(false, *_uart);
#ifdef USING_SUB_OUT
    _graph.reportOrder(true, *_uart);
#endif

    // Added blocks, after the graph: it says what they are
    uint8_t added[GRAPH_MAX_MODULES];
    size_t  nAdded = 0;
    {
        Hold lock(_pipeline->graphLock());
        const DspGraph* g = _pipeline->getGraph();
        for (size_t i = 0; g && i < g->nNodes; i++)
            if (g->node[i].id >= BLOCK_ID_ADDED && g->node[i].id < BLOCK_ID_PORT && nAdded < GRAPH_MAX_MODULES) added[nAdded++] = g->node[i].id;
    }
    for (size_t i = 0; i < nAdded; i++) sendBlock(added[i]);
    _graph.reportBlocks(*_uart);

#ifdef USING_AT_COMMAND_FOR_BT
    BtAt::reportCapability(*_uart);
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
    eqTypeFrom(params, type);
    params.f0      = (uint16_t)freq;
    params.gain    = (int16_t)(gainDb);
    params.Q       = (uint16_t)(q);

    DspModule*    m  = _pipeline->getModuleById(cmd.moduleId);
    ParametricEQ* eq = nullptr;
    uint8_t realBand = bandIdx;
    switch (m ? m->getBlockType() : 0) {
        case BLOCK_EQ:
            eq = static_cast<ParametricEQ*>(m);
            break;
        case BLOCK_LEFTRIGHT_EQ:            // bit 7 of the band: the right EQ
            eq = (bandIdx & 0x80) ? &static_cast<LeftRightEQ*>(m)->getEqRight() : &static_cast<LeftRightEQ*>(m)->getEqLeft();
            realBand = bandIdx & 0x7F;
            break;
        case BLOCK_DYNAMIC_EQ:
            if (cmd.cmd == CMD_SET_DYNEQ_LOW_BAND)       eq = &static_cast<DynamicEQ*>(m)->getEqLow();
            else if (cmd.cmd == CMD_SET_DYNEQ_HIGH_BAND) eq = &static_cast<DynamicEQ*>(m)->getEqHigh();
            break;
    }
    if (!eq) { ack(cmd.moduleId, 1); return; }
    eq->setPregain((int16_t)(pregainDb * 256.0f));
    if (realBand >= MAX_EQ_BANDS || !eqTypeValid(type) || !eq->hasRoom(realBand, params.slope)) { ack(cmd.moduleId, 1); return; }
    eq->setBand(realBand, params);
    QLOG_INFO(TAG, "PARAMETRIC_EQ: block 0x%02X pregain:%.1f dB, bandIdx:%d, type:%d, freq:%.0f Hz, gain:%.1f dB, Q:%.3f",
        cmd.moduleId, pregainDb, bandIdx, params.type, freq, DB_Q8_TO_FLOAT(gainDb), Q_Q610_TO_FLOAT(q));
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
    
    DynamicEQ* deqp = block<DynamicEQ>(cmd.moduleId);
    if (!deqp) { ack(cmd.moduleId, 1); return; }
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

    if (cmd.moduleId >= BLOCK_ID_PORT) {                            // input of a mixer: MIX_* + its number
        ack(cmd.moduleId, _pipeline->setMixerInput(cmd.moduleId, paramId & 0x0F, paramId & 0xF0, fValue) ? 0 : 1);
        return;
    }
    DspModule* m = _pipeline->getModuleById(cmd.moduleId);
    if (cmd.moduleId == MODULE_ID_MMPARAM_GAIN) m = nullptr;        // belongs to the TFT menu
    if (paramId == PARAM_FILTER_FORM) {
        const bool ok = m && m->hasFilters() && (fValue == 0.0f || fValue == 1.0f);         // FilterForm
        if (ok) m->setFilterForm((uint8_t)iValue);
        ack(cmd.moduleId, ok ? 0 : 1);
        return;
    }
    if (paramId >= PARAM_HIDDEN) {
        Compander* c = m && m->getBlockType() == BLOCK_COMPANDER ? static_cast<Compander*>(m) : nullptr;
        const float was = c ? c->gainNow() : 0.0f;
        const bool  ok  = m && setHidden(*m, paramId - PARAM_HIDDEN, fValue);
        if (c) c->glideFrom(was);
        ack(cmd.moduleId, ok ? 0 : 1);
        return;
    }
    switch (m ? m->getBlockType() : 0) {
        case BLOCK_VOLUME: {
            VolumeControl& v = static_cast<VolumeControl&>(*m);
            const bool sub = cmd.moduleId == MODULE_ID_SUB_GAIN, added = cmd.moduleId >= BLOCK_ID_ADDED;
            if (paramId == 0) v.setGainDb((int16_t)(fValue * 256.0f)); // dB → Q8.8
            else if (paramId == 1) v.setMute(iValue != 0);
            else if (paramId == (sub ? 2 : 3) && (sub || added)) v.setInvert(iValue != 0);
            else if (paramId == 2) v.setMono(iValue != 0);
            break;
        }
        case BLOCK_COMPANDER: {
            Compander& c = static_cast<Compander&>(*m);
            const float was = c.gainNow();
            const int   knee = (paramId - PARAM_COMP_KNEE) >> 2;
            if (paramId >= PARAM_COMP_KNEE && knee < COMP_KNEES) {
                CompanderKnee k = c.getKnee(knee);
                switch (paramId & 3) {
                    case 0:  k.enabled = iValue != 0; break;
                    case 1:  k.level = fValue; break;
                    case 2:  k.gain  = fValue; break;
                    default: k.width = fValue; break;
                }
                if (knee == 0 && (paramId & 3) < 2) { ack(cmd.moduleId, 1); return; }      // see uart_protocol.h
                c.setKnee(knee, k);
            }
            switch (paramId) {
                case 0: c.setThreshold(fValue); break; // dB
                case 1: c.setRatioBelow((int16_t)(fValue)); break;
                case 2: c.setRatioAbove((int16_t)(fValue)); break;
                case 3: c.setAttackTime(fValue);  break;
                case 4: c.setReleaseTime(fValue); break;
                case 5: c.setPregain((int16_t)(fValue * 4096.0f)); break; // dB → Q4.12
                case 6: c.setLookahead(fValue); break; // ms direct
                case PARAM_COMP_RMS:          c.setRms(iValue != 0);     break;
                case PARAM_COMP_AVERAGE:      c.setAverageTime(fValue);  break;
                case PARAM_COMP_GAIN_ATTACK:  c.setGainAttack(fValue);   break;
                case PARAM_COMP_GAIN_RELEASE: c.setGainRelease(fValue);  break;
                case PARAM_COMP_MAKEUP:       c.setMakeup(fValue);       break;
            }
            c.glideFrom(was);
            break;
        }
        case BLOCK_EXCITER: {
            Exciter& e = static_cast<Exciter&>(*m);
            switch (paramId) {
                case 0: e.setCutoffFreq(iValue); break;
                case 1: e.setDry(iValue);        break;
                case 2: e.setWet(iValue);        break;
                case 3: e.setOversampling(iValue != 0); break;
            }
            break;
        }
        case BLOCK_DYNAMIC_BASS: {
            DynamicBass& b = static_cast<DynamicBass&>(*m);
            switch (paramId) {
                case 0: b.setCutoffFreq(iValue);         break;
                case 1: b.setGainBoost((int32_t)(fValue * 100.0f)); break; // dB → ×100
                case 2: b.setEnhanced(iValue);           break;
                case 3: b.setBoostFullThreshold((int32_t)(fValue * 100.0f)); break; // dB → ×100
                case 4: b.setNeutralThreshold((int32_t)(fValue * 100.0f));   break; // dB → ×100
                case 5: b.setClipFullThreshold((int32_t)(fValue * 100.0f));  break; // dB → ×100
                case 6: b.setClipAttack(iValue);          break;
                case 7: b.setClipRelease(iValue);         break;
                case 8: b.setLookahead(fValue); break; // ms direct
            }
            break;
        }
        case BLOCK_BASS_ENHANCER: {
            BassEnhancer& b = static_cast<BassEnhancer&>(*m);
            switch (paramId) {
                case 0: b.setStrength(iValue);  break; // %
                case 1: b.setLowPass(iValue);   break; // Hz
                case 2: b.setHighPass(iValue);  break; // Hz
                case 3: b.setHarmonics(iValue); break; // %
                case 4: b.setCrossover(iValue); break; // Hz
                case 5: b.setBalance(iValue);   break; // %
                case 6: b.setLookahead(fValue); break; // ms
            }
            break;
        }
        case BLOCK_DC_BLOCKER:
            if (paramId == 0) static_cast<DcBlocker&>(*m).setFreq(fValue);      // Hz
            break;
        case BLOCK_LIMITER: {
            Limiter& l = static_cast<Limiter&>(*m);
            switch (paramId) {
                case 0: l.setCeiling(fValue);   break; // dBTP
                case 1: l.setRelease(fValue);   break; // ms
                case 2: l.setLookahead(fValue); break; // ms
                case 3: l.setBatteryCut(fValue); break; // dB
            }
            break;
        }
        case BLOCK_DELAY:
            if (paramId < 2) static_cast<Delay&>(*m).setDelay(paramId, fValue);   // ms, left and right
            break;
        case BLOCK_CROSSOVER: {
            Crossover& c = static_cast<Crossover&>(*m);
            if (paramId == 0)      c.setWays(iValue);                           // 2 or 3
            else if (paramId == 1) c.setLink(iValue);                           // 0, 1
            else if (paramId < 6)  c.setFreq(paramId - 2, iValue);              // Hz, edge 0 to 3
            else if (paramId < 10) c.setFilter(paramId - 6, iValue);            // XoverFilter
            else if (paramId < 13) c.setGain(paramId - 10, fValue);             // dB, low, mid, high
            else if (paramId < 16) c.setInvert(paramId - 13, iValue);           // 0, 1
            break;
        }
        case BLOCK_LOUDNESS: {
            Loudness& l = static_cast<Loudness&>(*m);
            switch (paramId) {
                case 0: l.setStrength(iValue);  break; // %
                case 1: l.setFullScale(fValue); break; // dB SPL at 0 LUFS
                case 2: l.setReference(fValue); break; // phon
                case 3: l.setMaxBoost(fValue);  break; // dB
            }
            break;
        }
        case BLOCK_LEVELER: {
            Leveler& l = static_cast<Leveler&>(*m);
            switch (paramId) {
                case 0: l.setTarget(fValue);   break; // LUFS
                case 1: l.setMaxBoost(fValue); break; // dB
                case 2: l.setMaxCut(fValue);   break; // dB
                case 3: l.setTime(fValue);     break; // s
            }
            break;
        }
        case BLOCK_STEREO_WIDTH: {
            StereoWidth& w = static_cast<StereoWidth&>(*m);
            switch (paramId) {
                case 0: w.setWidth(iValue);    break; // %
                case 1: w.setMonoBass(iValue); break; // Hz, 0 = off
                case 2: w.setStrength(iValue); break; // 3D, %
                case 3: w.setSpacing(iValue);  break; // cm
                case 4: w.setDistance(iValue); break; // cm
            }
            break;
        }
        case BLOCK_DRC: {
            DRC& drc = static_cast<DRC&>(*m);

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

bool ParamController::setBattery(uint8_t key, float v) {
    if (!_batteryMgr || !_batteryMgr->isPresent()) return false;
    BatteryConfig cfg = _batteryMgr->config();
    const auto in = [v](float lo, float hi) { return v >= lo && v <= hi; };     // false for NaN
    if      (key == SYS_KEY_BATT_CELLS && in(1.0f, 6.0f))       cfg.cellS     = (uint8_t)v;
    else if (key == SYS_KEY_BATT_MAH   && in(100.0f, 20000.0f)) cfg.cellMah   = (uint32_t)v;
    else if (key == SYS_KEY_BATT_SHUNT && in(1.0f, 1000.0f))    cfg.shuntMOhm = (uint32_t)v;
    else if (key == SYS_KEY_BATT_LIMIT_V && in(3.599f, 4.201f)) cfg.limitMv   = (uint16_t)lroundf(v * 1000.0f);
    else return false;
    _batteryMgr->setConfig(cfg);
    return true;
}

/** The device can ask the Bluetooth module for the connected device, and has room for the sounds that need it. */
bool ParamController::hasBtLink() const {
#ifdef USING_AT_COMMAND_FOR_BT
    return _sounds != nullptr;
#else
    return false;
#endif
}

void ParamController::reportSystem() {
    g_system.report(*_uart);
    if (hasBtLink()) g_btLink.report(*_uart);
#ifdef HAS_PANEL
    g_panel.report(*_uart);
#endif
    if (!_batteryMgr || !_batteryMgr->isPresent()) return;
    const BatteryConfig cfg = _batteryMgr->config();
    const struct { uint8_t key; float value; } values[] = { { SYS_KEY_BATT_CELLS, (float)cfg.cellS }, { SYS_KEY_BATT_MAH, (float)cfg.cellMah }, { SYS_KEY_BATT_SHUNT, (float)cfg.shuntMOhm },
        { SYS_KEY_BATT_LIMIT_V, cfg.limitV() }, { SYS_KEY_BATT_LIMIT, roundf(100.0f * _batteryMgr->limitPart()) } };
    for (const auto& v : values) {
        uint8_t pkt[5] = { v.key };
        packFloat(&pkt[1], v.value);
        _uart->sendFrame(CMD_SYS_REPORT, MODULE_ID_SYSTEM, pkt, sizeof(pkt));
    }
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
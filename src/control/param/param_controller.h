/**
 * @file param_controller.h
 * @brief Parameter dispatcher — routes UART commands to DSP modules
 */

#ifndef PARAM_CONTROLLER_H
#define PARAM_CONTROLLER_H

#include <atomic>
#include "../../audio/audio_io.h"
#include "../../effects/dsp_pipeline.h"
#include "preset_manager.h"
#include "../../utils/audio_cmd_queue.h"
#include "../uart_protocol.h"
#include "../graph_control.h"
#include "../wifi/wifi_manager.h"
#include "../display/battery_monitor.h"
#include "../../audio/sound_player.h"
#include "../../audio/compare.h"
#include "../../audio/test_signal.h"

extern volatile uint16_t s_cpu_usage;
extern volatile uint16_t s_coreLoad[2];      // see CMD_REPORT_CORE_LOAD
extern volatile uint8_t  s_heapPct;
extern volatile uint32_t s_fs;

class ParamController {
public:
    void init(DspPipeline* pipeline,
              UartProtocol* uart, PresetManager* presetMgr,
              WiFiManager* wifiMgr = nullptr);

    /** Wire up the WiFi manager instance so CMD_WIFI_* commands can be handled. */
    void setWifiManager(WiFiManager* wifiMgr);

    /** Wire up the battery monitor instance so CMD_GET_BATTERY_STATUS can report on it. */
    void setSounds(SoundPlayer* s) { _sounds = s; }      // only if the device has room for them
    void setBatteryMonitor(BatteryMonitor* batteryMgr);
    /** Laid over every preset that a command loads: volume and tone of the TFT menu. */
    void setOverlay(PresetPostApplyFn post, void* ctx) { _overlay = post; _overlayCtx = ctx; }

    /** Call from the control task loop to poll for UART commands. */
    void handleCommand(const UartCommand& cmd);

    void pollWifiStatus();

    /** Route module-mutating commands through the Core0->audio-task queue. */
    void setAudioQueue(AudioCmdQueue* q) { _aq = q; _graph.init(_pipeline, q); }     // after init()

    /** Send acks/errors produced by commands that ran on the audio task. Call from the Core 0 control loop. */
    void flushResults();

    /** Core 0: the device changed something by itself, show it in the app. */
    void tellBlock(uint8_t id);
    void tellState();                   // everything, like the answer to GET_ALL_STATE
    void reportSystem();                // system settings, with those of the battery monitor if there is one

private:
    // ── Core0 -> audio task plumbing ──────────────────────────────────────────
    AudioCmdQueue* _aq = nullptr;
    void dispatchQueued(const UartCommand& cmd);          // Core 0: copy into queue (or apply inline when idle)
    void applyQueued(const UartCommand& cmd);             // audio task: runs the real handler
    static void applyThunk(void* ctx, const uint8_t* payload, uint16_t len);
    bool onAudio() const { return _aq && _aq->inApply(); }
    void ack(uint8_t moduleId, uint8_t status);           // direct on Core 0, deferred when on audio task
    void err(uint8_t errorCode);

    struct Result { uint8_t moduleId; uint8_t code; uint8_t isError; };
    static constexpr uint16_t RES_N = 64;
    Result                _res[RES_N];
    std::atomic<uint32_t> _resHead{0};   // consumer (flushResults)
    std::atomic<uint32_t> _resTail{0};   // producer (whoever applies; serialised by the queue drain lock)
    std::atomic<uint32_t> _flushing{0};
    volatile uint32_t     _resDropped = 0;
    void pushResult(uint8_t moduleId, uint8_t code, uint8_t isError);

    DspPipeline*   _pipeline;
    UartProtocol*  _uart;
    PresetManager* _presetMgr;
    WiFiManager*   _wifiMgr = nullptr;
    BatteryMonitor* _batteryMgr = nullptr;
    SoundPlayer*    _sounds = nullptr;
    PresetPostApplyFn _overlay = nullptr;
    void*           _overlayCtx = nullptr;
    GraphControl    _graph;

    // ── Existing handlers ─────────────────────────────────────────────────────
    void handleEnableDisable(const UartCommand& cmd, bool enable);
    void handleSetParam(const UartCommand& cmd);
    void handleSetEqBand(const UartCommand& cmd);
    void handleSetDynEqThresholds(const UartCommand& cmd);
    void handleGetAllState(const UartCommand& cmd);
    void handleWifiScan(const UartCommand& cmd);
    void handleWifiSetSTA(const UartCommand& cmd);
    void handleWifiSetAP(const UartCommand& cmd);
    void handleWifiGetStatus(const UartCommand& cmd);

    // ── WiFi config view/edit (view SSID+pass, change root AP, forget STA) ────
    void handleWifiGetConfig(const UartCommand& cmd);
    void handleWifiSetApConfig(const UartCommand& cmd);
    void handleWifiClearSta(const UartCommand& cmd);

    // ── Battery ────────────────────────────────────────────────────────────────
    void handleGetBatteryStatus(const UartCommand& cmd);
    bool setBattery(uint8_t key, float v);      // SYS_KEY_BATT_...; false: no INA226, or out of range
    bool hasBtLink() const;

    // ── ISF handlers ──────────────────────────────────────────────────────────

    /**
     * CMD_SET_ISF_PRESET — write one preset slot to an ISF instance.
     *
     * Data layout:
     *   [0]     preset_index (uint8)   0..ISF_MAX_PRESETS-1
     *   [1..2]  threshold_q88 (int16)  RMS threshold dB in Q8.8
     *   [3..4]  pregain_q88   (int16)  pregain dB in Q8.8
     *   [5]     num_bands     (uint8)  0..ISF_MAX_BANDS
     *   [6+N*8] bands:
     *     [0]   enabled (uint8, 0/1)
     *     [1]   type    (uint8, EQFilterType)
     *     [2..3] freq   (uint16 LE, Hz)
     *     [4..5] gain   (int16 LE, Q8.8 dB)
     *     [6..7] Q      (uint16 LE, Q6.10)
     *
     * moduleId selects the block: MODULE_ID_ISF_1, MODULE_ID_ISF_2 or an added ISF
     */
    void handleSetIsfCommonPresetParams(const UartCommand& cmd);
    void handleSetIsfBandParams(const UartCommand& cmd);

    /**
     * CMD_SET_ISF_CONFIG — configure RMS window, slew rate, num presets.
     *
     * Data layout:
     *   [0]     num_presets  (uint8)   1..ISF_MAX_PRESETS
     *   [1..2]  rms_ms       (int16)   RMS window in ms
     *   [3..4]  slew_ms      (int16)   slew time per index step in ms
     *   [5..6]  override_q88 (int16)   level override dB in Q8.8;
     *                                  -32768 = auto (use RMS)
     */
    void handleSetIsfConfig(const UartCommand& cmd);

    /**
     * CMD_GET_ISF_STATE — REPORT_ISF of an added ISF when the module byte is its ID, otherwise of both built-in ones.
     */
    void handleGetIsfState(const UartCommand& cmd);

    // ── Reports of one block ──────────────────────────────────────────────────
    /** The parameters of a block, as in the state dump; nothing when it is gone. Only between startBatch() and endBatch(). */
    void sendBlock(uint8_t id);
    void sendParam(uint8_t id, uint8_t param, float value);
    void sendFilterForm(const DspModule& m);
    void sendHidden(DspModule& m);         // parameters that only the CLI shows
    void sendEq(uint8_t cmd, uint8_t id, const ParametricEQ& eq, uint8_t flag = 0);     // flag: added to the band index
    void sendIsfPresets(const IndexSelectableFilter& isf);
    void sendIsfState(const IndexSelectableFilter& isf);
    void sendMeter(uint8_t id);

    // ── Utilities ─────────────────────────────────────────────────────────────
    static int32_t extractInt32(const uint8_t* data);
    static int16_t extractInt16(const uint8_t* data);
    static uint16_t extractUint16(const uint8_t* data);
    
    /** Extract IEEE-754 float32 from 4 bytes, little-endian. */
    static float extractFloat(const uint8_t* data);
    
    /** Pack IEEE-754 float32 into 4 bytes, little-endian. */
    static void packFloat(uint8_t* dest, float value);

    /** The block with this ID if it is a T, otherwise nullptr. */
    template <class T> T* block(uint8_t id) const {
        DspModule* m = _pipeline->getModuleById(id);
        return m && m->getBlockType() == T::BLOCK_TYPE ? static_cast<T*>(m) : nullptr;
    }
};

#endif // PARAM_CONTROLLER_H
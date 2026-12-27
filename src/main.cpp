/**
 * @file main.cpp
 * @brief ESP32 DSP Core - Main entry point
 *
 * System architecture:
 *   Core 1 (Priority 24): Audio Task   — I2S read → DSP pipeline → I2S write
 *   Core 0 (Priority  5): Sync Task    — PCNT clock monitor (AudioSync)
 *   Core 0 (Priority  5): Control Task — UART command parsing → parameter updates
 *   Serial (USB):          Debug output
 *
 * Pipeline order:
 *   INPUT → Compander → Exciter → DynamicEQ → ISF EQ 1 → ISF EQ 2 → EQ1 → EQ2 → LeftRightEQ → DRC → Volume → OUTPUT
 */

#include <Arduino.h>

#include "config.h"
#include "pin_config.h"
#include "dsp_types.h"

#include "audio/audio_io.h"
#include "audio/audio_sync.h"
#include "effects/dsp_pipeline.h"
#include "effects/dsp_split.h"
#include "control/uart_protocol.h"
#include "control/bt_at.h"
#include "control/log_stream.h"
#include "control/system_control.h"
#include "control/param/param_controller.h"
#include "control/param/preset_manager.h"
#include "control/param/settings_manager.h"
#include "control/wifi/wifi_manager.h"
#include "control/wifi/web_server.h"
#include "control/display/display.h"
#include "control/display/encoder.h"
#include "control/display/battery_monitor.h"
#include "utils/status_led.h"
#include "utils/audio_cmd_queue.h"
#include "utils/debug_log.h"

// ============================================================================
// Global Objects (static allocation — no heap)
// ============================================================================

// Core 0 -> audio task command queue (see utils/audio_cmd_queue.h)
AudioCmdQueue g_audioCmdQ;

static DspPipeline     g_pipeline;
static AudioIO         g_audioIO;
static AudioSync       g_audioSync;
static UartProtocol    g_uart;
static ParamController g_paramCtrl;
static PresetManager   g_presetMgr;
static SettingsManager g_settingsMgr;
static WiFiManager     g_wifiMgr;
static DspWebServer    g_webServer;
static StatusLED       g_statusLED;
static Display         g_display;
static Encoder         g_encoder;
static BatteryMonitor  g_battery;

// Audio processing buffer (16-byte aligned for SIMD)
static float __attribute__((aligned(16))) g_audioBuf[DSP_FRAME_SAMPLES];
#if DSP_DUAL_CORE
static DspSplit g_split;   // main chain split over both cores (effects/dsp_split.h); unused if begin() fails
#endif

// Task handles
static TaskHandle_t g_audioTaskHandle   = NULL;
static TaskHandle_t g_controlTaskHandle = NULL;
static TaskHandle_t g_syncTaskHandle    = NULL;
static TaskHandle_t g_displayTaskHandle = NULL;

// Current sample rate — updated by AudioSync callback, read by controlTask
static volatile uint32_t g_currentSampleRate = DSP_SAMPLE_RATE_DEFAULT;
static volatile uint32_t g_lastReinitSampleRate = 0;

// Pipeline state — audioTask checks this each iteration
// A flag plus an acknowledge (g_audioParked) rather than a mutex, to avoid
// priority inversion between the high-priority audio task and the sync callback.
static volatile bool g_pipelineReady = false;
static volatile bool g_audioParked   = false;   // set by audioTask while it waits at the top of its loop

// Check User execute save parameter
volatile bool g_inNvsSaving = false;

// Clock Absent check flag
static volatile bool g_isclockabsent = false;

// Performance monitoring
static volatile uint32_t g_lastFrameUs = 0;
static volatile uint32_t g_maxFrameUs  = 0;

// Setting

volatile bool g_usingWifi = true;

// Shutdown Mechanism
#include "esp_timer.h"

static esp_timer_handle_t   g_autoShutdownTimerHandle = NULL;
volatile bool               g_shutdownButtonIsHolding = false;
volatile uint32_t           g_shutdownCountdown = 0;
volatile bool               g_softLatchPinIsAvailable = (POWER_PIN_OUT != -1 && POWER_PIN_OFF != -1);

volatile bool     g_userShutdownRequest = false;
volatile bool     g_timerShutdownTriggered = false;

static void autoShutdownTimerCallback(void* arg) {
    LOG_INFO("SYS", "Auto shutdown timer expired (no clock). Initiating shutdown...");
    #ifndef USING_DISPLAY
    g_userShutdownRequest = true;
    #else
    g_timerShutdownTriggered = true;
    #endif
}

static void startAutoShutdownTimer() {
    if (g_autoShutdownTimerHandle && !esp_timer_is_active(g_autoShutdownTimerHandle) && g_softLatchPinIsAvailable) {
        esp_timer_start_once(g_autoShutdownTimerHandle, (uint64_t)AUTO_SHUTDOWN_TIMER_MS * 1000ULL);
        LOG_INFO("SYS", "Auto shutdown timer started (%lu ms)", (unsigned long)AUTO_SHUTDOWN_TIMER_MS);
    } else if (!g_softLatchPinIsAvailable) {
        LOG_WARN("SYS", "Auto shutdown timer not started: soft latch pins not available");
    }
}

static void stopAutoShutdownTimer() {
    if (g_autoShutdownTimerHandle && esp_timer_is_active(g_autoShutdownTimerHandle) && g_softLatchPinIsAvailable) {
        esp_timer_stop(g_autoShutdownTimerHandle);
        LOG_INFO("SYS", "Auto shutdown timer stopped (clock restored)");
    } else if (!g_softLatchPinIsAvailable) {
        LOG_WARN("SYS", "Auto shutdown timer not stopped: soft latch pins not available");
    }
}

// ============================================================================
// Pipeline Reinit — called from AudioSync callback (sync task context, Core 0)
// ============================================================================

// Stop the audio task at a safe point. It must not be suspended or deleted while it is inside
// i2s_channel_read/write: the driver holds a semaphore there, and i2s_channel_disable() would
// then wait for it forever.
static void parkAudioTask() {
    g_pipelineReady = false;
    g_audioParked   = false;
    while (g_audioTaskHandle && !g_audioParked) {
        vTaskDelay(1);
    }
}

static void reinitPipeline(uint32_t newRateHz) {
    while (g_inNvsSaving) vTaskDelay(1);    // a preset is being saved: wait, a new rate is reported only once
    parkAudioTask();                // fades out first, so the mute pin does not cut into the signal
    g_system.setClock(false);       // muted (if enabled) while the audio is stopped
    g_system.updateMute();

    bool rateChanged = false;
    if (newRateHz > 0 && newRateHz != g_lastReinitSampleRate) {
        rateChanged = g_lastReinitSampleRate != 0;      // the first clock after boot is not a change
        g_lastReinitSampleRate = newRateHz;
        g_audioIO.reinit(newRateHz);
        g_presetMgr.reinit(g_pipeline, (int32_t)newRateHz, DSP_NUM_CHANNELS);
#if defined(USING_DISPLAY) && !defined(CONFIG_IDF_TARGET_ESP32)
        g_display.setPipeline(&g_pipeline, &g_presetMgr);       // lays volume and tone of the TFT menu over the preset
#endif
    }

    g_currentSampleRate = (newRateHz > 0) ? newRateHz : g_currentSampleRate;

    if (newRateHz > 0) {
        g_pipelineReady = true;
        g_isclockabsent = false;
        stopAutoShutdownTimer();
        if (rateChanged) g_system.rateChanged();        // before setClock(): the pin must not open in between
        g_system.setClock(true);
        LOG_INFO("SYNC", "Pipeline reinit done: %lu Hz", (unsigned long)newRateHz);
    } else {
        g_isclockabsent = true;
        startAutoShutdownTimer();
        // audioTask stays parked (g_pipelineReady == false)
        LOG_INFO("SYNC", "Pipeline stopped: clock absent");
    }
}

// ============================================================================
// AudioSync Rate Change Callback
// Called from AudioSync monitor task (Core 0, Priority 5)
// ============================================================================

static void onRateChange(ClockState state, uint32_t rateHz) {
    LOG_INFO("SYNC", "Clock state → %d, rate=%lu Hz", (int)state, (unsigned long)rateHz);

    switch (state) {

    case ClockState::ABSENT:
        reinitPipeline(0);
        break;

    case ClockState::RATE_44100:
    case ClockState::RATE_48000:
    case ClockState::RATE_96000:
        reinitPipeline(rateHz);
        break;

    case ClockState::RATE_UNKNOWN:
        // Transient during codec switch — AudioSync will re-detect in 100ms
        LOG_WARN("SYNC", "Unknown rate (%lu Hz) — waiting for stable clock", (unsigned long)rateHz);
        break;
    }
}

// ============================================================================
// Audio Task (Core 1, Priority 24)
// ============================================================================

// Two reads in a row without data (30 ms): the source stopped its clock, as it does before it changes the sample
// rate. AudioSync needs up to maxDetectMs() to report the new rate, and until then the I2S port and the DSP still
// run with the old one, so mute right away. If the rate stays the same the hold simply runs out.
static void IRAM_ATTR watchClockGap(size_t framesRead) {
    static uint8_t missed = 0;
    if (framesRead > 0) { missed = 0; return; }
    g_audioIO.cutOutput();                          // nothing is being played: fade in when data comes again
    if (missed < 2) missed++;
    if (missed == 2) g_system.holdMute(AudioSync::maxDetectMs());
}

void IRAM_ATTR audioTask(void* param) {
    LOG_INFO("AUDIO", "Audio task started on core %d", xPortGetCoreID());
    size_t sampleReadSize = 0;
#if DSP_DUAL_CORE
    bool splitWasUsed = false;
#endif

    while (true) {
#if DSP_DUAL_CORE
        // Stage A of the previous block must be finished before anything below touches DSP state.
        if (g_split.active()) g_split.waitIdle();
#endif
        // Pipeline not ready (reinit in progress or clock absent) — play on until the output has faded out
        // (17 blocks; at once without a clock), then wait here. At this point the task holds no I2S driver
        // lock, so the caller of parkAudioTask() may reconfigure.
        const bool ready = g_pipelineReady;
        const bool graphBusy = g_pipeline.graphBusy();   // another effect graph: switched while the output is silent
        g_audioIO.setOutputOn(ready && !g_system.holding() && !graphBusy, graphBusy);
        if (!ready && g_audioIO.outputDrained()) {
            g_audioIO.holdTx();                      // stopped on purpose: missed blocks are not counted
#if DSP_DUAL_CORE
            if (g_split.active()) g_split.flush();   // do not replay a block from before the restart
#endif
            g_audioParked = true;
            vTaskDelay(1);
            continue;
        }

        // 0. Apply queued parameter changes from Core 0 (bounded, never blocks).
        //    Runs before the blocking I2S read, i.e. in the slack of the frame period,
        //    so the audio task is the only thread that ever mutates live DSP state.
        g_audioCmdQ.drain();
        g_pipeline.serviceGraph(g_audioIO.silent());

#if DSP_DUAL_CORE
        const bool useSplit = g_split.active() && g_system.dualCore();    // switchable from the CLI
        if (splitWasUsed && !useSplit) g_split.flush();                   // drop the block in flight
        splitWasUsed = useSplit;
        if (useSplit) {
            // Both cores: core 0 runs the first part of the chain on the new block while this core runs the
            // rest of the chain (and the sub chain) on the previous one. One block of extra latency.
            float* in = g_split.inputBuffer();
            sampleReadSize = g_audioIO.readFrame(in, DSP_FRAME_SIZE);
            watchClockGap(sampleReadSize);
            if (sampleReadSize == 0) continue;
            g_system.feedLevel(in, sampleReadSize * DSP_NUM_CHANNELS);

            const DspSplit::Out out = g_split.process(sampleReadSize);
            g_lastFrameUs = out.busyUs;                       // the busier core: that is what limits the load
            if (out.busyUs > g_maxFrameUs) g_maxFrameUs = out.busyUs;

            g_audioIO.writeFrame(out.main, out.n);
#ifdef USING_SUB_OUT
            if (out.sub) g_audioIO.writeSub(out.sub, out.n);
            else         g_audioIO.holdSub();
#endif
            continue;
        }
#endif

        // 1. Read input frame from Source (I2S or USB) into g_audioBuf
        sampleReadSize = g_audioIO.readFrame(g_audioBuf, DSP_FRAME_SIZE);
        watchClockGap(sampleReadSize);
        if (sampleReadSize == 0) continue; // Read timeout or error — skip processing and try again
        g_system.feedLevel(g_audioBuf, sampleReadSize * DSP_NUM_CHANNELS);

        // 2. DSP pipeline
        uint32_t startUs = micros();
        const float* mainOut = g_pipeline.processFrame(g_audioBuf, sampleReadSize);
#ifdef USING_SUB_OUT
        // Sub out: tap where the graph takes it from the main path (inside processFrame) -> sub chain. Done BEFORE the blocking writes so
        // main and sub are written back to back (aligned), and its CPU counts in the frame time below.
        // processSub() returns nullptr while the sub output is switched off (no CPU, no write).
        const float* subOut = g_pipeline.processSub(sampleReadSize);
#endif
        uint32_t elapsed = micros() - startUs;

        g_lastFrameUs = elapsed;
        if (elapsed > g_maxFrameUs) g_maxFrameUs = elapsed;

        // 3. Write output frame to PCM5102A
        g_audioIO.writeFrame(mainOut, sampleReadSize);
#ifdef USING_SUB_OUT
        if (subOut) g_audioIO.writeSub(subOut, sampleReadSize);
        else        g_audioIO.holdSub();
#endif
    }
}

// ============================================================================
// Control Task (Core 0, Priority 12)
// ============================================================================

volatile uint16_t s_cpu_usage = 0;
volatile uint16_t s_coreLoad[2] = { CORE_NOT_USED, CORE_NOT_USED };
volatile uint8_t  s_heapPct = 0;
volatile uint32_t s_fs = 0;

void IRAM_ATTR controlTask(void* param) {
    LOG_INFO("CTRL", "Control task started on core %d", xPortGetCoreID());

    uint32_t lastPerfMonitorMs = millis();
    uint32_t lastStatusMs = millis();

    while (true) {
        g_system.updateMute();
        if (g_system.takeRebootRequest()) {
            LOG_INFO("SYS", "Reboot requested from the CLI");
            g_system.shutdownMute();
            delay(200);
            ESP.restart();
        }
        #ifndef USING_DISPLAY
        // 1. Long press detection for hard shutdown (5s)
        if (g_softLatchPinIsAvailable) {
            bool btnIsPressed = (digitalRead(POWER_PIN_OFF) == LOW); // LOW = pressed

            if (btnIsPressed) {
                if (!g_shutdownButtonIsHolding) {
                    g_shutdownButtonIsHolding = true;
                    g_shutdownCountdown = millis();
                } else if (millis() - g_shutdownCountdown >= 5000) {
                    g_userShutdownRequest = true;
                }
            } else {
                g_shutdownButtonIsHolding = false;
                g_shutdownCountdown = 0;
            }
        }
        #endif

            /*  Unused for now
            // 2. Click & Multi-press detection
            static bool lastBtnState = false; // false = released, true = pressed
            static uint32_t btnPressTime = 0;
            static uint32_t clickCount = 0;
            static uint32_t lastClickTime = 0;

            // Variables for non-blocking GPIO trigger timing
            static uint32_t triggerEndTime = 0;
            static bool triggerActive = false;

            if (btnIsPressed != lastBtnState) {
                lastBtnState = btnIsPressed;
                if (!btnIsPressed) { // Button released (transitioned from pressed to released)
                    uint32_t pressDuration = millis() - btnPressTime;
                    if (pressDuration >= 40 && pressDuration <= 600) { // Valid short click
                        clickCount++;
                        lastClickTime = millis();
                    }
                } else { // Button pressed
                    btnPressTime = millis();
                }
            }

            // Wait until inactivity timeout (350ms) to evaluate click count
            if (clickCount > 0 && (millis() - lastClickTime > 350)) {
                #ifdef TRIGGER_GPIO_PIN
                if (clickCount == 1) {
                    LOG_INFO("SYS", "Single press detected — Triggering GPIO %d for %d ms", TRIGGER_GPIO_PIN, TRIGGER_SINGLE_DURATION_MS);
                    digitalWrite(TRIGGER_GPIO_PIN, TRIGGER_GPIO_ACTIVE_LEVEL);
                    triggerEndTime = millis() + TRIGGER_SINGLE_DURATION_MS;
                    triggerActive = true;
                } else
                #endif
                if (clickCount == 2) {
                    #ifndef ONLY_SERIAL
                    LOG_INFO("SYS", "Double press detected — Toggling WiFi");
                    toggleWifiShutdown();
                    #else
                    LOG_INFO("SYS", "In ONLY_SERIAL mode Wifi in this mode is disable");
                    #endif
                }
                #ifdef TRIGGER_GPIO_PIN
                else if (clickCount == 3) {
                    LOG_INFO("SYS", "Triple press detected — Triggering GPIO %d for %d ms", TRIGGER_GPIO_PIN, TRIGGER_TRIPLE_DURATION_MS);
                    digitalWrite(TRIGGER_GPIO_PIN, TRIGGER_GPIO_ACTIVE_LEVEL);
                    triggerEndTime = millis() + TRIGGER_TRIPLE_DURATION_MS;
                    triggerActive = true;
                }
                #endif
                clickCount = 0;
            }

            // Non-blocking trigger duration control
            if (triggerActive && (millis() >= triggerEndTime)) {
                digitalWrite(TRIGGER_GPIO_PIN, !TRIGGER_GPIO_ACTIVE_LEVEL);
                triggerActive = false;
                LOG_INFO("SYS", "GPIO %d trigger finished", TRIGGER_GPIO_PIN);
            }
            */

        // WiFi on/off from the display menu or the CLI: both store the setting first, apply what is stored
        const bool wifiFromCli = g_system.takeWifiRequest();
        if (g_display.wifiOnOffTriggered || wifiFromCli) {
            g_display.wifiOnOffTriggered = false;
            const bool wantWifi = g_settingsMgr.getWifiEnabled();
            if (g_usingWifi && !wantWifi) {
                LOG_INFO("SYS", "User requested WiFi OFF");
                g_usingWifi = false;
                g_webServer.deinit();
                WiFi.disconnect(true);
                WiFi.mode(WIFI_OFF);
            } else if (!g_usingWifi && wantWifi) {
                LOG_INFO("SYS", "User requested WiFi ON");
                g_usingWifi = true;
                g_wifiMgr.init();
                g_paramCtrl.setWifiManager(&g_wifiMgr);   // was only set at boot: WiFi turned on from the menu left the control commands without it (error 0x10)
                g_webServer.init(&g_wifiMgr, &g_uart, &g_paramCtrl);
            }
        }

        // Poll UART for incoming commands
        if (g_uart.poll()) {
            g_paramCtrl.handleCommand(g_uart.getCommand());
        }
        #ifdef USING_AT_COMMAND_FOR_BT
        BtAt::poll(g_uart);           // BT module -> CLI of the app
        #endif
        g_paramCtrl.flushResults();   // acks of commands that ran on the audio task
        {   // blocks that were removed from the graph: delete them once the audio task has let go of them
            std::unique_lock<std::recursive_mutex> lock(g_pipeline.graphLock(), std::try_to_lock);
            if (lock) g_pipeline.freeRetired();
        }
        logStreamPoll(g_uart, g_pipeline, g_isclockabsent ? 0 : (uint32_t)g_currentSampleRate);   // Debug tab

        if (g_usingWifi) {
            g_wifiMgr.loop();             // also without an app: it falls back to AP mode when the saved network is not there
            g_paramCtrl.pollWifiStatus();
            if (g_webServer.isWsConnected()) g_webServer.loop();    // Web server housekeeping
        }

        // Push WiFi status if connection state changes (e.g., STA connected or fell back to AP)
        static bool lastWifiReady = false;
        static bool pendingReboot = false;
        static uint32_t rebootStartTime = 0;

        bool wifiReady = g_wifiMgr.isReady();
        if (wifiReady != lastWifiReady) {
            lastWifiReady = wifiReady;
            if (wifiReady) {
                uint8_t statusBuf[40];
                uint16_t statusLen = 0;
                g_wifiMgr.buildStatusPayload(statusBuf, statusLen);
                g_uart.sendFrame(CMD_WIFI_GET_STATUS, MODULE_ID_SYSTEM, statusBuf, statusLen);

                // If user just configured STA, save and reboot to switch to pure STA
                if (!g_wifiMgr.isAPMode() && g_wifiMgr.isNewlyConfiguredSTA()) {
                    g_wifiMgr.clearNewlyConfiguredSTA();
                    LOG_INFO("SYS", "New STA configured. Saving Preset 0...");
                    g_presetMgr.savePreset(g_presetMgr.getCurrentPresetIndex(), g_pipeline);
                    pendingReboot = true;
                    rebootStartTime = millis();
                }
            }
        }

        if (pendingReboot && (millis() - rebootStartTime >= 5000)) {
            LOG_INFO("SYS", "Rebooting to apply pure STA mode...");
            delay(100);
            ESP.restart();
        }

        if (g_userShutdownRequest) {
            g_system.shutdownMute();
            LOG_INFO("SYS", "Initiating shutdown sequence...");
            parkAudioTask();   // never delete it while it holds an I2S driver semaphore
            vTaskDelete(g_audioTaskHandle);
            LOG_INFO("SYS", "Audio task stopped.");
            vTaskDelete(g_syncTaskHandle);
            g_audioSync.clearHandle();
            LOG_INFO("SYS", "Audio synchronization stopped.");
            //g_audioIO.deinit(); // Some bug sometimes cause can't deinit ifself -> frozen here -> can't shutdown
            //LOG_INFO("SYS", "Audio interfaces deinitialized.");
            if (!g_usingWifi) {
                WiFi.status() == WL_CONNECTED ? WiFi.disconnect(true) : WiFi.softAPdisconnect(true);
                WiFi.mode(WIFI_OFF);
                LOG_INFO("SYS", "WiFi Transceiver turned OFF.");
            } else {
                LOG_INFO("SYS", "WiFi Transceiver already OFF.");
            }
            g_statusLED.fadeOff();
            LOG_INFO("SYS", "Status LED turned off.");
            delay(300);
            LOG_INFO("SYS", "System halted.");
            if (g_softLatchPinIsAvailable) {             
                pinMode(POWER_PIN_OUT, OUTPUT);
                digitalWrite(POWER_PIN_OUT, LOW); // Shutdown system
            }
            vTaskDelete(NULL); // Ensure task is deleted preventing auto restart
        }

        uint32_t nowMs = millis();

        static float s_usage = 0.0f;

        if (nowMs - lastStatusMs >= 500) {
            lastStatusMs = nowMs;

            // Use current dynamic sample rate for budget calculation
            s_fs = g_isclockabsent ? 0 : g_currentSampleRate;
            float budgetUs = (s_fs > 0)
                ? ((float)DSP_FRAME_SIZE / (float)s_fs * 1e6f)
                : 2666.67f; // fallback: 96kHz budget

            s_usage = (budgetUs > 0.0f)
                ? ((float)g_lastFrameUs / budgetUs * 100.0f)
                : 0.0f;
            if (s_usage > 100.0f) s_usage = 100.0f;

            s_usage = g_isclockabsent ? 0 : s_usage;

            s_cpu_usage = (uint16_t)(s_usage * 10.0f);

            uint16_t core0 = CORE_NOT_USED, core1 = s_cpu_usage;
            #if DSP_DUAL_CORE
            if (g_split.active() && g_system.dualCore() && !g_isclockabsent) {
                auto load = [budgetUs](uint32_t us) { return (uint16_t)fminf((float)us / budgetUs * 1000.0f, 9999.0f); };
                core0 = load(g_split.stageAUs());
                core1 = load(g_split.stageBUs());
            }
            #endif
            s_coreLoad[0] = core0;
            s_coreLoad[1] = core1;

            s_heapPct = (uint8_t)((float)ESP.getFreeHeap() / ESP.getHeapSize() * 100.0f);
        }

        if (nowMs - lastPerfMonitorMs >= 2000) {
            lastPerfMonitorMs = nowMs;

            #ifdef USING_DISPLAY
                g_display.setStats(
                    s_cpu_usage,          // uint16_t tenths (cpu_usage * 10)
                    s_heapPct,            // uint8_t
                    s_fs,                 // uint32_t current sample rate
                    g_uart.isSerialConnected() ? ConnectStatus::SERIAL_CONNECTED : (g_webServer.isWsConnected() ? ConnectStatus::WIFI_WS_CONNECTED : (g_usingWifi ? ConnectStatus::WIFI_ENABLE : ConnectStatus::WIFI_DISABLE)),
                    g_isclockabsent
                );
            #endif

            #ifndef DISABLE_PERF_LOG
            if (logStreamProfiling()) {         // `prof on`: printed all the time, these lines push every other log out
                if (!g_pipeline.getOutputGuard()) {     // switchable from the CLI
                    LOG_INFO("PERF", "[WARNING: Output Guard Disabled, getNanResets and takePeak: unavailable]");
                }
                LOG_INFO("PERF", "Frame: %lu us (%.1f%% @ %lu Hz), Max: %lu us", g_lastFrameUs, s_usage, (unsigned long)s_fs, g_maxFrameUs);
                LOG_INFO("PERF", "Heap: %lu/%lu (%u%% left), DMA largest block free: %u, Heap largest block free: %u", ESP.getFreeHeap(), ESP.getHeapSize(), s_heapPct, heap_caps_get_largest_free_block(MALLOC_CAP_DMA), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
                #ifdef USING_SUB_OUT
                const unsigned long subNanResets = g_pipeline.getSubNanResets();
                #else
                const unsigned long subNanResets = 0;
                #endif
                LOG_INFO("PERF", "Write timeout count: %lu, Read timeout count: %lu, DAC clip samples: %lu, NaN samples: %lu, NaN resets: main %lu, sub %lu, Peak: %.3f", (unsigned long)g_audioIO.getWriteTimeouts(), (unsigned long)g_audioIO.getReadTimeouts(), (unsigned long)g_audioIO.getClipSamples(), (unsigned long)g_audioIO.getNanSamples(), (unsigned long)g_pipeline.getNanResets(), subNanResets, (double)g_pipeline.takePeak());
                LOG_INFO("PERF", "CmdQ max: %lu us, applied: %lu, dropped: %lu, sync fallbacks: %lu", (unsigned long)g_audioCmdQ.takeMaxDrainUs(), (unsigned long)g_audioCmdQ.getApplied(), (unsigned long)g_audioCmdQ.getDropped(), (unsigned long)g_audioCmdQ.getSyncFallbacks());
                // Running totals: a number that goes up while audio plays is a dropout.
                LOG_INFO("PERF", "I2S: TX miss main %lu, sub %lu, RX overflow %lu",
                    (unsigned long)g_audioIO.getTxMisses(), (unsigned long)g_audioIO.getSubTxMisses(),
                    (unsigned long)g_audioIO.getRxOverflows());
                #if DSP_DUAL_CORE
                if (g_split.active() && g_system.dualCore() && !g_isclockabsent) {
                    LOG_INFO("PERF", "Dual core: core0 %lu us (max %lu), core1 %lu us (max %lu), on core0: %u main + %u sub modules, serial blocks: %lu",
                        (unsigned long)g_split.stageAUs(), (unsigned long)g_split.takeMaxAUs(),
                        (unsigned long)g_split.stageBUs(), (unsigned long)g_split.takeMaxBUs(),
                        (unsigned)g_pipeline.getSplit(), (unsigned)g_pipeline.getSubSplit(),
                        (unsigned long)g_split.serialFrames());
                }
                #endif
            } else {                            // the maxima always cover the last 2 s
                g_pipeline.takePeak();
                g_audioCmdQ.takeMaxDrainUs();
                #if DSP_DUAL_CORE
                g_split.takeMaxAUs();
                g_split.takeMaxBUs();
                #endif
            }
            #endif
            g_maxFrameUs = 0;
        }

        // Smooth RGB LED update (Core 0)
        g_statusLED.update(s_usage, s_heapPct, g_currentSampleRate, g_isclockabsent);

        #if defined(USING_BATTERY_MON) && !defined(USING_DISPLAY)
            if (g_battery.isPresent()) {
                g_battery.update();
            }
        #endif

        vTaskDelay(1);
    }
}

// ============================================================================
// Display Task (Core 0, Priority 5)
// ============================================================================

void IRAM_ATTR displayTask(void* param) {
    LOG_INFO("Display", "Display task started on core %d", xPortGetCoreID());

    while (true) {

        EncoderEvent ev;
        g_encoder.poll(&ev, g_display.usesDoubleClick());
        g_display.update(ev);

        vTaskDelay(1);
    }
}

// ============================================================================
// Arduino Setup
// ============================================================================

void setup() {
    g_system.muteEarly();           // amplifier muted from the first moment
    if (g_softLatchPinIsAvailable) {
        pinMode(POWER_PIN_OUT, OUTPUT);
        pinMode(POWER_PIN_OFF, INPUT_PULLUP);
        g_statusLED.off();

        digitalWrite(POWER_PIN_OUT, LOW);
        vTaskDelay(pdMS_TO_TICKS(1000)); // Allow time for power to stabilize before initializing components
    }

    esp_timer_create_args_t shutdown_timer_args = {
        .callback = &autoShutdownTimerCallback,
        .arg = NULL,
        .name = "auto_shutdown"
    };
    if (g_softLatchPinIsAvailable) {
        esp_timer_create(&shutdown_timer_args, &g_autoShutdownTimerHandle);
    }

    DBG_INIT(115200);
    DBG_PRINTLN();
    DBG_PRINTLN("=================================");
    DBG_PRINTF("  ESP32 DSP Core v%s\n", FIRMWARE_VERSION);
    DBG_PRINTLN("=================================");
    DBG_PRINTF("  CPU: %lu MHz\n", (unsigned long)ESP.getCpuFreqMHz());
    DBG_PRINTF("  Free heap: %lu bytes\n", (unsigned long)ESP.getFreeHeap());
    DBG_PRINTF("  Default rate: %d Hz (AudioSync will update)\n", DSP_SAMPLE_RATE_DEFAULT);
    DBG_PRINTF("  Frame size: %d samples\n", DSP_FRAME_SIZE);
    DBG_PRINTF("  Channels: %d\n", DSP_NUM_CHANNELS);
    DBG_PRINTLN("=================================");

    // 1. Init DSP pipeline at default rate
    //    AudioSync will reinit within ~100ms when QCC5125 clock is detected.
    LOG_INFO("INIT", "Initializing DSP pipeline (%d modules)...", (int)(PIPELINE_MAIN_COUNT));
    g_pipeline.init(DSP_SAMPLE_RATE_DEFAULT, DSP_NUM_CHANNELS);

    // 2. Init audio I/O at default rate, output in master mode initially
    //    (QCC5125 may not be clocking yet at boot)
    LOG_INFO("INIT", "Initializing audio I/O...");
    g_audioIO.init(DSP_SAMPLE_RATE_DEFAULT, DSP_NUM_CHANNELS);

    // 3. Init control layer
    LOG_INFO("INIT", "Initializing UART control...");
    g_uart.init();
    #ifdef USING_AT_COMMAND_FOR_BT
    BtAt::begin();                // Serial2 <-> BT module (shared with the display's CTRL buttons)
    #endif
    g_settingsMgr.init();
    g_system.begin(&g_pipeline, &g_settingsMgr);
    g_presetMgr.init();
    
    g_paramCtrl.init(&g_pipeline, &g_uart, &g_presetMgr, NULL);
    g_paramCtrl.setAudioQueue(&g_audioCmdQ);
    g_presetMgr.setAudioQueue(&g_audioCmdQ);

    #ifdef ONLY_SERIAL
    g_usingWifi = false;
    #else
    g_usingWifi = g_settingsMgr.getWifiEnabled();
    #endif

    if (g_usingWifi) {
        LOG_INFO("INIT", "Initializing WiFi & Web Server...");
        g_wifiMgr.init();
        g_paramCtrl.setWifiManager(&g_wifiMgr);
        g_webServer.init(&g_wifiMgr, &g_uart, &g_paramCtrl);
    } else {
        #ifdef ONLY_SERIAL
        LOG_INFO("INIT", "WiFi force disabled (ONLY_SERIAL mode)");
        #else
        LOG_INFO("INIT", "WiFi disabled (user setting)");   
        #endif
    }

    // 4. Load preset from default slot (configured in settings)
    uint8_t defaultSlot = g_presetMgr.getCurrentSlotIndex();
    LOG_INFO("INIT", "Auto-loading Preset Slot %d from NVS", defaultSlot);
    g_presetMgr.loadPreset(defaultSlot, g_pipeline);

    // 5. Init battery monitor
    #ifdef USING_BATTERY_MON
        g_battery.begin(BATT_SDA, BATT_SCL);
        g_paramCtrl.setBatteryMonitor(&g_battery);
        #ifndef USING_DISPLAY // display task will handle onCritical callback if USING_DISPLAY is defined
        g_battery.onCritical([]{ g_userShutdownRequest = true; });
        #endif
    #endif

    // 5.1 Load Main Menu Param
    #if defined(USING_DISPLAY) && !defined(CONFIG_IDF_TARGET_ESP32)
        g_display.init();
        g_display.setBattery(&g_battery);
        g_display.setWifiManager(&g_wifiMgr);
        g_display.setPipeline(&g_pipeline, &g_presetMgr);
        g_display.setSettings(&g_settingsMgr);
        g_encoder.init(ENCODER_A_PIN, ENCODER_B_PIN, ENCODER_BTN_PIN);
    #endif

    // 5.2 Start Display Task
    #if defined(USING_DISPLAY) && !defined(CONFIG_IDF_TARGET_ESP32) // Force Turn off display module when using esp32
    xTaskCreatePinnedToCore(
        displayTask,
        "DisplayTask",
        DISPLAY_TASK_STACK_SIZE,
        NULL,
        DISPLAY_TASK_PRIORITY,
        &g_displayTaskHandle,
        DISPLAY_TASK_CORE
    );
    #endif

#if DSP_DUAL_CORE
    if (g_split.begin(&g_pipeline)) {
        g_system.setDualCoreAvailable(true);
        if (g_system.dualCore()) {
            LOG_INFO("INIT", "Dual-core DSP: chain split over core %d and core %d", DSP_WORKER_CORE, AUDIO_TASK_CORE);
        } else {
            LOG_INFO("INIT", "Dual-core DSP: available, switched off (user setting)");
        }
    } else {
        LOG_ERROR("INIT", "Dual-core DSP: worker task not created, running on one core");
    }
#endif

    // 6. Create audio task (Core 1) — it waits (parked) until AudioSync
    //    reports the first clock.
    xTaskCreatePinnedToCore(
        audioTask,
        "AudioTask",
        AUDIO_TASK_STACK_SIZE,
        NULL,
        AUDIO_TASK_PRIORITY,
        &g_audioTaskHandle,
        AUDIO_TASK_CORE
    );
 
    // 7.1. Init AudioSync — starts PCNT clock monitor on Core 0, Priority 5
    #if defined(USE_MASTER_MODE)
    g_pipelineReady = true; // Start audio task immediately for testing without AudioSync 
    g_system.setClock(true);
    #else
    LOG_INFO("INIT", "Initializing AudioSync clock monitor...");
    g_audioSync.init(onRateChange);
    g_isclockabsent = true;
    #endif

    #if !defined(USE_MASTER_MODE)
    // 7.2. Create AudioSync monitor task (Core 0, Priority 5)
    xTaskCreatePinnedToCore(
        g_audioSync.monitorTask,
        "SyncTask",
        SYNC_TASK_STACK_SIZE,
        NULL,
        SYNC_TASK_PRIORITY,
        &g_syncTaskHandle,
        SYNC_TASK_CORE
    );
    #endif
    
    // 8. Create control task (Core 0)
    xTaskCreatePinnedToCore(
        controlTask,
        "ControlTask",
        CONTROL_TASK_STACK_SIZE,
        NULL,
        CONTROL_TASK_PRIORITY,
        &g_controlTaskHandle,
        CONTROL_TASK_CORE
    );

    // 9. Set POWER_PIN_OUT to high 
    if (g_softLatchPinIsAvailable) digitalWrite(POWER_PIN_OUT, HIGH);

    LOG_INFO("INIT", "System Ready, CPU: %lu MHz, Free Heap: %lu bytes",
             (unsigned long)ESP.getCpuFreqMHz(), (unsigned long)ESP.getFreeHeap());
    vTaskDelete(NULL); // Delete setup task to free memory
}

// ============================================================================
// Arduino Loop (unused)
// ============================================================================

void loop() {
    vTaskDelay(portMAX_DELAY);
}

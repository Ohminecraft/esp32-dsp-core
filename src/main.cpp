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
#include <mutex>

#include "config.h"
#include "pin_config.h"
#include "dsp_types.h"

#include "audio/audio_io.h"
#include "audio/audio_sync.h"
#include "audio/sound_player.h"
#include "effects/dsp_pipeline.h"
#include "effects/dsp_blocks.h"
#include "effects/dsp_split.h"
#include "control/uart_protocol.h"
#include "control/bt_at.h"
#include "control/bt_link.h"
#include "control/log_stream.h"
#include "control/system_control.h"
#include "control/quiet_pins.h"
#include "control/soft_latch.h"
#include "control/panel.h"
#include "control/param/param_controller.h"
#include "control/param/preset_manager.h"
#include "control/param/settings_manager.h"
#include "control/wifi/wifi_manager.h"
#include "control/wifi/web_server.h"
#include "control/wifi/wifi_switch.h"
#include "control/display/display.h"
#include "control/display/spectrum.h"
#include "control/display/battery_monitor.h"
#include "utils/status_led.h"
#include "utils/audio_cmd_queue.h"
#include "utils/crash_record.h"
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
#ifdef HAS_DISPLAY
static Display         g_display;
#endif
static BatteryMonitor  g_battery;

#if DSP_DUAL_CORE
static DspSplit g_split;   // both chains on one core or split over both, with the buffers of the inputs (effects/dsp_split.h)
#else
static float __attribute__((aligned(16))) g_audioBuf[DSP_FRAME_SAMPLES];
#ifdef USING_AUX_IN
static float __attribute__((aligned(16))) g_auxBuf[DSP_FRAME_SAMPLES];     // second input
#endif
#endif

// Task handles
static TaskHandle_t g_audioTaskHandle   = NULL;
static TaskHandle_t g_controlTaskHandle = NULL;
static TaskHandle_t g_syncTaskHandle    = NULL;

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

volatile bool g_usingWifi = false;                          // it runs, see applyWifi()

// Shutdown Mechanism
volatile bool               g_shutdownButtonIsHolding = false;
volatile uint32_t           g_shutdownCountdown = 0;
volatile bool               g_softLatchPinIsAvailable = (POWER_PIN_OUT != -1 && POWER_PIN_OFF != -1);

volatile bool     g_userShutdownRequest = false;
static bool       g_startupSound = false;                   // switched on, and the sound for it was not played yet
static volatile bool g_startupDue = false;                  // the first clock is there: now
static constexpr uint32_t STARTUP_SOUND_MS = 10000;
volatile uint8_t  g_offReason = SoftLatch::OFF_BUTTON;      // SoftLatch::OffReason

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

// A sound or a firmware is being stored: both cores stop again and again, so the output is silent and nothing is restarted
static bool flashInUse() {
    #ifndef ONLY_SERIAL
    if (g_update.writing()) return true;
    #endif
    return g_sounds.writing();
}

static std::mutex g_restartLock;            // the sync task and the control task both stop the audio

static void reinitPipeline(uint32_t newRateHz) {
    while (g_inNvsSaving) vTaskDelay(1);    // a preset is being saved: wait, a new rate is reported only once
    std::lock_guard<std::mutex> lock(g_restartLock);
    parkAudioTask();                // fades out first, so the mute pin does not cut into the signal
    g_sounds.abort();
    g_test.abort();
    if (newRateHz > 0) g_compare.restart((int32_t)newRateHz);
    g_system.setClock(false);       // muted (if enabled) while the audio is stopped
    g_system.updateMute();

    bool rateChanged = false;
    if (newRateHz > 0 && newRateHz != g_lastReinitSampleRate) {
        rateChanged = g_lastReinitSampleRate != 0;      // the first clock after boot is not a change
        g_lastReinitSampleRate = newRateHz;
#ifdef USING_AUX_IN
        g_audioIO.useAux(g_pipeline.hasAux());
#endif
        g_audioIO.reinit(newRateHz);
        if (!g_presetMgr.reinit(g_pipeline, (int32_t)newRateHz, DSP_NUM_CHANNELS)) {        // the preset again instead of what ran
#if defined(HAS_DISPLAY)
            g_display.overlay();                    // volume and tone of the TFT menu over the preset
#elif defined(HAS_PANEL)
            Panel::overlay(&g_panel, g_pipeline);
#endif
        }
    }

    g_currentSampleRate = (newRateHz > 0) ? newRateHz : g_currentSampleRate;

    if (newRateHz > 0) {
        g_pipelineReady = true;
        g_isclockabsent = false;
        if (rateChanged) g_system.rateChanged();        // before setClock(): the pin must not open in between
        g_system.setClock(true);
        // The first clock. If it comes late, with the first connection perhaps, nobody expects the sound any more
        if (g_startupSound && millis() < STARTUP_SOUND_MS) g_startupDue = true;
        g_startupSound = false;
        LOG_INFO("SYNC", "Pipeline reinit done: %lu Hz", (unsigned long)newRateHz);
    } else {
        g_isclockabsent = true;
        // audioTask stays parked (g_pipelineReady == false)
        LOG_INFO("SYNC", "Pipeline stopped: clock absent");
    }
}

#ifdef USING_AUX_IN
// Control task. The port of the second input is only open while the effect graph has an AUX IN: its buffers take 16 KB
// of internal RAM. All ports restart together, or the sub would be out of step with the mains.
static void followSecondInput() {
    if (g_pipeline.hasAux() == g_audioIO.wantsAux() || flashInUse()) return;
    std::unique_lock<std::mutex> lock(g_restartLock, std::try_to_lock);
    if (!lock) return;                      // a restart is in progress: next time
    const bool wasReady = g_pipelineReady;
    parkAudioTask();
    g_system.setClock(false);
    g_system.updateMute();
    g_audioIO.useAux(g_pipeline.hasAux());
    g_audioIO.reinit(g_currentSampleRate);
    g_pipelineReady = wasReady;
    g_system.setClock(wasReady);
}
#endif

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

/** After every block of the main input: the block of the second input that goes with it, the source the user picked, and a test signal in place of both. */
static void IRAM_ATTR prepareInputs(float* in, float* aux, size_t frames) {
    g_system.feedLevel(in, frames * DSP_NUM_CHANNELS);
    g_system.gateBluetooth(in, frames);
#ifdef USING_AUX_IN
    if (!g_pipeline.hasAux() && !g_audioIO.auxOpen()) aux = nullptr;        // nobody hears it, also not a graph that is fading out
    if (aux) {
        g_audioIO.readAux(aux, frames);
        g_system.feedAux(aux, frames * DSP_NUM_CHANNELS);
        g_system.pickSource(in, aux, frames);
    }
#else
    aux = nullptr;
#endif
    g_test.input(in, aux, frames, g_currentSampleRate);
    g_compare.input(in, aux, frames, g_pipeline.scratchpad, g_pipeline.getMMParamGain().gain());
#ifdef HAS_DISPLAY
    g_spectrum.feed(in, aux, frames, g_currentSampleRate);
#endif
}

/** Before the output: the comparison of two settings, then a test signal and the sounds of the device, behind all effects. main and sub are the blocks to play, sub may be nullptr. */
static inline void addSounds(float* main, float* sub, size_t frames) {
    g_compare.output(main, sub, frames, g_pipeline.scratchpad, !g_pipeline.graphBusy());
    g_test.output(main, sub, frames, g_currentSampleRate);
    g_sounds.mix(main, frames, g_currentSampleRate, sub);
    if (g_sounds.playing() || g_test.running()) g_system.soundPlaying();
}

void IRAM_ATTR audioTask(void* param) {
    LOG_INFO("AUDIO", "Audio task started on core %d", xPortGetCoreID());
    size_t sampleReadSize = 0;

    while (true) {
#if DSP_DUAL_CORE
        // Stage A of the previous block must be finished before anything below touches DSP state.
        g_split.waitIdle();
#endif
        // Pipeline not ready (reinit in progress or clock absent) — play on until the output has faded out
        // (17 blocks; at once without a clock), then wait here. At this point the task holds no I2S driver
        // lock, so the caller of parkAudioTask() may reconfigure.
        const bool ready = g_pipelineReady;
        const bool graphBusy = g_pipeline.graphBusy();   // another effect graph: switched while the output is silent
        g_audioIO.setOutputOn(ready && !g_system.holding() && !graphBusy && !flashInUse(), graphBusy);
        if (!ready && g_audioIO.outputDrained()) {
            g_audioIO.holdTx();                      // stopped on purpose: missed blocks are not counted
#if DSP_DUAL_CORE
            g_split.flush();                         // do not replay a block from before the restart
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
        // Both cores: core 0 runs the first part of the chain on the new block while this core runs the
        // rest of the chain (and the sub chain) on the previous one. One block of extra latency.
        // Switched off (CLI) or no worker task: everything here.
        float* in = g_split.inputBuffer();
        sampleReadSize = g_audioIO.readFrame(in, DSP_FRAME_SIZE);
        watchClockGap(sampleReadSize);
        if (sampleReadSize == 0) continue; // Read timeout or error — skip processing and try again
        prepareInputs(in, g_split.auxBuffer(), sampleReadSize);

        const DspSplit::Out out = g_split.process(sampleReadSize, g_split.active() && g_system.dualCore());
        g_lastFrameUs = out.busyUs;                       // the busier core: that is what limits the load
        if (out.busyUs > g_maxFrameUs) g_maxFrameUs = out.busyUs;

        addSounds(out.main, out.sub, out.n);
        g_audioIO.writeFrame(out.main, out.n);
#ifdef USING_SUB_OUT
        if (out.sub) g_audioIO.writeSub(out.sub, out.n);
        else         g_audioIO.holdSub();
#endif
#else
        // 1. Read input frame from Source (I2S or USB) into g_audioBuf
        sampleReadSize = g_audioIO.readFrame(g_audioBuf, DSP_FRAME_SIZE);
        watchClockGap(sampleReadSize);
        if (sampleReadSize == 0) continue; // Read timeout or error — skip processing and try again
        float* aux = nullptr;
#ifdef USING_AUX_IN
        aux = g_auxBuf;
#endif
        prepareInputs(g_audioBuf, aux, sampleReadSize);

        // 2. DSP pipeline
        uint32_t startUs = micros();
        float* mainOut = g_pipeline.processFrame(g_audioBuf, sampleReadSize, aux);
#ifdef USING_SUB_OUT
        // Sub out: tap where the graph takes it from the main path (inside processFrame) -> sub chain. Done BEFORE the blocking writes so
        // main and sub are written back to back (aligned), and its CPU counts in the frame time below.
        // processSub() returns nullptr while the sub output is switched off (no CPU, no write).
        float* subOut = g_pipeline.processSub(sampleReadSize);
#else
        float* subOut = nullptr;
#endif
        uint32_t elapsed = micros() - startUs;

        g_lastFrameUs = elapsed;
        if (elapsed > g_maxFrameUs) g_maxFrameUs = elapsed;

        // 3. Write output frame to PCM5102A
        addSounds(mainOut, subOut, sampleReadSize);
        g_audioIO.writeFrame(mainOut, sampleReadSize);
#ifdef USING_SUB_OUT
        if (subOut) g_audioIO.writeSub(subOut, sampleReadSize);
        else        g_audioIO.holdSub();
#endif
#endif  // DSP_DUAL_CORE
    }
}

// ============================================================================
// Control Task (Core 0, Priority 12)
// ============================================================================

volatile uint16_t s_cpu_usage = 0;
volatile uint16_t s_coreLoad[2] = { CORE_NOT_USED, CORE_NOT_USED };
volatile uint8_t  s_heapPct = 0;
volatile uint32_t s_fs = 0;

// ── WiFi, on the control task only ──

struct WifiParts {
    size_t freeBytes() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT); }
    bool   driver()    { return g_wifiMgr.init(); }
    void   server()    { g_paramCtrl.setWifiManager(&g_wifiMgr); g_webServer.init(&g_wifiMgr, &g_uart, &g_paramCtrl); }
    void   off()       { g_paramCtrl.setWifiManager(nullptr); g_wifiMgr.stop(); }        // else a scan for networks would start the driver again
};

/** WiFi on or off, as it is stored. */
static void applyWifi() {
    const bool want = g_settingsMgr.getWifiEnabled();
    WifiParts parts;
    if (g_usingWifi && !want) {
        g_usingWifi = false;
        g_webServer.deinit();
        parts.off();
        setWifiRunning(false);
        LOG_INFO("WIFI", "Switched off");
    } else if (!g_usingWifi && want) {
        const unsigned before = parts.freeBytes();
        const uint32_t missed = g_audioIO.getTxMisses(), from = millis();
        g_usingWifi = WifiSwitch::start(parts);
        setWifiRunning(g_usingWifi);
        if (g_usingWifi) LOG_INFO("WIFI", "Started in %lu ms, TX miss %lu. Internal RAM free: %u bytes, before %u", (unsigned long)(millis() - from),
            (unsigned long)(g_audioIO.getTxMisses() - missed), (unsigned)parts.freeBytes(), before);
        else LOG_ERROR("WIFI", "Not started, too little internal RAM: %u bytes free, it needs %u and %u behind its driver", before, (unsigned)WifiSwitch::BEFORE_DRIVER, (unsigned)WifiSwitch::BEFORE_SERVER);
    }
    g_system.setWifiNoRoom(want && !g_usingWifi);
}

#ifndef DISABLE_PERF_LOG
// Bytes of each stack that were never used
static void logStacks() {
    char line[160]; int n = 0;
    for (const char* name : { "AudioTask", "DspWorker", "SyncTask", "ControlTask", "Display", "async_tcp" })
        if (const TaskHandle_t t = xTaskGetHandle(name)) n += snprintf(line + n, sizeof(line) - n, "%s%s %u", n ? ", " : "", name, (unsigned)uxTaskGetStackHighWaterMark(t));
    LOG_INFO("PERF", "Stack never used: %s", line);
}
#endif

// Not in IRAM: nothing in it is in a hurry, and its 4 KB are missing elsewhere
void controlTask(void* param) {
    LOG_INFO("CTRL", "Control task started on core %d", xPortGetCoreID());
    #ifdef ONLY_SERIAL
    bool wifiDue = false;
    #else
    bool wifiDue = true;
    #endif

    #if defined(USING_BATTERY_MON) && !defined(HAS_DISPLAY)           // with a TFT its task does it
        g_battery.begin(BATT_SDA, BATT_SCL);
    #endif

    uint32_t lastPerfMonitorMs = millis();
    uint32_t lastStatusMs = millis();

    while (true) {
        g_system.updateMute();
        g_system.serviceInstall(!g_pipelineReady || g_audioIO.outputDrained(), g_uart);
        if (g_system.takeRebootRequest()) {
            LOG_INFO("SYS", "Reboot requested from the CLI");
            g_system.shutdownMute();
            delay(200);
            ESP.restart();
        }
        if (g_softLatchPinIsAvailable && !g_userShutdownRequest) {
            if (const uint8_t why = g_system.autoOff()) {
                LOG_INFO("SYS", "No %s for the time set. Initiating shutdown...", why == SoftLatch::OFF_NO_CLOCK ? "clock" : "music");
                g_offReason = why;
                g_userShutdownRequest = true;
            }
        }
        // 1. Long press detection for hard shutdown. The TFT shows how far it is
        if (g_softLatchPinIsAvailable) {
            bool btnIsPressed = SoftLatch::buttonDown();

            if (btnIsPressed) {
                if (!g_shutdownButtonIsHolding) {
                    g_shutdownButtonIsHolding = true;
                    g_shutdownCountdown = millis();
                } else if (millis() - g_shutdownCountdown >= g_system.powerOffMs()) {
                    g_userShutdownRequest = true;
                }
            } else {
                g_shutdownButtonIsHolding = false;
                g_shutdownCountdown = 0;
            }
        }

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

        // Poll UART for incoming commands
        if (g_uart.poll()) {
            g_paramCtrl.handleCommand(g_uart.getCommand());
        }
        const bool heard = g_pipelineReady && !g_system.holding();
        static SoundCue startCue;          // a phone that connects by itself now changes the sample rate: played again then
        if (g_startupDue) { g_startupDue = false; startCue.set(SOUND_STARTUP); }
        startCue.service(g_sounds, heard);
        #ifdef USING_AT_COMMAND_FOR_BT
        BtAt::poll(g_uart);           // BT module -> CLI of the app
        BtAt::watch(g_sounds, heard && startCue.idle());      // sounds for a device that connects or disconnects
        #endif
        const bool app = g_uart.isSerialConnected() || (g_usingWifi && g_webServer.isWsConnected());
        #if defined(HAS_PANEL)
        g_panel.poll(app, heard);
        #elif defined(HAS_DISPLAY)
        g_display.setApp(app);
        #endif
        #ifdef USING_AUX_IN
        static SourceCue sourceCue;
        sourceCue.service(g_sounds, g_system.source(), g_pipeline.hasAux() && heard);
        #endif
        for (uint8_t s = 0; s < SOUND_SLOTS; s++) g_sounds.setLevel(s, g_system.soundDb(s));     // those of the tones: panel.cpp
        g_audioSync.pause(flashInUse());
        const bool silent = !g_pipelineReady || g_audioIO.outputDrained();
        g_sounds.service(silent, g_uart);     // stores a new sound while the output is silent
        #ifndef ONLY_SERIAL
        if (const FwUpdate::Action then = g_update.service(silent, !g_settingsMgr.getWifiEnabled() || (g_usingWifi && g_wifiMgr.isReady()), millis(), g_uart)) {
            g_system.shutdownMute();
            for (const uint32_t from = millis(); millis() - from < 500; vTaskDelay(1)) g_uart.pumpWs();      // the app hears that it is done
            if (then == FwUpdate::GO_BACK) {
                LOG_WARN("UPDATE", "WiFi does not run: back to the firmware before this one");
                esp_ota_mark_app_invalid_rollback_and_reboot();
            }
            ESP.restart();
        }
        #endif
        g_test.service(g_uart, g_pipelineReady);
        g_compare.service(&g_audioCmdQ);
        g_paramCtrl.flushResults();   // acks of commands that ran on the audio task
        {   // blocks that were removed from the graph: delete them once the audio task has let go of them
            std::unique_lock<std::recursive_mutex> lock(g_pipeline.graphLock(), std::try_to_lock);
            if (lock) g_pipeline.freeRetired();
        }
        #ifdef USING_AUX_IN
        followSecondInput();
        const bool portsOpen = g_pipeline.hasAux() == g_audioIO.wantsAux();
        #else
        const bool portsOpen = true;
        #endif

        // WiFi, at the start and when display menu, encoder or CLI changed the setting. It gets the memory that the rest leaves
        if (g_system.takeWifiRequest()) wifiDue = true;
        if (wifiDue && portsOpen) { wifiDue = false; applyWifi(); }
        logStreamPoll(g_uart, g_pipeline, g_isclockabsent ? 0 : (uint32_t)g_currentSampleRate);   // Debug tab

        if (g_usingWifi) {
            g_wifiMgr.loop();             // also without an app: it falls back to AP mode when the saved network is not there
            g_paramCtrl.pollWifiStatus();
            if (g_webServer.isWsConnected()) g_webServer.loop();    // Web server housekeeping
            g_uart.pumpWs();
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
            g_test.stop(&g_audioCmdQ);
            if (g_offReason != SoftLatch::OFF_BATTERY && g_pipelineReady && g_sounds.play(SOUND_SHUTDOWN, true)) {
                const uint32_t from = millis();
                while (g_sounds.playing() && g_pipelineReady && millis() - from < 7000) { g_system.updateMute(); vTaskDelay(1); }
                delay(150);             // what is still in the effects and in the DMA buffers
            }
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
            if (g_usingWifi) {
                WiFi.status() == WL_CONNECTED ? WiFi.disconnect(true) : WiFi.softAPdisconnect(true);
                WiFi.mode(WIFI_OFF);
                LOG_INFO("SYS", "WiFi Transceiver turned OFF.");
            } else {
                LOG_INFO("SYS", "WiFi Transceiver already OFF.");
            }
            #ifdef HAS_DISPLAY
            g_display.dark();
            #endif
            g_statusLED.fadeOff();
            LOG_INFO("SYS", "Status LED turned off.");
            delay(300);
            LOG_INFO("SYS", "System halted.");
            if (g_softLatchPinIsAvailable) SoftLatch::off((SoftLatch::OffReason)g_offReason);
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
            CrashRecord::freeRam(ESP.getFreeHeap());
        }

        if (nowMs - lastPerfMonitorMs >= 2000) {
            lastPerfMonitorMs = nowMs;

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
                #ifdef USING_AUX_IN
                LOG_INFO("PERF", "Second input: miss %lu", (unsigned long)g_audioIO.getAuxMisses());
                #endif
                logStacks();
                #ifdef HAS_DISPLAY
                const Display::Pace p = g_display.takePace();
                LOG_INFO("PERF", "Display: %lu pictures/s, %lu us each (menu and music %lu, sending %lu), longest pass %lu us, stack never used %lu", (unsigned long)p.perSecond, (unsigned long)p.us,
                         (unsigned long)p.menuUs, (unsigned long)p.sendUs, (unsigned long)p.maxUs, (unsigned long)g_display.stackFree());
                #endif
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
        uint8_t rgb[3];
        #ifdef HAS_PANEL
        const bool panelLight = g_panel.light(rgb);
        #else
        const bool panelLight = false;
        #endif
        if (panelLight) g_statusLED.set(rgb);
        else            g_statusLED.update(s_usage, s_heapPct, g_currentSampleRate, g_isclockabsent);

        #if defined(USING_BATTERY_MON) && !defined(HAS_DISPLAY)       // with a TFT its task does it: same bus as the touch panel
            if (g_battery.isPresent()) {
                g_battery.update();
            }
        #endif

        vTaskDelay(1);
    }
}

// ============================================================================
// Arduino Setup
// ============================================================================

static void mustRun(BaseType_t created, const char* task) {
    if (created != pdPASS) LOG_ERROR("INIT", "No memory for the task %s", task);
}

void setup() {
    g_system.muteEarly();           // amplifier muted from the first moment
    AudioIO::quietLines();          // before the waiting below: the source may give a clock already
    QuietPins::hold(false);         // still held if an app has just installed this firmware
    SoftLatch::begin(g_system.readPowerOnMs());             // holds the power on, or goes back to sleep if the device was switched off
    g_system.setStartInfo((uint8_t)esp_reset_reason(), SoftLatch::lastOff());
    g_startupSound = esp_reset_reason() == ESP_RST_POWERON || SoftLatch::lastOff() != SoftLatch::OFF_NONE;      // not after a restart
    if (g_softLatchPinIsAvailable) {
        g_statusLED.off();
        if (millis() < 1000) vTaskDelay(pdMS_TO_TICKS(1000 - millis())); // Allow time for power to stabilize before initializing components
    }

    #ifdef CONFIG_SPIRAM
    heap_caps_malloc_extmem_enable(1024);           // malloc() from 1 KB on goes to the PSRAM (4 KB before): the internal RAM is for what asks for it
    #endif
    logBegin();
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

    CrashRecord::load();                            // what the chip wrote when the firmware crashed: `crash` in the CLI of the app
    if (CrashRecord::text()[0]) LOG_WARN("INIT", "Crash on record:\n%s", CrashRecord::text());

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
    #ifndef ONLY_SERIAL
    g_access.begin();
    g_update.begin();
    #endif
    g_presetMgr.init();
    
    g_paramCtrl.init(&g_pipeline, &g_uart, &g_presetMgr, NULL);
    g_paramCtrl.setAudioQueue(&g_audioCmdQ);
    #ifdef USING_AUX_IN
    const bool secondInput = true;
    #else
    const bool secondInput = false;
    #endif
    if (g_sounds.begin(secondInput)) {
        g_paramCtrl.setSounds(&g_sounds);
        g_system.setSoundsAvailable(g_sounds.forSource());
    }
    g_btLink.begin(g_startupSound);
    g_presetMgr.setAudioQueue(&g_audioCmdQ);

    // WiFi comes last, on the control task: applyWifi()
    #ifdef ONLY_SERIAL
    LOG_INFO("INIT", "WiFi force disabled (ONLY_SERIAL mode)");
    #else
    if (!g_settingsMgr.getWifiEnabled()) LOG_INFO("INIT", "WiFi disabled (user setting)");
    #endif

    // 4. Load preset from default slot (configured in settings)
    uint8_t defaultSlot = g_presetMgr.getCurrentSlotIndex();
    LOG_INFO("INIT", "Auto-loading Preset Slot %d from NVS", defaultSlot);
    g_presetMgr.loadPreset(defaultSlot, g_pipeline);

    #ifdef HAS_PANEL
    g_panel.begin(&g_pipeline, &g_presetMgr, &g_paramCtrl, &g_audioCmdQ);
    #endif

    // 5. Init battery monitor
    #ifdef USING_BATTERY_MON
        g_paramCtrl.setBatteryMonitor(&g_battery);              // the task that reads it opens the bus: see i2c_bus.h
        g_battery.onCritical([]{ g_offReason = SoftLatch::OFF_BATTERY; g_userShutdownRequest = true; });
        g_battery.onLimit(Limiter::setBattery);
    #endif

    // 5.1 Display: volume and tone of its menu over the preset, then its task
    #ifdef HAS_DISPLAY
    DisplayLinks links;
    links.pipeline = &g_pipeline;
    links.presets  = &g_presetMgr;
    links.settings = &g_settingsMgr;
    links.params   = &g_paramCtrl;
    #ifndef ONLY_SERIAL
    links.wifi     = &g_wifiMgr;
    #endif
    #ifdef USING_BATTERY_MON
    links.battery  = &g_battery;
    #endif
    g_display.begin(links);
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
    mustRun(xTaskCreatePinnedToCore(
        audioTask,
        "AudioTask",
        AUDIO_TASK_STACK_SIZE,
        NULL,
        AUDIO_TASK_PRIORITY,
        &g_audioTaskHandle,
        AUDIO_TASK_CORE
    ), "AudioTask");
 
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
    mustRun(xTaskCreatePinnedToCore(
        g_audioSync.monitorTask,
        "SyncTask",
        SYNC_TASK_STACK_SIZE,
        NULL,
        SYNC_TASK_PRIORITY,
        &g_syncTaskHandle,
        SYNC_TASK_CORE
    ), "SyncTask");
    #endif
    
    // 8. Create control task (Core 0)
    mustRun(xTaskCreatePinnedToCore(
        controlTask,
        "ControlTask",
        CONTROL_TASK_STACK_SIZE,
        NULL,
        CONTROL_TASK_PRIORITY,
        &g_controlTaskHandle,
        CONTROL_TASK_CORE
    ), "ControlTask");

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

#pragma once
// What the tests of the TFT menu share: the device around it, the display task and the audio task, and ways to go through the pages.
// The knob turns on a thread of its own, the "display task"; the main thread is the audio task. SUITE is the name in the output.
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include "fake_control.h"
#include "edit_graph.h"
#include "effects/dsp_blocks.h"
#include "control/param/settings_manager.h"
#include "control/display/battery_monitor.h"
#include "control/display/menu.h"
#include "control/soft_latch.h"
#include "control/sys_cmd.h"

static int fails = 0;
static void check(bool ok, const char* name, const std::string& got = "") {
    printf("%s  " SUITE ": %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) { printf("      %s\n", got.substr(0, 1500).c_str()); fails++; }
}

// ── What the menu needs besides ─────────────────────────────────────────────
uint32_t g_ms = 1000;
AudioCmdQueue g_audioCmdQ;
volatile bool g_userShutdownRequest = false, g_shutdownButtonIsHolding = false;
volatile uint32_t g_shutdownCountdown = 0;
volatile uint8_t g_offReason = SoftLatch::OFF_BUTTON;
void BatteryMonitor::resetCoulombCounter() {}
static uint8_t g_light = 255;
static int g_lightWrites = 0;
static bool g_wifiOn = false;
uint8_t SettingsManager::getBrightness() { return g_light; }
bool SettingsManager::getWifiEnabled() { return g_wifiOn; }
static bool g_spectrumOn = true;
bool SettingsManager::getSpectrum() { return g_spectrumOn; }
void SettingsManager::setSpectrum(bool on) { g_spectrumOn = on; }
void SettingsManager::setBrightness(uint8_t v) { g_light = v; g_lightWrites++; }
void SettingsManager::setWifiEnabled(bool) {}
static float g_peak = 0;
float SystemControl::heardPeak() const { return g_peak; }
static std::vector<int> g_bt;
void Menu::bluetooth(Bluetooth what) { g_bt.push_back(what); }

// ── Audio task and display task ─────────────────────────────────────────────
static Menu& menu = *new Menu;
static SettingsManager settings;
static int direct = 0;                  // edits that did not go through the queue
static std::string lastDirect;
static bool g_app = false;              // is one connected
static const MenuView& v() { return menu.view(); }

/** All settings of all blocks, which are on, and the inputs of the mixers. */
static std::string state() {
    std::string s;
    static uint8_t rec[4096];
    for (int id = 1; id < 0x80; id++) {
        DspModule* m = pl->getModuleById((uint8_t)id);
        if (!m) continue;
        s += (char)('0' + m->isEnabled());
        s.append((char*)rec, packBlock(*m, rec, sizeof(rec)));
    }
    for (VolumeControl* c : { &pl->getMMParamGain(), &pl->getPreGain(), &pl->getPostGain() }) s += std::to_string(c->getGainDb()) + (c->isMuted() ? "m" : " ");
    const DspGraph& g = *pl->getGraph();
    s.append((const char*)g.wire, sizeof(GraphWire) * g.nWires);
    return s;
}
static void audio() {
    g_audioCmdQ.drain();
    if (pl->graphBusy()) pl->serviceGraph(true);
}
static std::string where() { return "page " + std::to_string((int)v().page) + " \"" + v().title + "\" focus " + std::to_string(v().focus); }

/** Something the user does. An edit has to wait for the audio task: as long as that does nothing, nothing may change. Returns whether
 *  something did in the end. */
static bool act(const std::function<void()>& what) {
    audio();
    const std::string before = state(), at = where();
    const uint32_t applied = g_audioCmdQ.getApplied();
    std::atomic<bool> done{false};
    std::thread t([&] { what(); done = true; });
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool early = state() != before;
    while (!done) { audio(); std::this_thread::yield(); }
    t.join();
    const bool changed = state() != before;
    if (early || (changed && g_audioCmdQ.getApplied() == applied)) { direct++; lastDirect = "last: " + at; }
    g_ms += 200;
    menu.update(g_ms, g_app);
    return changed;
}
static bool turn(int steps) { return act([steps] { menu.turn(steps, g_ms); }); }
static bool click() { return act([] { menu.click(g_ms); }); }
static bool hold()  { return act([] { menu.hold(g_ms); }); }
static bool tap(int item) { return act([item] { menu.tap(item, g_ms); }); }
static void later(uint32_t ms) { for (uint32_t i = 0; i < ms; i += 20) { g_ms += 20; menu.update(g_ms, false); } }

static void focus(int item) { for (int i = 0; v().focus != item && i < 200; i++) turn(v().focus < item ? 1 : -1); }
static void home() { for (int i = 0; i < 20 && v().page != Page::HOME; i++) hold(); }
static int find(const char* name) { for (int i = 0; i < v().rows; i++) if (!strcmp(v().row[i].name, name)) return i; return -99; }
static bool go(const char* name) { const int i = find(name); if (i < 0) return false; focus(i); click(); return true; }
static void openList() { home(); hold(); go("Effects"); }
static bool openPage(const char* name) { openList(); return go(name) && !strcmp(v().title, name); }
static std::string rows() { std::string s; for (int i = 0; i < v().rows; i++) s += (i ? ", " : "") + std::string(v().row[i].name); return s; }

/** Factory graph with changes, as the app sends it. */
static void useGraph(const std::function<void(DspGraph&)>& edit) {
    std::unique_ptr<DspPipeline::GraphUpdate> u(new DspPipeline::GraphUpdate);
    pl->factoryGraph(u->graph);
    edit(u->graph);
    const GraphResult r = pl->prepareGraph(*u);
    if (r.err != GRAPH_OK) { check(false, "graph of the test", std::to_string(r.err) + " " + std::to_string(r.node)); return; }
    pl->useGraph(*u);
    for (int i = 0; i < 200 && pl->graphBusy(); i++) pl->serviceGraph(true);
    pl->freeRetired();
    later(200);
}
static void factory(DspGraph&) {}
static void moveBlock(DspGraph& g, uint8_t id, uint8_t before) { const uint8_t kind = pl->getModuleById(id)->getBlockType(); removeNode(g, id); insert(g, id, kind, before); }
static const uint8_t REMOVABLE[] = { MODULE_ID_EQ_DSP_1, MODULE_ID_EQ_DSP_2, MODULE_ID_LEFTRIGHT_EQ, MODULE_ID_ISF_1, MODULE_ID_ISF_2, MODULE_ID_COMPANDER,
                                     MODULE_ID_EXCITER, MODULE_ID_DYNAMIC_BASS, MODULE_ID_DYNAMIC_EQ, MODULE_ID_DRC };
static const uint8_t MIX = 0x90;

/** The device as it starts with a stored volume of -9 dB and the tones 2, 0, -3 dB. */
static void startMenu(WiFiManager* wifi = nullptr, BatteryMonitor* battery = nullptr) {
    startDevice();
    pm.setAudioQueue(&g_audioCmdQ); pc.setAudioQueue(&g_audioCmdQ);
    g_audioCmdQ.stallUs = g_audioCmdQ.syncTimeoutUs = 60000000;         // the audio task is never taken for dead
    pm.loadPreset(0, *pl);
    MainMenuParam stored = { -9, { 2, 0, -3 } };
    pm.saveMainMenuParam(&stored);
    DisplayLinks l;
    l.pipeline = pl; l.presets = &pm; l.settings = &settings; l.params = &pc; l.wifi = wifi; l.battery = battery;
    menu.begin(l, g_ms);                                                // as at boot, before the audio runs
    menu.update(g_ms += 200, false);
}

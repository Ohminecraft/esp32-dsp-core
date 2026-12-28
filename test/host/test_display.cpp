// Host test of the TFT menu (src/control/display/display.cpp) with a TFT that only remembers texts, the real pipeline and presets.
// The knob turns on a thread of its own, the "display task"; the main thread is the audio task.
#include <atomic>
#include <functional>
#include "fake_control.h"
#include "edit_graph.h"
#include "effects/dsp_blocks.h"
#include "control/param/settings_manager.h"
#include "control/display/battery_monitor.h"
#define private public                  // where the focus is, and which page is open
#include "control/display/display.h"
#undef private

static int fails = 0;
static void check(bool ok, const char* name, const std::string& got = "") {
    printf("%s  display: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) { printf("      %s\n", got.substr(0, 1500).c_str()); fails++; }
}

// ── What the display needs besides ──────────────────────────────────────────
uint32_t g_ms = 1000;
HardwareSerial Serial2;
AudioCmdQueue g_audioCmdQ;
volatile bool g_userShutdownRequest = false, g_timerShutdownTriggered = false, g_softLatchPinIsAvailable = false, g_shutdownButtonIsHolding = false;
volatile uint32_t g_shutdownCountdown = 0;
volatile uint8_t g_offReason = 0;
static bool g_button = false;           // power button
bool SoftLatch::buttonDown() { return g_button; }
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t, uint8_t) {}
int  digitalRead(uint8_t) { return HIGH; }
void BatteryMonitor::update() {}
void BatteryMonitor::applyConfig() {}
void BatteryMonitor::resetCoulombCounter() {}
uint8_t SettingsManager::getBrightness() { return 255; }
bool SettingsManager::getWifiEnabled() { return false; }
void SettingsManager::setBrightness(uint8_t) {}
void SettingsManager::setWifiEnabled(bool) {}

// ── Audio task and display task ─────────────────────────────────────────────
static Display& tft = *new Display;
static int direct = 0;                  // edits that did not go through the queue
static std::string lastDirect;

/** All settings of the built-in blocks, and which are on. */
static std::string state() {
    std::string s;
    static uint8_t rec[4096];
    for (uint8_t id = 1; id < 0x20; id++) {
        DspModule* m = pl->getModuleById(id);
        if (!m) continue;
        s += (char)('0' + m->isEnabled());
        s.append((char*)rec, packBlock(*m, rec, sizeof(rec)));
    }
    for (VolumeControl* v : { &pl->getMMParamGain(), &pl->getPreGain(), &pl->getPostGain() }) s += std::to_string(v->getGainDb()) + (v->isMuted() ? "m" : " ");
    return s;
}
static void audio() {
    g_audioCmdQ.drain();
    if (pl->graphBusy()) pl->serviceGraph(true);
}

/** One event of the knob. An edit has to wait for the audio task: as long as that does nothing, nothing may change. Returns whether
 *  something did in the end. */
static bool turn(EncoderEvent e) {
    static const char* const EVENTS[] = { "ccw", "none", "cw", "click", "double", "hold3" };
    audio();
    const std::string before = state(), where = "screen " + std::to_string((int)tft.currentScreen()) + " effect " + std::to_string((int)tft.currentNav().module)
                                              + " item " + std::to_string(tft._focusIdx) + " " + EVENTS[(int)e + 1];
    const uint32_t applied = g_audioCmdQ.getApplied();
    std::atomic<bool> done{false};
    std::thread t([&] { tft.update(e); done = true; });
    for (int i = 0; i < 5 && !done; i++) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool early = state() != before;
    while (!done) { audio(); std::this_thread::yield(); }
    t.join();
    const bool changed = state() != before;
    if (early || (changed && g_audioCmdQ.getApplied() == applied)) { direct++; lastDirect = "last: " + where; }
    g_ms += 1000;                       // animations end
    tft.update(EncoderEvent::NONE);
    return changed;
}
static void focus(int item) { for (int i = 0; tft._focusIdx != item && i < 100; i++) turn(EncoderEvent::CW); }
static void home() { while (tft.currentScreen() != ScreenID::MAIN_MENU) turn(EncoderEvent::SW_HOLD3); tft._mainMenuTab = 0; tft._focusIdx = 1; }
static void openList() { home(); turn(EncoderEvent::SW_DOUBLE); }
static std::string text() { std::string s; for (auto& t : tft._spr.texts) s += t + "|"; return s; }
static bool shows(const char* t) { return ("|" + text()).find("|" + std::string(t) + "|") != std::string::npos; }

/** The effects of the list, from top to bottom. It has to be open. */
static std::vector<std::string> effects() {
    std::vector<std::string> all;
    const int back = tft.getItemCount() - 1;
    for (int i = MAX_PRESET_SLOTS + 1; i < back; i++) {
        focus(i);
        for (auto& r : tft._spr.rows) if (std::find(all.begin(), all.end(), r) == all.end()) all.push_back(r);
    }
    return all;
}
static std::string joined(const std::vector<std::string>& v) { std::string s; for (auto& x : v) s += (s.empty() ? "" : ", ") + x; return s; }
/** Opens the page of an effect. */
static bool openPage(const char* name) {
    openList();
    const std::vector<std::string> all = effects();
    const auto it = std::find(all.begin(), all.end(), name);
    if (it == all.end()) return false;
    focus(MAX_PRESET_SLOTS + 1 + (int)(it - all.begin()));
    turn(EncoderEvent::SW_DOUBLE);
    return true;
}

/** Factory graph with changes, as the app sends it. */
static void useGraph(const std::function<void(DspGraph&)>& edit) {
    DspPipeline::GraphUpdate* u = new DspPipeline::GraphUpdate;
    pl->factoryGraph(u->graph);
    edit(u->graph);
    if (pl->prepareGraph(*u).err != GRAPH_OK) check(false, "graph of the test");
    else {
        pl->useGraph(*u);
        for (int i = 0; i < 200 && pl->graphBusy(); i++) pl->serviceGraph(true);
        pl->freeRetired();
    }
    delete u;
}
static void factory(DspGraph&) {}
static void moveBlock(DspGraph& g, uint8_t id, uint8_t before) { const uint8_t kind = pl->getModuleById(id)->getBlockType(); removeNode(g, id); insert(g, id, kind, before); }
/** Effects of the menu that a graph can do without. */
static const uint8_t REMOVABLE[] = { MODULE_ID_EQ_DSP_1, MODULE_ID_EQ_DSP_2, MODULE_ID_LEFTRIGHT_EQ, MODULE_ID_ISF_1, MODULE_ID_ISF_2, MODULE_ID_COMPANDER,
                                     MODULE_ID_EXCITER, MODULE_ID_DYNAMIC_BASS, MODULE_ID_DYNAMIC_EQ, MODULE_ID_DRC };

// ── The list of effects ─────────────────────────────────────────────────────
static void list() {
#ifdef USING_SUB_OUT
    const char* all = "Pre Gain, Compander, Exciter, Dynamic Bass, DynEQ Thresholds, DynEQ - Low, DynEQ - High, ISF EQ 1, EQ 1, EQ 2, Left EQ, Right EQ, DRC, Post Gain, ISF EQ 2";
#else
    const char* all = "Pre Gain, Compander, Exciter, Dynamic Bass, DynEQ Thresholds, DynEQ - Low, DynEQ - High, ISF EQ 1, ISF EQ 2, EQ 1, EQ 2, Left EQ, Right EQ, DRC, Post Gain";
#endif
    openList();
    std::string got = joined(effects());
    check(got == all, "the effects of the factory graph, first the main path, then the sub", got);

    useGraph([](DspGraph& g) {
        for (uint8_t id : { MODULE_ID_EQ_DSP_2, MODULE_ID_COMPANDER, MODULE_ID_ISF_2 }) removeNode(g, id);
        moveBlock(g, MODULE_ID_DRC, MODULE_ID_EXCITER);
        insert(g, 0x20, BLOCK_EQ, MODULE_ID_EXCITER);
    });
    openList();
    got = joined(effects());
    check(got == "Pre Gain, DRC, Exciter, Dynamic Bass, DynEQ Thresholds, DynEQ - Low, DynEQ - High, ISF EQ 1, EQ 1, Left EQ, Right EQ, Post Gain",
          "only those that are in the graph, in its order", got);

    useGraph(factory);
    openPage("EQ 1");
    check(tft.currentScreen() == ScreenID::EFFECT_EQ_COMMON && shows("EQ 1"), "a page of an effect", text());
    useGraph([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_2); });
    turn(EncoderEvent::NONE);
    check(tft.currentScreen() == ScreenID::EFFECT_EQ_COMMON && shows("EQ 1"), "it stays while another effect is taken out", text());
    useGraph([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_1); });
    turn(EncoderEvent::NONE);
    check(tft.currentScreen() == ScreenID::DSP_LIST, "an effect that is taken out closes its page", text());

    useGraph(factory);
    openList();
    focus(tft.getItemCount() - 2);
    useGraph([](DspGraph& g) { for (uint8_t id : REMOVABLE) removeNode(g, id); });
    turn(EncoderEvent::NONE);
    check(tft._focusIdx < tft.getItemCount(), "the focus stays inside a list that got shorter", std::to_string(tft._focusIdx) + " of " + std::to_string(tft.getItemCount()));
    got = joined(effects());
    check(got == "Pre Gain, Post Gain", "a graph with nothing but gains", got);
    useGraph(factory);
}

// ── Meters on the first screen ──────────────────────────────────────────────
static void meters() {
    home();
    for (uint8_t id : { MODULE_ID_COMPANDER, MODULE_ID_DRC, MODULE_ID_ISF_2 }) pl->getModuleById(id)->enable();
#ifdef USING_SUB_OUT
    pl->getSubGain().enable();
#endif
    turn(EncoderEvent::NONE);
    check(shows("Comp") && shows("DRC") && shows("ISF2"), "meters of the effects that are on", text());
#ifdef USING_SUB_OUT
    pl->getSubGain().disable();
    turn(EncoderEvent::NONE);
    check(shows("Comp") && !shows("ISF2"), "none of an effect of the sub while that is off", text());
#endif
    useGraph([](DspGraph& g) { removeNode(g, MODULE_ID_COMPANDER); });
    pl->getCompander().enable();
    turn(EncoderEvent::NONE);
    check(!shows("Comp") && shows("DRC"), "none of an effect that is not in the graph", text());
    useGraph(factory);
}

// ── Edits ───────────────────────────────────────────────────────────────────
/** Clicks the item with the focus, turns the knob and clicks again. Did anything change? */
static bool edit() {
    bool changed = turn(EncoderEvent::SW);
    if (!tft._editMode) return changed;
    changed |= turn(EncoderEvent::CW);
    changed |= turn(EncoderEvent::CCW);
    if (!changed) changed = turn(EncoderEvent::CCW);
    turn(EncoderEvent::SW);
    return changed;
}
/** Ends the keypad with a number. */
static bool enter(const char* number) {
    if (tft.currentScreen() != ScreenID::KEYBOARD) return false;
    strcpy(tft._kb.buf, number); tft._kb.len = (uint8_t)strlen(number);
    tft._kb.cursorRow = 4; tft._kb.cursorCol = 2;
    return turn(EncoderEvent::SW);
}
static void edits() {
    std::string dead;                   // items that did nothing
    auto all = [&](std::string page, int from, int n) { for (int i = from; i < from + n; i++) { focus(i); if (!edit()) dead += " " + page + " " + std::to_string(i) + ","; } };
    auto open = [&](const char* page) { if (openPage(page)) return true; dead += std::string(" no page ") + page + ","; return false; };
    auto band = [&](std::string page) {
        focus(tft.getItemCount() - 2); turn(EncoderEvent::SW);          // graph
        focus(1); turn(EncoderEvent::SW);                               // band 2
        if (tft.currentScreen() == ScreenID::EQ_BAND_EDIT) { all(page, 1, 3); all(page, 0, 1); }
        else dead += " no band " + page + ",";
    };
    direct = 0;

    home();
    for (int i = 1; i <= 4; i++) { focus(i); if (!turn(EncoderEvent::CCW)) dead += " " + std::to_string(i); turn(EncoderEvent::SW); }
    check(dead.empty(), "volume, bass, mid and treble", dead);

    dead = "";
    for (const char* page : { "Pre Gain", "Compander", "Exciter", "Dynamic Bass", "DynEQ Thresholds", "Post Gain" })
        if (open(page)) all(page, 0, tft.getItemCount() - 1);
    check(dead.empty(), "every value of the plain pages", dead);

    dead = "";
    for (const char* page : { "EQ 1", "EQ 2", "Left EQ", "Right EQ", "DynEQ - Low", "DynEQ - High" }) {
        if (!open(page)) continue;
        ParametricEQ* eq = tft.getEqPtr(tft.currentNav().module);
        EQFilterParams p = eq->getBandParams(1); p.enabled = 0; p.type = EQ_FILTER_TYPE_PEAKING; p.f0 = 1000; p.Q = FLOAT_TO_Q_Q610(1.0f); eq->setBand(1, p);
        all(page, 0, 3);                                                // pregain, switches of two bands
        band(std::string("band of ") + page);
    }
    check(dead.empty(), "every value of the EQs", dead);

    dead = "";
    for (const char* page : { "ISF EQ 1", "ISF EQ 2" }) {
        if (!open(page)) continue;
        IndexSelectableFilter& isf = *tft.getIsfPtr(tft.currentNav().module);
        isf.setNumPresets(2);
        all(page, 3, 2);                                                // one preset more, one less
        for (int i = 0; i < 3; i++) { focus(i); turn(EncoderEvent::SW); if (!enter("9")) dead += std::string(" ") + page + " " + std::to_string(i) + ","; }
        focus(5 + 1); turn(EncoderEvent::SW);                           // second preset
        all(std::string("preset of ") + page, 0, 3);
        band(std::string("band of ") + page);
    }
    check(dead.empty(), "every value of the ISF", dead);

    dead = "";
    if (open("DRC")) {
        DRC& drc = pl->getDrc();
        drc.setMode(DRC_MODE_2BAND); drc.setCrossoverType(DRC_CF_LR4);
        all("DRC", 0, 2);
        drc.setMode(DRC_MODE_3BAND); drc.setCrossoverType(DRC_CF_QCTRL_2);
        for (int i = 2; i < 6; i++) { focus(i); turn(EncoderEvent::SW); if (!enter(i % 2 ? "2.5" : "777")) dead += " crossover " + std::to_string(i) + ","; }
        focus(tft.getItemCount() - 2); turn(EncoderEvent::SW);
        focus(1); turn(EncoderEvent::SW);
        if (tft.currentScreen() == ScreenID::DRC_BAND_PARAMS) all("DRC band", 0, 6);
        else dead += " no band";
    }
    check(dead.empty(), "every value of the DRC", dead);

    dead = "";
    openList();
    for (int i = MAX_PRESET_SLOTS + 1; i < tft.getItemCount() - 1; i++) {
        focus(i);
        if (!turn(EncoderEvent::SW)) dead += " " + std::to_string(i - MAX_PRESET_SLOTS - 1);
    }
#ifdef USING_SUB_OUT
    check(dead == " 0 13", "the switch of every effect but Pre Gain and Post Gain", dead);
#else
    check(dead == " 0 14", "the switch of every effect but Pre Gain and Post Gain", dead);
#endif
    check(direct == 0, "every edit goes through the audio task", std::to_string(direct) + " did not, " + lastDirect);
}

// ── Anything, in any order ──────────────────────────────────────────────────
static void anything(int steps) {
    Rng r{ 7 };
    direct = 0;
    int bad = 0;
    std::string where;
    for (int i = 0; i < steps; i++) {
        if (r.pick(60) == 0) useGraph([&](DspGraph& g) { for (uint8_t id : REMOVABLE) if (r.pick(4) == 0) removeNode(g, id); });
        const int e = r.pick(20);
        turn(e < 7 ? EncoderEvent::CW : e < 10 ? EncoderEvent::CCW : e < 16 ? EncoderEvent::SW : e < 19 ? EncoderEvent::SW_DOUBLE : r.pick(4) ? EncoderEvent::NONE : EncoderEvent::SW_HOLD3);
        const int n = tft.getItemCount();
        const DspModule* m = tft.getModulePtr(tft.currentNav().module);
        const DspGraph& g = *pl->getGraph();
        bool there = !m;
        for (int k = 0; m && k < g.nNodes; k++) there |= g.node[k].id == m->getModuleId();
        if (there && tft._focusIdx < n) continue;
        bad++;
        where = "screen " + std::to_string((int)tft.currentScreen()) + " item " + std::to_string(tft._focusIdx) + " of " + std::to_string(n) + (there ? "" : ", its effect is not in the graph");
    }
    check(bad == 0, "the focus is always on an item of an effect that is there", std::to_string(bad) + " times not, last " + where);
    check(direct == 0, "whatever is done goes through the audio task", std::to_string(direct) + " did not, " + lastDirect);
}

/** The power button and 30 minutes without music: the page for 5 seconds, then off. Last, the menu does not come back from it. */
static void timerShutdown() {
    int ms = 0;
    g_softLatchPinIsAvailable = g_button = true;
    for (; ms < 20000 && !tft._powerOffScreenActive; ms += 10) { g_ms += 10; tft.update(EncoderEvent::NONE); }
    check(ms >= 4900 && ms <= 5200 && !g_userShutdownRequest, "power button: held for the time set, then the page", std::to_string(ms) + " ms");
    tft._powerOffScreenActive = g_softLatchPinIsAvailable = g_button = false;

    g_timerShutdownTriggered = true;
    ms = 0;
    for (; ms < 20000 && !g_userShutdownRequest; ms += 10) { g_ms += 10; tft.update(EncoderEvent::NONE); }
    check(g_userShutdownRequest && ms >= 4900 && ms <= 5200, "no clock: switched off after the page", std::to_string(ms) + " ms");
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    startDevice();
    pm.setAudioQueue(&g_audioCmdQ); pc.setAudioQueue(&g_audioCmdQ);
    g_audioCmdQ.stallUs = g_audioCmdQ.syncTimeoutUs = 60000000;         // the audio task is never taken for dead
    tft.init();
    tft.setPipeline(pl, &pm);                                           // as at boot, before the audio runs
    g_ms += 5000;
    turn(EncoderEvent::NONE);
    check(tft.currentScreen() == ScreenID::MAIN_MENU, "comes up", text());
    list();
    meters();
    edits();
    anything(3000);
    timerShutdown();
    return fails ? 1 : 0;
}

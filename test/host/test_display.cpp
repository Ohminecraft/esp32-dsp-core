// The TFT menu (src/control/display/menu.*) with the real pipeline and presets: what it lists, what the knob and a finger do.
#define SUITE "display"
#include "fake_menu.h"
#include "control/display/spectrum.h"

// ── Volume and tone ─────────────────────────────────────────────────────────
static void volume() {
    auto vol = [] { return pl->getMMParamGain().getGainDb() / 256.0f; };
    auto tone = [](int i) { return pl->getPreEq().getBandParams((uint8_t)i).gain / 256.0f; };
    home();
    turn(-1);
    check(vol() == -10 && v().home.volume == -10 && !v().home.active, "the knob turns the volume", std::to_string(vol()));
    turn(-100);
    check(pl->getMMParamGain().isMuted() && v().home.silent, "at its end it is silent");
    turn(44);
    check(vol() == -20 && !pl->getMMParamGain().isMuted(), "and comes back", std::to_string(vol()));
    std::string got;
    for (int i = 0; i < 3; i++) { click(); turn(i + 1); got += std::to_string(v().home.active) + ":" + std::to_string((int)tone(i)) + " "; }
    check(got == "1:3 2:2 3:0 ", "a click goes on to bass, mid and treble", got);
    click();
    check(v().home.active == 0, "and back to the volume", std::to_string(v().home.active));
    click(); later(8200);
    check(v().home.active == 0, "a tone left alone for 8 s: volume again");

    g_step = 3; g_low = -6; g_high = 9;
    click(); turn(30); const float top = tone(0); turn(-30);
    check(top == 9 && tone(0) == -6, "bass: from end to end of its range", std::to_string(top) + " " + std::to_string(tone(0)));
    turn(1); check(tone(0) == -3, "one step has the dB that were set", std::to_string(tone(0)));
    g_step = 1; g_low = -16; g_high = 16;
    home(); later(9000);

    act([] { menu.setHome(0, -12.3f, g_ms); }); const float v1 = vol();
    act([] { menu.setHome(3, 4.2f, g_ms); });
    check(v1 == -12.5f && tone(2) == 4 && v().home.active == 3, "a finger sets both in steps of 0.5 dB", std::to_string(v1) + " " + std::to_string(tone(2)));
    later(9000);
    MainMenuParam stored; pm.loadMainMenuParam(&stored);
    check(stored.vol == -12.5f && stored.tone[2] == 4, "stored a while after the last change", std::to_string(stored.vol));
    pl->getMMParamGain().setGainDb(-7 * 256);       // the app
    later(300); turn(1);
    check(vol() == -6, "goes on from what the app has set", std::to_string(vol()));

    g_peak = 0.5f; later(100); const int loud = v().home.level; g_peak = 0; later(500); const int less = v().home.level; later(6000);
    check(abs(loud + 385) < 3 && less < loud - 600 && less > -96 * 64 && v().home.level == -96 * 64, "the level comes up at once and falls slowly", std::to_string(loud) + " " + std::to_string(less));
    s_fs = 0; g_peak = 1; later(100); check(v().home.level == -96 * 64 && v().home.rate == 0, "no clock: no level"); s_fs = 48000; g_peak = 0;
}

// ── The list of effects ─────────────────────────────────────────────────────
static void list() {
#ifdef USING_SUB_OUT
    const char* all = "Pre Gain, Compander, Exciter, Dynamic Bass, Dynamic EQ, ISF 1, EQ 1, EQ 2, Left/Right EQ, DRC, Post Gain, Sub Dynamic Bass, Sub EQ, Sub Dynamic EQ, ISF 2, Sub DRC, Sub Gain";
#else
    const char* all = "Pre Gain, Compander, Exciter, Dynamic Bass, Dynamic EQ, ISF 1, ISF 2, EQ 1, EQ 2, Left/Right EQ, DRC, Post Gain";
#endif
    useGraph(factory);
    openList();
    check(v().page == Page::EFFECTS && rows() == all, "the effects of the factory graph, first the main path, then the sub", rows());
    std::string wrong;
    for (int i = 0; i < v().rows; i++) {
        const MenuRow& r = v().row[i];
        const bool gain = !strcmp(r.name, "Pre Gain") || !strcmp(r.name, "Post Gain");
        if (r.toggle == gain) wrong += std::string(" ") + r.name + " switch";
        if (r.thumb == (gain || !strcmp(r.name, "Sub Gain") || !strcmp(r.name, "Exciter"))) wrong += std::string(" ") + r.name + " curve";
#ifdef USING_SUB_OUT
        if (r.sub != (strstr(r.name, "Sub") || !strcmp(r.name, "ISF 2"))) wrong += std::string(" ") + r.name + " sub";
#endif
    }
    check(wrong.empty(), "switches, curves and which are of the sub", wrong);

    // One of every type that there is, so that none is forgotten when there is a new one
    wrong.clear();
    useGraph([](DspGraph& g) { for (uint8_t t = 1; t < BLOCK_TYPES; t++) if (t != BLOCK_OLD_VIRTUAL_BASS && t != BLOCK_OLD_CROSSOVER) { insert(g, 0x20 + t, t, MODULE_ID_POST_GAIN); g.node[g.nNodes - 1].num = 9; } });
    openList();
    int added = 0;
    for (int i = 0; i < v().rows; i++) if (strstr(v().row[i].name, " 9")) { added++; if (!v().row[i].thumb && v().row[i].symbol == Symbol::EFFECTS) wrong += std::string(" ") + v().row[i].name; }
    check(added == BLOCK_TYPES - 3 && wrong.empty(), "every effect has a curve or an icon of its own", std::to_string(added) + wrong);

    useGraph([](DspGraph& g) {
        for (uint8_t id : { MODULE_ID_EQ_DSP_2, MODULE_ID_COMPANDER, MODULE_ID_ISF_2 }) removeNode(g, id);
        moveBlock(g, MODULE_ID_DRC, MODULE_ID_EXCITER);
        insert(g, 0x20, BLOCK_EQ, MODULE_ID_EXCITER); g.node[g.nNodes - 1].num = 3;
        insert(g, 0x21, BLOCK_LIMITER, MODULE_ID_POST_GAIN); setName(g, 0x21, "Loa ph\xE1\xBA\xA3i");
        insertMixer(g, MIX, MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN); g.node[g.nNodes - 1].num = 1;
    });
    openList();
    const std::string got = rows();
    check(got.find("Pre Gain, DRC, EQ 3, Exciter, Dynamic Bass, Dynamic EQ, ISF 1, EQ 1, Left/Right EQ, Loa ph\xE1\xBA\xA3i, Post Gain") == 0 && got.find(", Mixer 1") == got.size() - 9,
          "only those that are in the graph, in its order, added ones with their names, mixers last", got);

    useGraph(factory);
    openPage("EQ 1");
    check(v().page == Page::BLOCK && !strcmp(v().title, "EQ 1") && v().pane.kind == MenuPane::FREQUENCY, "a page of an effect", where());
    useGraph([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_2); });
    check(v().page == Page::BLOCK && !strcmp(v().title, "EQ 1"), "it stays while another effect is taken out", where());
    go("2  Peak");
    check(!strcmp(v().title, "Band 2"), "a page of a band", where());
    useGraph([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_1); });
    check(v().page == Page::EFFECTS, "an effect that is taken out closes its pages", where());

    useGraph(factory);
    openList();
    focus(find("DRC"));
    useGraph([](DspGraph& g) { removeNode(g, MODULE_ID_EQ_DSP_1); removeNode(g, MODULE_ID_EXCITER); });
    check(v().focus == find("DRC"), "the focus stays on its effect in another graph", where());
    focus(v().rows - 1);
    useGraph([](DspGraph& g) { for (uint8_t id : REMOVABLE) removeNode(g, id); });
    check(v().focus >= 0 && v().focus < v().rows, "and inside a list that got shorter", where() + " of " + std::to_string(v().rows));
    useGraph(factory);

    openPage("EQ 2");
    check(!pl->getEqDsp_2().isEnabled() && v().focus == MenuView::SWITCH, "an effect that is off: the focus is on its switch", where());
    click();
    check(pl->getEqDsp_2().isEnabled() && v().switchOn, "a click switches it on");
    hold(); go("EQ 2");
    check(v().focus == 0, "one that is on: on its first value", where());
}

// ── Graphs of the effects ───────────────────────────────────────────────────
static void panes() {
    useGraph(factory);
    std::string wrong;
    struct { const char* name; MenuPane::Kind kind; int curves; } P[] = {
        { "EQ 1", MenuPane::FREQUENCY, 1 }, { "Left/Right EQ", MenuPane::FREQUENCY, 2 }, { "Dynamic EQ", MenuPane::FREQUENCY, 3 }, { "ISF 1", MenuPane::FREQUENCY, 1 },
        { "Dynamic Bass", MenuPane::FREQUENCY, 1 }, { "Compander", MenuPane::LEVELS, 1 }, { "Exciter", MenuPane::NONE, 0 } };
    for (auto& p : P) { openPage(p.name); if (v().pane.kind != p.kind || v().pane.curves != p.curves) wrong += std::string(" ") + p.name + " " + std::to_string(v().pane.curves); }
    check(wrong.empty(), "each effect has the curves that fit", wrong);

    ParametricEQ& eq = pl->getEqDsp_1();
    for (int i = 0; i < 3; i++) { EQFilterParams b = {}; b.enabled = i != 2; b.f0 = (uint16_t)(100 << i); b.Q = 1024; b.gain = (int16_t)(256 * 4); eq.setBand((uint8_t)i, b); }
    openPage("EQ 1");
    const int dots = v().pane.dots;
    go("3  Peak");
    check(dots == 2 && v().pane.dots == 3 && v().pane.dot[2].chosen && !v().pane.dot[2].on && v().pane.dot[2].db == 256,
          "points: the bands that are on, and the one that is open", std::to_string(dots) + " " + std::to_string(v().pane.dots));

    DRC& d = pl->getDrc();
    d.setEnabled(true); d.setMode(DRC_MODE_3BAND);
    openPage("DRC");
    const bool three = v().pane.curves == 3 && v().pane.bars == 3 && !strcmp(v().pane.bar[1].name, "Mid");
    go("Mid band");
    check(three && v().pane.curves == 1 && v().pane.threshold != MenuPane::NO_LEVEL && v().pane.bars == 3, "DRC: a curve and a bar for each band, on the page of one its own",
          std::to_string(v().pane.curves) + " " + std::to_string(v().pane.bars));
    d.setMode(DRC_MODE_FULLBAND);
    later(200);
    check(v().page == Page::BLOCK && !strcmp(v().title, "DRC"), "a band that is gone closes its page", where());
    d.setEnabled(false); later(200);
    check(v().pane.level == MenuPane::NO_LEVEL && !v().pane.bars, "off: nothing moves");
}

// ── Edits ───────────────────────────────────────────────────────────────────
/** Clicks the row, turns the knob and clicks again. Did anything change? */
static bool edit(int row) {
    focus(row);
    bool changed = click();
    if (!v().editing) return changed;
    changed |= turn(1);
    if (!changed) changed = turn(-1);
    click();
    return changed;
}
/** Every row of the page, and those behind it. */
static int page(std::string& dead, int depth) {
    int n = 0;
    const std::string title = v().title;
    if (v().hasSwitch) { focus(MenuView::SWITCH); if (!click()) dead += " switch of " + title + ","; click(); n++; }
    for (int i = 0; i < v().rows; i++) {
        const MenuRow r = v().row[i];
        if (r.look == MenuRow::READING) continue;
        if (r.look == MenuRow::OPEN) {
            if (depth == 0 && i > 3 && !strncmp(r.name, "4  ", 3)) continue;
            focus(i); click();
            if (!strcmp(v().title, title.c_str())) { dead += " no page " + title + "/" + r.name + ","; continue; }
            n += page(dead, depth + 1);
            hold();
            if (v().focus != i) dead += " focus lost behind " + title + "/" + r.name + ",";
            continue;
        }
        n++;
        if (!edit(i)) dead += " " + title + "/" + r.name + ",";
        else if (r.look == MenuRow::SWITCH || (r.look == MenuRow::VALUE && !r.scale)) while (strcmp(v().row[i].name, r.name)) { focus(i); if (!edit(i)) break; }
    }
    return n;
}
static void edits() {
    useGraph([](DspGraph& g) {
        for (uint8_t t : TYPES) { insert(g, (uint8_t)(0x20 + t), t, MODULE_ID_DRC); g.node[g.nNodes - 1].num = 9; }
        insertMixer(g, MIX, MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN); g.node[g.nNodes - 1].num = 1;
    });
    direct = 0;
    std::string dead;
    openList();
    std::vector<std::string> names;
    for (int i = 0; i < v().rows; i++) names.push_back(v().row[i].name);
    int n = 0;
    for (const std::string& name : names) {
        if (!openPage(name.c_str())) { dead += " no page " + name + ","; continue; }
        n += page(dead, 0);
    }
    check(dead.empty() && n > 700, "every row of every effect changes something", std::to_string(n) + " rows, dead:" + dead);
    check(direct == 0, "every edit goes through the audio task", std::to_string(direct) + " did not, " + lastDirect);

    openPage("EQ 1");
    pl->getEqDsp_1().setPregain(0);
    focus(0); click(); turn(3); const int slow = pl->getEqDsp_1().getPregain();
    act([] { menu.turn(1, g_ms); menu.turn(1, g_ms + 20); menu.turn(1, g_ms + 40); });
    const int fast = pl->getEqDsp_1().getPregain() - slow;
    check(slow == 3 * 128 && fast == 11 * 128, "turned fast it goes further", std::to_string(slow) + " " + std::to_string(fast));
    hold();
    check(!v().editing && v().page == Page::BLOCK, "holding the knob ends editing, not the page", where());

    // a finger
    tap(0); const bool edits = v().editing && !v().byKnob; act([] { menu.nudge(-1, g_ms); }); const int nudged = pl->getEqDsp_1().getPregain() - slow - fast;
    tap(0);
    check(edits && nudged == -128 && !v().editing, "finger: a tap edits, - and + change by one step", std::to_string(nudged));
    tap(MenuView::BACK);
    const int eq = find("EQ 1"); const bool was = pl->getEqDsp_1().isEnabled();
    act([eq] { menu.toggle(eq, g_ms); });
    check(v().page == Page::EFFECTS && pl->getEqDsp_1().isEnabled() != was, "a tap on the switch in the list does not open the page", where());
    tap(99); tap(-7);
    check(v().page == Page::EFFECTS, "a tap beside everything does nothing");
}

// ── Presets, Bluetooth, settings ────────────────────────────────────────────
static void rest() {
    useGraph(factory);
    home(); hold(); go("Presets");
    check(v().tiles == MAX_PRESET_SLOTS && v().focus == pm.getCurrentPresetIndex() && v().row[1].dim, "presets: the focus is on the one in use, empty ones are dim", where());
    pl->getEqDsp_1().setPregain(-512);
    go("Save"); const bool asks = !strcmp(v().title, "Save to");
    focus(2); click();
    check(asks && pm.isStored(2) && !v().row[2].dim && !strcmp(v().note, "Saved in 3") && !strcmp(v().title, "Presets"), "saves to the one that is picked", std::string(v().title) + " " + v().note);
    pl->getEqDsp_1().setPregain(256);
    act([] { menu.setHome(0, -30, g_ms); });
    focus(2); click();
    check(pl->getEqDsp_1().getPregain() == -512 && pl->getMMParamGain().getGainDb() == -30 * 256 && v().row[2].on, "loads one, the volume stays", std::to_string(pl->getEqDsp_1().getPregain()));
    go("Save"); hold();
    check(v().page == Page::PRESETS && !strcmp(v().title, "Presets"), "holding the knob goes back from saving", where());
    act([] { menu.setHome(0, -24, g_ms); menu.setHome(1, 5, g_ms); });      // not stored yet
    act([] { send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, Bytes{ 2 }); });
    check(pl->getEqDsp_1().getPregain() == -512 && pl->getMMParamGain().getGainDb() == -24 * 256 && pl->getPreEq().getBandParams(0).gain == 5 * 256,
          "a preset that the app loads: volume and tone stay, too", std::to_string(pl->getMMParamGain().getGainDb() / 256) + " " + std::to_string(pl->getPreEq().getBandParams(0).gain / 256));

    home(); hold(); go("Bluetooth"); click(); focus(3); click();
    check(g_bt == std::vector<int>({ Menu::BT_PLAY, Menu::BT_DISCONNECT }), "buttons for the Bluetooth module", std::to_string(g_bt.size()));

    home(); hold(); go("Settings"); go("Brightness");
    const int writes = g_lightWrites;
    turn(-4); turn(-2); const uint8_t light = menu.light(); const bool early = g_lightWrites != writes;
    click(); later(3500);
    check(light == 225 && !early && g_light == 225 && g_lightWrites == writes + 1, "brightness: at once, stored a while later, once", std::to_string(light) + " " + std::to_string(g_lightWrites - writes));

    std::string off;
    for (int i = 0; i < Spectrum::POINTS; i++) if (fabsf(20.0f * powf(1000.0f, (float)i / (Spectrum::POINTS - 1)) / MenuCurve::freqAt(i) - 1) > 1e-4f) off += std::to_string(i) + " ";
    check(Spectrum::POINTS == MenuCurve::POINTS && off.empty(), "the spectrum has the points of the tone curve", off);
    auto sound = [](int pictures) { for (int k = 0; k < pictures; k++) { static float a[2 * 1584]; for (int i = 0; i < 1584; i++) a[2 * i] = a[2 * i + 1] = (float)sin(2 * M_PI * i / 48); g_spectrum.feed(a, nullptr, 1584, 48000); g_ms += 33; menu.update(g_ms, false); } };
    const int at = 91;                                      // 1 kHz
    home(); sound(20);
    const MenuHome& h = v().home;
    const bool shown = h.spectrum && h.music[at] > -5 * 64 && h.music[40] < -50 * 64;
    hold(); sound(20); const bool looked = g_spectrum.busy(); home();
    turn(-100); sound(5); const bool silent = g_spectrum.busy(); act([] { menu.setHome(0, -24, g_ms); });
    check(shown && !looked && !silent, "home page: the music over the frequency, calculated only while it is to be seen", std::to_string(h.music[at] / 64) + std::to_string(looked) + std::to_string(silent));
    hold(); go("Settings"); go("Spectrum");
    const bool was = g_spectrumOn; later(3500);
    home(); sound(5);
    check(was && !g_spectrumOn && !h.spectrum && !g_spectrum.busy(), "it can be switched off, stored a while later");
    hold(); go("Settings"); go("Spectrum"); later(3500); home(); sound(5);
    check(g_spectrumOn && h.spectrum && g_spectrum.busy(), "and on again");

    home(); hold();
    const bool none = find("Source") < 0;
#ifdef USING_AUX_IN
    useGraph([](DspGraph& g) {
        insertMixer(g, MIX, MODULE_ID_MMPARAM_GAIN, 0x91); g.node[g.nNodes - 1].num = 1;
        g.node[g.nNodes++] = { 0x91, GRAPH_KIND_IN_AUX, 0, 0, 0 };
    });
    g_sys[SYS_KEY_SOURCE] = 0;
    go("Source");
    check(none && g_sys[SYS_KEY_SOURCE] == 1 && v().page == Page::MENU, "the source: only if the graph has a second input, a click changes it", where());
    useGraph(factory);
#endif
}

/** The app hears of everything, but only while it is connected, and with no lock held (a report takes the wire first). */
static void app() {
    useGraph(factory);
    auto told = [](bool connected) {
        std::string s;                                  // since the last time
        g_app = connected;
        for (int i = 0; i < 40; i++) { g_ms += 20; menu.update(g_ms, g_app); }
        std::vector<int> ids;
        for (const Frame& f : g_sent) if (std::find(ids.begin(), ids.end(), f.module) == ids.end()) ids.push_back(f.module);
        for (int id : ids) s += std::to_string(id) + " ";
        g_sent.clear();
        return s;
    };
    openPage("EQ 2"); hold(); go("EQ 2"); told(true);
    turn(0); focus(0); click(); turn(2); click();
    const std::string one = told(true), none = told(true);
    g_app = false;
    click(); turn(1); click();
    const std::string off = told(false), after = told(true);
    g_app = false;
    check(one == std::to_string(MODULE_ID_EQ_DSP_2) + " " && none.empty() && off.empty() && after.empty(), "the app is told about the effect that was changed, once", one + "|" + none + "|" + off + "|" + after);
}

// ── Anything, in any order ──────────────────────────────────────────────────
static void anything(int steps) {
    Rng r{ 7 };
    direct = 0;
    int bad = 0, seen[(int)Page::TOUCH + 1] = {};
    std::string at;
    for (int i = 0; i < steps; i++) {
        if (r.pick(60) == 0) useGraph([&](DspGraph& g) {
            for (uint8_t id : REMOVABLE) if (r.pick(4) == 0) removeNode(g, id);
            for (uint8_t t : TYPES) if (r.pick(4) == 0) insert(g, (uint8_t)(0x20 + t), t, MODULE_ID_POST_GAIN);
            if (r.pick(2)) insertMixer(g, MIX, MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN);
        });
        const int e = r.pick(24);
        if (e < 8)       turn(1 + r.pick(3));
        else if (e < 11) turn(-1 - r.pick(3));
        else if (e < 17) click();
        else if (e < 19) hold();
        else if (e < 22) { const int k = r.pick(v().rows + 3) - 2; tap(k); }
        else if (e < 23) { const int k = r.pick(v().rows + 1); act([k] { menu.toggle(k, g_ms); }); }
        else             act([&] { menu.nudge(1, g_ms); });
        seen[(int)v().page]++;
        const bool there = v().focus >= -2 && v().focus < std::max<int>(v().rows, 1) && (v().focus != -1 || v().hasSwitch);
        if (there && (!v().editing || v().row[v().focus].look == MenuRow::VALUE)) continue;
        bad++;
        at = where() + " of " + std::to_string(v().rows) + (v().editing ? " editing" : "");
    }
    check(bad == 0, "the focus is always on something that is there", std::to_string(bad) + " times not, last " + at);
    check(direct == 0, "whatever is done goes through the audio task", std::to_string(direct) + " did not, " + lastDirect);
    check(seen[(int)Page::BLOCK] > steps / 8 && seen[(int)Page::PRESETS] && seen[(int)Page::DEVICE] && seen[(int)Page::TOUCH], "and all of it was visited", std::to_string(seen[(int)Page::BLOCK]));
}

/** A resistive panel: four crosses, before the finger can do anything else. */
static void crosses() {
    TouchSetup& su = *new TouchSetup;
    bool taken = false;
    auto raw = [&](bool down, int x = 0, int y = 0) { act([&] { taken = menu.raw(down, x, y, g_ms); }); };
    auto cross = [&](int i, int off = 0) { const auto c = TouchSetup::cross(i); for (int n = 0; n < 10; n++) raw(true, 200 + 11 * (c.x + off), 300 + 15 * c.y); raw(false); };
    home(); hold(); go("Settings");
    const bool without = find("Touch panel") < 0;
    raw(true, 5, 5); const bool other = !taken;
    menu.setTouch(&su); later(200);
    check(without && other && find("Touch panel") >= 0, "a line in the settings, only for a panel that has to be set up", rows());

    home();
    raw(false); const bool idle = !taken && v().page == Page::HOME;
    raw(true, 900, 900);
    check(idle && taken && v().page == Page::TOUCH && !strcmp(v().status, "1 of 4") && v().cross == 0, "never set up: the first finger opens the page", where());
    for (int i = 0; i < 12; i++) raw(true, 900, 900);
    const bool held = v().crossHeld;
    raw(false);
    check(!held && v().cross == 0, "but is not the first cross", v().status);
    std::string s;
    for (int i = 0; i < 3; i++) { cross(i); s += std::string(v().status) + ", "; }
    cross(3);
    raw(true, 900, 900);
    check(s == "2 of 4, 3 of 4, 4 of 4, " && v().page == Page::HOME && !strcmp(v().note, "Touch panel ready") && su.known() && !taken && g_nvs["sys"].count("touch"),
          "four of them, then it is stored and the finger is for the picture", s + where() + " " + v().note);
    const auto p = su.place(200 + 11 * 250, 300 + 15 * 77);
    check(p.x == 250 && p.y == 77, "and it is known where it is", std::to_string(p.x) + " " + std::to_string(p.y));

    hold(); go("Settings"); go("Touch panel");
    raw(true, 1, 1); const bool page = taken && v().page == Page::TOUCH;
    raw(false); cross(0); cross(1); cross(2, 60); cross(3);
    check(page && v().page == Page::TOUCH && v().cross == 0 && !strcmp(v().note, "Not exact, once more") && su.known(), "one missed: from the start again", where() + " " + v().note);
    click(); const bool byClick = v().page == Page::SETTINGS;
    go("Touch panel"); hold(); const bool byHold = v().page == Page::SETTINGS;
    go("Touch panel"); later(15000); raw(true, 9, 9); raw(false); later(15000); const bool stays = v().page == Page::TOUCH; later(6000);
    check(byClick && byHold && stays && v().page == Page::SETTINGS && su.known(), "the knob leaves it, and it closes 20 s after the last finger", std::to_string(byClick) + std::to_string(byHold) + std::to_string(stays) + " " + where());
    home();
}

/** The control task switches off, the display only shows how far the button is. */
static void power() {
    openPage("EQ 1");
    g_shutdownCountdown = g_ms; g_shutdownButtonIsHolding = true;
    later(300);
    const bool early = v().page == Page::HOME;
    later(700); const int a = v().home.off; const std::string text = v().home.offText;
    later(2000); const int b = v().home.off;
    check(!early && v().page == Page::HOME && a > 20 && b > a && text == "Hold to switch off", "power button: seen on every page while it is held", std::to_string(a) + " " + std::to_string(b) + " " + text);
    g_shutdownButtonIsHolding = false; later(200);
    check(v().page == Page::BLOCK && !strcmp(v().title, "EQ 1"), "let go: the page comes back", where());
    g_offReason = SoftLatch::OFF_BATTERY; g_userShutdownRequest = true; later(100);
    check(v().home.ending && v().home.off == 200 && !strcmp(v().home.offText, "Battery empty"), "switching off says why", v().home.offText);
    g_userShutdownRequest = false; later(200);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    startMenu();
    check(v().page == Page::HOME && v().home.volume == -9 && pl->getMMParamGain().getGainDb() == -9 * 256 && pl->getPreEq().getBandParams(2).gain == -3 * 256,
          "comes up with the volume and tone that were stored", where());
    volume();
    list();
    panes();
    edits();
    rest();
    app();
    crosses();
    power();
    anything(2500);
    return fails ? 1 : 0;
}

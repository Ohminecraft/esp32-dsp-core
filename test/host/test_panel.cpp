// Host test of the encoder and the tone potentiometers of a device without a display (src/control/panel.cpp), with the real settings,
// presets, commands and pipeline, on a fake clock and fake pins. Built with USING_ENCODER, and again with USING_TONE_POTS.
#define REAL_SYSTEM
#include "fake_control.h"
#include "control/panel.h"
#include "control/sys_cmd.h"
#include "control/param/settings_manager.h"
#include <RotaryEncoder.h>

uint32_t g_ms = 100000;
static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  panel: %s (%g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

// ── The knob, the potentiometers, WiFi ──
static bool g_pressed = false;
static long g_knob = 0;
static float g_mv[3] = { 1650, 1650, 1650 };
static bool g_wifi = false;
void pinMode(uint8_t, uint8_t) {}
esp_err_t gpio_hold_en(gpio_num_t) { return ESP_OK; }
esp_err_t gpio_hold_dis(gpio_num_t) { return ESP_OK; }
void digitalWrite(uint8_t, uint8_t) {}
int digitalRead(uint8_t pin) { return pin == ENCODER_BTN_PIN && g_pressed ? LOW : HIGH; }
long RotaryEncoder::getPosition() { return g_knob; }
#ifdef USING_TONE_POTS
uint32_t analogReadMilliVolts(uint8_t pin) { return (uint32_t)std::max(0.0f, g_mv[pin == POT_BASS_PIN ? 0 : pin == POT_MID_PIN ? 1 : 2] + (float)((int)(g_ms * 7919 % 41) - 20)); }      // with noise
#endif
bool SettingsManager::getWifiEnabled() { return g_wifi; }
void SettingsManager::setWifiEnabled(bool on) { g_wifi = on; }
static SettingsManager g_settings;

static Frames g_told;                                       // what the app got on its own
static int light() { uint8_t c[3]; return g_panel.light(c) ? c[0] << 16 | c[1] << 8 | c[2] : -1; }
static bool g_heard = true;
static int g_blinks = 0;                                    // since the last click
static void run(uint32_t ms) {
    static bool was = false;
    for (; ms--; g_ms++) {
        g_sent.clear(); g_panel.poll(true, g_heard); g_told.insert(g_told.end(), g_sent.begin(), g_sent.end());
        const bool on = light() > 0; g_blinks += on && !was; was = on;
    }
}
static void turn(int n) { for (int i = 0; i < abs(n); i++) { g_knob += n > 0 ? 1 : -1; run(5); } }
static void press(uint32_t ms) { g_pressed = true; run(ms); g_pressed = false; run(60); }
static void click(int n) { g_blinks = 0; while (n--) press(60); run(400); }
static void restart() { g_panel.~Panel(); new (&g_panel) Panel; g_panel.begin(pl, &pm, &pc, &q); run(2); }
static double volume() { return pl->getMMParamGain().isMuted() ? -99 : pl->getMMParamGain().getGainDb() / 256.0; }
static double tone(int i) { return pl->getPreEq().getBandParams(i).gain / 256.0; }
static bool near(double a, double b) { return fabs(a - b) < 0.17; }        // the menu has steps of 0.32 dB
static bool set(uint8_t key, float v) { send(CMD_SYS_SET, MODULE_ID_SYSTEM, Bytes{ key } + f32({ v })); return g_sent[0].cmd == CMD_ACK_RESPONSE && g_sent[0].data[0] == 0; }
static bool text(uint8_t key, const std::string& s) { Bytes b{ key }; b.insert(b.end(), s.begin(), s.end()); send(CMD_SYS_TEXT_SET, MODULE_ID_SYSTEM, b); return g_sent[0].data[0] == 0; }
static float shown(uint8_t key) { send(CMD_SYS_GET); for (const Frame& f : g_sent) if (f.cmd == CMD_SYS_REPORT && f.data[0] == key) { float v; memcpy(&v, &f.data[1], 4); return v; } return -1; }
static std::string shownText(uint8_t key) { send(CMD_SYS_GET); for (const Frame& f : g_sent) if (f.cmd == CMD_SYS_TEXT_REPORT && f.data[0] == key) return std::string(f.data.begin() + 1, f.data.end()); return "?"; }
static bool told(uint8_t cmd, uint8_t module) { for (const Frame& f : g_told) if (f.cmd == cmd && f.module == module) return true; return false; }
static int blinks() { run(3000); return g_blinks; }
#ifdef USING_TONE_POTS
static void mute() { click(1); }
#else
static void mute() { press(1500); }
#endif

// ── Gestures alone ──
static std::string gestures(std::vector<std::pair<uint32_t, int>> what, int clicks = 3, bool longHold = true, bool pushTurn = true) {     // time, 1 = down, 0 = up, others: turned by that - 10
    static const char* const NAMES[] = { "", "turn", "push", "click1", "click2", "click3", "hold", "long" };
    KnobGestures k; k.clicks = (uint8_t)clicks; k.longHold = longHold; k.pushTurn = pushTurn;
    std::string out; bool down = false;
    for (uint32_t t = 0; t < 8000; t++) {
        int steps = 0;
        for (auto& w : what) if (w.first == t) { if (w.second < 2) down = w.second; else steps = w.second - 10; }
        const KnobGestures::Event e = k.update(down, steps, t + 0xFFFFFC00u);           // across the wrap of millis()
        if (e.what) out += std::string(out.empty() ? "" : " ") + NAMES[e.what] + (e.steps ? std::to_string(e.steps) : "") + "@" + std::to_string(t);
    }
    return out;
}
static void knob() {
    auto is = [](const std::string& got, const char* want, const char* name) { check(got == want, name); if (got != want) printf("      %s instead of %s\n", got.c_str(), want); };
    is(gestures({ { 100, 1 }, { 180, 0 } }), "click1@480", "one click, once no more can follow");
    is(gestures({ { 100, 1 }, { 180, 0 } }, 1), "click1@180", "one click at once when more mean nothing");
    is(gestures({ { 100, 1 }, { 180, 0 }, { 300, 1 }, { 380, 0 } }), "click2@680", "two clicks");
    is(gestures({ { 100, 1 }, { 180, 0 }, { 300, 1 }, { 380, 0 }, { 500, 1 }, { 580, 0 } }), "click3@580", "three clicks");
    is(gestures({ { 100, 1 }, { 103, 0 }, { 105, 1 }, { 180, 0 }, { 184, 1 }, { 188, 0 } }), "click1@480", "contacts that bounce");
    is(gestures({ { 100, 1 }, { 1500, 0 } }), "hold@1500", "held: when it comes up, as it could have become a long one");
    is(gestures({ { 100, 1 }, { 1500, 0 } }, 3, false), "hold@1100", "held: at once when a long one means nothing");
    is(gestures({ { 100, 1 }, { 6000, 0 } }), "long@5100", "held long, and only that");
    is(gestures({ { 100, 12 }, { 101, 9 } }), "turn2@100 turn-1@101", "turned");
    is(gestures({ { 100, 1 }, { 300, 11 }, { 400, 11 }, { 2500, 0 } }), "push1@300 push1@400", "turned while pressed: neither a click nor a hold");
    is(gestures({ { 100, 1 }, { 130, 11 }, { 180, 0 } }, 3, true, false), "click1@480", "turned while pressed, which means nothing: a click all the same");
    is(gestures({ { 100, 1 }, { 180, 0 }, { 250, 11 } }), "click1@250 turn1@251", "turned right after a click: the click comes first");
}

static void encoder() {
    send(CMD_SET_PARAM, MODULE_ID_SUB_GAIN, Bytes{ 0 } + f32({ -4 }));
    for (uint8_t s : { 0, 2, 4 }) { send(CMD_SET_PARAM, MODULE_ID_PRE_GAIN, Bytes{ 0 } + f32({ -1.0f - s })); send(CMD_SAVE_PRESET, 0, { s }); }
    send(CMD_LOAD_PRESET, 0, { 0 });
    check(volume() == 0 && light() == -1, "at first: full volume, the LED as ever", volume());

    turn(-5); check(volume() == -10, "turned: volume in steps of 2 dB", volume());
    turn(-100); check(volume() == -99, "turned down all the way: silent"); turn(200); check(volume() == 0, "and up", volume()); turn(-3);
    mute(); const bool off = volume() == -99, red = light() > 0 && !(light() & 0xFFFF); mute(); check(off && red && volume() == -6 && light() == -1, "held, with potentiometers one click: mute and back, red meanwhile", volume());
    mute(); turn(1); check(volume() == -4, "turning ends the mute", volume());

#ifdef USING_SUB_OUT
    g_pressed = true; run(100); turn(-3); g_pressed = false; g_told.clear(); run(500);
    check(pl->getSubGain().getGainDb() == -7 * 256 && volume() == -4, "turned while pressed: sub level, from where the preset had it", pl->getSubGain().getGainDb() / 256.0);
    check(told(CMD_SET_PARAM, MODULE_ID_SUB_GAIN), "the app sees it");
#endif

#ifndef USING_TONE_POTS
    g_played.clear(); int colours[4]; for (int i = 0; i < 3; i++) { click(1); colours[i] = light(); turn(i + 2); }
    check(near(tone(0), 2) && near(tone(1), 3) && near(tone(2), 4) && volume() == -4, "clicked: the knob changes bass, mid, treble", tone(2));
    check(colours[0] > 0 && colours[1] > 0 && colours[2] > 0 && colours[0] != colours[1] && colours[1] != colours[2] && colours[0] != colours[2], "each has its colour");
    check(g_played == std::vector<int>({ SOUND_BASS, SOUND_MID, SOUND_TREBLE }) && g_playLevel == -45, "and its tone", g_playLevel);
    g_told.clear(); run(400); check(told(CMD_SET_EQ_BAND, MODULE_ID_PRE_EQ), "the app sees the tone");
    click(1); turn(1); check(volume() == -2 && g_played.size() == 4 && g_played[3] == SOUND_VOLUME, "clicked again: volume", volume());
    click(1); turn(-40); check(tone(0) == -16, "bass down to -16 dB", tone(0)); run(8100); turn(-1); check(volume() == -4 && tone(0) == -16 && light() == -1, "back to the volume after 8 s", volume());
    click(1); turn(16); check(tone(0) == 0, "exactly 0 dB in the middle", tone(0)); turn(2); run(8100);
    check(g_played.size() == 6, "no tone when it goes back by itself", (double)g_played.size());
    check(set(SYS_KEY_TONE_DB, -20) && shown(SYS_KEY_TONE_DB) == -20 && !set(SYS_KEY_TONE_DB, 1) && !set(SYS_KEY_TONE_DB, -61), "level of the tones"); click(1); run(8100); check(g_playLevel == -20 && g_played.size() == 7, "is used", g_playLevel);
    set(SYS_KEY_TONE_DB, -60); click(1); run(8100); check(g_played.size() == 7, "-60 dB: no tones"); restart(); check(shown(SYS_KEY_TONE_DB) == -60, "stored");
    {   // from when the tones went through the volume: a level that would be much louder now
        auto old = [&](float db) { set(SYS_KEY_TONE_DB, db); g_nvs["sys"]["panel"][3] &= 127; restart(); return shown(SYS_KEY_TONE_DB); };
        check(old(-60) == -60 && old(-20) == -45 && old(-52) == -52, "level of the tones: an older one is at most that of the factory"); set(SYS_KEY_TONE_DB, -10); restart(); check(shown(SYS_KEY_TONE_DB) == -10, "level of the tones: what is set now counts as it is"); }
    g_heard = false; click(1); run(8100); g_heard = true; check(g_played.size() == 7, "nothing is heard: no tone, later neither");
#else
    check(shown(SYS_KEY_TONE_DB) == -1 && !set(SYS_KEY_TONE_DB, -20), "with potentiometers there are no tones");
    press(1500); check(volume() == -4 && shown(SYS_KEY_ENC_HOLD) == 0, "with potentiometers holding means nothing", volume());
    check(!set(SYS_KEY_ENC_CLICK1, Panel::ACT_TONE) && !set(SYS_KEY_ENC_TURN, Panel::TURN_BASS), "with potentiometers the encoder cannot change the tone");
#endif

    // Range of the tone, and dB of one step of the knob
#ifndef USING_TONE_POTS
    { const double was[3] = { tone(0), tone(1), tone(2) }, vol = volume();
      check(shown(SYS_KEY_BASS_MIN) == -16 && shown(SYS_KEY_TREBLE_MAX) == 16 && shown(SYS_KEY_STEP_VOLUME) == 2 && shown(SYS_KEY_STEP_TONE) == 1, "range and steps: factory values");
      check(set(SYS_KEY_BASS_MAX, 6) && set(SYS_KEY_BASS_MIN, -3) && set(SYS_KEY_MID_MAX, 20), "range: one for each band"); click(1); turn(30); check(tone(0) == 6, "bass ends at its maximum", tone(0)); turn(-30); check(tone(0) == -3, "and minimum", tone(0));
      click(1); turn(40); check(tone(1) == 20, "mid at another one, more than 16 dB", tone(1)); run(8100);
      g_told.clear(); set(SYS_KEY_MID_MAX, 4); run(400); check(tone(1) == 4 && told(CMD_SET_EQ_BAND, MODULE_ID_PRE_EQ), "a smaller range counts at once, and the app sees it", tone(1));
      check(!set(SYS_KEY_BASS_MIN, 1) && !set(SYS_KEY_BASS_MAX, -1) && !set(SYS_KEY_BASS_MIN, -25) && !set(SYS_KEY_TREBLE_MAX, 25) && !set(SYS_KEY_MID_MAX, NAN), "range: 0 dB is always in it, at most 24 dB");
      check(set(SYS_KEY_STEP_TONE, 0.5f) && set(SYS_KEY_STEP_VOLUME, 0.5f), "steps can be set"); click(1); turn(3); check(tone(0) == -1.5, "tone in steps of 0.5 dB", tone(0)); run(8100); turn(-1); check(volume() == vol - 0.5, "volume, too", volume());
      set(SYS_KEY_STEP_VOLUME, 3); turn(-1); check(volume() == -6, "on multiples of the step", volume()); turn(-100); check(volume() == -99, "down to silence"); turn(1); check(volume() == -63, "and up from there", volume()); turn(100); check(volume() == 0, "exactly 0 dB at the end", volume());
      check(!set(SYS_KEY_STEP_TONE, 0) && !set(SYS_KEY_STEP_VOLUME, 6.1f) && !set(SYS_KEY_STEP_SUB, NAN), "steps: 0.1 to 6 dB");
      run(3100); pl->init(48000, 2); restart(); check(near(tone(0), -1.5) && tone(1) == 4 && shown(SYS_KEY_BASS_MAX) == 6 && near(shown(SYS_KEY_STEP_TONE), 0.5), "stored", tone(0));
#ifdef USING_SUB_OUT
      set(SYS_KEY_STEP_SUB, 1.5f); g_pressed = true; run(100); turn(1); g_pressed = false; run(500); const int sub = pl->getSubGain().getGainDb(); check(sub == -6 * 256, "sub level in steps of 1.5 dB", sub / 256.0); g_pressed = true; run(100); turn(1); g_pressed = false; run(3500); pl->init(48000, 2); restart(); check(pl->getSubGain().getGainDb() == (int)(-4.5 * 256), "half dB of the sub level are stored", pl->getSubGain().getGainDb() / 256.0);
      set(SYS_KEY_STEP_SUB, 1); g_pressed = true; run(100); turn(-3); g_pressed = false; run(500);
#endif
      set(SYS_KEY_STEP_VOLUME, 2); set(SYS_KEY_STEP_TONE, 1); for (int i = 0; i < 3; i++) { set((uint8_t)(SYS_KEY_BASS_MIN + 2 * i), -16); set((uint8_t)(SYS_KEY_BASS_MAX + 2 * i), 16); }
      for (int i = 0; i < 3; i++) { click(1); turn(-40); turn(16 + (int)lround(was[i])); } click(1); turn(-40); turn(32 + (int)(vol / 2)); check(volume() == vol && near(tone(0), was[0]), "back", volume()); run(3500); g_told.clear(); }
#else
    check(shown(SYS_KEY_BASS_MIN) == -16 && shown(SYS_KEY_STEP_VOLUME) == 2 && shown(SYS_KEY_STEP_TONE) == -1 && !set(SYS_KEY_STEP_TONE, 1), "with potentiometers: a range, and no step for the tone");
#endif

    // Source, preset
    check(g_system.source() == 0, "source: Bluetooth"); g_told.clear(); click(2); check(g_system.source() == 1 && shown(SYS_KEY_SOURCE) == 1 && blinks() == 2 && told(CMD_SYS_REPORT, MODULE_ID_SYSTEM), "two clicks: AUX, and the LED and the app say so");
    click(2); check(g_system.source() == 0 && blinks() == 1, "and back"); set(SYS_KEY_SOURCE, 2); click(2); check(g_system.source() == 0, "from both, which only the CLI sets, to Bluetooth"); run(3000);
    g_told.clear(); click(3); check(pm.getCurrentPresetIndex() == 2 && pl->getPreGain().getGainDb() == -3 * 256 && blinks() == 3, "three clicks: the next preset that was saved", pm.getCurrentPresetIndex());
    check(told(CMD_GET_CURRENT_PRESET_INDEX, MODULE_ID_SYSTEM) && told(CMD_ACK_RESPONSE, MODULE_ID_SYSTEM), "the app gets all of it");
    check(volume() == -4 && pm.getCurrentSlotIndex() == 2, "the volume stays, and the slot is stored", volume());
#ifndef USING_TONE_POTS
    check(near(tone(0), 2) && near(tone(1), 3), "so does the tone", tone(0));
#endif
    click(3); click(3); check(pm.getCurrentPresetIndex() == 0, "the first one after the last");
#ifdef USING_SUB_OUT
    check(pl->getSubGain().getGainDb() == -7 * 256, "the sub level of the knob holds for every preset");
    send(CMD_SET_PARAM, MODULE_ID_SUB_GAIN, Bytes{ 0 } + f32({ -9 })); send(CMD_SAVE_PRESET, 0, { 0 }); click(3); check(pl->getSubGain().getGainDb() == -4 * 256, "until the app sets one: then those of the presets count", pl->getSubGain().getGainDb() / 256.0);
    send(CMD_LOAD_PRESET, 0, { 0 }); check(pl->getSubGain().getGainDb() == -9 * 256, "as saved"); g_pressed = true; run(100); turn(1); g_pressed = false; run(100);
#endif

    // Stored, and not at every step
    run(3100); const Bytes menu = g_nvs["main_menu_param"]["blob"]; turn(-1); run(2000); const bool waits = g_nvs["main_menu_param"]["blob"] == menu; run(1200);
    check(waits && g_nvs["main_menu_param"]["blob"] != menu, "stored 3 s after the last turn");
    pl->init(48000, 2); restart(); check(volume() == -6, "after a restart: the volume", volume());
#ifdef USING_SUB_OUT
    check(pl->getSubGain().getGainDb() == -8 * 256, "... and the sub level", pl->getSubGain().getGainDb() / 256.0);
#endif
    send(CMD_LOAD_PRESET, 0, { 4 }); check(volume() == -6 && pl->getPreGain().getGainDb() == -5 * 256, "a preset that the app loads: the volume stays", volume());

    // Volume of the Bluetooth module, by AT command
    auto sent = [](const char* cmd) { int n = 0; std::string all; for (const Frame& f : g_told) if (f.cmd == CMD_BT_AT_RX) all.append(f.data.begin() + 1, f.data.end()); for (size_t p = 0; (p = all.find(cmd, p)) != std::string::npos; p++) n++; return n; };
    const double mm = volume(); check(set(SYS_KEY_ENC_PUSH_TURN, Panel::TURN_BT_VOLUME), "Bluetooth volume: for turning while pressed, say"); g_pressed = true; run(100); g_told.clear(); turn(3); g_pressed = false; run(500);
    check(sent("got AT+VUP\r\n") == 3 && sent("AT+VDN") == 0 && volume() == mm, "one command for each step, the volume of the device stays", sent("AT+VUP"));
    set(SYS_KEY_ENC_TURN, Panel::TURN_BT_VOLUME); g_told.clear(); turn(-10); check(sent("AT+VDN") <= 2, "not faster than the module can follow", sent("AT+VDN")); run(1000); check(sent("AT+VDN") == 10 && sent("AT+VUP") == 0, "but all of them", sent("AT+VDN"));
    g_told.clear(); turn(60); run(3000); check(sent("AT+VUP") >= 16 && sent("AT+VUP") <= 25, "turned far: no long queue", sent("AT+VUP"));
    g_told.clear(); turn(4); turn(-4); run(1000); check(sent("AT+VUP") == sent("AT+VDN") && sent("AT+VUP") < 4, "turned back at once", sent("AT+VUP"));
    set(SYS_KEY_ENC_TURN, Panel::TURN_VOLUME_BOTH); g_told.clear(); turn(-2); run(500); check(volume() == mm - 4 && sent("AT+VDN") == 2, "both volumes together", volume()); turn(2); run(500);
    set(SYS_KEY_ENC_TURN, Panel::TURN_BT_VOLUME);
#ifndef USING_TONE_POTS
    g_played.clear(); for (int i = 0; i < 4; i++) click(1); g_told.clear(); turn(1); run(1000); check(g_played.back() == SOUND_VOLUME && sent("AT+VUP") == 1 && volume() == mm && light() == -1, "after bass, mid, treble back to what the knob is for", volume());
#endif
    check(shownText(SYS_TEXT_BT_VOL_UP) == "AT+VUP" && shownText(SYS_TEXT_BT_VOL_DOWN) == "AT+VDN" && text(SYS_TEXT_BT_VOL_UP, "AT+VOL=+1") && !text(SYS_TEXT_BT_VOL_DOWN + 1, "x"), "the commands can be changed");
    pl->init(48000, 2); restart(); g_told.clear(); turn(1); run(100); check(sent("got AT+VOL=+1\r\n") == 1 && shownText(SYS_TEXT_BT_VOL_DOWN) == "AT+VDN" && shown(SYS_KEY_ENC_TURN) == Panel::TURN_BT_VOLUME, "stored");
    set(SYS_KEY_DEFAULTS, 0); check(shownText(SYS_TEXT_BT_VOL_UP) == "AT+VUP", "sys defaults: those, too");

    // Other actions
    check(set(SYS_KEY_ENC_CLICK1, Panel::ACT_AT1) && set(SYS_KEY_ENC_CLICK2, Panel::ACT_MUTE) && set(SYS_KEY_ENC_CLICK3, Panel::ACT_SOURCE) && set(SYS_KEY_ENC_HOLD, Panel::ACT_AT3) && set(SYS_KEY_ENC_PUSH_TURN, Panel::TURN_NONE), "every gesture can have another action");
    g_told.clear(); click(1); std::string at; for (const Frame& f : g_told) if (f.cmd == CMD_BT_AT_RX) at.append(f.data.begin() + 1, f.data.end());
    check(at.find("got AT+PLAY\r\n") == 0, "an AT command"); check(shownText(SYS_TEXT_AT1) == "AT+PLAY" && shownText(SYS_TEXT_AT2) == "AT+DISB" && shownText(SYS_TEXT_AT3).empty(), "the commands are those of config.h");
    g_told.clear(); press(1500); check(!told(CMD_BT_AT_RX, MODULE_ID_SYSTEM), "one without a text sends nothing"); check(text(SYS_TEXT_AT3, "AT+X=1") && !text(SYS_TEXT_AT3, "a\r\nb") && !text(SYS_TEXT_AT3, std::string(49, 'x')), "a text of the user");
    press(1500); check(told(CMD_BT_AT_RX, MODULE_ID_SYSTEM) && shownText(SYS_TEXT_AT3) == "AT+X=1", "is sent then");
    click(3); const int a = g_system.source(); click(3); check(a == 1 && g_system.source() == 0, "the source with another gesture", a);
    check(!set(SYS_KEY_ENC_CLICK1, Panel::ACTIONS) && !set(SYS_KEY_ENC_TURN, Panel::TURNS) && !set(SYS_KEY_ENC_CLICK1, -1) && !set(SYS_KEY_ENC_CLICK1, 1.5f) && !set(SYS_KEY_ENC_CLICK1, NAN), "no such action: refused");
#ifdef ONLY_SERIAL
    check(!set(SYS_KEY_ENC_LONG, Panel::ACT_WIFI) && shown(SYS_KEY_ENC_LONG) == 0, "no WiFi in this build: refused, and holding long does nothing");
#endif
    restart(); check(shown(SYS_KEY_ENC_CLICK1) == Panel::ACT_AT1 && shown(SYS_KEY_ENC_PUSH_TURN) == 0 && shownText(SYS_TEXT_AT3) == "AT+X=1", "the actions are stored");
    set(SYS_KEY_ENC_TURN, Panel::TURN_NONE); const double v = volume(); turn(5); check(volume() == v, "turning that does nothing");
    set(SYS_KEY_DEFAULTS, 0); check(shown(SYS_KEY_ENC_TURN) == Panel::TURN_VOLUME && shown(SYS_KEY_ENC_CLICK2) == Panel::ACT_SOURCE && shownText(SYS_TEXT_AT3).empty(), "sys defaults");
    restart(); check(shown(SYS_KEY_ENC_CLICK3) == Panel::ACT_PRESET, "sys defaults: stored");
    for (uint8_t s : { 0, 2, 4 }) g_nvs.erase("preset_" + std::to_string(s)); const int slot = pm.getCurrentPresetIndex(); click(3); check(pm.getCurrentPresetIndex() == slot && blinks() == 2, "no preset saved: nothing happens, and the LED says so");
    g_sent.clear(); turn(1); for (int i = 0; i < 1000; i++, g_ms++) g_panel.poll(false, true); check(g_sent.empty(), "no app: nothing is sent");
}

#ifdef USING_TONE_POTS
static void pots() {
    run(500); check(tone(0) == 0 && tone(1) == 0 && tone(2) == 0, "potentiometers in the middle: exactly 0 dB, noise or not", tone(1));
    g_mv[0] = 3150; g_mv[1] = 30; g_mv[2] = 2300; run(1500); check(tone(0) == 16 && tone(1) == -16 && tone(2) > 5 && tone(2) < 10, "to the ends, one by one", tone(2));
    int changes = 0; for (int i = 0; i < 5000; i++) { const double was = tone(2); run(1); changes += tone(2) != was; } check(changes == 0, "noise moves nothing", changes);
    bool steady = true; double was = 16; for (float mv = 3150; mv > 0; mv -= 5) { g_mv[0] = mv; run(60); steady = steady && tone(0) <= was && was - tone(0) < 1; was = tone(0); } check(steady && was == -16, "steadily from one end to the other", was);
    g_mv[0] = g_mv[1] = 1700; run(1500); check(tone(0) == 0 && tone(1) == 0, "about the middle is the middle");
    set(SYS_KEY_BASS_MAX, 6); set(SYS_KEY_BASS_MIN, -12); g_mv[0] = 3150; run(1500); const double top = tone(0); g_mv[0] = 30; run(1500); const double low = tone(0); g_mv[0] = 1700; run(1500);
    check(top == 6 && low == -12 && tone(0) == 0, "the ends are the range of the band, the middle stays 0 dB", top); g_mv[0] = 3150; run(1500); set(SYS_KEY_BASS_MAX, 10); run(100); check(tone(0) == 10, "another range counts at once", tone(0));
    set(SYS_KEY_BASS_MAX, 16); set(SYS_KEY_BASS_MIN, -16); g_mv[0] = 1700; run(3500);
    const auto nvs = g_nvs; g_mv[1] = 2000; run(5000); check(nvs == g_nvs && tone(1) > 1, "nothing to store", tone(1));
    send(CMD_LOAD_PRESET, 0, { 1 }); check(tone(1) > 1 && tone(2) > 5, "holds for every preset", tone(1));
    pl->init(48000, 2); restart(); run(100); check(tone(1) > 1 && tone(2) > 5, "after a restart: where they stand", tone(1));
}
#endif

int main() {
    startDevice();
    g_system.begin(pl, &g_settings);
    g_panel.begin(pl, &pm, &pc, &q); run(2);
    knob();
    encoder();
#ifdef USING_TONE_POTS
    pots();
#endif
    return fails ? 1 : 0;
}

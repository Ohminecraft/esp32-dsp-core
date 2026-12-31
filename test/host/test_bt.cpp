// Host test of the question whether a Bluetooth device is connected, and of the sounds for it (src/control/bt_link.cpp, bt_at.cpp,
// the cue in sound_player.cpp), against a module that only answers when it is asked.
#define private public
#include "control/system_control.h"
#undef private
#include "fake_control.h"
#include "audio/sound_player.h"
#include "control/bt_link.h"
#include "control/sys_cmd.h"
#include <esp_rom_crc.h>

uint32_t g_ms = 1000;
HardwareSerial Serial2;
static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  bt: %s (%g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

// ── The module: a line in, an answer 40 ms later ──
static struct Module {
    std::vector<std::string> devices;
    std::string query = "AT+GRBN", yes = "+REMOTE_NAME", no = "+ERR=1\r\n", in;
    bool silent = false, echo = false;
    int  asked = 0;
    std::vector<std::string> others;                        // commands of the user
    std::vector<std::pair<uint32_t, std::string>> out;
    void run() {
        in += Serial2.out; Serial2.out.clear();
        for (size_t e; (e = in.find("\r\n")) != std::string::npos; in.erase(0, e + 2)) {
            const std::string line = in.substr(0, e);
            const bool mine = line == query;
            std::string a = echo ? line + "\r\n" : "";
            if (mine) { asked++; for (size_t i = 0; i < devices.size(); i++) a += yes + std::to_string(i + 1) + "=" + devices[i] + "\r\n"; if (devices.empty()) a += no; }
            else { others.push_back(line); a += "got " + line + "\r\nOK\r\n"; }
            if (!silent) out.push_back({ g_ms + 40, a });
        }
        while (out.size() && (int32_t)(g_ms - out[0].first) >= 0) { Serial2.in += out[0].second; out.erase(out.begin()); }
    }
} bt;

// ── The device: what the control task and the audio task do ──
static bool g_running = true;
static int  g_heard[SOUND_SLOTS];                                     // how often each sound started where it can be heard
static std::string g_shown;                                 // what the app got from the module
static uint32_t g_startMs[SOUND_SLOTS], g_endMs[SOUND_SLOTS];
static SoundCue g_start;                                    // the sound for switching on, as in main.cpp
static uint32_t g_musicFrom = 0;                            // music has been heard since then, 0 = it is not
static void loop(uint32_t ms) {
    static int last = -1;
    while (ms--) {
        g_ms++;
        bt.run();
        g_sent.clear();
        BtAt::poll(uart);
        g_start.service(g_sounds, g_running);
        BtAt::watch(g_sounds, g_running && g_start.idle());
        if (!g_music || !g_running || g_system._btHeld) g_musicFrom = 0; else if (!g_musicFrom) g_musicFrom = g_ms;
        for (const Frame& f : g_sent) if (f.cmd == CMD_BT_AT_RX) g_shown.append(f.data.begin() + 1, f.data.end());
        if (g_ms % 5) continue;
        float x[480] = {};
        g_sounds.mix(x, 240, 48000);
        const int slot = g_running && x[0] == x[478] ? (int)lroundf(x[240] * 10.0f) - 1 : -1;       // slot s holds the constant (s + 1) / 10; not its fades
        if (slot != last && slot >= 0) { g_heard[slot]++; g_startMs[slot] = g_ms; }
        if (slot >= 0) g_endMs[slot] = g_ms;
        last = slot;
    }
}
/** Until the next question, 5 s at most. */
static void untilAsked() { const int n = bt.asked; for (int i = 0; i < 5000 && bt.asked == n; i++) loop(1); }
static void fresh(bool switchedOn = true) { loop(6000); for (int& h : g_heard) h = 0; bt.asked = 0; bt.others.clear(); g_shown.clear(); g_btLink.begin(switchedOn); }
static int  shown() { g_sent.clear(); g_btLink.report(uart); for (const Frame& f : g_sent) if (f.cmd == CMD_SYS_REPORT && f.data[0] == SYS_KEY_BT_DEVICE) { float v; memcpy(&v, &f.data[1], 4); return (int)v; } return -1; }
static std::string text(uint8_t key) { g_sent.clear(); g_btLink.report(uart); for (const Frame& f : g_sent) if (f.cmd == CMD_SYS_TEXT_REPORT && f.data[0] == key) return std::string(f.data.begin() + 1, f.data.end()); return "?"; }
static bool setText(uint8_t key, const std::string& s) { return g_btLink.setText(key, (const uint8_t*)s.data(), s.size()); }
static void store(int slot, double seconds) {
    const std::vector<int16_t> v((size_t)(seconds * 48000), (int16_t)lround(3276.8 * (slot + 1)));
    const uint8_t* d = (const uint8_t*)v.data(); const uint32_t n = (uint32_t)v.size() * 2, frames = (uint32_t)v.size(), crc = esp_rom_crc32_le(0, d, n);
    auto u32 = [](Bytes b, uint32_t x) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(x >> 8 * i)); return b; };
    send(CMD_SOUND, MODULE_ID_SYSTEM, u32({ 1, (uint8_t)slot, 1 }, frames));
    for (uint32_t at = 0; at < n; at += 60) { Bytes b = u32({}, at); b.insert(b.end(), d + at, d + std::min(n, at + 60)); send(CMD_SOUND_DATA, MODULE_ID_SYSTEM, b); }
    send(CMD_SOUND, MODULE_ID_SYSTEM, u32({ 2, (uint8_t)slot }, crc));
    for (int i = 0; i < 1000 && g_sounds.writing(); i++) { g_ms++; g_sounds.service(true, uart); }
}
static void removeSound(int slot) { send(CMD_SOUND, MODULE_ID_SYSTEM, { 4, (uint8_t)slot }); for (int i = 0; i < 1000 && g_sounds.writing(); i++) { g_ms++; g_sounds.service(true, uart); } }
/** Until this sound is heard once more, 30 s at most. */
static void untilHeard(int slot) { const int n = g_heard[slot]; for (int i = 0; i < 30000 && g_heard[slot] == n; i++) loop(1); }

int main() {
    startDevice();
    BtAt::begin();
    g_sounds.begin(true); pc.setSounds(&g_sounds);

    bt.devices = { "Phone" };
    fresh(); loop(10000); check(bt.asked == 0 && shown() == BtLink::NOT_ASKED, "no sound for it is stored: the module is not asked", bt.asked);

    // ── waiting for a device: only that sound is stored ──
    int n; uint32_t from;
    store(SOUND_PAIRING, 0.4); fresh(); loop(20000);
    check(bt.asked > 0 && g_heard[6] == 0, "pairing: asked for this sound alone, too; a device is there: no sound", g_heard[6]);
    from = g_ms; bt.devices.clear(); loop(7000);
    check(g_heard[6] == 1 && g_startMs[6] - from > 3000 && g_startMs[6] - from < 6000, "pairing: the device is gone: heard after a moment, ms", g_startMs[6] - from);
    from = g_startMs[6]; untilHeard(6); check(g_startMs[6] - from > 10400 && g_startMs[6] - from < 11500, "pairing: again and again, 10 s after its end, ms", g_startMs[6] - from);
    g_btHeard = false; loop(1000); n = g_heard[6]; loop(40000); check(g_heard[6] == n, "pairing: not with another source"); g_btHeard = true; loop(4500); check(g_heard[6] == n + 1, "pairing: Bluetooth picked again: at once, not after 10 s", g_heard[6] - n);
    g_running = false; loop(1000); n = g_heard[6]; loop(30000); g_running = true; loop(500); check(g_heard[6] == n, "pairing: nothing piles up while nothing can be heard"); untilHeard(6); check(g_heard[6] == n + 1, "pairing: ... then it goes on");
    fresh(); loop(170000); from = g_startMs[6]; n = g_heard[6]; loop(60000); const int most = g_heard[6]; loop(200000);
    check(n >= 14 && most <= 17 && g_heard[6] == most, "pairing: nobody comes: it stops after 3 minutes", most);
    g_btHeard = false; loop(1000); g_btHeard = true; loop(4500); check(g_heard[6] == most + 1, "pairing: ... until Bluetooth is picked again");
    g_system._pairingS = 0; fresh(); loop(100000); check(g_heard[6] == 1, "pairing: 0 s = only once", g_heard[6]); g_system._pairingS = 10;
    bt.silent = true; fresh(); loop(20000); check(g_heard[6] == 0, "pairing: the module does not answer: nobody knows, no sound"); bt.silent = false;
    removeSound(SOUND_PAIRING); fresh(); loop(10000); check(bt.asked == 0 && g_heard[6] == 0, "pairing: removed: not asked any more", bt.asked);

    store(SOUND_STARTUP, 1.0); store(SOUND_CONNECT, 0.5); store(SOUND_DISCONNECT, 0.5);

    // ── the usual day ──
    fresh(); loop(10000);
    check(bt.asked >= 9 && bt.asked <= 11, "no device: asked once per second", bt.asked);
    check(g_heard[2] + g_heard[3] == 0 && shown() == BtLink::NO_DEVICE, "no device: no sound");
    check(g_shown.empty(), "the app does not see these answers", (double)g_shown.size());
    g_music = true; loop(3000); g_music = false; loop(5000);
    check(g_heard[2] + g_heard[3] == 0 && shown() == BtLink::NO_DEVICE, "no device was there: music that stops, of a cable perhaps, has no sound either");
    from = g_ms; bt.devices = { "Phone of T\xC3\xA2m" }; loop(4000);
    check(g_heard[2] == 1 && g_heard[3] == 0 && shown() == BtLink::DEVICE, "a device connects: its sound, once", g_heard[2]);
    check(g_startMs[2] - from < 2500, "... ms until it is heard", g_startMs[2] - from);
    g_music = true; loop(1500); bt.asked = 0; loop(60000);
    check(bt.asked == 0, "music plays: not asked", bt.asked);
    g_music = false; loop(5000);
    check(bt.asked >= 4 && g_heard[2] == 1 && g_heard[3] == 0, "the music stops: asked again, the device is still there: no sound", bt.asked);
    bt.devices.push_back("Tablet"); loop(5000); bt.devices.pop_back(); loop(5000);
    check(g_heard[2] == 1 && g_heard[3] == 0, "a second device comes and goes: no sound");
    g_music = true; loop(5000); from = g_ms; bt.devices.clear(); loop(500); g_music = false; loop(5000);
    check(g_heard[3] == 1 && g_heard[2] == 1 && shown() == BtLink::NO_DEVICE, "it disconnects while music plays: the other sound, once", g_heard[3]);
    check(g_startMs[3] - from < 3500, "... ms until it is heard", g_startMs[3] - from);
    bt.devices = { "Tablet" }; loop(4000); check(g_heard[2] == 2, "the next device: sound again", g_heard[2]);

    // ── answers that are none ──
    bt.no = "+ERR=1\r\n";
    { bt.devices.clear(); untilAsked(); bt.devices = { "Tablet" }; loop(5000);
      check(g_heard[3] == 1 && shown() == BtLink::DEVICE, "one answer without the device: asked again before anything is said"); }
    bt.silent = true; loop(8000); check(g_heard[3] == 1 && shown() == BtLink::NO_ANSWER, "the module does not answer: nothing changes", shown());
    bt.silent = false; loop(3000); check(g_heard[2] == 2 && shown() == BtLink::DEVICE, "it answers again: no sound");
    bt.echo = true; loop(5000); check(g_heard[3] == 1 && shown() == BtLink::DEVICE, "a module that repeats the command");
    bt.devices.clear(); loop(5000); check(g_heard[3] == 2, "... and what it says without a device"); bt.echo = false;
    bt.devices = { std::string(200, 'x') + "+ERR=1" }; loop(4000); check(g_heard[2] == 3, "a long name");
    bt.no = "+ERR=1"; bt.devices.clear(); loop(5000); check(g_heard[3] == 3, "an answer without an end of line"); bt.no = "+ERR=1\r\n";

    // ── after the start ──
    bt.devices = { "Phone" }; fresh(true); loop(5000); check(g_heard[2] == 1, "switched on, the device is there at the first question: sound", g_heard[2]);
    fresh(false); loop(5000); check(g_heard[2] == 0 && shown() == BtLink::DEVICE, "only the firmware restarted: no sound", g_heard[2]);
    bt.devices.clear(); loop(5000); check(g_heard[3] == 1, "... but when it disconnects", g_heard[3]);
    fresh(); g_sounds.play(SOUND_STARTUP); bt.devices = { "Phone" }; loop(6000);
    check(g_heard[0] == 1 && g_heard[2] == 1 && g_startMs[2] > g_endMs[0], "the sound for switching on ends first");

    // ── waiting for a device, with the other sounds ──
    store(SOUND_PAIRING, 4.0); bt.devices = { "Phone" }; fresh(); loop(4000); bt.devices.clear(); untilHeard(6);
    check(g_heard[3] == 1 && g_startMs[6] - g_endMs[3] > 2900 && g_startMs[6] - g_endMs[3] < 4500, "pairing: a moment after the sound for disconnecting, ms", g_startMs[6] - g_endMs[3]);
    loop(300); from = g_ms; n = g_heard[2]; bt.devices = { "Phone" }; untilHeard(2);
    check(g_heard[2] == n + 1 && g_startMs[2] - from < 2500 && g_endMs[6] < g_startMs[2], "pairing: a device connects: its sound does not wait for the end, ms", g_startMs[2] - from);
    n = g_heard[6]; loop(40000); check(g_heard[6] == n && g_heard[2] == 2, "pairing: ... and that was it", g_heard[6] - n);
    bt.devices.clear(); fresh(); g_sounds.play(SOUND_STARTUP); untilHeard(6); check(g_heard[0] == 1 && g_startMs[6] - g_endMs[0] > 2900, "pairing: a moment after the sound for switching on, ms", g_startMs[6] - g_endMs[0]);
    removeSound(SOUND_PAIRING);

    // ── the sample rate changes ──
    auto rateChange = [](uint32_t muted) { g_running = false; loop(2000); g_sounds.abort(); loop(muted); g_running = true; };
    bt.devices.clear(); fresh(); loop(2000); bt.devices = { "Phone" };
    for (int i = 0; i < 5000 && !g_heard[2]; i++) loop(1);
    loop(100); rateChange(3000); loop(3000);
    check(g_heard[2] == 2 && g_endMs[2] - g_startMs[2] > 480, "cut off by a new sample rate: again from the start", g_endMs[2] - g_startMs[2]);
    loop(10000); check(g_heard[2] == 2, "... once");
    bt.devices.clear(); fresh(); loop(2000); bt.devices = { "Phone" }; loop(100); rateChange(3000); loop(3000);
    check(g_heard[2] == 1, "the new rate comes before the sound: it waits", g_heard[2]);
    bt.devices.clear(); fresh(); loop(2000); bt.devices = { "Phone" }; loop(1200); rateChange(30000); loop(3000);
    check(g_heard[2] == 0, "too late: it is left out", g_heard[2]);
    bt.devices.clear(); fresh(); loop(2000); bt.devices = { "Phone" }; loop(1200); g_running = false; loop(1000); bt.devices.clear(); loop(4000); g_running = true; loop(4000);
    check(g_heard[2] == 0 && g_heard[3] == 1, "connected and gone again meanwhile: only the last one", g_heard[3]);

    // ── switched on, and the phone connects by itself: as on a recording of the user ──
    bt.devices.clear(); fresh(); g_start.set(SOUND_STARTUP); loop(1170); check(g_heard[0] == 1, "switched on: its sound starts"); bt.devices = { "Phone" }; rateChange(3000); from = g_ms; g_music = true; untilHeard(2); loop(1000);
    check(g_heard[0] == 2 && g_endMs[0] - g_startMs[0] > 980, "switched on: the phone changes the sample rate: the sound is played again, whole", g_endMs[0] - g_startMs[0]);
    check(g_heard[2] == 1 && g_startMs[2] - g_endMs[0] > 500 && g_startMs[2] - g_endMs[0] < 1000, "switched on: then a pause, then the one for connecting, ms", g_startMs[2] - g_endMs[0]);
    check(g_musicFrom >= g_endMs[2] && g_musicFrom - g_endMs[2] < 50, "switched on: and only then the music, ms", (double)g_musicFrom - g_endMs[2]); check(g_endMs[2] - from < 4000, "... ms after the restart", g_endMs[2] - from);
    g_music = false; loop(5000); check(g_heard[0] == 2 && g_heard[2] == 1, "switched on: ... once");

    // ── the music waits for the sound ──
    for (int first = 0; first < 1000; first += 130) {
        bt.devices.clear(); fresh(); loop(3000 + first); g_running = true; from = g_ms; bt.devices = { "Phone" }; g_music = true; untilHeard(2); loop(1000);
        if (!(g_heard[2] == 1 && g_musicFrom >= g_endMs[2] && g_musicFrom - g_endMs[2] < 50 && g_startMs[2] - from < 1300)) { check(false, "a phone connects and plays at once: first the sound, then the music", g_startMs[2] - from); break; }
        if (first == 910) check(true, "a phone connects and plays at once: first the sound, then the music, ms until the sound", g_startMs[2] - from);
        g_music = false; }
    loop(3000); g_music = true; loop(100); check(g_musicFrom != 0, "the phone is there: music is heard at once"); rateChange(3000); loop(20); check(g_musicFrom != 0 && g_heard[2] == 1, "the phone is there, a new sample rate: so is the music after it");
    for (int during = 0; during < 2; during++) {
        g_music = false; bt.devices.clear(); fresh(); loop(2000); bt.devices = { "Phone" }; g_music = true; if (during) untilHeard(2); loop(during ? 200 : 300); rateChange(3000); loop(20);
        check(!g_musicFrom && g_heard[2] == during, during ? "a new sample rate during the sound: the music still waits" : "a new sample rate before the sound: the music still waits"); loop(3000);
        check(g_heard[2] == 1 + during && g_musicFrom >= g_endMs[2], "... until it was heard whole", (double)g_musicFrom - g_endMs[2]); }
    g_music = false; bt.devices.clear(); fresh(); loop(3000); from = g_ms; g_music = true; loop(5000); check(g_musicFrom - from > 2500 && g_musicFrom - from < 3500, "music while the module says that no device is there: heard after a moment, ms", g_musicFrom - from);
    g_music = false; loop(5000); g_music = true; loop(100); check(g_musicFrom != 0, "... the next time at once"); bt.devices = { "Phone" }; { uint32_t gone = 0; for (int i = 0; i < 3000; i++) { loop(1); gone += !g_musicFrom; } check(!gone, "... and does not stop when a device connects", gone); } check(g_heard[2] == 1, "... and what is heard already goes on under the sound", g_heard[2]);
    g_music = false; bt.devices.clear(); loop(5000); bt.devices = { "Phone" }; g_music = true; untilHeard(2); check(g_heard[2] == 2 && !g_musicFrom, "... after that phone it is as before");
    g_music = false; bt.silent = true; fresh(); loop(3000); g_music = true; loop(20); check(g_musicFrom != 0, "the module does not answer: the music does not wait"); bt.silent = false;
    g_music = false; fresh(false); loop(200); g_music = true; loop(20); check(g_musicFrom != 0, "only the firmware restarted: the music does not wait");
    g_music = false; removeSound(SOUND_CONNECT); bt.devices.clear(); fresh(); loop(3000); g_music = true; loop(20); check(g_musicFrom != 0, "no sound for connecting is stored: the music does not wait"); g_music = false; store(SOUND_CONNECT, 0.5);

    // ── the user talks to the module ──
    fresh();
    auto user = [](const std::string& s) { send(CMD_BT_AT_SEND, MODULE_ID_SYSTEM, Bytes(s.begin(), s.end())); };
    untilAsked();
    user("AT+"); user("VER\r\n"); check(Serial2.out.empty(), "a command of the user waits for the answer to ours");
    bt.asked = 0; loop(2500);
    check(bt.others.size() == 1 && bt.others[0] == "AT+VER" && g_shown == "got AT+VER\r\nOK\r\n", "... is sent whole, and only its answer is shown");
    check(bt.asked == 0, "not asked while the user talks to it", bt.asked); loop(3000); check(bt.asked >= 1, "... and again after that", bt.asked);
    g_shown.clear(); Serial2.in = "+HELLO\r\n"; loop(20); check(g_shown == "+HELLO\r\n" || g_shown.empty(), "what the module says by itself");
    { untilAsked(); user(std::string(64, 'a')); for (int i = 0; i < 5; i++) user(std::string(64, 'a')); user("\r\n"); loop(3000);
      check(bt.others.size() == 2 && bt.others[1] == std::string(384, 'a'), "a very long command arrives whole", bt.others.size() > 1 ? bt.others[1].size() : 0); }

    // ── another module ──
    check(text(SYS_TEXT_BT_QUERY) == "AT+GRBN" && text(SYS_TEXT_BT_CONNECTED) == "+REMOTE_NAME", "the command and the text at first");
    check(!setText(SYS_TEXT_BT_QUERY, "") && !setText(SYS_TEXT_BT_QUERY, std::string(49, 'a')) && !setText(SYS_TEXT_BT_QUERY, "AT\r\nAT+OFF") && !setText(9, "a") && text(SYS_TEXT_BT_QUERY) == "AT+GRBN", "text that cannot be used is refused");
    bt.devices = { "Phone" }; loop(5000); for (int& h : g_heard) h = 0;
    bt.query = "AT+STAT=?"; bt.yes = "+STAT:CONNECTED"; bt.no = "+STAT:IDLE\r\n";
    check(setText(SYS_TEXT_BT_QUERY, "AT+STAT=?") && setText(SYS_TEXT_BT_CONNECTED, "+STAT:CONN"), "other ones are accepted");
    loop(5000); check(shown() == BtLink::DEVICE && g_heard[2] + g_heard[3] == 0, "they are used, without a sound for the change", shown());
    bt.devices.clear(); loop(4000); check(g_heard[3] == 1, "... and tell when it disconnects");
    { BtLink again; again.begin(true); char q[BtLink::MAX_TEXT + 1]; again.copyQuery(q); check(!strcmp(q, "AT+STAT=?"), "stored"); }
    check(setText(SYS_TEXT_BT_QUERY, std::string(48, 'a')) && text(SYS_TEXT_BT_QUERY).size() == 48, "48 characters");
    g_btLink.defaults(); { BtLink again; again.begin(true); char q[BtLink::MAX_TEXT + 1]; again.copyQuery(q); check(!strcmp(q, "AT+GRBN") && text(SYS_TEXT_BT_CONNECTED) == "+REMOTE_NAME", "back to the first ones"); }

    // ── commands ──
    auto ack = [](const Frames& f) { for (const Frame& x : f) if (x.cmd == CMD_ACK_RESPONSE) return (int)x.data[0]; return -1; };
    check(ack(send(CMD_SYS_TEXT_SET, MODULE_ID_SYSTEM, { 1, 'A', 'T' })) == 0 && text(1) == "AT" && ack(send(CMD_SYS_TEXT_SET, MODULE_ID_SYSTEM, { 1 })) == 1 && ack(send(CMD_SYS_TEXT_SET)) == 1, "set by a command");
    int texts = 0; for (const Frame& f : send(CMD_GET_ALL_STATE)) texts += f.cmd == CMD_SYS_TEXT_REPORT; check(texts == 2, "part of a state dump", texts);
    { Bytes b{ SYS_KEY_DEFAULTS, 0, 0, 0, 0 }; send(CMD_SYS_SET, MODULE_ID_SYSTEM, b); check(text(1) == "AT+GRBN", "sys defaults"); }
    return fails ? 1 : 0;
}

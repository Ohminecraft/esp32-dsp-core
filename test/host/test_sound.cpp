// Host test of the sounds for switching on and off (src/audio/sound_player.cpp) on a fake flash: storing, refusing, playing at all rates.
#include "fake_control.h"
#include "audio/sound_player.h"
#include <esp_rom_crc.h>

uint32_t g_ms = 1000;
static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  sound: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static void u32(Bytes& b, uint32_t v) { for (int i = 0; i < 4; i++) b.push_back((uint8_t)(v >> 8 * i)); }
static uint32_t get32(const Bytes& b, size_t at) { uint32_t v; memcpy(&v, &b[at], 4); return v; }
static bool ok(const Frames& f) { for (const Frame& x : f) if (x.cmd == CMD_ACK_RESPONSE) return x.data[0] == 0; return false; }
static bool cmd(uint8_t op, int slot = -1, const Bytes& rest = {}) { Bytes b{ op }; if (slot >= 0) b.push_back((uint8_t)slot); b.insert(b.end(), rest.begin(), rest.end()); return ok(send(CMD_SOUND, MODULE_ID_SYSTEM, b)); }
static long received(const Frames& f) { long n = -1; for (const Frame& x : f) if (x.cmd == CMD_SOUND_REPORT && x.data[0] == 1) n = get32(x.data, 1); return n; }
static uint32_t frames(int slot) { for (const Frame& x : send(CMD_SOUND, MODULE_ID_SYSTEM, { 0 })) if (x.cmd == CMD_SOUND_REPORT && x.data[0] == 0 && x.data[1] == slot) return get32(x.data, 3); return 99; }
static long data(uint32_t at, const uint8_t* d, size_t n) { Bytes b; u32(b, at); b.insert(b.end(), d, d + n); return received(send(CMD_SOUND_DATA, MODULE_ID_SYSTEM, b)); }

static std::vector<int16_t> tone(double hz, double seconds, int channels, double level = 0.5) {
    std::vector<int16_t> v;
    for (int i = 0; i < seconds * 48000; i++) for (int c = 0; c < channels; c++) v.push_back((int16_t)lrint(32767 * level * sin(2 * M_PI * hz * i / 48000) * (c ? 0.5 : 1)));
    return v;
}
static bool begin(int slot, int channels, uint32_t n) { Bytes b{ (uint8_t)channels }; u32(b, n); return cmd(1, slot, b); }
static bool store(int slot, uint32_t crc) { Bytes b; u32(b, crc); return cmd(2, slot, b); }
/** The control task until the sound is stored. Returns the result, -1 = none. */
static int service(bool silent = true, int steps = 1000) {
    g_sent.clear();
    for (int i = 0; i < steps && g_sounds.writing(); i++) { g_ms++; g_sounds.service(silent, uart); }
    for (const Frame& x : g_sent) if (x.cmd == CMD_SOUND_REPORT && x.data[0] == 2) return x.data[1];
    return -1;
}
static uint32_t sendAll(const std::vector<int16_t>& v) {
    const uint8_t* d = (const uint8_t*)v.data(); const size_t n = v.size() * 2;
    for (size_t at = 0; at < n; at += 60) data((uint32_t)at, d + at, std::min<size_t>(60, n - at));
    return esp_rom_crc32_le(0, d, (uint32_t)n);
}
static int upload(int slot, const std::vector<int16_t>& v, int channels) { return begin(slot, channels, (uint32_t)(v.size() / channels)) && store(slot, sendAll(v)) ? service() : -2; }
static std::vector<float> g_other;                         // the same music at the sub output
/** What comes out while music of this level goes in. */
static std::vector<float> run(uint32_t rate, double seconds, float music = 0.0f) {
    std::vector<float> out;
    for (size_t n = 0; n < seconds * rate; n += 256) { float x[512]; for (float& v : x) v = music; float y[512]; memcpy(y, x, sizeof(y)); g_sounds.mix(x, 256, rate, y); g_other.insert(g_other.end(), y, y + 512); out.insert(out.end(), x, x + 512); }
    return out;
}
static std::vector<float> other(const std::vector<float>& x) { return { g_other.end() - (long)x.size(), g_other.end() }; }       // of the last run(), which gave x
static double amplitude(const std::vector<float>& x, int ch, double hz, uint32_t rate, double from, double to) {
    double s = 0, c = 0; int n = 0;
    for (size_t i = (size_t)(from * rate); i < (size_t)(to * rate); i++, n++) { s += x[2 * i + ch] * sin(2 * M_PI * hz * i / rate); c += x[2 * i + ch] * cos(2 * M_PI * hz * i / rate); }
    return 2 * sqrt(s * s + c * c) / n;
}
static double maxStep(const std::vector<float>& x) { double m = 0; for (size_t i = 2; i < x.size(); i++) m = std::max(m, (double)fabsf(x[i] - x[i - 2])); return m; }

/** The device after a restart: another player on the same flash. */
struct Restarted : SoundPlayer { std::map<uint32_t, size_t> before = g_flash.mapped; ~Restarted() { g_flash.mapped = before; } };

int main() {
    startDevice();
    g_flash.there = false; { SoundPlayer none; check(!none.begin(true) && !none.available() && !none.play(0), "no partition: no sounds"); }
    g_flash.there = true;
    {   SoundPlayer one; one.begin(false); pc.setSounds(&one); check(frames(3) == 0 && frames(4) == 99 && frames(5) == 99 && !begin(4, 1, 100) && begin(3, 1, 100) && !one.forSource(), "no second input: none for the source"); check(frames(6) == 0 && begin(6, 1, 100), "no second input: one for pairing all the same"); send(CMD_SOUND, MODULE_ID_SYSTEM, { 4, 3 }); }
    check(g_sounds.begin(true) && g_sounds.forSource(), "there is room");
    pc.setSounds(&g_sounds);
    check(frames(0) == 0 && frames(1) == 0 && !g_sounds.play(0) && !cmd(3, 0), "nothing stored at first");

    const std::vector<int16_t> a = tone(1000, 1.0, 2), b = tone(500, 0.6, 1);
    check(upload(0, a, 2) == 0 && frames(0) == 48000 && frames(1) == 0, "stored", frames(0));
    check(upload(1, b, 1) == 0 && frames(1) == 28800 && frames(0) == 48000, "the other one too, in mono", frames(1));
    { Restarted again; again.begin(true); check(again.play(0) && again.play(1), "both are there after a restart"); }
    int dumped = 0; for (const Frame& f : send(CMD_GET_ALL_STATE)) dumped += f.cmd == CMD_SOUND_REPORT;
    check(dumped == 7, "part of a state dump", dumped);

    // ── refused ──
    check(!begin(7, 2, 1000) && !begin(0, 3, 1000) && !begin(0, 2, 0) && !begin(0, 2, 240001) && begin(0, 2, 240000), "wrong slot, channels or length are refused");
    check(!begin(6, 1, 240001) && begin(6, 1, 240000), "5 s for all of them");
    check(!cmd(9) && !cmd(1) && !cmd(3, 7) && !cmd(4, 7), "wrong commands are refused");
    const uint8_t some[60] = { 1, 2, 3 };
    begin(0, 2, 1000);
    check(!store(0, 0), "not all of it has arrived: not stored");
    check(data(60, some, 60) == 0 && data(120, some, 60) == -1, "a gap is reported, once");
    check(data(0, some, 60) == -1 && data(120, some, 60) == 60, "goes on where it stopped");
    check(data(60, some, 60) == -1 && data(60, some, 60) == 120, "a piece that comes twice counts once");
    for (uint32_t at = 120; at < 900; at += 60) data(at, some, 60);
    check(data(900, some, 60) == 960, "every 960 bytes are reported");
    begin(0, 2, 1000); uint32_t crc = sendAll(std::vector<int16_t>(2000, 5));
    check(!store(1, crc) && store(0, crc ^ 1) && service() == SOUND_BAD_CRC && frames(0) == 48000, "wrong checksum: the old sound stays", frames(0));
    { std::vector<int16_t> v(2000, 5); begin(0, 2, 1000); Bytes x; u32(x, 3960); x.insert(x.end(), 60, 0); sendAll(std::vector<int16_t>(v.begin(), v.end() - 20));
      send(CMD_SOUND_DATA, MODULE_ID_SYSTEM, x); check(!store(0, 0), "more than was announced is not taken"); }

    // ── while it is written ──
    begin(0, 1, 4800); crc = sendAll(tone(700, 0.1, 1)); g_sounds.play(1); store(0, crc);
    const uint32_t erased = g_flash.erased;
    service(false, 5); check(g_sounds.writing() && g_flash.erased == erased, "waits until the output is silent");
    check(!begin(1, 1, 100) && !cmd(4, 1) && !cmd(3, 1) && !g_sounds.play(1), "nothing else meanwhile");
    service(true, 40); check(g_flash.erased == erased, "and until the audio task has let go of the old sound, also when it was silent before");
    { const std::vector<float> x = run(48000, 0.01, 0.25f); check(!g_sounds.playing() && x.back() == 0.25f, "a sound that plays is stopped"); }
    check(service() == SOUND_OK && frames(0) == 4800 && frames(1) == 28800, "then it is stored");
    g_flash.broken = true; check(upload(0, a, 2) == SOUND_BAD_FLASH && frames(0) == 0 && !g_sounds.play(0), "damaged flash is noticed"); g_flash.broken = false;
    { Restarted again; again.begin(true); check(!again.play(0) && again.play(1), "and not played after a restart"); }
    check(upload(0, a, 2) == 0 && cmd(4, 1) && service() == 0 && frames(1) == 0 && frames(0) == 48000 && !g_sounds.play(1), "removed");
    check(upload(1, b, 1) == 0, "and stored again");
    { const size_t bytes = g_heap.bytes; begin(1, 2, 200000); const bool held = g_heap.bytes > bytes; g_ms += 31000; g_sounds.service(true, uart);
      check(held && g_heap.bytes == bytes, "memory of a transfer that stopped is given back"); }

    {   // as long as they may be, all of them: none reaches into the next
        std::vector<std::vector<int16_t>> full;
        for (int s = 0; s < 7; s++) { full.emplace_back(SOUND_MAX_FRAMES * 2, (int16_t)(1000 + s)); check(upload(s, full[s], 2) == 0, "longest sound stored", s); }
        Restarted again; again.begin(true); bool same = true;
        for (int s = 0; s < 7; s++) same = same && again.has(s) && g_flash.data[(s + 1) % 7 * 0x100000 + 256] == (uint8_t)(1000 + s);        // the partition grew downwards: the first six lie where they were in the flash
        check(same, "all of them are there after a restart"); }
    for (int s = 4; s < 7; s++) check(cmd(4, s) && service() == 0 && frames(s) == 0, "removed", s);
    check(cmd(4, 2) && service() == 0 && cmd(4, 3) && service() == 0 && upload(0, a, 2) == 0 && upload(1, b, 1) == 0, "two of them again");

    // ── playing ──
    { const std::vector<float> x = run(48000, 0.1, 0.3f); check(std::all_of(x.begin(), x.end(), [](float v) { return v == 0.3f; }), "without a sound the music passes unchanged"); }
    g_sounds.setLevel(0, -6.0206f); g_sounds.setLevel(1, 0.0f);
    for (uint32_t rate : { 44100u, 48000u, 96000u }) {
        g_sounds.play(0); std::vector<float> x = run(rate, 2.0);
        const double l = amplitude(x, 0, 1000, rate, 0.6, 1.0), r = amplitude(x, 1, 1000, rate, 0.6, 1.0);
        check(fabs(l - 0.25) < 0.002 && fabs(r - 0.125) < 0.001, "pitch, level and channels", l);
        size_t first = 0, last = 0; for (size_t i = 0; i < x.size() / 2; i++) if (fabsf(x[2 * i]) > 1e-4f) { if (!first) first = i; last = i; }
        check(fabs((double)(last - first) / rate - 1.0) < 0.002 && first > 0.29 * rate && first < 0.31 * rate, "starts after 0.3 s and has the right length", (double)(last - first) / rate);
        check(!g_sounds.playing() && maxStep(x) < 0.25 * 2 * M_PI * 1000 / rate * 1.05, "ends, without a click", maxStep(x));
        double err = 0; for (size_t i = (size_t)(0.6 * rate); i < rate; i++) err += pow(x[2 * i], 2); err = sqrt(2 * err / (0.4 * rate)); check(fabs(err - l) < 0.0005, "clean at this rate", err - l);
    }
    g_sounds.play(1); { const std::vector<float> x = run(48000, 1.2); check(fabs(amplitude(x, 0, 500, 48000, 0.4, 0.8) - 0.5) < 0.003 && fabs(amplitude(x, 1, 500, 48000, 0.4, 0.8) - 0.5) < 0.003, "mono comes from both sides"); }
    g_sounds.setLevel(0, -30.0f); g_sounds.play(0); { const std::vector<float> x = run(48000, 1.5, 0.2f), o = other(x); check(fabsf(x.back() - 0.2f) < 1e-6f && fabsf(x[0] - 0.2f) < 1e-3f && *std::min_element(o.begin(), o.end()) > 0.193f, "the music goes on under a sound", *std::min_element(o.begin(), o.end())); }
    for (float db : { -30.0f, -6.0f, 0.0f }) { g_sounds.setLevel(0, db); g_sounds.play(0); const std::vector<float> x = run(48000, 1.6, 0.9f); const float top = *std::max_element(x.begin(), x.end());
        check(top <= 1.0f && !g_sounds.playing() && run(48000, 0.5, 0.9f).back() == 0.9f, "no Limiter comes behind it: the music gives way so far that the sum stays below full scale", top); }
    g_sounds.setLevel(0, -6.0206f);
    {   g_sounds.play(1, true); const std::vector<float> x = run(48000, 0.298, 0.5f), y = run(48000, 1.0, 0.5f);
        check(fabsf(x[0] - 0.5f) < 0.01f && fabsf(x[2 * 14300]) < 0.01f && maxStep(x) < 0.01, "switching off: the music fades out first", x[2 * 14300]);
        { const std::vector<float> o(g_other.end() - (long)(x.size() + y.size()), g_other.end() - (long)y.size());
          check(fabsf(o[0] - 0.5f) < 0.01f && o[2 * 14300] == 0 && o[2 * 14300 + 1] == 0 && o.back() == 0 && maxStep(o) < 0.01, "switching off: so does that of the sub, which does not get the sound", o[2 * 14300]); }
        check(!g_sounds.playing() && y.back() == 0.0f, "switching off: it does not come back"); }
    g_sounds.play(0); run(48000, 0.5); g_sounds.abort();
    { const std::vector<float> x = run(48000, 0.1, 0.5f); check(!g_sounds.playing() && x.back() == 0.5f, "a new sample rate ends the sound"); }
    check(cmd(3, 0) && g_sounds.playing(), "played by a command");
    g_sounds.abort();

    // ── the source was changed: the music is 20 dB lower until the sound is over ──
    check(upload(4, tone(1000, 1.0, 1), 1) == 0 && upload(5, tone(500, 1.0, 1), 1) == 0, "source: one for each");
    for (int s = 4; s < SOUND_COUNT; s++) g_sounds.setLevel((uint8_t)s, 0.0f);
    {   SourceCue cue; cue.service(g_sounds, 0, true); cue.service(g_sounds, 0, true); check(!g_sounds.playing(), "source: no sound at the start and without a change");
        cue.service(g_sounds, 1, true); check(g_sounds.playing(), "source: a change has one");
        const std::vector<float> x = run(48000, 2.0, 0.4f), o = other(x);
        check(fabsf(x[0] - 0.4f) < 0.01f && fabsf(x[2 * 2000] - 0.04f) < 1e-6f && fabsf(o[2 * 2000] - 0.04f) < 1e-6f && maxStep(o) < 0.4 / 900, "source: the music of main and sub goes down within 20 ms, without a click", maxStep(o));
        check(fabs(amplitude(x, 0, 500, 48000, 0.5, 1.2) - 0.5) < 0.003 && fabsf(o[2 * 48000] - 0.04f) < 1e-6f, "source: AUX has its own sound", amplitude(x, 0, 500, 48000, 0.5, 1.2));
        check(!g_sounds.playing() && x.back() == 0.4f && o.back() == 0.4f, "source: then the music is as before", x.back());
        cue.service(g_sounds, 2, true); check(!g_sounds.playing(), "source: none for both, which only the CLI sets");
        cue.service(g_sounds, 1, false); cue.service(g_sounds, 1, true); check(!g_sounds.playing(), "source: changed while nothing is heard: no sound, later neither");
        cue.service(g_sounds, 0, true); run(48000, 0.6, 0.4f); cue.service(g_sounds, 1, true); check(g_sounds.playing(), "source: changed again during the sound");
        const std::vector<float> z = run(48000, 0.32, 0.4f), w = run(48000, 1.6, 0.4f);
        check(maxStep(z) < 0.5 * 2 * M_PI * 1000 / 48000 * 1.05 && fabsf(z[2 * 1000] - 0.04f) < 1e-6f && fabs(amplitude(w, 0, 500, 48000, 0.2, 0.6) - 0.5) < 0.003 && amplitude(w, 0, 1000, 48000, 0.2, 0.6) < 0.003, "source: the first one ends without a click, the second one is heard whole", maxStep(z));
        check(!g_sounds.playing() && w.back() == 0.4f, "source: and the music is as before"); }
    {   int gaps = 0; g_sounds.play(4); run(48000, 0.5); g_sounds.play(5); for (int i = 0; i < 100; i++) { run(48000, 0.005); gaps += !g_sounds.playing(); } check(!gaps, "source: playing() holds from one to the next", gaps); g_sounds.abort(); }
    {   g_sounds.play(4); run(48000, 0.5, 0.4f); g_sounds.play(1, true); run(48000, 2.0, 0.4f); const std::vector<float> x = run(48000, 0.5, 0.4f); check(!g_sounds.playing() && x.back() == 0, "source: switched off during its sound: the music stays away"); g_sounds.abort(); }
    {   g_sounds.play(4); run(48000, 0.5, 0.4f); check(cmd(4, 5) && service(true, 3) == -1, "source: a sound is removed while one plays"); run(48000, 0.01, 0.4f); service(); const std::vector<float> x = run(48000, 0.5, 0.4f); check(x.back() == 0.4f, "source: the music is as before after that, too", x.back()); }
    cmd(4, 5); service(); check(!g_sounds.play(5), "source: without a stored sound there is none");

    // ── what the knob changes now: made by the firmware, nothing stored ──
    const double HZ[4] = { 250, 1000, 4000, 500 };
    { SoundPlayer bare; check(bare.play(SOUND_BASS) && bare.playing() && !bare.play(SOUND_COUNT), "tone: also without room for sounds"); }
    check(!cmd(3, SOUND_BASS) && !begin(SOUND_BASS, 1, 100) && !cmd(4, SOUND_BASS), "tone: not a slot");
    for (uint32_t rate : { 44100u, 48000u, 96000u }) for (int k = 0; k < 4; k++) {
        g_sounds.play((uint8_t)(SOUND_BASS + k)); const std::vector<float> x = run(rate, 0.8), y = (g_sounds.play((uint8_t)(SOUND_BASS + k)), run(rate, 0.8, 0.4f)), o = other(y);
        size_t first = 0, last = 0; double top = 0, own = amplitude(x, 0, HZ[k], rate, 0.06, 0.11), rest = 0;
        for (size_t i = 0; i < x.size() / 2; i++) { if (fabsf(x[2 * i]) > 1e-3f) { if (!first) first = i; last = i; } top = std::max(top, (double)fabsf(x[2 * i])); }
        for (int j = 0; j < 4; j++) if (j != k) rest = std::max(rest, amplitude(x, 0, HZ[j], rate, 0.06, 0.11));
        check(own > 5 * rest && top > 0.25 && top < 1.0 && x[2 * (last / 2)] == x[2 * (last / 2) + 1], "tone: each has a pitch of its own", own / rest);
        check(first > 0.045 * rate && first < 0.06 * rate && last < 0.33 * rate && !g_sounds.playing(), "tone: starts at once and is short", (double)last / rate);
        check(maxStep(x) < top * 2 * M_PI * HZ[k] / rate * 1.05 && maxStep(o) < 0.4 / (0.018 * rate) && fabsf(o[2 * (rate / 20)] - 0.04f) < 1e-6f && o.back() == 0.4f && y.back() == 0.4f, "tone: without a click, the music is lower meanwhile", maxStep(x));
    }
    {   std::vector<float> x; for (int k = 0; k < 4; k++) { g_sounds.play((uint8_t)(SOUND_BASS + k)); const std::vector<float> y = run(48000, 0.1, 0.4f); x.insert(x.end(), y.begin(), y.end()); }
        const std::vector<float> y = run(48000, 1.0, 0.4f); check(!g_sounds.playing() && y.back() == 0.4f && fabsf(x[2 * 9600] - 0.04f) < 0.04f, "tone: one click after the other", x[2 * 9600]); }
    return fails ? 1 : 0;
}

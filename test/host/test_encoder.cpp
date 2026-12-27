// Host test of the button of the rotary encoder (src/control/display/encoder.cpp) on a fake clock and pin.
#include <cstdio>
#include <string>
#include <vector>
#include "control/display/encoder.h"

static int fails = 0;
static void check(bool ok, const char* name, const std::string& got) {
    printf("%s  encoder: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) { printf("      %s\n", got.c_str()); fails++; }
}

// ── Fakes ───────────────────────────────────────────────────────────────────
uint32_t g_ms = 0;
HardwareSerial Serial, Serial0;
static uint32_t g_t0;                               // start of the case
static std::vector<uint32_t> g_edges;               // the button changes at these times, first time: pressed
static long g_knob = 0;
static int g_reads = 0;                             // of the pin, in one poll
static bool g_stuck = false;
int digitalRead(uint8_t) {
    if (++g_reads > 1000) { g_stuck = true; return HIGH; }      // it waits for the button instead of returning
    int level = HIGH;
    for (uint32_t t : g_edges) if (g_ms - g_t0 >= t) level = level == HIGH ? LOW : HIGH;
    return level;
}
void pinMode(uint8_t, uint8_t) {}
long RotaryEncoder::getPosition() { return g_knob; }

// ── Cases ───────────────────────────────────────────────────────────────────
static Encoder enc;
/** What the display gets, as "event@ms", with a poll every `pollMs` (1, or as long as it takes to draw). */
static std::string run(std::vector<uint32_t> edges, bool wantDouble, uint32_t untilMs, uint32_t pollMs = 1) {
    static const char* const NAMES[] = { "ccw", "", "cw", "click", "double", "hold3", "hold5", "press", "release" };
    std::string out;
    g_edges = std::move(edges); g_t0 = g_ms; g_stuck = false;
    for (; g_ms - g_t0 < untilMs; g_ms += pollMs) {
        EncoderEvent ev = EncoderEvent::NONE;
        g_reads = 0;
        enc.poll(&ev, wantDouble);
        if (ev != EncoderEvent::NONE) out += (out.empty() ? "" : " ") + std::string(NAMES[(int)ev + 1]) + "@" + std::to_string(g_ms - g_t0);
    }
    g_edges.clear();
    for (int i = 0; i < 1000; i++) { g_ms++; EncoderEvent ev; g_reads = 0; enc.poll(&ev, wantDouble); }
    return g_stuck ? out + " STUCK" : out;
}
/** The names of the events only. */
static std::string names(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) { if (s[i] == '@') while (i < s.size() && s[i] != ' ') i++; if (i < s.size()) out += s[i]; }
    return out;
}
/** The time of event number `n`. */
static uint32_t at(const std::string& s, int n) {
    size_t p = 0;
    while (n-- >= 0) p = s.find('@', p) + 1;
    return (uint32_t)atoi(s.c_str() + p);
}

int main() {
    enc.init(1, 2, 3);
    g_ms = 5000;
    std::string r;

    r = run({ 0, 80 }, false, 600);
    check(names(r) == "press click" && at(r, 1) <= 82, "a click is there at once when a double click does nothing", r);
    r = run({ 0, 80 }, true, 600);
    check(names(r) == "press release click" && at(r, 1) <= 82 && at(r, 2) <= 300, "it waits for a second one where that has a meaning", r);

    for (uint32_t gap : { 60u, 100u, 150u, 190u }) {
        r = run({ 0, 80, 80 + gap, 160 + gap }, true, 900);
        check(names(r) == "press release double", ("double click, second press after " + std::to_string(gap) + " ms").c_str(), r);
        r = run({ 0, 80, 80 + gap, 160 + gap }, true, 900, 25);
        check(names(r) == "press release double", ("the same while the display draws for 25 ms at a time, " + std::to_string(gap) + " ms").c_str(), r);
    }
    r = run({ 0, 80, 480, 560 }, true, 1200);
    check(names(r) == "press release click press release click", "two slow clicks are no double click", r);
    r = run({ 0, 80, 160, 240 }, false, 900);
    check(names(r) == "press click press click", "two fast clicks where a double click does nothing", r);

    // The contacts bounce for some ms, and a poll can see that
    for (bool wantDouble : { false, true }) {
        const char* where = wantDouble ? "with double clicks" : "without";
        const char* click = wantDouble ? "press release click" : "press click";
        r = run({ 0, 1, 3, 4, 5, 120 }, wantDouble, 900);
        check(names(r) == click, (std::string("bounce when it is pressed: still one click, ") + where).c_str(), r);
        r = run({ 0, 120, 121, 123, 124, 125 }, wantDouble, 900);
        check(names(r) == click, (std::string("bounce when it is let go: still one click, ") + where).c_str(), r);
        r = run({ 0, 10 }, wantDouble, 900);
        check(names(r) == click, (std::string("a very short click, ") + where).c_str(), r);
        r = run({ 0, 3500, 3501, 3504, 3506, 3507 }, wantDouble, 4500);
        check(names(r) == "press hold3" && at(r, 1) >= 3500, (std::string("held for 3.5 s, bounce at the end, ") + where).c_str(), r);
        r = run({ 0, 6000, 6001, 6003 }, wantDouble, 7000);
        check(names(r) == "press hold5" && at(r, 1) >= 5000 && at(r, 1) <= 5002, (std::string("held for 6 s: once, at 5 s, ") + where).c_str(), r);
    }
    r = run({ 0, 80, 200, 6500 }, true, 8000);
    check(names(r) == "press release double", "second press held: the display goes on, nothing else happens", r);
    r = run({ 0, 80 }, true, 600);
    check(names(r) == "press release click", "and the next click works", r);

    g_knob += 3; r = run({}, true, 100, 2);
    check(names(r).substr(0, 2) == "cw", "turned to the right", r);
    g_knob -= 1; r = run({}, true, 100, 2);
    check(names(r) == "ccw", "turned to the left", r);
    return fails ? 1 : 0;
}

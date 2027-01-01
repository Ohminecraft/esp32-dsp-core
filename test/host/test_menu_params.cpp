// The table behind the TFT menu (menu_params.*) and its curves (menu_curve.*): every value of every effect can be set over its whole
// range and reads back, and a curve is what the effect really does to a tone.
#include <algorithm>
#include <math.h>
#include <memory>
#include "fake_control.h"
#include "edit_graph.h"
#include "effects/dsp_blocks.h"
#include "control/display/menu_curve.h"
#include "control/display/menu_params.h"
#include "control/display/menu.h"

uint32_t g_ms = 1000;
static int fails = 0;
static void check(bool ok, const char* name, const std::string& got = "") {
    printf("%s  menu_params: %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok) { printf("      %s\n", got.substr(0, 1500).c_str()); fails++; }
}
static std::string str(double v) { char s[32]; snprintf(s, sizeof(s), "%.4g", v); return s; }

static void useGraph(void (*edit)(DspGraph&)) {
    std::unique_ptr<DspPipeline::GraphUpdate> u(new DspPipeline::GraphUpdate);
    pl->factoryGraph(u->graph);
    edit(u->graph);
    const GraphResult r = pl->prepareGraph(*u);
    if (r.err != GRAPH_OK) { check(false, "graph of the test", std::to_string(r.err)); exit(1); }
    pl->useGraph(*u);
    for (int i = 0; i < 200 && pl->graphBusy(); i++) pl->serviceGraph(true);
    pl->freeRetired();
}
static const uint8_t MIX = 0x90;
static uint8_t added(uint8_t type) { return (uint8_t)(0x20 + type); }

// ── Values ──────────────────────────────────────────────────────────────────

static std::string where(Place at, const char* name) {
    char title[MenuParams::MAX_NAME];
    MenuParams::title(*pl, { at.id }, title, sizeof(title));
    return std::string(title) + " " + std::to_string(at.group) + "." + std::to_string(at.item) + " " + name;
}
/** Everything a page leads to. */
static void pages(Place at, std::vector<Place>& all) {
    all.push_back(at);
    MenuEntry e[MenuParams::MAX_ENTRIES];
    const size_t n = MenuParams::entries(*pl, at, e);
    for (size_t i = 0; i < n; i++) if (e[i].kind == MenuEntry::OPEN) pages(e[i].to, all);
}
static std::vector<uint8_t> blocks() {
    std::vector<uint8_t> ids;
    const DspGraph& g = *pl->getGraph();
    for (int i = 0; i < g.nNodes; i++) if (MenuParams::kindOf(*pl, g.node[i].id)) ids.push_back(g.node[i].id);
    return ids;
}
/** Values that others hide: each mode of the DRC, both detectors of the Compander, a band of every type. */
static void modes(int k) {
    for (uint8_t id : blocks()) {
        DspModule* m = pl->getModuleById(id);
        if (!m) continue;
        if (m->getBlockType() == BLOCK_DRC)       { ((DRC*)m)->setMode((DRCMode)(k % 3)); ((DRC*)m)->setCrossoverType(k < 3 ? DRC_CF_QCTRL_2 : DRC_CF_LR4); }
        if (m->getBlockType() == BLOCK_COMPANDER) ((Compander*)m)->setRms(k & 1);
        if (m->getBlockType() == BLOCK_ISF)       ((IndexSelectableFilter*)m)->setNumPresets(1 + k);
        if (m->getBlockType() == BLOCK_EQ)        { EQFilterParams b = {}; b.type = (uint8_t)(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH + k); b.f0 = 1000; b.Q = FLOAT_TO_Q_Q610(1); ((ParametricEQ*)m)->setBand(0, b); }
    }
}

static void values() {
    std::string bad, stuck, words;
    size_t seen = 0, slopes = 0;
    int most = 0;
    for (int k = 0; k < 6; k++) {
        modes(k);
        for (uint8_t id : blocks()) {
            if (id == MODULE_ID_PRE_EQ) continue;           // the tone: not in the list of effects, and only three bands
            std::vector<Place> all;
            pages({ id }, all);
            for (Place at : all) {
                MenuEntry e[MenuParams::MAX_ENTRIES];
                const size_t n = MenuParams::entries(*pl, at, e);
                if (n >= MenuParams::MAX_ENTRIES) bad += " too many rows: " + where(at, "");
                for (size_t i = 0; i < n; i++) {
                    if (e[i].kind != MenuEntry::PARAM || !e[i].param->set) continue;
                    const MenuParam& p = *e[i].param;
                    const std::string name = where(at, p.name);
                    seen++;
                    if (strlen(p.unit) >= sizeof(MenuRow::unit)) words += " " + name + ": " + p.unit;
                    if (!strcmp(p.name, "Slope")) slopes++;
                    auto roundTrip = [&](float v) {
                        p.set(*pl, at, v);
                        const float got = p.get(*pl, at);
                        if (!(fabsf(got - v) <= p.step * 0.51f)) bad += " " + name + " " + str(v) + " reads " + str(got) + ",";
                    };
                    const float was = p.get(*pl, at);
                    // up from the lower end to the upper one and down again, one step of the knob at a time
                    float v = p.low;
                    int steps = 0;
                    roundTrip(v);
                    for (; v < p.high && steps < 5000; steps++) {
                        const float next = p.turned(v, 1);
                        if (!(next > v)) { stuck += " " + name + " at " + str(v); break; }
                        v = next;
                        if (steps % 7 == 0 || v >= p.high) roundTrip(v);
                    }
                    int down = 0;
                    for (; v > p.low && down < 5000; down++) { const float next = p.turned(v, -1); if (!(next < v)) { stuck += " " + name + " down at " + str(v); break; } v = next; }
                    if (abs(down - steps) > 2) stuck += " " + name + " " + std::to_string(steps) + " up, " + std::to_string(down) + " down,";
                    most = std::max(most, steps);
                    if (p.place(p.low) != 0.0f || p.place(p.high) != 1.0f) bad += " " + name + " place";
                    char text[32];
                    p.print(p.low, text, sizeof(text)); if (!text[0]) words += " " + name;
                    p.print(p.high, text, sizeof(text)); if (!text[0]) words += " " + name;
                    p.set(*pl, at, was);
                }
            }
        }
    }
    check(seen > 1500, "goes through the values of all blocks", std::to_string(seen));
    check(bad.empty(), "every value can be set from end to end and reads back", bad);
    check(stuck.empty(), "the knob gets from end to end and back in the same steps", stuck);
    check(words.empty() && slopes >= 6, "every value can be printed, with its whole unit", words + " " + std::to_string(slopes));
    check(most <= 2001, "no value needs more than 2000 steps", std::to_string(most));

    MenuParam p = { "", "Hz", 20, 20000, 1, 0, MenuParam::FINE, nullptr, nullptr, nullptr, nullptr };
    check(p.turned(1000, 1) == 1020 && p.turned(1020, -1) == 1000 && p.turned(1000, -1) == 990 && p.turned(97, 1) == 98 && p.turned(1013, 1) == 1020,
          "steps of a frequency", str(p.turned(1000, 1)) + " " + str(p.turned(1020, -1)) + " " + str(p.turned(1000, -1)) + " " + str(p.turned(97, 1)) + " " + str(p.turned(1013, 1)));
    char t[16];
    menuNumber(-3.5f, 1, true, t, sizeof(t));  std::string got = t;
    menuNumber(-0.01f, 1, true, t, sizeof(t)); got += std::string(" ") + t;
    menuNumber(2, 1, true, t, sizeof(t));      got += std::string(" ") + t;
    check(got == "\xE2\x88\x92" "3.5 0.0 +2.0", "numbers", got);
}

static void names() {
    useGraph([](DspGraph& g) {
        insert(g, 0x20, BLOCK_EQ, MODULE_ID_DRC); g.node[g.nNodes - 1].num = 3;
        insert(g, 0x21, BLOCK_EQ, MODULE_ID_DRC); g.node[g.nNodes - 1].num = 0xC4;       // bits 6 and 7: how the app draws it
        insertMixer(g, MIX, MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN, 0, GRAPH_WIRE_OFF);
        setName(g, 0x21, "Ph\xC3\xB2ng kh\xC3\xA1" "ch");
    });
    std::string got;
    char name[MenuParams::MAX_NAME], value[32];
    for (Place at : { Place{ 0x20 }, Place{ 0x21 }, Place{ MODULE_ID_EQ_DSP_1 }, Place{ MIX, 0, 1 }, Place{ MIX, 0, 2 } }) {
        const bool on = MenuParams::row(*pl, at, name, sizeof(name), value, sizeof(value));
        got += std::string(name) + "=" + value + (on ? "" : " off") + "|";
    }
    check(got == "EQ 3=|Ph\xC3\xB2ng kh\xC3\xA1" "ch=|EQ 1=|DRC=0.0 dB|Pre Gain=0.0 dB off|", "names of blocks, inputs of a mixer by what feeds them", got);
    EQFilterParams b = {}; b.enabled = 0; b.type = EQ_FILTER_TYPE_LOW_SHELF; b.f0 = 60; b.Q = 724; b.gain = -896;
    pl->getEqDsp_1().setBand(1, b);
    const bool on = MenuParams::row(*pl, { MODULE_ID_EQ_DSP_1, 0, 2 }, name, sizeof(name), value, sizeof(value));
    check(!on && std::string(name) + "|" + value == "2  Low shelf|60 Hz  \xE2\x88\x92" "3.5 dB", "a band in a list", std::string(name) + "|" + value);
}

static void presets() {
    IndexSelectableFilter& f = pl->getIsf1();
    f.setNumPresets(1);
    MenuParams::addPreset(*pl, MODULE_ID_ISF_1);
    const bool more = f.getNumPresets() == 2 && f.getPreset(1).thresholdDb == f.getPreset(0).thresholdDb + 6 * 256;
    for (int i = 0; i < 20; i++) MenuParams::addPreset(*pl, MODULE_ID_ISF_1);
    const int full = f.getNumPresets();
    for (int i = 0; i < 20; i++) MenuParams::removePreset(*pl, MODULE_ID_ISF_1);
    check(more && full == ISF_MAX_PRESETS && f.getNumPresets() == 1, "presets of an ISF: one more, one less", std::to_string(full) + " " + std::to_string(f.getNumPresets()));
}

// ── Curves ──────────────────────────────────────────────────────────────────
static MenuCurve s_curve;
static SharedScratchpad s_pad;              // the pipeline hands it to a block when it runs it
static float s_db[MenuCurve::POINTS];

static EQFilterParams band(int type, int f0, float q, float db) {
    EQFilterParams p = {};
    p.enabled = 1; p.type = (int16_t)type; p.f0 = (uint16_t)f0; p.Q = FLOAT_TO_Q_Q610(q); p.gain = FLOAT_TO_DB_Q8(db);
    return p;
}
/** Level of a tone behind the effect, minus that in front of it, dB. Lets it settle first. */
static float measured(DspModule& m, float rate, float freq, float level, float settleS) {
    const int N = DSP_FRAME_SIZE;
    std::vector<float> buf(N * 2);
    const double w = 2 * M_PI * freq / rate;
    long n = 0;
    double re = 0, im = 0, win = 0;
    const long from = (long)(settleS * rate) / N * N, len = (long)(rate * 0.25f) / N * N;
    for (; n < from + len; n += N) {
        for (int i = 0; i < N; i++) buf[2 * i] = buf[2 * i + 1] = level * (float)sin(w * (double)(n + i));
        m.process(buf.data(), N);
        if (n < from) continue;
        for (int i = 0; i < N; i++) {
            const double h = 0.5 - 0.5 * cos(2 * M_PI * (double)(n + i - from) / (double)len), x = buf[2 * i] * h;
            re += x * cos(w * (double)(n + i)); im += x * sin(w * (double)(n + i)); win += h;
        }
    }
    return 20.0f * (float)log10(2 * sqrt(re * re + im * im) / win / level + 1e-9);
}
static const int AT[] = { 5, 24, 47, 66, 80, 101, 122, 141, 155 };
static float curveAt(int i) { return s_db[i]; }

/** The curve of a place against the block itself at several frequencies. Returns the largest difference. */
static float compare(DspModule& m, Place at, bool live, float rate, float level, float settleS, std::string& what) {
    float worst = 0;
    s_curve.setRate(rate);
    for (int i : AT) {
        m.reset();
        float real = -200;                                          // of a crossover the output that is the loudest
        for (uint8_t b = 0; b < (m.part(1) == &m ? 1 : GRAPH_MAX_OUTPUTS); b++) { m.part(b)->setScratchpad(&s_pad); real = fmaxf(real, measured(*m.part(b), rate, MenuCurve::freqAt(i), level, settleS)); }
        if (!s_curve.response(*pl, at, live, s_db)) { what = "no curve"; return 99; }
        const float d = fabsf(curveAt(i) - real);
        if (real < -60 && curveAt(i) < -60) continue;
        if (d > worst) { worst = d; what = str(MenuCurve::freqAt(i)) + " Hz: drawn " + str(curveAt(i)) + ", real " + str(real); }
    }
    return worst;
}

static void responses(float rate) {
    startDevice((int32_t)rate);
    useGraph([](DspGraph& g) {
        insert(g, added(BLOCK_CROSSOVER), BLOCK_CROSSOVER, MODULE_ID_DRC);
        insert(g, added(BLOCK_DC_BLOCKER), BLOCK_DC_BLOCKER, MODULE_ID_DRC);
    });
    char name[80];
    std::string what;
    auto test = [&](const char* n, DspModule& m, Place at, bool live, float level, float settle, float limit) {
        m.enable(); m.setScratchpad(&s_pad);
        const float d = compare(m, at, live, rate, level, settle, what);
        snprintf(name, sizeof(name), "curve of %s at %.0f Hz is what it does to a tone", n, rate);
        check(d < limit, name, what);
    };

    ParametricEQ& eq = pl->getEqDsp_1();
    eq.setPregain(-512);
    eq.setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF, 60, 0.7f, 6));       eq.setBand(1, band(EQ_FILTER_TYPE_PEAKING, 220, 1.4f, -5));
    eq.setBand(2, band(EQ_FILTER_TYPE_HIGH_SHELF, 6000, 0.8f, 4));    eq.setBand(3, band(EQ_FILTER_TYPE_NOTCH, 3000, 3.0f, 0));
    eq.setBand(4, band(EQ_FILTER_TYPE_HIGH_PASS, 30, 0.7f, 0));       eq.setBand(5, band(EQ_FILTER_TYPE_LOW_PASS_ORDER1, 15000, 1, 0));
    test("an EQ", eq, { MODULE_ID_EQ_DSP_1 }, false, 0.1f, 0.4f, 0.1f);
    for (int b = 0; b < 10; b++) eq.setBand(b, EQFilterParams{});
    eq.setBand(0, band(EQ_FILTER_TYPE_LOW_PASS, 2000, 0.7f, 0)); eq.setBand(1, band(EQ_FILTER_TYPE_HIGH_PASS_ORDER1, 50, 1, 0));
    test("low-pass and first-order high-pass", eq, { MODULE_ID_EQ_DSP_1 }, false, 0.1f, 0.4f, 0.1f);
    eq.setBand(0, band(EQ_FILTER_TYPE_BAND_PASS, 700, 0.6f, 0)); eq.setBand(1, EQFilterParams{});
    test("a band-pass", eq, { MODULE_ID_EQ_DSP_1 }, false, 0.1f, 0.4f, 0.1f);

    Crossover& x = *(Crossover*)pl->getModuleById(added(BLOCK_CROSSOVER));
    x.setFreq(0, 300);
    test("a Crossover", x, { added(BLOCK_CROSSOVER) }, false, 0.5f, 0.4f, 0.15f);
    x.setWays(3); x.setFilter(0, XOVER_LR48); x.setFilter(2, XOVER_BW18); x.setFreq(2, 2500); x.setGain(0, 4); x.setGain(1, -6); x.setInvert(1, 1);
    test("a Crossover with three ways", x, { added(BLOCK_CROSSOVER) }, false, 0.5f, 0.4f, 0.15f);
    x.setLink(0); x.setFilter(1, XOVER_BESSEL24); x.setFreq(1, 500); x.setFilter(3, XOVER_BW12); x.setFreq(3, 4000);
    test("a Crossover without link", x, { added(BLOCK_CROSSOVER) }, false, 0.5f, 0.4f, 0.15f);
    DcBlocker& dc = *(DcBlocker*)pl->getModuleById(added(BLOCK_DC_BLOCKER));
    dc.setFreq(20);
    test("a DC Blocker", dc, { added(BLOCK_DC_BLOCKER) }, false, 0.1f, 0.5f, 0.1f);

    // Effects that follow the music, each at a quiet and at a loud level
    DynamicBass& bass = pl->getDynamicBass();
    bass.setCutoffFreq(90); bass.setGainBoost(900); bass.setBoostFullThreshold(-4000); bass.setNeutralThreshold(-2500); bass.setClipFullThreshold(-600);
    for (int k = 0; k < 2; k++) {
        bass.setEnhanced(k);
        test("Dynamic Bass, quiet music", bass, { MODULE_ID_DYNAMIC_BASS }, true, 0.003f, 2.5f, 0.35f);
        test("Dynamic Bass, loud music", bass, { MODULE_ID_DYNAMIC_BASS }, true, 0.45f, 2.5f, 0.35f);
    }
    DynamicEQ& dyn = pl->getDynamicEq();
    dyn.getEqLow().setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF, 120, 0.7f, 6));
    dyn.getEqHigh().setBand(1, band(EQ_FILTER_TYPE_PEAKING, 2500, 1.0f, -6));
    dyn.setLowEnergyThreshold(-4500); dyn.setNormalEnergyThreshold(-2500); dyn.setHighEnergyThreshold(-900);
    for (float level : { 0.002f, 0.03f, 0.5f }) test("Dynamic EQ", dyn, { MODULE_ID_DYNAMIC_EQ }, true, level, 3.0f, 0.35f);

    IndexSelectableFilter& isf = pl->getIsf1();
    for (int i = 0; i < 3; i++) {
        ISFPreset p; p.thresholdDb = (int16_t)((-60 + 20 * i) * 256); p.filters.setPregain((int16_t)(-256 * i));
        p.filters.setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF, 150, 0.7f, 8.0f - 3 * i));
        isf.setPreset(i, p);
    }
    isf.setSlewMs(300); isf.setRmsWindowMs(100);
    for (float level : { 0.003f, 0.03f, 0.5f }) test("an ISF", isf, { MODULE_ID_ISF_1 }, true, level, 2.5f, 0.35f);
}

/** Output level of a constant signal: peak, RMS and true peak are the same. */
static void levels() {
    startDevice(48000);
    useGraph([](DspGraph& g) { insert(g, added(BLOCK_LIMITER), BLOCK_LIMITER, MODULE_ID_POST_GAIN); });
    auto test = [&](const char* name, DspModule& m, Place at, float limit) {
        float db[MenuCurve::LEVELS], worst = 0;
        std::string what = "no curve";
        m.enable(); m.setScratchpad(&s_pad);
        const bool has = MenuCurve::overLevel(*pl, at, db);
        for (int i = 5; has && i < MenuCurve::LEVELS; i += 13) {
            const float in = MenuCurve::levelAt(i), a = powf(10.0f, in / 20.0f);
            std::vector<float> buf(DSP_FRAME_SIZE * 2);
            m.reset();
            for (int n = 0; n < 600; n++) { std::fill(buf.begin(), buf.end(), a); m.process(buf.data(), DSP_FRAME_SIZE); }
            const float out = 20.0f * log10f(fabsf(buf.back()) + 1e-9f), d = fabsf(out - db[i]);
            if (d > worst) { worst = d; what = str(in) + " dB: drawn " + str(db[i]) + ", real " + str(out); }
        }
        check(has && worst < limit, name, what);
    };
    Compander& c = pl->getCompander();
    c.setKnee(0, true, -30, 0, 10); c.setKnee(1, true, -50, -6, 0); c.setKnee(2, true, -12, -3, 4); c.setRatioAbove(400); c.setRatioBelow(50); c.setMakeup(4); c.setPregain(5793);
    test("curve of a Compander is what it does to a level", c, { MODULE_ID_COMPANDER }, 0.3f);
    DRC& d = pl->getDrc();
    d.setMode(DRC_MODE_FULLBAND); d.setThreshold(0, -24); d.setRatio(0, 400); d.setPregain(0, 3);
    test("curve of the DRC is what it does to a level", d, { MODULE_ID_DRC }, 0.3f);
    check(fabsf(MenuCurve::threshold(*pl, { MODULE_ID_DRC }) + 27) < 0.01f, "its threshold is where the curve bends, with the pregain in front of it", str(MenuCurve::threshold(*pl, { MODULE_ID_DRC })));
    d.setMode(DRC_MODE_3BAND);
    float db[MenuCurve::LEVELS];
    check(!MenuCurve::overLevel(*pl, { MODULE_ID_DRC }, db) && MenuCurve::overLevel(*pl, { MODULE_ID_DRC, 0, 2 }, db), "with several bands each has a curve of its own");
    Limiter& l = *(Limiter*)pl->getModuleById(added(BLOCK_LIMITER));
    l.setCeiling(-9);
    test("curve of a Limiter is what it does to a level", l, { added(BLOCK_LIMITER) }, 0.3f);
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    startDevice();
    useGraph([](DspGraph& g) {
        for (uint8_t t : TYPES) insert(g, added(t), t, MODULE_ID_DRC);
        insertMixer(g, MIX, MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN);
    });
    values();
    names();
    presets();
    responses(48000);
    responses(96000);
    levels();
    return fails ? 1 : 0;
}

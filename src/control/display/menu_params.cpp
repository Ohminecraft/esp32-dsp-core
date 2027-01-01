/** @file menu_params.cpp — see menu_params.h */
#include "display.h"

#ifdef HAS_DISPLAY

#include "menu_params.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../effects/dsp_pipeline.h"

// ── Values ──────────────────────────────────────────────────────────────────

static const char* const ON_OFF[] = { "Off", "On" };
bool MenuParam::isSwitch() const { return names == ON_OFF; }

static float gridAt(const MenuParam& p, float v, bool up) {
    if (p.grows == MenuParam::EVEN) return p.step;
    v = fabsf(v) * (up ? 1.0001f : 0.9999f);                // at 100 it depends on the direction
    if (v < p.step) return p.step;
    const float decade = powf(10.0f, floorf(log10f(v))), m = v / decade;
    const float s = decade * (p.grows == MenuParam::FINE ? (m < 2.0f ? 0.02f : m < 5.0f ? 0.05f : 0.1f) : (m < 2.0f ? 0.1f : m < 5.0f ? 0.2f : 0.5f));
    return s < p.step ? p.step : s;
}

float MenuParam::turned(float v, int steps) const {
    const bool up = steps > 0;
    for (int n = up ? steps : -steps; n > 0; n--) {
        const float grid = gridAt(*this, v, up), at = v / grid;
        v = (up ? floorf(at + 0.01f) + 1.0f : ceilf(at - 0.01f) - 1.0f) * grid;
        if (v <= low || v >= high) break;
    }
    return v < low ? low : v > high ? high : v;
}

float MenuParam::place(float v) const {
    float at;
    if (grows == EVEN) at = (v - low) / (high - low);
    else {
        const float from = low > step ? low : step;         // a range from 0 on: its first step is the end of the scale
        at = v <= from ? 0.0f : logf(v / from) / logf(high / from);
    }
    return at < 0.0f ? 0.0f : at > 1.0f ? 1.0f : at;
}

void menuNumber(float v, int digits, bool plus, char* out, size_t size) {
    const float unit = digits == 0 ? 1.0f : digits == 1 ? 0.1f : 0.01f;
    if (fabsf(v) < unit * 0.5f) v = 0.0f;                   // no "-0.0"
    snprintf(out, size, "%s%.*f", v < 0.0f ? "\xE2\x88\x92" : plus && v > 0.0f ? "+" : "", digits, (double)fabsf(v));
}

void MenuParam::print(float v, char* out, size_t size) const {
    if (names) { snprintf(out, size, "%s", names[(int)(v + 0.5f)]); return; }
    menuNumber(v, grows == EVEN || v < 9.995f ? digits : v < 99.95f && digits ? 1 : 0, false, out, size);
}

// ── Access to the effects ───────────────────────────────────────────────────

template <class T> static T& block(DspPipeline& pl, Place at) { return *static_cast<T*>(pl.getModuleById(at.id)); }
static uint8_t typeOf(DspPipeline& pl, uint8_t id) { const DspModule* m = pl.getModuleById(id); return m ? m->getBlockType() : 0; }

static ParametricEQ& eqOf(DspPipeline& pl, Place at) {
    switch (typeOf(pl, at.id)) {
        case BLOCK_LEFTRIGHT_EQ: { LeftRightEQ& e = block<LeftRightEQ>(pl, at); return at.group == 2 ? e.getEqRight() : e.getEqLeft(); }
        case BLOCK_DYNAMIC_EQ:   { DynamicEQ& e = block<DynamicEQ>(pl, at);     return at.group == 2 ? e.getEqHigh() : e.getEqLow(); }
        case BLOCK_ISF:          return block<IndexSelectableFilter>(pl, at).getPreset(at.group - 1).filters;
        default:                 return block<ParametricEQ>(pl, at);
    }
}
const EQFilterParams& MenuParams::band(DspPipeline& pl, Place at) { return eqOf(pl, at).getBandParams(at.item - 1); }
float MenuParams::pregain(DspPipeline& pl, Place at) { return DB_Q8_TO_FLOAT(eqOf(pl, at).getPregain()); }

static int16_t q8(float db)   { return (int16_t)lroundf(db * 256.0f); }
static int32_t x100(float v)  { return (int32_t)lroundf(v * 100.0f); }
static int32_t whole(float v) { return (int32_t)lroundf(v); }

/** One value of a band. The ISF takes presets, not bands. */
template <class F> static void editBand(DspPipeline& pl, Place at, F edit) {
    EQFilterParams b = MenuParams::band(pl, at);
    edit(b);
    if (typeOf(pl, at.id) == BLOCK_ISF) {
        ISFPreset p;
        p.filters.setBand(at.item - 1, b);
        block<IndexSelectableFilter>(pl, at).setPreset(at.group - 1, p, ISF_SET_BAND, at.item - 1);
    } else {
        eqOf(pl, at).setBand(at.item - 1, b);
    }
}
template <class F> static void editPreset(DspPipeline& pl, Place at, F edit) {
    IndexSelectableFilter& f = block<IndexSelectableFilter>(pl, at);
    ISFPreset p;
    p.thresholdDb = f.getPreset(at.group - 1).thresholdDb;
    p.filters.setPregain(f.getPreset(at.group - 1).filters.getPregain());
    edit(p);
    f.setPreset(at.group - 1, p, ISF_SET_COMMON);
}
/** A change of the Compander while it plays: the gain glides. */
template <class F> static void glide(Compander& c, F edit) { const float was = c.gainNow(); edit(); c.glideFrom(was); }
template <class F> static void editKnee(Compander& c, Place at, F edit) { glide(c, [&] { CompanderKnee k = c.getKnee(at.item - 1); edit(k); c.setKnee(at.item - 1, k); }); }

static const GraphWire* wireOf(DspPipeline& pl, Place at) {
    const DspGraph* g = pl.getGraph();
    for (int i = 0; g && i < g->nWires; i++) if (g->wire[i].dst == at.id && g->wire[i].pin == at.item - 1) return &g->wire[i];
    return nullptr;
}
static bool wireHas(DspPipeline& pl, Place at, uint8_t flag) { const GraphWire* w = wireOf(pl, at); return w && (w->flags & flag); }

static bool hasQ(int type)    { return type != EQ_FILTER_TYPE_LOW_PASS_ORDER1 && type != EQ_FILTER_TYPE_HIGH_PASS_ORDER1 && !eqHasSlope(type); }
/** Q and ripple share a place: neither makes sense as the other. */
static void setType(EQFilterParams& b, int type) {
    if (eqIsChebyshev(b.type) != eqIsChebyshev(type)) b.Q = eqIsChebyshev(type) ? 512 : 724;       // 0.5 dB, 0.7071
    b.type = (int16_t)type;
}
static float toDb(float v)    { return v > 1.6e-5f ? 20.0f * log10f(v) : -96.0f; }

// ── The table ───────────────────────────────────────────────────────────────

#define GET(T, value)   [](DspPipeline& pl, Place at) -> float { T& x = block<T>(pl, at); (void)x; return (float)(value); }
#define SET(T, what)    [](DspPipeline& pl, Place at, float v) { T& x = block<T>(pl, at); (void)x; what; }
#define WHEN(T, is)     [](DspPipeline& pl, Place at) -> bool { T& x = block<T>(pl, at); (void)x; return is; }
#define BAND(value)     [](DspPipeline& pl, Place at) -> float { const EQFilterParams& b = MenuParams::band(pl, at); return (float)(value); }
#define SETBAND(what)   [](DspPipeline& pl, Place at, float v) { editBand(pl, at, [v](EQFilterParams& b) { what; }); }
#define SWITCH          0, 1, 1, 0, EVEN, ON_OFF
#define CHOICE(names)   0, (float)(sizeof(names) / sizeof(names[0]) - 1), 1, 0, EVEN, names

static const char* const BAND_TYPES[] = { "Peak", "Low shelf", "High shelf", "Low-pass", "High-pass", "Band-pass", "Notch", "Low-pass 1", "High-pass 1",
                                          "Butterworth LP", "Butterworth HP", "Bessel LP", "Bessel HP", "Chebyshev LP", "Chebyshev HP", "All-pass" };
static_assert(sizeof(BAND_TYPES) / sizeof(BAND_TYPES[0]) == EQ_FILTER_TYPE_COUNT, "a name for each type");
static const char* const DETECTORS[]  = { "Peak", "RMS" };
static const char* const XOVERS[]     = { "LR 12 dB", "LR 24 dB", "LR 48 dB", "Butterworth 12", "Butterworth 18", "Butterworth 24", "Bessel 12", "Bessel 24" };
static_assert(sizeof(XOVERS) / sizeof(XOVERS[0]) == XOVER_FILTERS, "a name for each filter");
static const char* const DRC_MODES[]  = { "Fullband", "2-band", "3-band" };
static const char* const DRC_XOVERS[] = { "Butterworth 1", "Linkwitz-Riley 2", "Linkwitz-Riley 4", "Q-controlled" };
const char* MenuParams::bandType(int type) { return type >= 0 && type < EQ_FILTER_TYPE_COUNT ? BAND_TYPES[type] : ""; }

struct List { const MenuParam* p; size_t n; };
#define LIST(array) List{ array, sizeof(array) / sizeof(array[0]) }

// Inside a friend of the effects: some values have no getter
struct MenuTable {
    static constexpr MenuParam::Grows EVEN = MenuParam::EVEN, FINE = MenuParam::FINE, COARSE = MenuParam::COARSE;

    static List volume() {
        static const MenuParam P[] = {
            { "Gain", "dB", -96, 24, 0.5f, 1, EVEN, nullptr, GET(VolumeControl, DB_Q8_TO_FLOAT(x.getGainDb())), SET(VolumeControl, x.setGainDb(q8(v))), nullptr },
            { "Mute", "", SWITCH, GET(VolumeControl, x.isMuted()), SET(VolumeControl, x.setMute(v > 0.5f)), nullptr },
            { "Mono", "", SWITCH, GET(VolumeControl, x.isMono()), SET(VolumeControl, x.setMono(v > 0.5f)), WHEN(VolumeControl, at.id != MODULE_ID_SUB_GAIN) },
            { "Phase invert", "", SWITCH, GET(VolumeControl, x.isInverted()), SET(VolumeControl, x.setInvert(v > 0.5f)),
              WHEN(VolumeControl, at.id == MODULE_ID_SUB_GAIN || at.id >= BLOCK_ID_ADDED) },
        };
        return LIST(P);
    }
    /** An EQ, or one of those in a block. */
    static List eq() {
        static const MenuParam P[] = {
            { "Pregain", "dB", -24, 24, 0.5f, 1, EVEN, nullptr, [](DspPipeline& pl, Place at) -> float { return MenuParams::pregain(pl, at); },
              [](DspPipeline& pl, Place at, float v) { eqOf(pl, at).setPregain(q8(v)); }, nullptr },
        };
        return LIST(P);
    }
    static List band() {
        static const MenuParam P[] = {
            { "On", "", SWITCH, BAND(b.enabled != 0), SETBAND(b.enabled = v > 0.5f), nullptr },
            { "Type", "", CHOICE(BAND_TYPES), BAND(b.type), SETBAND(setType(b, whole(v))), nullptr },
            { "Frequency", "Hz", 20, 20000, 1, 0, FINE, nullptr, BAND(b.f0), SETBAND(b.f0 = (uint16_t)whole(v)), nullptr },
            { "Gain", "dB", -24, 24, 0.5f, 1, EVEN, nullptr, BAND(DB_Q8_TO_FLOAT(b.gain)), SETBAND(b.gain = q8(v)),
              [](DspPipeline& pl, Place at) -> bool { return eqHasGain(MenuParams::band(pl, at).type); } },
            { "Q", "", 0.1f, 20, 0.01f, 2, FINE, nullptr, BAND(Q_Q610_TO_FLOAT(b.Q)), SETBAND(b.Q = (int16_t)lroundf(v * 1024.0f)),
              [](DspPipeline& pl, Place at) -> bool { return hasQ(MenuParams::band(pl, at).type); } },
            { "Slope", "dB/oct", 12, 48, 12, 0, EVEN, nullptr, BAND(12 * (b.slope + 1)), SETBAND(b.slope = (uint8_t)(whole(v) / 12 - 1)),
              [](DspPipeline& pl, Place at) -> bool { return eqHasSlope(MenuParams::band(pl, at).type) && eqOf(pl, at).hasRoom(at.item - 1, 1); } },
            { "Ripple", "dB", EQ_RIPPLE_MIN, EQ_RIPPLE_MAX, 0.1f, 1, EVEN, nullptr, BAND(Q_Q610_TO_FLOAT(b.Q)), SETBAND(b.Q = (int16_t)lroundf(v * 1024.0f)),
              [](DspPipeline& pl, Place at) -> bool { return eqIsChebyshev(MenuParams::band(pl, at).type); } },
        };
        return LIST(P);
    }
    static List compander() {
        static const MenuParam P[] = {
            { "Threshold", "dB", -90, 0, 0.5f, 1, EVEN, nullptr, GET(Compander, x.getKnee(0).level), SET(Compander, glide(x, [&] { x.setThreshold(v); })), nullptr },
            { "Ratio above", ":1", 1, 100, 0.01f, 2, FINE, nullptr, GET(Compander, x.getRatioAbove()), SET(Compander, glide(x, [&] { x.setRatioAbove(x100(v)); })), nullptr },
            { "Ratio below", ":1", 0.1f, 10, 0.01f, 2, FINE, nullptr, GET(Compander, x.getRatioBelow()), SET(Compander, glide(x, [&] { x.setRatioBelow(x100(v)); })), nullptr },
            { "Make-up gain", "dB", -24, 24, 0.5f, 1, EVEN, nullptr, GET(Compander, x._makeupDb), SET(Compander, glide(x, [&] { x.setMakeup(v); })), nullptr },
            { "Detector", "", CHOICE(DETECTORS), GET(Compander, x.isRms()), SET(Compander, glide(x, [&] { x.setRms(v > 0.5f); })), nullptr },
            { "Average time", "ms", 0.01f, 5000, 0.01f, 2, COARSE, nullptr, GET(Compander, x._averageMs), SET(Compander, x.setAverageTime(v)), WHEN(Compander, x.isRms()) },
            { "Attack", "ms", 0.01f, 5000, 0.01f, 2, COARSE, nullptr, GET(Compander, x._attackMs), SET(Compander, x.setAttackTime(v)), WHEN(Compander, !x.isRms()) },
            { "Release", "ms", 0.01f, 5000, 0.01f, 2, COARSE, nullptr, GET(Compander, x._releaseMs), SET(Compander, x.setReleaseTime(v)), WHEN(Compander, !x.isRms()) },
            { "Gain attack", "ms", 0, 5000, 0.1f, 1, COARSE, nullptr, GET(Compander, x._gainAttackMs), SET(Compander, glide(x, [&] { x.setGainAttack(v); })), nullptr },
            { "Gain release", "ms", 0, 5000, 0.1f, 1, COARSE, nullptr, GET(Compander, x._gainReleaseMs), SET(Compander, glide(x, [&] { x.setGainRelease(v); })), nullptr },
            { "Pregain", "dB", -40, 18, 0.5f, 1, EVEN, nullptr, GET(Compander, toDb((float)x._pregainQ412 / 4096.0f)),
              SET(Compander, glide(x, [&] { x.setPregain((int32_t)lroundf(4096.0f * powf(10.0f, v / 20.0f))); })), nullptr },
            { "Lookahead", "ms", 0, 10, 0.1f, 1, EVEN, nullptr, GET(Compander, x._lookaheadMs), SET(Compander, x.setLookahead(v)), nullptr },
        };
        return LIST(P);
    }
    /** A point of its curve. The first one is always on, and its level is the threshold. */
    static List knee() {
        static const MenuParam P[] = {
            { "On", "", SWITCH, GET(Compander, x.getKnee(at.item - 1).enabled != 0), SET(Compander, editKnee(x, at, [v](CompanderKnee& k) { k.enabled = v > 0.5f; })),
              [](DspPipeline&, Place at) { return at.item > 1; } },
            { "Level", "dB", -90, 0, 0.5f, 1, EVEN, nullptr, GET(Compander, x.getKnee(at.item - 1).level), SET(Compander, editKnee(x, at, [v](CompanderKnee& k) { k.level = v; })), nullptr },
            { "Gain", "dB", -60, 24, 0.5f, 1, EVEN, nullptr, GET(Compander, x.getKnee(at.item - 1).gain), SET(Compander, editKnee(x, at, [v](CompanderKnee& k) { k.gain = v; })), nullptr },
            { "Knee", "dB", 0, 24, 0.5f, 1, EVEN, nullptr, GET(Compander, x.getKnee(at.item - 1).width), SET(Compander, editKnee(x, at, [v](CompanderKnee& k) { k.width = v; })), nullptr },
        };
        return LIST(P);
    }
    static List exciter() {
        static const MenuParam P[] = {
            { "Cutoff", "Hz", 300, 10000, 10, 0, FINE, nullptr, GET(Exciter, x._fCut), SET(Exciter, x.setCutoffFreq(whole(v))), nullptr },
            { "Dry", "%", 0, 100, 1, 0, EVEN, nullptr, GET(Exciter, x._dry), SET(Exciter, x.setDry(whole(v))), nullptr },
            { "Wet", "%", 0, 100, 1, 0, EVEN, nullptr, GET(Exciter, x._wet), SET(Exciter, x.setWet(whole(v))), nullptr },
            { "Oversampling", "", SWITCH, GET(Exciter, x.getOversampling()), SET(Exciter, x.setOversampling(v > 0.5f)), nullptr },
        };
        return LIST(P);
    }
    static List dynamicBass() {
        static const MenuParam P[] = {
            { "Cutoff", "Hz", 30, 300, 1, 0, EVEN, nullptr, GET(DynamicBass, x.getCutoffFreq()), SET(DynamicBass, x.setCutoffFreq(whole(v))), nullptr },
            { "Gain boost", "dB", 0, 24, 0.5f, 1, EVEN, nullptr, GET(DynamicBass, x.getGainBoost() * 0.01f), SET(DynamicBass, x.setGainBoost(x100(v))), nullptr },
            { "Boost enhanced", "", SWITCH, GET(DynamicBass, x.getEnhanced()), SET(DynamicBass, x.setEnhanced(v > 0.5f)), nullptr },
            { "Boost threshold", "dB", -60, 0, 0.5f, 1, EVEN, nullptr, GET(DynamicBass, x.getBoostFullThresh() * 0.01f), SET(DynamicBass, x.setBoostFullThreshold(x100(v))), nullptr },
            { "Neutral threshold", "dB", -60, 0, 0.5f, 1, EVEN, nullptr, GET(DynamicBass, x.getNeutralThresh() * 0.01f), SET(DynamicBass, x.setNeutralThreshold(x100(v))), nullptr },
            { "Clip threshold", "dB", -60, 0, 0.5f, 1, EVEN, nullptr, GET(DynamicBass, x.getClipFullThresh() * 0.01f), SET(DynamicBass, x.setClipFullThreshold(x100(v))), nullptr },
            { "Clip attack", "ms", 1, 2000, 1, 0, COARSE, nullptr, GET(DynamicBass, x.getClipAttack()), SET(DynamicBass, x.setClipAttack(whole(v))), nullptr },
            { "Clip release", "ms", 1, 2000, 1, 0, COARSE, nullptr, GET(DynamicBass, x.getClipRelease()), SET(DynamicBass, x.setClipRelease(whole(v))), nullptr },
            { "Lookahead", "ms", 0, 10, 0.1f, 1, EVEN, nullptr, GET(DynamicBass, x._lookaheadMs), SET(DynamicBass, x.setLookahead(v)), nullptr },
            { "Bass level", "dB", -96, 0, 1, 0, EVEN, nullptr, GET(DynamicBass, x.getEnergyDb()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List bassEnhancer() {
        static const MenuParam P[] = {
            { "Effect strength", "%", 0, 100, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getStrength()), SET(BassEnhancer, x.setStrength(whole(v))), nullptr },
            { "Low-pass corner", "Hz", 40, 400, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getLowPass()), SET(BassEnhancer, x.setLowPass(whole(v))), nullptr },
            { "High-pass corner", "Hz", 20, 200, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getHighPass()), SET(BassEnhancer, x.setHighPass(whole(v))), nullptr },
            { "Harmonic content", "%", 0, 100, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getHarmonics()), SET(BassEnhancer, x.setHarmonics(whole(v))), nullptr },
            { "Crossover", "Hz", 40, 500, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getCrossover()), SET(BassEnhancer, x.setCrossover(whole(v))), nullptr },
            { "Mixing balance", "%", 0, 100, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getBalance()), SET(BassEnhancer, x.setBalance(whole(v))), nullptr },
            { "Lookahead", "ms", 0, 5, 0.1f, 1, EVEN, nullptr, GET(BassEnhancer, x.getLookahead()), SET(BassEnhancer, x.setLookahead(v)), nullptr },
            { "Bass level", "dB", -96, 0, 1, 0, EVEN, nullptr, GET(BassEnhancer, x.getLevelDb()), nullptr, nullptr },
            { "Boost", "dB", -96, 24, 1, 1, EVEN, nullptr, GET(BassEnhancer, x.getBoostDb()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List dcBlocker() {
        static const MenuParam P[] = { { "Cutoff", "Hz", 1, 20, 0.5f, 1, EVEN, nullptr, GET(DcBlocker, x.getFreq()), SET(DcBlocker, x.setFreq(v)), nullptr } };
        return LIST(P);
    }
    static List limiter() {
        static const MenuParam P[] = {
            { "Ceiling", "dBTP", -24, 0, 0.1f, 1, EVEN, nullptr, GET(Limiter, x.getCeiling()), SET(Limiter, x.setCeiling(v)), nullptr },
            { "Release", "ms", 10, 2000, 1, 0, COARSE, nullptr, GET(Limiter, x.getRelease()), SET(Limiter, x.setRelease(v)), nullptr },
            { "Lookahead", "ms", 0.5f, 5, 0.1f, 1, EVEN, nullptr, GET(Limiter, x.getLookahead()), SET(Limiter, x.setLookahead(v)), nullptr },
            { "Low battery cut", "dB", 0, 24, 0.5f, 1, EVEN, nullptr, GET(Limiter, x.getBatteryCut()), SET(Limiter, x.setBatteryCut(v)), nullptr },
            { "True peak in", "dB", -96, 24, 1, 1, EVEN, nullptr, GET(Limiter, x.getLevelDb()), nullptr, nullptr },
            { "Reduction", "dB", 0, 96, 1, 1, EVEN, nullptr, GET(Limiter, -x.getGainDb()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List delay() {
        static const MenuParam P[] = {
            { "Left", "ms", 0, 20, 0.01f, 2, EVEN, nullptr, GET(Delay, x.getDelay(0)), SET(Delay, x.setDelay(0, v)), nullptr },
            { "Right", "ms", 0, 20, 0.01f, 2, EVEN, nullptr, GET(Delay, x.getDelay(1)), SET(Delay, x.setDelay(1, v)), nullptr },
        };
        return LIST(P);
    }
    static List crossover() {
        static const MenuParam P[] = {
            { "Ways", "", 2, 3, 1, 0, EVEN, nullptr, GET(Crossover, x.getWays()), SET(Crossover, x.setWays(whole(v))), nullptr },
            { "Link", "", SWITCH, GET(Crossover, x.getLink()), SET(Crossover, x.setLink(v > 0.5f)), nullptr },
#define EDGE(name, e, when) \
            { name, "Hz", 20, 20000, 1, 0, FINE, nullptr, GET(Crossover, x.getFreq(e)), SET(Crossover, x.setFreq(e, whole(v))), WHEN(Crossover, when) }, \
            { name " filter", "", CHOICE(XOVERS), GET(Crossover, x.getFilter(e)), SET(Crossover, x.setFilter(e, whole(v))), WHEN(Crossover, when) }
            EDGE("Low to high", 0, x.getLink() && x.getWays() == 2),
            EDGE("Low to mid",  0, x.getLink() && x.getWays() == 3),
            EDGE("Mid to high", 2, x.getLink() && x.getWays() == 3),
            EDGE("Low end",     0, !x.getLink()),
            EDGE("Mid start",   1, !x.getLink() && x.getWays() == 3),
            EDGE("Mid end",     2, !x.getLink() && x.getWays() == 3),
            EDGE("High start",  1, !x.getLink() && x.getWays() == 2),
            EDGE("High start",  3, !x.getLink() && x.getWays() == 3),
#undef EDGE
#define OUTPUT_OF(name, b, when) \
            { name " gain", "dB", -24, 24, 0.5f, 1, EVEN, nullptr, GET(Crossover, x.getGain(b)), SET(Crossover, x.setGain(b, v)), when }, \
            { name " inverted", "", SWITCH, GET(Crossover, x.getInvert(b)), SET(Crossover, x.setInvert(b, v > 0.5f)), when }
            OUTPUT_OF("Low", 0, nullptr),
            OUTPUT_OF("Mid", 1, WHEN(Crossover, x.getWays() == 3)),
            OUTPUT_OF("High", 2, nullptr),
#undef OUTPUT_OF
        };
        return LIST(P);
    }
    static List loudness() {
        static const MenuParam P[] = {
            { "Strength", "%", 0, 100, 1, 0, EVEN, nullptr, GET(Loudness, x.getStrength()), SET(Loudness, x.setStrength(whole(v))), nullptr },
            { "SPL at 0 LUFS", "dB", 70, 120, 1, 0, EVEN, nullptr, GET(Loudness, x.getFullScale()), SET(Loudness, x.setFullScale(v)), nullptr },
            { "Reference level", "phon", 60, 90, 1, 0, EVEN, nullptr, GET(Loudness, x.getReference()), SET(Loudness, x.setReference(v)), nullptr },
            { "Max boost", "dB", 0, 20, 0.5f, 1, EVEN, nullptr, GET(Loudness, x.getMaxBoost()), SET(Loudness, x.setMaxBoost(v)), nullptr },
            { "Boost at 20 Hz", "dB", 0, 20, 1, 1, EVEN, nullptr, GET(Loudness, x.getBoostDb()), nullptr, nullptr },
            { "Momentary", "LUFS", -96, 24, 1, 1, EVEN, nullptr, GET(Loudness, x.getMomentary()), nullptr, nullptr },
            { "Short-term", "LUFS", -96, 24, 1, 1, EVEN, nullptr, GET(Loudness, x.getShortTerm()), nullptr, nullptr },
            { "Integrated", "LUFS", -96, 24, 1, 1, EVEN, nullptr, GET(Loudness, x.getIntegrated()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List leveler() {
        static const MenuParam P[] = {
            { "Target", "LUFS", -40, -8, 0.5f, 1, EVEN, nullptr, GET(Leveler, x.getTarget()), SET(Leveler, x.setTarget(v)), nullptr },
            { "Max boost", "dB", 0, 20, 0.5f, 1, EVEN, nullptr, GET(Leveler, x.getMaxBoost()), SET(Leveler, x.setMaxBoost(v)), nullptr },
            { "Max cut", "dB", 0, 24, 0.5f, 1, EVEN, nullptr, GET(Leveler, x.getMaxCut()), SET(Leveler, x.setMaxCut(v)), nullptr },
            { "Response time", "s", 1, 60, 1, 0, EVEN, nullptr, GET(Leveler, x.getTime()), SET(Leveler, x.setTime(v)), nullptr },
            { "Music", "LUFS", -96, 24, 1, 1, EVEN, nullptr, GET(Leveler, x.getLevel()), nullptr, nullptr },
            { "Gain", "dB", -24, 20, 1, 1, EVEN, nullptr, GET(Leveler, x.getGainDb()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List stereoWidth() {
        static const MenuParam P[] = {
            { "Width", "%", 0, 200, 1, 0, EVEN, nullptr, GET(StereoWidth, x.getWidth()), SET(StereoWidth, x.setWidth(whole(v))), nullptr },
            { "Mono bass", "Hz", 0, 500, 5, 0, EVEN, nullptr, GET(StereoWidth, x.getMonoBass()), SET(StereoWidth, x.setMonoBass(whole(v))), nullptr },
            { "3D", "%", 0, 100, 1, 0, EVEN, nullptr, GET(StereoWidth, x.getStrength()), SET(StereoWidth, x.setStrength(whole(v))), nullptr },
            { "Speaker spacing", "cm", 5, 100, 1, 0, EVEN, nullptr, GET(StereoWidth, x.getSpacing()), SET(StereoWidth, x.setSpacing(whole(v))), nullptr },
            { "Listening distance", "cm", 30, 500, 5, 0, EVEN, nullptr, GET(StereoWidth, x.getDistance()), SET(StereoWidth, x.setDistance(whole(v))), nullptr },
        };
        return LIST(P);
    }
    static List dynamicEq() {
        static const MenuParam P[] = {
            { "Low threshold", "dB", -60, 0, 0.5f, 1, EVEN, nullptr, GET(DynamicEQ, x._lowThreshDb * 0.01f), SET(DynamicEQ, x.setLowEnergyThreshold(x100(v))), nullptr },
            { "Normal threshold", "dB", -60, 0, 0.5f, 1, EVEN, nullptr, GET(DynamicEQ, x._normalThreshDb * 0.01f), SET(DynamicEQ, x.setNormalEnergyThreshold(x100(v))), nullptr },
            { "High threshold", "dB", -60, 0, 0.5f, 1, EVEN, nullptr, GET(DynamicEQ, x._highThreshDb * 0.01f), SET(DynamicEQ, x.setHighEnergyThreshold(x100(v))), nullptr },
            { "Attack", "ms", 1, 2000, 1, 0, COARSE, nullptr, GET(DynamicEQ, x._attackMs), SET(DynamicEQ, x.setAttackTime(whole(v))), nullptr },
            { "Release", "ms", 1, 2000, 1, 0, COARSE, nullptr, GET(DynamicEQ, x._releaseMs), SET(DynamicEQ, x.setReleaseTime(whole(v))), nullptr },
            { "Lookahead", "ms", 0, 10, 0.1f, 1, EVEN, nullptr, GET(DynamicEQ, x._lookaheadMs), SET(DynamicEQ, x.setLookahead(v)), nullptr },
            { "Signal level", "dB", -96, 0, 1, 0, EVEN, nullptr, GET(DynamicEQ, x.getEnergyDb()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List drc() {
        static const MenuParam P[] = {
            { "Mode", "", CHOICE(DRC_MODES), GET(DRC, x._mode), SET(DRC, x.setMode((DRCMode)whole(v))), nullptr },
            { "Crossover", "", CHOICE(DRC_XOVERS), GET(DRC, x._cfType), SET(DRC, x.setCrossoverType((DRCCrossoverType)whole(v))), WHEN(DRC, x._mode != DRC_MODE_FULLBAND) },
            { "Frequency", "Hz", 20, 20000, 1, 0, FINE, nullptr, GET(DRC, x._fc[0]), SET(DRC, x.setCrossoverFreq(0, whole(v))), WHEN(DRC, x._mode == DRC_MODE_2BAND) },
            { "Low to mid", "Hz", 20, 20000, 1, 0, FINE, nullptr, GET(DRC, x._fc[0]), SET(DRC, x.setCrossoverFreq(0, whole(v))), WHEN(DRC, x._mode == DRC_MODE_3BAND) },
            { "Mid to high", "Hz", 20, 20000, 1, 0, FINE, nullptr, GET(DRC, x._fc[1]), SET(DRC, x.setCrossoverFreq(1, whole(v))), WHEN(DRC, x._mode == DRC_MODE_3BAND) },
            { "Low-pass Q", "", 0.1f, 10, 0.01f, 2, FINE, nullptr, GET(DRC, x._qLp / 1024.0f), SET(DRC, x.setCrossoverQ(0, (int32_t)lroundf(v * 1024.0f))), WHEN(DRC, x._mode != DRC_MODE_FULLBAND && x._cfType == DRC_CF_QCTRL_2) },
            { "High-pass Q", "", 0.1f, 10, 0.01f, 2, FINE, nullptr, GET(DRC, x._qHp / 1024.0f), SET(DRC, x.setCrossoverQ(1, (int32_t)lroundf(v * 1024.0f))), WHEN(DRC, x._mode != DRC_MODE_FULLBAND && x._cfType == DRC_CF_QCTRL_2) },
        };
        return LIST(P);
    }
    static int drcBands(DRC& d) { return d.getNumBands(); }
    static DRCBand& drcBand(DRC& d, Place at) { return d._bands[drcIndex(d, at)]; }
    /** Of the DRC: 0 is the only band of the fullband mode, 1 to 3 are those of the others. */
    static uint8_t drcIndex(DRC& d, Place at) { return d._mode == DRC_MODE_FULLBAND ? 0 : at.item; }
    static List drcBandParams() {
        static const MenuParam P[] = {
            { "Threshold", "dB", -90, 0, 0.5f, 1, EVEN, nullptr, GET(DRC, drcBand(x, at).thresholdDb), SET(DRC, x.setThreshold(drcIndex(x, at), v)), nullptr },
            { "Ratio", ":1", 1, 100, 0.01f, 2, FINE, nullptr, GET(DRC, drcBand(x, at).ratioX100 * 0.01f), SET(DRC, x.setRatio(drcIndex(x, at), x100(v))), nullptr },
            { "Attack", "ms", 1, 2000, 1, 0, COARSE, nullptr, GET(DRC, drcBand(x, at).attackMs), SET(DRC, x.setAttackTime(drcIndex(x, at), whole(v))), nullptr },
            { "Release", "ms", 1, 2000, 1, 0, COARSE, nullptr, GET(DRC, drcBand(x, at).releaseMs), SET(DRC, x.setReleaseTime(drcIndex(x, at), whole(v))), nullptr },
            { "Pregain", "dB", -72, 18, 0.5f, 1, EVEN, nullptr, GET(DRC, drcBand(x, at).pregainIn), SET(DRC, x.setPregain(drcIndex(x, at), v)), nullptr },
            { "Lookahead", "ms", 0, 10, 0.1f, 1, EVEN, nullptr, GET(DRC, drcBand(x, at).lookaheadMs), SET(DRC, x.setLookahead(drcIndex(x, at), v)), nullptr },
        };
        return LIST(P);
    }
    static List isf() {
        static const MenuParam P[] = {
            { "RMS window", "ms", 10, 30000, 10, 0, COARSE, nullptr, GET(IndexSelectableFilter, x.getRmsWindowMs()), SET(IndexSelectableFilter, x.setRmsWindowMs(whole(v))), nullptr },
            { "Slew time", "ms", 10, 30000, 10, 0, COARSE, nullptr, GET(IndexSelectableFilter, x.getSlewMs()), SET(IndexSelectableFilter, x.setSlewMs(whole(v))), nullptr },
            { "Lookahead", "ms", 0, 10, 0.1f, 1, EVEN, nullptr, GET(IndexSelectableFilter, x.getLookaheadMs()), SET(IndexSelectableFilter, x.setLookahead(v)), nullptr },
            { "Signal level", "dB", -96, 0, 1, 0, EVEN, nullptr, GET(IndexSelectableFilter, x.getCurrentLevelDb()), nullptr, nullptr },
        };
        return LIST(P);
    }
    static List isfPreset() {
        static const MenuParam P[] = {
            { "Threshold", "dB", -96, 0, 0.5f, 1, EVEN, nullptr, GET(IndexSelectableFilter, DB_Q8_TO_FLOAT(x.getPreset(at.group - 1).thresholdDb)),
              [](DspPipeline& pl, Place at, float v) { editPreset(pl, at, [v](ISFPreset& p) { p.thresholdDb = q8(v); }); }, nullptr },
            { "Pregain", "dB", -24, 24, 0.5f, 1, EVEN, nullptr, GET(IndexSelectableFilter, DB_Q8_TO_FLOAT(x.getPreset(at.group - 1).filters.getPregain())),
              [](DspPipeline& pl, Place at, float v) { editPreset(pl, at, [v](ISFPreset& p) { p.filters.setPregain(q8(v)); }); }, nullptr },
        };
        return LIST(P);
    }
    static List mixerInput() {
        static const MenuParam P[] = {
            { "On", "", SWITCH, [](DspPipeline& pl, Place at) -> float { return !wireHas(pl, at, GRAPH_WIRE_OFF); },
              [](DspPipeline& pl, Place at, float v) { pl.setMixerInput(at.id, at.item - 1, MIX_ON, v); }, nullptr },
            { "Gain", "dB", MIX_GAIN_MIN, GRAPH_MAX_GAIN_DB, 0.5f, 1, EVEN, nullptr, [](DspPipeline& pl, Place at) -> float { const GraphWire* w = wireOf(pl, at); return w ? DB_Q8_TO_FLOAT(w->gainQ88) : 0.0f; },
              [](DspPipeline& pl, Place at, float v) { pl.setMixerInput(at.id, at.item - 1, MIX_GAIN, v); }, nullptr },
            { "Phase invert", "", SWITCH, [](DspPipeline& pl, Place at) -> float { return wireHas(pl, at, GRAPH_WIRE_INVERT); },
              [](DspPipeline& pl, Place at, float v) { pl.setMixerInput(at.id, at.item - 1, MIX_INVERT, v); }, nullptr },
            { "Sync delay", "", SWITCH, [](DspPipeline& pl, Place at) -> float { return !wireHas(pl, at, GRAPH_WIRE_EARLY); },
              [](DspPipeline& pl, Place at, float v) { pl.setMixerInput(at.id, at.item - 1, MIX_SYNC, v); }, nullptr },
        };
        return LIST(P);
    }

    /** The values on the page of a place. */
    static List of(uint8_t kind, Place at) {
        const bool part = at.group || at.item;
        switch (kind) {
            case BLOCK_VOLUME:        return volume();
            case BLOCK_EQ:            return at.item ? band() : eq();
            case BLOCK_LEFTRIGHT_EQ:  return at.item ? band() : at.group ? eq() : List{ nullptr, 0 };
            case BLOCK_COMPANDER:     return at.item ? knee() : compander();
            case BLOCK_EXCITER:       return exciter();
            case BLOCK_DYNAMIC_BASS:  return dynamicBass();
            case BLOCK_DYNAMIC_EQ:    return at.item ? band() : at.group ? eq() : dynamicEq();
            case BLOCK_ISF:           return at.item ? band() : at.group ? isfPreset() : isf();
            case BLOCK_DRC:           return part ? drcBandParams() : drc();
            case BLOCK_BASS_ENHANCER: return bassEnhancer();
            case BLOCK_DC_BLOCKER:    return dcBlocker();
            case BLOCK_LIMITER:       return limiter();
            case BLOCK_DELAY:         return delay();
            case BLOCK_CROSSOVER:     return crossover();
            case BLOCK_LOUDNESS:      return loudness();
            case BLOCK_LEVELER:       return leveler();
            case BLOCK_STEREO_WIDTH:  return stereoWidth();
            case GRAPH_KIND_MIXER:    return part ? mixerInput() : List{ nullptr, 0 };
            default:                  return { nullptr, 0 };
        }
    }
    /** How many parts the page lists, and whether they are groups. */
    static int parts(DspPipeline& pl, uint8_t kind, Place at, bool& groups) {
        groups = false;
        if (at.item) return 0;
        switch (kind) {
            case BLOCK_EQ:           return MAX_EQ_BANDS;
            case BLOCK_LEFTRIGHT_EQ:
            case BLOCK_DYNAMIC_EQ:   groups = !at.group; return at.group ? MAX_EQ_BANDS : 2;
            case BLOCK_COMPANDER:    return COMP_KNEES;
            case BLOCK_DRC:          return drcBands(block<DRC>(pl, at));
            case BLOCK_ISF:          groups = !at.group; return at.group ? MAX_EQ_BANDS : block<IndexSelectableFilter>(pl, at).getNumPresets();
            case GRAPH_KIND_MIXER:   return GRAPH_MAX_PINS;
            default:                 return 0;
        }
    }
};

// ── Pages ───────────────────────────────────────────────────────────────────

uint8_t MenuParams::kindOf(DspPipeline& pl, uint8_t id) {
    const DspGraph* g = pl.getGraph();
    const GraphNode* n = g ? graphFindNode(*g, id) : nullptr;
    if (!n) return 0;
    if (n->kind == GRAPH_KIND_MIXER) return n->kind;
    return typeOf(pl, id);
}

bool MenuParams::exists(DspPipeline& pl, Place at) {
    const uint8_t kind = kindOf(pl, at.id);
    if (!kind) return false;
    if (kind == BLOCK_DRC && at.item > MenuTable::drcBands(block<DRC>(pl, at))) return false;
    if (kind == BLOCK_ISF && at.group > block<IndexSelectableFilter>(pl, at).getNumPresets()) return false;
    return kind != GRAPH_KIND_MIXER || !at.item || wireOf(pl, at);
}

size_t MenuParams::entries(DspPipeline& pl, Place at, MenuEntry* out) {
    const uint8_t kind = kindOf(pl, at.id);
    if (!kind) return 0;
    size_t n = 0;
    auto put = [&](const MenuEntry& e) { if (n < MAX_ENTRIES) out[n++] = e; };
    const List list = MenuTable::of(kind, at);
    const DspModule* m = pl.getModuleById(at.id);
    const bool running = m && pl.runs(*m);
    auto values = [&](bool readings) {
        for (size_t i = 0; i < list.n; i++) {
            const MenuParam& p = list.p[i];
            if (!p.set == readings && (p.set || running) && (!p.there || p.there(pl, at))) put({ MenuEntry::PARAM, &p, at });
        }
    };
    values(false);
    bool groups;
    const int parts = MenuTable::parts(pl, kind, at, groups);
    for (int i = 1; i <= parts; i++) {
        Place to = at;
        (groups ? to.group : to.item) = (uint8_t)i;
        if (kind != GRAPH_KIND_MIXER || wireOf(pl, to)) put({ MenuEntry::OPEN, nullptr, to });
    }
    if (kind == BLOCK_ISF && !at.group) {
        if (parts < ISF_MAX_PRESETS) put({ MenuEntry::ADD, nullptr, at });
        if (parts > 1) put({ MenuEntry::REMOVE, nullptr, at });
    }
    values(true);
    return n;
}

static const char* typeName(uint8_t kind) {
    switch (kind) {
        case BLOCK_VOLUME:        return "Gain";
        case BLOCK_EQ:            return "EQ";
        case BLOCK_COMPANDER:     return "Compander";
        case BLOCK_EXCITER:       return "Exciter";
        case BLOCK_DYNAMIC_BASS:  return "Dynamic Bass";
        case BLOCK_DYNAMIC_EQ:    return "Dynamic EQ";
        case BLOCK_ISF:           return "ISF";
        case BLOCK_LEFTRIGHT_EQ:  return "Left/Right EQ";
        case BLOCK_DRC:           return "DRC";
        case BLOCK_BASS_ENHANCER: return "Bass Enhancer";
        case BLOCK_DC_BLOCKER:    return "DC Blocker";
        case BLOCK_LIMITER:       return "Limiter";
        case BLOCK_DELAY:         return "Delay";
        case BLOCK_CROSSOVER:     return "Crossover";
        case BLOCK_LOUDNESS:      return "Loudness";
        case BLOCK_LEVELER:       return "Leveler";
        case BLOCK_STEREO_WIDTH:  return "Stereo Width";
        case GRAPH_KIND_MIXER:    return "Mixer";
        case GRAPH_KIND_MONO:     return "Mono";
        case GRAPH_KIND_IN:       return "Bluetooth";
        case GRAPH_KIND_IN_AUX:   return "AUX";
        default:                  return "";
    }
}

static const char* builtinName(uint8_t id) {
    switch (id) {
        case MODULE_ID_PRE_GAIN:         return "Pre Gain";
        case MODULE_ID_POST_GAIN:        return "Post Gain";
        case MODULE_ID_MMPARAM_GAIN:     return "Volume";
        case MODULE_ID_PRE_EQ:           return "Tone";
        case MODULE_ID_EQ_DSP_1:         return "EQ 1";
        case MODULE_ID_EQ_DSP_2:         return "EQ 2";
        case MODULE_ID_ISF_1:            return "ISF 1";
        case MODULE_ID_ISF_2:            return "ISF 2";
        case MODULE_ID_SUB_GAIN:         return "Sub Gain";
        case MODULE_ID_SUB_DYNAMIC_BASS: return "Sub Dynamic Bass";
        case MODULE_ID_SUB_EQ:           return "Sub EQ";
        case MODULE_ID_SUB_DYNAMIC_EQ:   return "Sub Dynamic EQ";
        case MODULE_ID_SUB_DRC:          return "Sub DRC";
        default:                         return nullptr;
    }
}

static void nodeName(DspPipeline& pl, uint8_t id, char* out, size_t size) {
    out[0] = 0;
    const DspGraph* g = pl.getGraph();
    const GraphNode* n = g ? graphFindNode(*g, id) : nullptr;
    if (!n) return;
    for (size_t i = 0; i + 2 <= g->namesSize; i += 2 + g->names[i + 1])
        if (g->names[i] == id) { snprintf(out, size, "%.*s", (int)g->names[i + 1], (const char*)&g->names[i + 2]); return; }
    const char* own = builtinName(id);
    const int number = id < BLOCK_ID_ADDED ? 0 : n->num & 63;
    if (own)         snprintf(out, size, "%s", own);
    else if (number) snprintf(out, size, "%s %d", typeName(n->kind), number);
    else             snprintf(out, size, "%s", typeName(n->kind));
}

static const char* drcBandName(DRC& d, Place at) {
    const int bands = MenuTable::drcBands(d);
    return bands == 1 ? "Full band" : at.item == 1 ? "Low band" : at.item == bands ? "High band" : "Mid band";
}

void MenuParams::title(DspPipeline& pl, Place at, char* out, size_t size) {
    const uint8_t kind = kindOf(pl, at.id);
    if (!at.group && !at.item) { nodeName(pl, at.id, out, size); return; }
    if (kind == BLOCK_COMPANDER)           snprintf(out, size, "Point %d", at.item);
    else if (kind == BLOCK_DRC)            snprintf(out, size, "%s", drcBandName(block<DRC>(pl, at), at));
    else if (kind == GRAPH_KIND_MIXER) {
        const GraphWire* w = wireOf(pl, at);
        char from[GRAPH_NAME_MAX + 1] = "";
        if (w) nodeName(pl, w->src, from, sizeof(from));
        snprintf(out, size, "%s", from);
    }
    else if (at.item)                      snprintf(out, size, "Band %d", at.item);
    else if (kind == BLOCK_ISF)            snprintf(out, size, "Preset %d", at.group);
    else if (kind == BLOCK_DYNAMIC_EQ)     snprintf(out, size, "%s", at.group == 2 ? "EQ High" : "EQ Low");
    else                                   snprintf(out, size, "%s", at.group == 2 ? "Right" : "Left");
}

bool MenuParams::row(DspPipeline& pl, Place at, char* name, size_t nameSize, char* value, size_t valueSize) {
    const uint8_t kind = kindOf(pl, at.id);
    char a[16], b[16];
    value[0] = 0;
    if (at.item && kind != BLOCK_COMPANDER && kind != BLOCK_DRC && kind != GRAPH_KIND_MIXER) {
        const EQFilterParams& p = band(pl, at);
        snprintf(name, nameSize, "%d  %s", at.item, bandType(p.type));
        if (eqHasGain(p.type)) { menuNumber(DB_Q8_TO_FLOAT(p.gain), 1, true, a, sizeof(a)); snprintf(value, valueSize, "%u Hz  %s dB", (unsigned)p.f0, a); }
        else                 snprintf(value, valueSize, "%u Hz", (unsigned)p.f0);
        return p.enabled;
    }
    title(pl, at, name, nameSize);
    if (kind == BLOCK_COMPANDER) {
        const CompanderKnee& k = block<Compander>(pl, at).getKnee(at.item - 1);
        menuNumber(k.level, 1, false, a, sizeof(a)); menuNumber(k.gain, 1, true, b, sizeof(b));
        snprintf(value, valueSize, "%s dB  %s dB", a, b);
        return k.enabled;
    }
    if (kind == BLOCK_DRC) {
        const DRCBand& d = MenuTable::drcBand(block<DRC>(pl, at), at);
        menuNumber(d.thresholdDb, 1, false, a, sizeof(a)); menuNumber(d.ratioX100 * 0.01f, 1, false, b, sizeof(b));
        snprintf(value, valueSize, "%s dB  %s:1", a, b);
    } else if (kind == GRAPH_KIND_MIXER) {
        const GraphWire* w = wireOf(pl, at);
        if (!w) return false;
        menuNumber(DB_Q8_TO_FLOAT(w->gainQ88), 1, true, a, sizeof(a));
        snprintf(value, valueSize, "%s dB", a);
        return !(w->flags & GRAPH_WIRE_OFF);
    } else if (kind == BLOCK_ISF) {
        menuNumber(DB_Q8_TO_FLOAT(block<IndexSelectableFilter>(pl, at).getPreset(at.group - 1).thresholdDb), 0, false, a, sizeof(a));
        snprintf(value, valueSize, "%s dB", a);
    }
    return true;
}

bool MenuParams::hasSwitch(DspPipeline& pl, uint8_t id) { return id != MODULE_ID_PRE_GAIN && id != MODULE_ID_POST_GAIN && pl.getModuleById(id); }

void MenuParams::addPreset(DspPipeline& pl, uint8_t id) {
    IndexSelectableFilter& f = block<IndexSelectableFilter>(pl, { id });
    const uint8_t n = f.getNumPresets();
    if (n >= ISF_MAX_PRESETS) return;
    ISFPreset p;                                            // flat, for music that is a bit louder than the last one is for
    const int next = n ? f.getPreset(n - 1).thresholdDb + 6 * 256 : -96 * 256;
    p.thresholdDb = (int16_t)(next < 0 ? next : 0);
    f.setPreset(n, p);
}

void MenuParams::removePreset(DspPipeline& pl, uint8_t id) {
    IndexSelectableFilter& f = block<IndexSelectableFilter>(pl, { id });
    if (f.getNumPresets() > 1) f.setNumPresets(f.getNumPresets() - 1);
}

#endif // HAS_DISPLAY

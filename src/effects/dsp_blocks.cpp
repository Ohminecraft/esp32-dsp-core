/** @file dsp_blocks.cpp — see dsp_blocks.h */
#include "dsp_blocks.h"
#include "dsp_pipeline.h"
#include <esp_heap_caps.h>
#include <new>
#include <string.h>

static float within(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

// The two directions of a record. An effect lists its parameters once, as (value now, neutral value, setter): the writer
// stores the value, the reader hands the stored one to the setter, or the neutral one where the record has already ended.
// hidden(): one that only the CLI shows, as (value, smallest, largest, neutral value). It has no setter, but changed().
struct RecordWriter {
    static constexpr bool READS = false;
    uint8_t *p, *end;
    bool     full;
    template <class T> void put(T v) {
        if ((size_t)(end - p) < sizeof(T)) { full = true; return; }
        memcpy(p, &v, sizeof(T));
        p += sizeof(T);
    }
    template <class S> void u8 (uint8_t now, uint8_t, S) { put(now); }
    template <class S> void i16(int16_t now, int16_t, S) { put(now); }
    template <class S> void i32(int32_t now, int32_t, S) { put(now); }
    template <class S> void f32(float now, float, S)     { put(now); }
    void hidden(float& now, float, float, float)         { put(now); }
};
struct RecordReader {
    static constexpr bool READS = true;
    const uint8_t *p, *end;
    template <class T> T take(T neutral) {
        if ((size_t)(end - p) < sizeof(T)) { p = end; return neutral; }
        T v;
        memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return v;
    }
    template <class S> void u8 (uint8_t, uint8_t neutral, S set) { set(take(neutral)); }
    template <class S> void i16(int16_t, int16_t neutral, S set) { set(take(neutral)); }
    template <class S> void i32(int32_t, int32_t neutral, S set) { set(take(neutral)); }
    template <class S> void f32(float, float neutral, S set)     { set(take(neutral)); }
    void hidden(float& now, float lo, float hi, float neutral)   { const float v = take(neutral); now = v == v ? within(v, lo, hi) : neutral; }
};
/** Goes through the same lists to find the hidden parameter with a number. */
struct HiddenFinder {
    static constexpr bool READS = false;
    int    before;                      // that many come before it
    float *value = nullptr, lo = 0.0f, hi = 0.0f;
    template <class S> void u8 (uint8_t, uint8_t, S) {}
    template <class S> void i16(int16_t, int16_t, S) {}
    template <class S> void i32(int32_t, int32_t, S) {}
    template <class S> void f32(float, float, S)     {}
    void hidden(float& now, float l, float h, float) { if (before-- == 0) { value = &now; lo = l; hi = h; } }
};

// Friend of the effects. head(): parameters an effect has once. item(): entry i of those it has several of; count() says
// how many there are to write, room() how many to fill when reading. Neutral values are those of a new block.
struct BlockParams {
    static constexpr int16_t Q_BAND = 724;      // 0.7071 in Q6.10

    // ── EQ bands: 8 bytes ──
    template <class F> static void band(F& f, EQFilterParams& b) {
        f.u8 (b.enabled,    0,                      [&](uint8_t v) { b.enabled = v != 0; });
        f.u8 (eqTypeByte(b), EQ_FILTER_TYPE_PEAKING, [&](uint8_t v) { eqTypeFrom(b, v); });
        f.i16(b.f0,         1000,                   [&](int16_t v) { b.f0 = (uint16_t)v; });
        f.i16(b.gain,       0,                      [&](int16_t v) { b.gain = v; });
        f.i16(b.Q,          Q_BAND,                 [&](int16_t v) { b.Q = v; });
    }
    template <class F> static void band(F& f, ParametricEQ& e, int i) {
        EQFilterParams b = e._params[i];
        band(f, b);
        if (F::READS) e.setBand(i, b);
    }
    static int usedBands(const ParametricEQ& e) {       // without the untouched ones at the end
        auto untouched = [](const EQFilterParams& b) { return !b.enabled && b.type == EQ_FILTER_TYPE_PEAKING && b.f0 == 1000 && b.gain == 0 && b.Q == Q_BAND; };
        int n = e._totalavaliablebands;
        while (n > 0 && untouched(e._params[n - 1])) n--;
        return n;
    }
    template <class F> static void pregain(F& f, ParametricEQ& e) { f.i16(e.getPregain(), 0, [&](int16_t v) { e.setPregain(v); }); }

    // ── Volume ──
    template <class F> static void head(F& f, VolumeControl& v) {
        const uint8_t id = v.getModuleId();
        if (id == MODULE_ID_MMPARAM_GAIN) return;                                       // belongs to the TFT menu
        const bool ownMute = id == MODULE_ID_PRE_GAIN || id == MODULE_ID_POST_GAIN;     // a preset never touches their mute
        f.i16(v.getGainDb(), 0, [&](int16_t g) { v.setGainDb(g); });
        f.u8((v.isMuted() && !ownMute ? 1 : 0) | (v.isMono() ? 2 : 0) | (v.isInverted() ? 4 : 0), 0,
             [&](uint8_t b) { if (!ownMute) v.setMute(b & 1); v.setMono(b & 2); v.setInvert(b & 4); });
    }

    // ── EQ ──
    template <class F> static void head(F& f, ParametricEQ& e)        { pregain(f, e); }
    template <class F> static void item(F& f, ParametricEQ& e, int i) { band(f, e, i); }
    static void begin(ParametricEQ& e, int) { e.forgetSlopes(); }
    static int count(ParametricEQ& e) { return usedBands(e); }
    static int room(ParametricEQ& e)  { return e._totalavaliablebands; }

    // ── Compander ──
    template <class F> static void head(F& f, Compander& c) {
        f.f32(c._knees[0].level, -20.0f, [&](float v) { c.setThreshold(v); });
        f.i32(c._ratioBelowQ88, 100,   [&](int32_t v) { c.setRatioBelow(v); });
        f.i32(c._ratioAboveQ88, 400,   [&](int32_t v) { c.setRatioAbove(v); });
        f.i32((int32_t)c._attackMs,  10,  [&](int32_t v) { c.setAttackTime(v < 1 ? 1 : v); });       // whole ms, see below
        f.i32((int32_t)c._releaseMs, 200, [&](int32_t v) { c.setReleaseTime(v < 1 ? 1 : v); });
        f.i32(c._pregainQ412,   4096,  [&](int32_t v) { c.setPregain(v); });
        f.f32(c._lookaheadMs,   0.0f,  [&](float v)   { c.setLookahead(v); });
        // From here on not in older records. The times again, with their fraction: without one the whole ms count.
        f.f32(c._attackMs,      c._attackMs,  [&](float v) { c.setAttackTime(v); });
        f.f32(c._releaseMs,     c._releaseMs, [&](float v) { c.setReleaseTime(v); });
        f.u8 (c._rms,           0,      [&](uint8_t v) { c.setRms(v != 0); });
        f.f32(c._averageMs,     100.0f, [&](float v)   { c.setAverageTime(v); });
        f.f32(c._gainAttackMs,  0.0f,   [&](float v)   { c.setGainAttack(v); });
        f.f32(c._gainReleaseMs, 0.0f,   [&](float v)   { c.setGainRelease(v); });
        f.f32(c._makeupDb,      0.0f,   [&](float v)   { c.setMakeup(v); });
        f.hidden(c._maxGainDb, 0, 36, 36);
        f.hidden(c._maxCutDb,  0, 96, 96);
        f.hidden(c._glideMs,   1, 1000, 20);
        f.hidden(c._measure,   0, 1, 0);
        f.hidden(c._holdMs,    1, 200, 25);
    }
    static void changed(Compander& c) { c.recalcCoeffs(); }
    // An item is a point of the curve. The level of the first one is in the head, too: that of older records.
    template <class F> static void item(F& f, Compander& c, int i) {
        CompanderKnee k = c._knees[i];
        const CompanderKnee none;
        f.u8 (k.enabled, i == 0,                      [&](uint8_t v) { k.enabled = v != 0; });
        f.f32(k.level,   i ? none.level : k.level,    [&](float v)   { k.level = v; });
        f.f32(k.gain,    none.gain,                   [&](float v)   { k.gain = v; });
        f.f32(k.width,   none.width,                  [&](float v)   { k.width = v; });
        if (F::READS) c.setKnee(i, k);
    }
    static int count(Compander& c) {
        const CompanderKnee none;
        int n = COMP_KNEES;
        for (; n > 0; n--) {
            const CompanderKnee& k = c._knees[n - 1];
            if (k.gain != none.gain || k.width != none.width || (n > 1 && (k.enabled || k.level != none.level))) break;
        }
        return n;
    }
    static int room(Compander&) { return COMP_KNEES; }

    // ── Exciter ──
    template <class F> static void head(F& f, Exciter& e) {
        f.i32(e._fCut, 3000, [&](int32_t v) { e.setCutoffFreq(v); });
        f.i32(e._dry,  100,  [&](int32_t v) { e.setDry(v); });
        f.i32(e._wet,  30,   [&](int32_t v) { e.setWet(v); });
        f.hidden(e._bassFreq,     50, 300, 250);
        f.hidden(e._drivePercent, 10, 400, 90);
        f.u8(e.getOversampling(), 0, [&](uint8_t v) { e.setOversampling(v != 0); });
    }
    static void changed(Exciter& e) { e.recalcCoeffs(); }

    // ── Dynamic Bass ──
    template <class F> static void head(F& f, DynamicBass& b) {
        f.i32(b.getCutoffFreq(),      60,    [&](int32_t v) { b.setCutoffFreq(v); });
        f.i32(b.getGainBoost(),       600,   [&](int32_t v) { b.setGainBoost(v); });
        f.i32(b.getEnhanced(),        0,     [&](int32_t v) { b.setEnhanced(v != 0); });
        f.i32(b.getBoostFullThresh(), -2400, [&](int32_t v) { b.setBoostFullThreshold(v); });
        f.i32(b.getNeutralThresh(),   -1600, [&](int32_t v) { b.setNeutralThreshold(v); });
        f.i32(b.getClipFullThresh(),  -800,  [&](int32_t v) { b.setClipFullThreshold(v); });
        f.i32(b.getClipAttack(),      5,     [&](int32_t v) { b.setClipAttack(v); });
        f.i32(b.getClipRelease(),     200,   [&](int32_t v) { b.setClipRelease(v); });
        f.f32(b._lookaheadMs,         0.0f,  [&](float v)   { b.setLookahead(v); });
        f.hidden(b._extraPercent, 0, 200, 90);
        f.hidden(b._extraMaxDb,   0, 24, 9);
        f.hidden(b._punchPercent, 0, 100, 35);
        f.hidden(b._protectFreq,  20, 100, 35);
        f.hidden(b._shelfSlope,   0.3f, 1, 1);
        f.hidden(b._rmsMs,        1, 500, 20);
        f.hidden(b._guardMs,      1, 2000, 40);
        f.hidden(b._ceilingDb,    -24, 0, 0);
        f.hidden(b._zoneGapDb,    0.1f, 12, 0.5f);
    }
    static void changed(DynamicBass& b) { b.recalcFilters(); b.updateThresholds(); }

    // ── Bass Enhancer ──
    template <class F> static void head(F& f, BassEnhancer& b) {
        f.i32(b.getStrength(),  50,  [&](int32_t v) { b.setStrength(v); });
        f.i32(b.getLowPass(),   100, [&](int32_t v) { b.setLowPass(v); });
        f.i32(b.getHighPass(),  100, [&](int32_t v) { b.setHighPass(v); });
        f.i32(b.getHarmonics(), 100, [&](int32_t v) { b.setHarmonics(v); });
        f.i32(b.getCrossover(), 200, [&](int32_t v) { b.setCrossover(v); });
        f.i32(b.getBalance(),   50,  [&](int32_t v) { b.setBalance(v); });
        f.hidden(b._gateDb,      -120, -40, -90);
        f.hidden(b._startMs,     1, 2000, 40);
        f.hidden(b._maxRaiseDb,  0, 24, 14);
        f.hidden(b._harmDb,      -24, 12, 0);
        f.hidden(b._risePercent, 10, 1000, 100);
        f.hidden(b._fallPercent, 10, 1000, 100);
        f.hidden(b._guardMs,     1, 2000, 40);
        f.hidden(b._ceilingDb,   -24, 0, 0);
        f.f32(b.getLookahead(), 0.0f, [&](float v) { b.setLookahead(v); });
        f.hidden(b._averageMs,   10, 10000, 500);
        f.hidden(b._raiseMs,     1, 1000, 21);
        f.hidden(b._changeMs,    1, 1000, 10);
        f.hidden(b._knee,        100, 20000, 1930);
        f.hidden(b._floor,       0, 0.5f, 0.125f);
    }
    static void changed(BassEnhancer& b) { b.design(); b.targets(); }

    // ── DC Blocker ──
    template <class F> static void head(F& f, DcBlocker& b) {
        f.f32(b.getFreq(), 5.0f, [&](float v) { b.setFreq(v); });
    }

    // ── Limiter ──
    template <class F> static void head(F& f, Limiter& l) {
        f.f32(l.getCeiling(),   -1.0f,  [&](float v) { l.setCeiling(v); });
        f.f32(l.getRelease(),   100.0f, [&](float v) { l.setRelease(v); });
        f.f32(l.getLookahead(), 2.0f,   [&](float v) { l.setLookahead(v); });
        f.f32(l.getBatteryCut(), 0.0f,  [&](float v) { l.setBatteryCut(v); });
    }

    // ── Delay ──
    template <class F> static void head(F& f, Delay& d) {
        f.f32(d.getDelay(0), 0.0f, [&](float v) { d.setDelay(0, v); });
        f.f32(d.getDelay(1), 0.0f, [&](float v) { d.setDelay(1, v); });
    }

    // ── Crossover ──
    template <class F> static void head(F& f, Crossover& c) {
        f.u8((uint8_t)c.getWays(), 2, [&](uint8_t v) { c.setWays(v); });
        f.u8((uint8_t)c.getLink(), 1, [&](uint8_t v) { c.setLink(v); });             // before the edges: with it, one sets two
        for (int e = 0; e < XOVER_EDGES; e++) {
            f.i16((int16_t)c.getFreq(e), e < 2 ? 80 : 3000,   [&](int16_t v) { c.setFreq(e, v); });
            f.u8 ((uint8_t)c.getFilter(e), XOVER_LR24,        [&](uint8_t v) { c.setFilter(e, v); });
        }
        for (int b = 0; b < XOVER_BANDS; b++) {
            f.f32(c.getGain(b), 0.0f,                         [&](float v)   { c.setGain(b, v); });
            f.u8 ((uint8_t)c.getInvert(b), 0,                 [&](uint8_t v) { c.setInvert(b, v); });
        }
        f.hidden(c._q4,  0.3f, 4, 0.70711f);
        f.hidden(c._q8a, 0.3f, 4, 0.54120f);
        f.hidden(c._q8b, 0.3f, 4, 1.30656f);
    }
    static void changed(Crossover& c) { c.update(); }

    // ── Loudness ──
    template <class F> static void head(F& f, Loudness& l) {
        f.i32(l.getStrength(),  100,    [&](int32_t v) { l.setStrength(v); });
        f.f32(l.getFullScale(), 100.0f, [&](float v) { l.setFullScale(v); });
        f.f32(l.getReference(), 80.0f,  [&](float v) { l.setReference(v); });
        f.f32(l.getMaxBoost(),  12.0f,  [&](float v) { l.setMaxBoost(v); });
        f.hidden(l._averageMs,  200.0f, 20000.0f, 2000.0f);
        f.hidden(l._gateDb,     -90.0f, -40.0f,   -70.0f);
        f.hidden(l._lowHz,      10.0f, 100.0f, 27.5f);
        f.hidden(l._midHz,      50.0f, 1000.0f, 133.5f);
        f.hidden(l._trebleHz,   2000.0f, 16000.0f, 8988.0f);
        f.hidden(l._trebleQ,    0.3f, 4.0f, 0.745f);
        f.hidden(l._perPhon,    0.1f, 2.0f, 0.524f);
        f.hidden(l._offset,     -12.0f, 12.0f, -0.648f);
        for (float& p : l._percent) f.hidden(p, 0.0f, 200.0f, 100.0f);
    }
    static void changed(Loudness& l) { l.design(); }

    // ── Leveler ──
    template <class F> static void head(F& f, Leveler& l) {
        f.f32(l.getTarget(),   -16.0f, [&](float v) { l.setTarget(v); });
        f.f32(l.getMaxBoost(), 6.0f,   [&](float v) { l.setMaxBoost(v); });
        f.f32(l.getMaxCut(),   12.0f,  [&](float v) { l.setMaxCut(v); });
        f.f32(l.getTime(),     15.0f,  [&](float v) { l.setTime(v); });
        f.hidden(l._gateDb,   -80.0f, -20.0f,  -50.0f);
        f.hidden(l._jump,     0.0f,   20.0f,   4.0f);
        f.hidden(l._gap,      0.5f,   20.0f,   2.0f);
        f.hidden(l._rise,     0.1f,   60.0f,   3.0f);
        f.hidden(l._fall,     0.1f,   100.0f,  12.0f);
        f.hidden(l._peakFall, 0.1f,   60.0f,   0.5f);
    }

    // ── Stereo Width ──
    template <class F> static void head(F& f, StereoWidth& w) {
        f.i32(w.getWidth(),    100, [&](int32_t v) { w.setWidth(v); });
        f.i32(w.getMonoBass(), 0,   [&](int32_t v) { w.setMonoBass(v); });
        f.i32(w.getStrength(), 0,   [&](int32_t v) { w.setStrength(v); });
        f.i32(w.getSpacing(),  30,  [&](int32_t v) { w.setSpacing(v); });
        f.i32(w.getDistance(), 150, [&](int32_t v) { w.setDistance(v); });
        f.hidden(w._q,      0.3f,  2.0f,    0.70711f);
        f.hidden(w._most,   10.0f, 90.0f,   75.0f);
        f.hidden(w._lowHz,  20.0f, 1000.0f, 200.0f);
        f.hidden(w._headCm, 5.0f,  12.0f,   8.75f);
    }
    static void changed(StereoWidth& w) { w.design(); }

    // ── Dynamic EQ: an item is band i of the low EQ and of the high EQ ──
    template <class F> static void head(F& f, DynamicEQ& d) {
        f.i32(d._lowThreshDb,    -4000, [&](int32_t v) { d.setLowEnergyThreshold(v); });
        f.i32(d._normalThreshDb, -2000, [&](int32_t v) { d.setNormalEnergyThreshold(v); });
        f.i32(d._highThreshDb,   -600,  [&](int32_t v) { d.setHighEnergyThreshold(v); });
        f.i32(d._attackMs,       10,    [&](int32_t v) { d.setAttackTime(v); });
        f.i32(d._releaseMs,      100,   [&](int32_t v) { d.setReleaseTime(v); });
        f.f32(d._lookaheadMs,    0.0f,  [&](float v)   { d.setLookahead(v); });
        pregain(f, d._eqLow);
        pregain(f, d._eqHigh);
        f.hidden(d._rmsMs, 1, 500, 20);
    }
    static void changed(DynamicEQ& d) { d.recalcCoeffs(); }
    template <class F> static void item(F& f, DynamicEQ& d, int i) { band(f, d._eqLow, i); band(f, d._eqHigh, i); }
    static int count(DynamicEQ& d) { const int a = usedBands(d._eqLow), b = usedBands(d._eqHigh); return a > b ? a : b; }
    static int room(DynamicEQ&)    { return MAX_EQ_BANDS; }

    // ── Left/Right EQ: an item is band i of the left EQ and of the right EQ ──
    template <class F> static void head(F& f, LeftRightEQ& e)        { pregain(f, e.getEqLeft()); pregain(f, e.getEqRight()); }
    template <class F> static void item(F& f, LeftRightEQ& e, int i) { band(f, e.getEqLeft(), i); band(f, e.getEqRight(), i); }
    static void begin(LeftRightEQ& e, int) { e.getEqLeft().forgetSlopes(); e.getEqRight().forgetSlopes(); }
    static int count(LeftRightEQ& e) { const int a = usedBands(e.getEqLeft()), b = usedBands(e.getEqRight()); return a > b ? a : b; }
    static int room(LeftRightEQ&)    { return MAX_EQ_BANDS; }

    // ── DRC: an item is a band, 0 = the one of the fullband mode ──
    template <class F> static void head(F& f, DRC& d) {
        f.i32(d._mode,   DRC_MODE_FULLBAND,    [&](int32_t v) { d.setMode((DRCMode)v); });
        f.i32(d._cfType, DRC_CF_BUTTERWORTH_1, [&](int32_t v) { d.setCrossoverType((DRCCrossoverType)v); });
        f.i32(d._fc[0],  120,                  [&](int32_t v) { d.setCrossoverFreq(0, v); });
        f.i32(d._fc[1],  6000,                 [&](int32_t v) { d.setCrossoverFreq(1, v); });
        f.i32(d._qLp,    724,                  [&](int32_t v) { d.setCrossoverQ(0, v); });
        f.i32(d._qHp,    724,                  [&](int32_t v) { d.setCrossoverQ(1, v); });
        f.hidden(d._measure, 0, 1, 0);
        f.hidden(d._holdMs,  1, 200, 25);
    }
    static void changed(DRC& d) { finish(d); }
    template <class F> static void item(F& f, DRC& d, int i) {
        // Not through the setters: in fullband mode they send every band to band 0. finish() does the rest of their work.
        DRCBand& b = d._bands[i];
        f.f32(b.thresholdDb, -15.0f, [&](float v)   { b.thresholdDb = v; });
        f.i32(b.ratioX100,   400,    [&](int32_t v) { b.ratioX100 = v < 100 ? 100 : v; });
        f.i32(b.attackMs,    5,      [&](int32_t v) { b.attackMs = v < 1 ? 1 : v; });
        f.i32(b.releaseMs,   160,    [&](int32_t v) { b.releaseMs = v < 1 ? 1 : v; });
        f.f32(b.pregainIn,   0.0f,   [&](float v)   { b.pregainIn = v; });
        f.f32(b.lookaheadMs, 0.0f,   [&](float v)   { b.lookaheadMs = v < 0.0f ? 0.0f : v; });
    }
    static int  count(DRC&)    { return DRC_MAX_BANDS; }
    static int  room(DRC&)     { return DRC_MAX_BANDS; }
    static void finish(DRC& d) { for (int i = 0; i < DRC_MAX_BANDS; i++) d.recalcBand(i); }

    // ── ISF: an item is a preset with all its bands ──
    template <class F> static void head(F& f, IndexSelectableFilter& s) {
        f.i32(s._rmsMs,       ISF_DEFAULT_RMS_MS,  [&](int32_t v) { s.setRmsWindowMs(v); });
        f.i32(s._slewMs,      ISF_DEFAULT_SLEW_MS, [&](int32_t v) { s.setSlewMs(v); });
        f.f32(s._lookaheadMs, 0.0f,                [&](float v)   { s.setLookahead(v); });
        f.hidden(s._hysteresisDb, 0, 12, 3);
    }
    template <class F> static void preset(F& f, ISFPreset& p) {
        f.i16(p.thresholdDb, -96 * 256, [&](int16_t v) { p.thresholdDb = v; });
        pregain(f, p.filters);
        for (EQFilterParams& b : p.filters._params) band(f, b);
    }
    static void item(RecordWriter& f, IndexSelectableFilter& s, int i) { preset(f, s._presets[i]); }
    static void item(RecordReader& f, IndexSelectableFilter& s, int i) {
        if (!s._presets) return;
        if (i >= s._numPresets && !s._presets[i].valid) return;         // never used
        ISFPreset p;
        if (i < s._numPresets) { preset(f, p); s.setPreset(i, p); return; }
        ISFPreset& old = s._presets[i];                                 // left from other settings: it would come back when
        old.thresholdDb = p.thresholdDb;                                // somebody raises the number of presets
        old.valid = false;
        old.filters.setPregain(0);
        for (int b = 0; b < MAX_EQ_BANDS; b++) old.filters.setBand(b, p.filters._params[b]);
    }
    static void begin(IndexSelectableFilter& s, int items) { s.setNumPresets(items < 1 ? 1 : items); }
    static int  count(IndexSelectableFilter& s) { return s._numPresets; }
    static int  room(IndexSelectableFilter&)    { return ISF_MAX_PRESETS; }

    // Effects without items, without anything to do before or after them, and without hidden parameters
    template <class F> static void item(F&, DspModule&, int) {}
    static void changed(DspModule&)    {}
    static int  count(DspModule&)      { return 0; }
    static int  room(DspModule&)       { return 0; }
    static void begin(DspModule&, int) {}
    static void finish(DspModule&)     {}
};

// Call f with the block as what it really is
template <class F> static bool withType(DspModule& m, F f) {
    switch (m.getBlockType()) {
        case BLOCK_VOLUME:       f(static_cast<VolumeControl&>(m));         return true;
        case BLOCK_EQ:           f(static_cast<ParametricEQ&>(m));          return true;
        case BLOCK_COMPANDER:    f(static_cast<Compander&>(m));             return true;
        case BLOCK_EXCITER:      f(static_cast<Exciter&>(m));               return true;
        case BLOCK_DYNAMIC_BASS: f(static_cast<DynamicBass&>(m));           return true;
        case BLOCK_DYNAMIC_EQ:   f(static_cast<DynamicEQ&>(m));             return true;
        case BLOCK_ISF:          f(static_cast<IndexSelectableFilter&>(m)); return true;
        case BLOCK_LEFTRIGHT_EQ: f(static_cast<LeftRightEQ&>(m));           return true;
        case BLOCK_DRC:          f(static_cast<DRC&>(m));                   return true;
        case BLOCK_BASS_ENHANCER: f(static_cast<BassEnhancer&>(m));         return true;
        case BLOCK_DC_BLOCKER:   f(static_cast<DcBlocker&>(m));             return true;
        case BLOCK_LIMITER:      f(static_cast<Limiter&>(m));               return true;
        case BLOCK_DELAY:        f(static_cast<Delay&>(m));                 return true;
        case BLOCK_CROSSOVER:    f(static_cast<Crossover&>(m));             return true;
        case BLOCK_LOUDNESS:     f(static_cast<Loudness&>(m));              return true;
        case BLOCK_LEVELER:      f(static_cast<Leveler&>(m));               return true;
        case BLOCK_STEREO_WIDTH: f(static_cast<StereoWidth&>(m));           return true;
        default:                 return false;
    }
}

size_t packBlock(DspModule& m, uint8_t* out, size_t cap) {
    if (cap < BLOCK_RECORD_HEADER) return 0;
    RecordWriter w = { out + BLOCK_RECORD_HEADER, out + cap, false };
    const uint8_t* items = w.p;
    int n = 0;
    withType(m, [&](auto& b) {
        BlockParams::head(w, b);
        items = w.p;
        n = BlockParams::count(b);
        for (int i = 0; i < n; i++) BlockParams::item(w, b, i);
    });
    if (w.full) return 0;
    out[0] = m.getModuleId();
    out[1] = m.getBlockType();
    out[2] = (uint8_t)((m.isEnabled() ? 1 : 0) | m.filterForm() << 1);
    out[3] = (uint8_t)(items - out - BLOCK_RECORD_HEADER);
    out[4] = (uint8_t)n;
    out[5] = n ? (uint8_t)((w.p - items) / n) : 0;
    return (size_t)(w.p - out);
}

const uint8_t* findRecord(const uint8_t* records, size_t size, uint8_t id, uint8_t type, size_t& len) {
    for (size_t at = 0; size - at >= BLOCK_RECORD_HEADER; at += len) {
        const uint8_t* q = records + at;
        len = BLOCK_RECORD_HEADER + q[3] + (size_t)q[4] * q[5];
        if (len > size - at) break;
        if (q[0] == id && q[1] == type) return q;
    }
    return type == BLOCK_CROSSOVER ? findRecord(records, size, id, BLOCK_OLD_CROSSOVER, len) : nullptr;
}

// One side of a crossover per block. Its record: [0 low-pass, 1 high-pass][0 LR4, 1 LR8][Hz int32], then the three hidden ones
void newCrossovers(DspGraph& g, const uint8_t* records, size_t size) {
    for (size_t i = 0; i < g.nNodes; i++) {
        GraphNode& n = g.node[i];
        if (n.kind != BLOCK_OLD_CROSSOVER) continue;
        n.kind = BLOCK_CROSSOVER;
        size_t len;
        const uint8_t* r = findRecord(records, size, n.id, BLOCK_OLD_CROSSOVER, len);
        const uint8_t out = r && r[3] && r[BLOCK_RECORD_HEADER] ? XOVER_HIGH : XOVER_LOW;
        for (size_t w = 0; w < g.nWires; w++) if (g.wire[w].src == n.id) g.wire[w].out = out;
    }
}
static void applyOldCrossover(Crossover& c, const uint8_t* rec, size_t len) {
    applyBlock(c, nullptr, 0);
    RecordReader h = { rec + BLOCK_RECORD_HEADER, rec + len };
    h.take<uint8_t>(0);                                         // which side: now in the wire
    c.setFilter(0, h.take<uint8_t>(0) ? XOVER_LR48 : XOVER_LR24);
    c.setFreq(0, h.take<int32_t>(80));
    for (int i = 0; i < 3; i++) { float q = 0.0f; getHidden(c, i, q); setHidden(c, i, h.take(q)); }
    c.setFilterForm((rec[2] >> 1) & 1);
    c.setEnabled(rec[2] & 1);
}

void applyBlock(DspModule& m, const uint8_t* rec, size_t len) {
    static const uint8_t EMPTY[BLOCK_RECORD_HEADER] = {};
    if (len < BLOCK_RECORD_HEADER) { rec = EMPTY; len = sizeof(EMPTY); }
    if (rec[1] == BLOCK_OLD_CROSSOVER && m.getBlockType() == BLOCK_CROSSOVER) { applyOldCrossover(static_cast<Crossover&>(m), rec, len); return; }
    const uint8_t* const end   = rec + len;
    const uint8_t* const start = rec + BLOCK_RECORD_HEADER;
    const uint8_t* const items = (size_t)(end - start) < rec[3] ? end : start + rec[3];
    const size_t n = rec[4], size = rec[5];
    m.setFilterForm((rec[2] >> 1) & 1);
    withType(m, [&](auto& b) {
        RecordReader h = { start, items };
        BlockParams::head(h, b);
        BlockParams::changed(b);
        BlockParams::begin(b, (int)n);
        for (int i = 0; i < BlockParams::room(b); i++) {
            const bool there = (size_t)i < n && (size_t)(end - items) >= (i + 1) * size;
            RecordReader r = { there ? items + i * size : end, there ? items + (i + 1) * size : end };
            BlockParams::item(r, b, i);
        }
        BlockParams::finish(b);
    });
    m.setEnabled(rec[2] & 1);
}

static HiddenFinder findHidden(DspModule& m, int number) {
    HiddenFinder f = { number };
    withType(m, [&](auto& b) { BlockParams::head(f, b); });
    return f;
}

bool getHidden(DspModule& m, int number, float& value) {
    const HiddenFinder f = findHidden(m, number);
    if (!f.value) return false;
    value = *f.value;
    return true;
}

bool setHidden(DspModule& m, int number, float value) {
    const HiddenFinder f = findHidden(m, number);
    if (!f.value || value != value) return false;
    *f.value = within(value, f.lo, f.hi);
    withType(m, [](auto& b) { BlockParams::changed(b); });
    return true;
}

void resetBlock(DspModule& m) {
    applyBlock(m, nullptr, 0);
    bool on = false;
    auto band = [](int16_t type, uint16_t f0, float db, int16_t q) {
        EQFilterParams b = {};
        b.enabled = 1; b.type = type; b.f0 = f0; b.Q = q; b.gain = FLOAT_TO_DB_Q8(db);
        return b;
    };
    switch (m.getModuleId()) {
        case MODULE_ID_MMPARAM_GAIN:
        case MODULE_ID_PRE_GAIN:
        case MODULE_ID_POST_GAIN:
            on = true;
            break;
        case MODULE_ID_PRE_EQ: {
            ParametricEQ& e = static_cast<ParametricEQ&>(m);
            e.setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF,  80,   0.0f, 724));
            e.setBand(1, band(EQ_FILTER_TYPE_PEAKING,    1000, 0.0f, 724));
            e.setBand(2, band(EQ_FILTER_TYPE_HIGH_SHELF, 8000, 0.0f, 724));
            on = true;
            break;
        }
        case MODULE_ID_SUB_EQ: {
            // 4th-order Butterworth low-pass at 80 Hz: a sub that is switched on never gets the full range
            ParametricEQ& e = static_cast<ParametricEQ&>(m);
            e.setBand(0, band(EQ_FILTER_TYPE_LOW_PASS, 80, 0.0f, FLOAT_TO_Q_Q610(0.5412f)));
            e.setBand(1, band(EQ_FILTER_TYPE_LOW_PASS, 80, 0.0f, FLOAT_TO_Q_Q610(1.3066f)));
            on = true;
            break;
        }
        case MODULE_ID_ISF_1: {
            // The quieter the music, the more bass and presence
            static const float CURVE[5][3] = { { -96, 6.0f, 2.0f }, { -50, 4.5f, 1.5f }, { -35, 3.0f, 1.0f }, { -25, 1.5f, 0.0f }, { -15, 0.0f, -1.0f } };
            for (int i = 0; i < 5; i++) {
                ISFPreset p;
                p.thresholdDb = FLOAT_TO_DB_Q8(CURVE[i][0]);
                p.filters.setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF, 80,   CURVE[i][1], 724));
                p.filters.setBand(1, band(EQ_FILTER_TYPE_PEAKING,   200,  -1.0f,       1448));
                p.filters.setBand(2, band(EQ_FILTER_TYPE_PEAKING,   3000, CURVE[i][2], 1448));
                static_cast<IndexSelectableFilter&>(m).setPreset(i, p);
            }
            break;
        }
        default:                                    // a crossover that is off gives everything to every output
            on = (m.getBlockType() == BLOCK_VOLUME || m.getBlockType() == BLOCK_CROSSOVER) && m.getModuleId() >= BLOCK_ID_ADDED;
            break;
    }
    m.setEnabled(on);
}

static volatile bool s_wifi = false;
void   setWifiRunning(bool on) { s_wifi = on; }
size_t blockHeapReserve() { return s_wifi ? BLOCK_HEAP_RESERVE_WIFI : BLOCK_HEAP_RESERVE; }

template <class T> static DspModule* make(uint8_t id, int32_t sampleRate) {
    static_assert(alignof(T) <= sizeof(void*), "heap_caps_malloc() aligns to a pointer");
    void* mem = heap_caps_malloc(sizeof(T), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!mem) return nullptr;
    T* t = new (mem) T();           // with (): members without an initialiser are zeroed, as in the static blocks
    t->setModuleId(id);
    t->init(sampleRate, DSP_NUM_CHANNELS);
    return t;
}

DspModule* createBlock(uint8_t type, uint8_t id, int32_t sampleRate) {
    DspModule* m = nullptr;
    switch (type) {
        case BLOCK_VOLUME:       m = make<VolumeControl>(id, sampleRate);         break;
        case BLOCK_EQ:           m = make<ParametricEQ>(id, sampleRate);          break;
        case BLOCK_COMPANDER:    m = make<Compander>(id, sampleRate);             break;
        case BLOCK_EXCITER:      m = make<Exciter>(id, sampleRate);               break;
        case BLOCK_DYNAMIC_BASS: m = make<DynamicBass>(id, sampleRate);           break;
        case BLOCK_DYNAMIC_EQ:   m = make<DynamicEQ>(id, sampleRate);             break;
        case BLOCK_ISF:          m = make<IndexSelectableFilter>(id, sampleRate); break;
        case BLOCK_LEFTRIGHT_EQ: m = make<LeftRightEQ>(id, sampleRate);           break;
        case BLOCK_DRC:          m = make<DRC>(id, sampleRate);                   break;
        case BLOCK_BASS_ENHANCER: m = make<BassEnhancer>(id, sampleRate);         break;
        case BLOCK_DC_BLOCKER:   m = make<DcBlocker>(id, sampleRate);             break;
        case BLOCK_LIMITER:      m = make<Limiter>(id, sampleRate);               break;
        case BLOCK_DELAY:        m = make<Delay>(id, sampleRate);                 break;
        case BLOCK_CROSSOVER:    m = make<Crossover>(id, sampleRate);             break;
        case BLOCK_LOUDNESS:     m = make<Loudness>(id, sampleRate);              break;
        case BLOCK_LEVELER:      m = make<Leveler>(id, sampleRate);               break;
        case BLOCK_STEREO_WIDTH: m = make<StereoWidth>(id, sampleRate);           break;
    }
    if (!m) return nullptr;
    if (type == BLOCK_ISF && !static_cast<IndexSelectableFilter*>(m)->ready()) { destroyBlock(m); return nullptr; }
    if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < blockHeapReserve()) { destroyBlock(m); return nullptr; }
    resetBlock(*m);
    return m;
}

DspModule* createMixInput(const GraphStep& s) {
    void* mem = heap_caps_malloc(sizeof(MixInput), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!mem) return nullptr;
    MixInput* m = new (mem) MixInput();
    if (m->begin(s.block, s.late, s.gain, !s.early) && heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= blockHeapReserve()) return m;
    destroyBlock(m);
    return nullptr;
}

void destroyBlock(DspModule* m) {
    if (!m) return;
    m->~DspModule();
    heap_caps_free(m);
}

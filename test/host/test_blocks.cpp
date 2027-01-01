// Effect blocks on the heap and their parameters as bytes (dsp_blocks.h): a block made from a record must sound exactly like
// the one the record was taken from, for every parameter of every effect.
#include <Arduino.h>
#include <algorithm>
#include <functional>
#include <new>
#include <vector>
#include "effects/dsp_blocks.h"
#include "effects/dsp_pipeline.h"
#include "edit_graph.h"

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}

static int fails = 0;
static void check(bool ok, const char* name, int value = 0) { printf("%s  blocks: %s (%d)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static const int RATE = 96000, N = DSP_FRAME_SIZE;
typedef std::vector<uint8_t> Bytes;
typedef std::function<void(DspModule&)> Edit;
#define EDIT(T, call) [](DspModule& m) { T& b = static_cast<T&>(m); call; }

static EQFilterParams band(int type, int f0, float q, float db) {
    EQFilterParams p{};
    p.enabled = 1; p.type = type; p.f0 = f0; p.Q = FLOAT_TO_Q_Q610(q); p.gain = FLOAT_TO_DB_Q8(db);
    return p;
}
static EQFilterParams steep(int type, int f0, int slope, float ripple = 0.7071f) { EQFilterParams p = band(type, f0, ripple, 0); p.slope = (uint8_t)slope; return p; }
static void isfPreset(IndexSelectableFilter& f, int i, float threshold, float pregain) {
    ISFPreset p;
    p.thresholdDb = (int16_t)(threshold * 256);
    p.filters.setPregain((int16_t)(pregain * 256));
    p.filters.setBand(i % 10, band(EQ_FILTER_TYPE_PEAKING, 300 + 100 * i, 1.0f, 4.0f));
    f.setPreset(i, p);
}

// The effects that have filters
static bool filters(uint8_t type) {
    for (uint8_t t : { BLOCK_EQ, BLOCK_EXCITER, BLOCK_DYNAMIC_BASS, BLOCK_BASS_ENHANCER, BLOCK_DYNAMIC_EQ, BLOCK_ISF, BLOCK_LEFTRIGHT_EQ, BLOCK_DRC, BLOCK_CROSSOVER, BLOCK_LOUDNESS, BLOCK_LEVELER, BLOCK_STEREO_WIDTH }) if (t == type) return true;
    return false;
}

// One call of every setter
static std::vector<Edit> edits(uint8_t type) {
    std::vector<Edit> e;
    switch (type) {
        case BLOCK_VOLUME: e = { EDIT(VolumeControl, b.setGainDb(-1000)), EDIT(VolumeControl, b.setMute(true)), EDIT(VolumeControl, b.setMono(true)), EDIT(VolumeControl, b.setInvert(true)) }; break;
        case BLOCK_EQ: e = { EDIT(ParametricEQ, b.setPregain(-700)), EDIT(ParametricEQ, b.setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF, 90, 0.8f, 5))),
                             EDIT(ParametricEQ, b.setBand(9, band(EQ_FILTER_TYPE_HIGH_PASS, 20, 0.7f, 0))), EDIT(ParametricEQ, b.setBand(4, band(EQ_FILTER_TYPE_PEAKING, 1000, 0.7071f, 0))),
                             EDIT(ParametricEQ, b.setBand(1, steep(EQ_FILTER_TYPE_LOW_PASS_BUTTERWORTH, 9000, 3))), EDIT(ParametricEQ, b.setBand(2, steep(EQ_FILTER_TYPE_HIGH_PASS_CHEBYSHEV, 60, 1, 1.5f))),
                             EDIT(ParametricEQ, b.setBand(3, steep(EQ_FILTER_TYPE_ALL_PASS, 90, 0))) }; break;
        case BLOCK_COMPANDER: e = { EDIT(Compander, b.setThreshold(-31.5f)), EDIT(Compander, b.setRatioBelow(80)), EDIT(Compander, b.setRatioAbove(733)), EDIT(Compander, b.setAttackTime(3)),
                                    EDIT(Compander, b.setReleaseTime(77)), EDIT(Compander, b.setPregain(5000)), EDIT(Compander, b.setLookahead(2.35f)), EDIT(Compander, b.setAttackTime(0.25f)),
                                    EDIT(Compander, b.setReleaseTime(33.5f)), EDIT(Compander, b.setRms(true)), EDIT(Compander, b.setAverageTime(12.5f)), EDIT(Compander, b.setGainAttack(0.5f)),
                                    EDIT(Compander, b.setGainRelease(45)), EDIT(Compander, b.setMakeup(4.5f)), EDIT(Compander, b.setKnee(0, true, -31.5f, 2, 3)), EDIT(Compander, b.setKnee(1, true, -55, -4, 0)),
                                    EDIT(Compander, b.setKnee(2, false, -11, 0, 0)), EDIT(Compander, b.setKnee(3, true, -9, -5, 12)), EDIT(Compander, b.setKnee(4, true, -72, -20, 5)) }; break;
        case BLOCK_EXCITER: e = { EDIT(Exciter, b.setCutoffFreq(4100)), EDIT(Exciter, b.setDry(71)), EDIT(Exciter, b.setWet(44)), EDIT(Exciter, b.setOversampling(true)) }; break;
        case BLOCK_DYNAMIC_BASS: e = { EDIT(DynamicBass, b.setCutoffFreq(95)), EDIT(DynamicBass, b.setGainBoost(840)), EDIT(DynamicBass, b.setEnhanced(true)), EDIT(DynamicBass, b.setBoostFullThreshold(-3100)),
                                       EDIT(DynamicBass, b.setNeutralThreshold(-1900)), EDIT(DynamicBass, b.setClipFullThreshold(-500)), EDIT(DynamicBass, b.setClipAttack(9)),
                                       EDIT(DynamicBass, b.setClipRelease(140)), EDIT(DynamicBass, b.setLookahead(4.05f)) }; break;
        case BLOCK_BASS_ENHANCER: e = { EDIT(BassEnhancer, b.setStrength(83)), EDIT(BassEnhancer, b.setLowPass(130)), EDIT(BassEnhancer, b.setHighPass(35)), EDIT(BassEnhancer, b.setHarmonics(40)),
                                           EDIT(BassEnhancer, b.setCrossover(170)), EDIT(BassEnhancer, b.setBalance(62)), EDIT(BassEnhancer, b.setLookahead(3.25f)) }; break;
        case BLOCK_DC_BLOCKER: e = { EDIT(DcBlocker, b.setFreq(12.5f)) }; break;
        case BLOCK_DELAY: e = { EDIT(Delay, b.setDelay(0, 1.37f)), EDIT(Delay, b.setDelay(1, 7.5f)) }; break;
        case BLOCK_CROSSOVER: e = { EDIT(Crossover, b.setWays(3)), EDIT(Crossover, b.setFreq(0, 230)), EDIT(Crossover, b.setFilter(0, XOVER_BESSEL24)), EDIT(Crossover, b.setFreq(2, 1700)), EDIT(Crossover, b.setFilter(2, XOVER_BW18)),
                                    EDIT(Crossover, b.setLink(0)), EDIT(Crossover, b.setFreq(1, 310)), EDIT(Crossover, b.setFilter(1, XOVER_LR48)), EDIT(Crossover, b.setFreq(3, 2900)), EDIT(Crossover, b.setFilter(3, XOVER_BW12)),
                                    EDIT(Crossover, b.setGain(0, -3.5f)), EDIT(Crossover, b.setGain(1, 2.25f)), EDIT(Crossover, b.setGain(2, -11)), EDIT(Crossover, b.setInvert(0, 1)), EDIT(Crossover, b.setInvert(1, 1)), EDIT(Crossover, b.setInvert(2, 1)) }; break;
        case BLOCK_LOUDNESS: e = { EDIT(Loudness, b.setStrength(63)), EDIT(Loudness, b.setFullScale(87.5f)), EDIT(Loudness, b.setReference(77.5f)), EDIT(Loudness, b.setMaxBoost(9.5f)) }; break;
        case BLOCK_LEVELER: e = { EDIT(Leveler, b.setTarget(-22.5f)), EDIT(Leveler, b.setMaxBoost(17.5f)), EDIT(Leveler, b.setMaxCut(9.25f)), EDIT(Leveler, b.setTime(1.5f)) }; break;
        case BLOCK_STEREO_WIDTH: e = { EDIT(StereoWidth, b.setWidth(163)), EDIT(StereoWidth, b.setMonoBass(140)), EDIT(StereoWidth, b.setStrength(70)), EDIT(StereoWidth, b.setSpacing(44)), EDIT(StereoWidth, b.setDistance(210)) }; break;
        case BLOCK_LIMITER: e = { EDIT(Limiter, b.setCeiling(-7.5f)), EDIT(Limiter, b.setRelease(33.5f)), EDIT(Limiter, b.setLookahead(0.75f)), EDIT(Limiter, b.setBatteryCut(4.5f)) }; break;
        case BLOCK_DYNAMIC_EQ: e = { EDIT(DynamicEQ, b.setLowEnergyThreshold(-4500)), EDIT(DynamicEQ, b.setNormalEnergyThreshold(-2500)), EDIT(DynamicEQ, b.setHighEnergyThreshold(-900)), EDIT(DynamicEQ, b.setAttackTime(21)),
                                     EDIT(DynamicEQ, b.setReleaseTime(310)), EDIT(DynamicEQ, b.setLookahead(1.25f)), EDIT(DynamicEQ, b.getEqLow().setPregain(300)), EDIT(DynamicEQ, b.getEqHigh().setPregain(-300)),
                                     EDIT(DynamicEQ, b.getEqLow().setBand(2, band(EQ_FILTER_TYPE_PEAKING, 500, 1, 6))), EDIT(DynamicEQ, b.getEqHigh().setBand(9, band(EQ_FILTER_TYPE_HIGH_SHELF, 5000, 0.7f, -6))),
                                     EDIT(DynamicEQ, b.getEqHigh().setBand(3, steep(EQ_FILTER_TYPE_LOW_PASS_BESSEL, 7000, 0))) }; break;
        case BLOCK_ISF: e = { EDIT(IndexSelectableFilter, b.setRmsWindowMs(120)), EDIT(IndexSelectableFilter, b.setSlewMs(90)), EDIT(IndexSelectableFilter, b.setLookahead(3.15f)), EDIT(IndexSelectableFilter, isfPreset(b, 0, -90, 1)),
                              EDIT(IndexSelectableFilter, isfPreset(b, 3, -40, 0)), EDIT(IndexSelectableFilter, isfPreset(b, 9, -20, -2)) }; break;
        case BLOCK_LEFTRIGHT_EQ: e = { EDIT(LeftRightEQ, b.getEqLeft().setPregain(200)), EDIT(LeftRightEQ, b.getEqRight().setPregain(-200)), EDIT(LeftRightEQ, b.setEqLeft(0, band(EQ_FILTER_TYPE_PEAKING, 700, 2, 3))),
                                       EDIT(LeftRightEQ, b.setEqRight(9, band(EQ_FILTER_TYPE_PEAKING, 2700, 2, -3))), EDIT(LeftRightEQ, b.setEqLeft(5, steep(EQ_FILTER_TYPE_HIGH_PASS_BESSEL, 70, 2))),
                                       EDIT(LeftRightEQ, b.setEqRight(5, steep(EQ_FILTER_TYPE_LOW_PASS_CHEBYSHEV, 8000, 3, 0.25f))) }; break;
        case BLOCK_DRC:
            e = { EDIT(DRC, b.setMode(DRC_MODE_2BAND)), EDIT(DRC, b.setMode(DRC_MODE_3BAND)), EDIT(DRC, b.setCrossoverType(DRC_CF_LR4)), EDIT(DRC, b.setCrossoverFreq(0, 200)), EDIT(DRC, b.setCrossoverFreq(1, 3000)),
                  EDIT(DRC, b.setCrossoverQ(0, 600)), EDIT(DRC, b.setCrossoverQ(1, 900)), EDIT(DRC, b.setThreshold(0, -22.5f)) };
            for (int i = 0; i < 4; i++) {
                e.push_back([i](DspModule& m) { DRC& b = static_cast<DRC&>(m); b.setMode(DRC_MODE_3BAND); b.setThreshold(i, -30.25f - i); });
                e.push_back([i](DspModule& m) { DRC& b = static_cast<DRC&>(m); b.setMode(DRC_MODE_3BAND); b.setRatio(i, 250 + i); });
                e.push_back([i](DspModule& m) { DRC& b = static_cast<DRC&>(m); b.setMode(DRC_MODE_3BAND); b.setAttackTime(i, 11 + i); });
                e.push_back([i](DspModule& m) { DRC& b = static_cast<DRC&>(m); b.setMode(DRC_MODE_3BAND); b.setReleaseTime(i, 61 + i); });
                e.push_back([i](DspModule& m) { DRC& b = static_cast<DRC&>(m); b.setMode(DRC_MODE_3BAND); b.setPregain(i, 1.75f + i); });
                e.push_back([i](DspModule& m) { DRC& b = static_cast<DRC&>(m); b.setMode(DRC_MODE_3BAND); b.setLookahead(i, 1.5f + i); });
            }
            break;
    }
    if (filters(type)) e.push_back([](DspModule& m) { m.setFilterForm(FILTER_SVF); });
    DspModule* fresh = createBlock(type, 0x20, RATE);
    float neutral;
    for (int i = 0; getHidden(*fresh, i, neutral); i++) e.push_back([i, neutral](DspModule& m) { setHidden(m, i, 0.75f * neutral - 0.5f); float v; if (getHidden(m, i, v) && v == neutral) setHidden(m, i, 1); });
    destroyBlock(fresh);
    return e;
}

static Bytes rec(DspModule& m) { Bytes r(BLOCK_RECORD_MAX); r.resize(packBlock(m, r.data(), r.size())); return r; }
static void  setTo(DspModule& m, const Bytes& r) { applyBlock(m, r.data(), r.size()); }
static DspModule* make(uint8_t type, uint8_t id = 0x20) { return createBlock(type, id, RATE); }

// Both from a clean state through the same noise: same samples?
static SharedScratchpad g_pad;
static bool sameSound(DspModule& whole, DspModule& other, uint8_t part = 0) {
    static float x[2 * N], y[2 * N];
    DspModule &a = *whole.part(part), &b = *other.part(part);
    a.setScratchpad(&g_pad); b.setScratchpad(&g_pad);
    a.reset(); b.reset();
    uint32_t s = 1;
    double t = 0;
    const bool slow = a.getBlockType() == BLOCK_LEVELER;        // loud, a pause, quiet, 1.5 s each
    for (int f = 0; f < (slow ? 840 : 60); f++) {
        const float level = slow ? (f < 280 ? 0.6f : f < 560 ? 0.0002f : 0.05f) : f < 20 ? 0.6f : f < 40 ? 0.01f : 0.3f;
        for (int i = 0; i < 2 * N; i++) {
            s = s * 1664525u + 1013904223u;
            x[i] = y[i] = level * ((float)(s >> 16) / 65535.0f - 0.5f + 0.5f * (float)sin(2 * M_PI * 70 * t));
            if (i & 1) t += 1.0 / RATE;
        }
        a.process(x, N); b.process(y, N);
        if (memcmp(x, y, sizeof(x))) return false;
    }
    return part + 1 == GRAPH_MAX_OUTPUTS || whole.part(part + 1) == &a || sameSound(whole, other, part + 1);         // the other outputs of a crossover
}

// A block that lives in the pipeline object: static memory is zeroed
template <class T> static DspModule* builtin(uint8_t id) { T* t = new (calloc(1, sizeof(T))) T; t->setModuleId(id); t->init(RATE, 2); return t; }
static DspModule* builtin(uint8_t type, uint8_t id) {
    switch (type) {
        case BLOCK_VOLUME:       return builtin<VolumeControl>(id);
        case BLOCK_EQ:           return builtin<ParametricEQ>(id);
        case BLOCK_COMPANDER:    return builtin<Compander>(id);
        case BLOCK_EXCITER:      return builtin<Exciter>(id);
        case BLOCK_DYNAMIC_BASS: return builtin<DynamicBass>(id);
        case BLOCK_DYNAMIC_EQ:   return builtin<DynamicEQ>(id);
        case BLOCK_ISF:          return builtin<IndexSelectableFilter>(id);
        case BLOCK_LEFTRIGHT_EQ: return builtin<LeftRightEQ>(id);
        case BLOCK_BASS_ENHANCER: return builtin<BassEnhancer>(id);
        case BLOCK_DC_BLOCKER:   return builtin<DcBlocker>(id);
        case BLOCK_LIMITER:      return builtin<Limiter>(id);
        case BLOCK_DELAY:        return builtin<Delay>(id);
        case BLOCK_CROSSOVER:    return builtin<Crossover>(id);
        case BLOCK_LOUDNESS:     return builtin<Loudness>(id);
        case BLOCK_LEVELER:      return builtin<Leveler>(id);
        case BLOCK_STEREO_WIDTH: return builtin<StereoWidth>(id);
        default:                 return builtin<DRC>(id);
    }
}

static void heap() {
    const HostHeap base = g_heap;
    int bad = 0;
    std::vector<DspModule*> all;
    for (uint8_t type : TYPES) {
        DspModule* m = make(type, 0x30 + type);
        if (!m || m->getBlockType() != type || m->getModuleId() != 0x30 + type || m->isEnabled() != (type == BLOCK_VOLUME || type == BLOCK_CROSSOVER)) bad++;
        all.push_back(m);
    }
    check(!bad && g_heap.blocks > base.blocks, "every type can be created: right type and ID, only volume and crossover are on", bad);
    for (DspModule* m : all) destroyBlock(m);
    check(g_heap.blocks == base.blocks && g_heap.bytes == base.bytes, "and gives all its memory back", (int)(g_heap.bytes - base.bytes));
    bad = 0;
    for (int type = 0; type <= BLOCK_TYPES; type++) if (std::find(TYPES.begin(), TYPES.end(), type) == TYPES.end() && make((uint8_t)type)) bad++;
    check(!bad && g_heap.blocks == base.blocks, "0, 6, 15 and types to come: no block", bad);
    bad = 0;
    for (uint8_t type : TYPES) {
        g_heap.internalFree = BLOCK_HEAP_RESERVE; if (make(type)) bad++;
        g_heap.internalFree = 20; if (make(type)) bad++;
        g_heap.internalFree = base.internalFree;
    }
    check(!bad && g_heap.blocks == base.blocks, "too little internal RAM left: no block, nothing lost", bad);
    // WiFi has taken its share already: the rest may be smaller
    g_heap.internalFree = BLOCK_HEAP_RESERVE;
    DspModule* before = make(BLOCK_EQ);
    setWifiRunning(true);  DspModule* with = make(BLOCK_EQ);
    setWifiRunning(false); DspModule* after = make(BLOCK_EQ);
    check(!before && with && !after, "less is kept free while WiFi runs", 0);
    destroyBlock(with);
    g_heap.internalFree = base.internalFree;
    // The table of the ISF is in the PSRAM: only one or two of its presets are at work
    DspModule* isf = make(BLOCK_ISF);
    const size_t took = base.internalFree - g_heap.internalFree;
    check(isf && took < 1024, "an ISF: bytes of internal RAM", (int)took);
    destroyBlock(isf);
    g_heap.noPsram = true;
    isf = make(BLOCK_ISF);
    check(isf && sameSound(*isf, *isf), "an ISF without PSRAM: from the internal RAM", 0);
    destroyBlock(isf);
    g_heap.internalFree = 3000;
    isf = make(BLOCK_ISF);
    g_heap.internalFree = base.internalFree; g_heap.noPsram = false;
    check(!isf && g_heap.blocks == base.blocks, "an ISF without memory for its table: no block, nothing lost", 0);
}

static void records() {
    int missing = 0, changed = 0, sound = 0, twice = 0, left = 0, longer = 0, n = 0, size = 0;
    for (uint8_t type : TYPES) {
        DspModule* neutral = make(type);
        const Bytes r0 = rec(*neutral);
        const std::vector<Edit> list = edits(type);
        DspModule* all = builtin(type, 0x20);
        for (size_t i = 0; i <= list.size(); i++) {                 // the last round: all edits together
            DspModule* a = i < list.size() ? builtin(type, 0x20) : all;
            if (i < list.size()) { applyBlock(*a, r0.data(), r0.size()); list[i](*a); list[i](*all); }
            a->enable();
            const Bytes r = rec(*a);
            size = std::max(size, (int)r.size());
            Bytes off = r; off[2] ^= (off[2] ^ r0[2]) & 1;
            if (r.empty() || (i < list.size() && off == r0)) { missing++; printf("      type %d, edit %d is not in the record\n", type, (int)i); }
            DspModule* b = make(type);
            setTo(*b, r);
            if (rec(*b) != r) { changed++; printf("      type %d, edit %d comes back different\n", type, (int)i); }
            if (!b->isEnabled() || !sameSound(*a, *b)) { sound++; printf("      type %d, edit %d sounds different\n", type, (int)i); }
            setTo(*b, r);
            if (rec(*b) != r) twice++;
            // Cut short: nothing of the old settings may be left. All ten ISF presets are looked at, also the unused ones.
            if (i + 1 >= list.size()) for (size_t cut = 0; cut <= r.size(); cut++) {
                const Bytes part(r.begin(), r.begin() + cut);
                DspModule *dirty = make(type), *fresh = make(type);
                for (const Edit& e : list) e(*dirty);
                setTo(*dirty, part); setTo(*fresh, part);
                if (type == BLOCK_ISF) { static_cast<IndexSelectableFilter*>(dirty)->setNumPresets(10); static_cast<IndexSelectableFilter*>(fresh)->setNumPresets(10); }
                if (rec(*dirty) != rec(*fresh)) { if (!left++) printf("      type %d: something is left after a record of %d bytes\n", type, (int)cut); }
                destroyBlock(dirty); destroyBlock(fresh);
            }
            // From a newer firmware: longer head and items
            Bytes l(r.begin(), r.begin() + 6);
            l[3] += 3; l[5] += 2;
            l.insert(l.end(), r.begin() + 6, r.begin() + 6 + r[3]); l.insert(l.end(), 3, 0x55);
            for (int k = 0; k < r[4]; k++) { l.insert(l.end(), r.begin() + 6 + r[3] + k * r[5], r.begin() + 6 + r[3] + (k + 1) * r[5]); l.insert(l.end(), 2, 0x55); }
            setTo(*b, l);
            if (rec(*b) != r) longer++;
            destroyBlock(b);
            n++;
        }
        destroyBlock(neutral);
    }
    check(!missing, "every parameter is in the record", n);
    check(!changed && !twice, "a record read back gives the same record", changed + twice);
    check(!sound, "a block made from the record: same samples as the built-in one", sound);
    check(!left, "a record that is cut short leaves nothing of the old settings", left);
    check(!longer, "longer records of a newer firmware can be read", longer);
    check(size <= BLOCK_RECORD_MAX, "largest record, bytes", size);
    DspModule* m = make(BLOCK_ISF);
    uint8_t out[BLOCK_RECORD_MAX];
    const size_t need = packBlock(*m, out, sizeof(out));
    check(need && packBlock(*m, out, need) == need && packBlock(*m, out, need - 1) == 0, "a record that does not fit is refused", (int)need);
    destroyBlock(m);
}

static void factory() {
    int wrong = 0;
    auto is = [&](bool ok, const char* what) { if (!ok) { wrong++; printf("      %s\n", what); } };
    auto eqBand = [](const ParametricEQ& e, int i, bool on, int type, int f0, int q, int gain) {
        const EQFilterParams& p = e.getBandParams(i); return (p.enabled != 0) == on && p.type == type && p.f0 == f0 && p.Q == q && p.gain == gain; };
    static const uint8_t on[] = { MODULE_ID_MMPARAM_GAIN, MODULE_ID_PRE_EQ, MODULE_ID_PRE_GAIN, MODULE_ID_POST_GAIN, MODULE_ID_SUB_EQ };
    for (int id = 1; id <= 0x15; id++) {
        const uint8_t type = builtinType(id);
        if (id == 0x0F || id == 0x15) { is(type == 0, "an ID that is not used again"); continue; }
        DspModule* m = builtin(type, id);
        if (id == MODULE_ID_PRE_EQ) static_cast<ParametricEQ*>(m)->setNumBand(3);
        for (const Edit& e : edits(type)) e(*m);
        m->setEnabled(memchr(on, id, sizeof(on)) == nullptr);
        resetBlock(*m);
        is(m->isEnabled() == (memchr(on, id, sizeof(on)) != nullptr), "wrong blocks are on");
        if (type == BLOCK_EQ) {
            ParametricEQ& e = static_cast<ParametricEQ&>(*m);
            is(e.getPregain() == 0, "EQ pregain");
            if (id == MODULE_ID_PRE_EQ) is(eqBand(e, 0, true, EQ_FILTER_TYPE_LOW_SHELF, 80, 724, 0) && eqBand(e, 1, true, EQ_FILTER_TYPE_PEAKING, 1000, 724, 0) && eqBand(e, 2, true, EQ_FILTER_TYPE_HIGH_SHELF, 8000, 724, 0), "Pre EQ");
            else for (int b = 0; b < 10; b++) {
                if (id == MODULE_ID_SUB_EQ && b < 2) is(eqBand(e, b, true, EQ_FILTER_TYPE_LOW_PASS, 80, FLOAT_TO_Q_Q610(b ? 1.3066f : 0.5412f), 0), "Sub EQ low-pass");
                else is(eqBand(e, b, false, EQ_FILTER_TYPE_PEAKING, 1000, 724, 0), "EQ band");
            }
        }
        if (type == BLOCK_ISF) {
            IndexSelectableFilter& f = static_cast<IndexSelectableFilter&>(*m);
            is(f.getNumPresets() == (id == MODULE_ID_ISF_1 ? 5 : 1) && f.getPreset(0).thresholdDb == -96 * 256 && f.getRmsWindowMs() == ISF_DEFAULT_RMS_MS && f.getSlewMs() == ISF_DEFAULT_SLEW_MS && f.getLookaheadMs() == 0, "ISF");
            if (id == MODULE_ID_ISF_1) is(f.getPreset(4).thresholdDb == -15 * 256 && eqBand(f.getPreset(1).filters, 0, true, EQ_FILTER_TYPE_LOW_SHELF, 80, 724, 1152) && eqBand(f.getPreset(4).filters, 2, true, EQ_FILTER_TYPE_PEAKING, 3000, 1448, -256)
                                                 && eqBand(f.getPreset(2).filters, 1, true, EQ_FILTER_TYPE_PEAKING, 200, 1448, -256), "ISF 1 curve");
            else is(eqBand(f.getPreset(0).filters, 0, false, EQ_FILTER_TYPE_PEAKING, 1000, 724, 0), "ISF 2 is flat");
        }
        if (type == BLOCK_VOLUME) { VolumeControl& v = static_cast<VolumeControl&>(*m); if (id == MODULE_ID_SUB_GAIN) is(v.getGainDb() == 0 && !v.isMuted() && !v.isInverted() && !v.isMono(), "Sub Gain"); }
        if (type == BLOCK_DYNAMIC_BASS) { DynamicBass& b = static_cast<DynamicBass&>(*m); is(b.getCutoffFreq() == 60 && b.getGainBoost() == 600 && !b.getEnhanced() && b.getBoostFullThresh() == -2400 && b.getNeutralThresh() == -1600 && b.getClipFullThresh() == -800 && b.getClipAttack() == 5 && b.getClipRelease() == 200 && b.latencySamples() == 0, "Dynamic Bass"); }
    }
    check(!wrong, "factory values of the built-in blocks", wrong);

    // MM Param Gain belongs to the TFT menu, and mute of the main gains was never part of a preset
    int touched = 0;
    for (uint8_t id : { MODULE_ID_MMPARAM_GAIN, MODULE_ID_PRE_GAIN, MODULE_ID_POST_GAIN }) {
        VolumeControl& v = static_cast<VolumeControl&>(*builtin(BLOCK_VOLUME, id));
        v.setGainDb(-2560); v.setMute(true);
        const Bytes r = rec(v);
        resetBlock(v); if (!v.isMuted() || (v.getGainDb() == -2560) != (id == MODULE_ID_MMPARAM_GAIN)) touched++;
        setTo(v, r);   if (!v.isMuted() || v.getGainDb() != -2560) touched++;
        v.setMute(false); setTo(v, r); if (v.isMuted()) touched++;
    }
    check(!touched, "menu volume and the mute of the main gains are left alone", touched);
}

// ── Parameters that only the CLI shows ──
/** Gain for a sine, dB: what comes out at `out` Hz (0 = the same frequency). The loudest sample goes to `peak`. */
static double gain(DspModule& block, double hz, double db, double out = 0, float* peak = nullptr) {
    static float x[2 * N];
    DspModule& m = *block.part(0);                              // of a crossover the low output
    m.setScratchpad(&g_pad); m.enable(); m.reset();
    if (!out) out = hz;
    const double a = pow(10, db / 20);
    double re = 0, im = 0; long t = 0;
    for (; t < 3 * RATE; t += N) {                              // measured over the last second
        for (int i = 0; i < N; i++) x[2 * i] = x[2 * i + 1] = (float)(a * sin(2 * M_PI * hz * (t + i) / RATE));
        m.process(x, N);
        for (int i = 0; i < N; i++) {
            if (peak) *peak = std::max(*peak, fabsf(x[2 * i]));
            if (t + i < 2 * RATE || t + i >= 3 * RATE) continue;
            re += x[2 * i] * cos(2 * M_PI * out * (t + i) / RATE); im += x[2 * i] * sin(2 * M_PI * out * (t + i) / RATE);
        }
    }
    return 20 * log10(hypot(re, im) * 2 / RATE / a + 1e-12);
}

struct Hidden { uint8_t type; int number; float neutral, lo, hi; const char* name; };
static const Hidden HIDDEN[] = {
    { BLOCK_COMPANDER, 0, 36, 0, 36, "largest gain of the curve" }, { BLOCK_COMPANDER, 1, 96, 0, 96, "largest reduction of the curve" }, { BLOCK_COMPANDER, 2, 20, 1, 1000, "time of a glide" }, { BLOCK_COMPANDER, 3, 0, 0, 1, "way to measure the level" }, { BLOCK_DRC, 0, 0, 0, 1, "way to measure the level" },
    { BLOCK_EXCITER, 0, 250, 50, 300, "corner of the bass" }, { BLOCK_EXCITER, 1, 90, 10, 400, "drive" },
    { BLOCK_DYNAMIC_BASS, 0, 90, 0, 200, "quiet zone, part of the boost" }, { BLOCK_DYNAMIC_BASS, 1, 9, 0, 24, "quiet zone, at most" }, { BLOCK_DYNAMIC_BASS, 2, 35, 0, 100, "punch" },
    { BLOCK_DYNAMIC_BASS, 3, 35, 20, 100, "frequency of the protection" }, { BLOCK_DYNAMIC_BASS, 4, 1, 0.3f, 1, "slope of the shelf" }, { BLOCK_DYNAMIC_BASS, 5, 20, 1, 500, "RMS time" },
    { BLOCK_DYNAMIC_BASS, 6, 40, 1, 2000, "release of the guard" }, { BLOCK_DYNAMIC_BASS, 7, 0, -24, 0, "ceiling" },
    { BLOCK_DYNAMIC_EQ, 0, 20, 1, 500, "RMS time" }, { BLOCK_ISF, 0, 3, 0, 12, "hysteresis" },
    { BLOCK_BASS_ENHANCER, 0, -90, -120, -40, "gate" }, { BLOCK_BASS_ENHANCER, 1, 40, 1, 2000, "fade after a pause" }, { BLOCK_BASS_ENHANCER, 2, 14, 0, 24, "largest raise" },
    { BLOCK_BASS_ENHANCER, 3, 0, -24, 12, "level of the harmonics" }, { BLOCK_BASS_ENHANCER, 4, 100, 10, 1000, "levelling, up" }, { BLOCK_BASS_ENHANCER, 5, 100, 10, 1000, "levelling, down" },
    { BLOCK_BASS_ENHANCER, 6, 40, 1, 2000, "release of the guard" }, { BLOCK_BASS_ENHANCER, 7, 0, -24, 0, "ceiling" },
    { BLOCK_LOUDNESS, 0, 2000, 200, 20000, "averaging time" }, { BLOCK_LOUDNESS, 1, -70, -90, -40, "gate" },
    { BLOCK_LEVELER, 0, -50, -80, -20, "gate" }, { BLOCK_LEVELER, 1, 4, 0, 20, "louder at once" }, { BLOCK_LEVELER, 2, 2, 0.5f, 20, "pause before another piece" },
    { BLOCK_LEVELER, 3, 3, 0.1f, 60, "speed up" }, { BLOCK_LEVELER, 4, 12, 0.1f, 100, "speed down" }, { BLOCK_LEVELER, 5, 0.5f, 0.1f, 60, "speed of the peak" },
    // Constants of the algorithms: the CLI warns before it changes one
    { BLOCK_COMPANDER, 4, 25, 1, 200, "time a peak is held" }, { BLOCK_DRC, 1, 25, 1, 200, "time a peak is held" }, { BLOCK_DYNAMIC_BASS, 8, 0.5f, 0.1f, 12, "distance of the thresholds" },
    { BLOCK_BASS_ENHANCER, 8, 500, 10, 10000, "average for the gate" }, { BLOCK_BASS_ENHANCER, 9, 21, 1, 1000, "time of the raise" }, { BLOCK_BASS_ENHANCER, 10, 10, 1, 1000, "time of a change" },
    { BLOCK_BASS_ENHANCER, 11, 1930, 100, 20000, "levelling, knee" }, { BLOCK_BASS_ENHANCER, 12, 0.125f, 0, 0.5f, "what stays below the corner" },
    { BLOCK_CROSSOVER, 0, 0.70711f, 0.3f, 4, "Q of LR4" }, { BLOCK_CROSSOVER, 1, 0.54120f, 0.3f, 4, "first Q of LR8" }, { BLOCK_CROSSOVER, 2, 1.30656f, 0.3f, 4, "second Q of LR8" },
    { BLOCK_STEREO_WIDTH, 0, 0.70711f, 0.3f, 2, "Q of the mono bass" }, { BLOCK_STEREO_WIDTH, 1, 75, 10, 90, "3D at 100 %" }, { BLOCK_STEREO_WIDTH, 2, 200, 20, 1000, "3D, lowest tones" },
    { BLOCK_STEREO_WIDTH, 3, 8.75f, 5, 12, "3D, radius of the head" },
    { BLOCK_LOUDNESS, 2, 27.5f, 10, 100, "corner, low" }, { BLOCK_LOUDNESS, 3, 133.5f, 50, 1000, "corner, middle" }, { BLOCK_LOUDNESS, 4, 8988, 2000, 16000, "corner, treble" }, { BLOCK_LOUDNESS, 5, 0.745f, 0.3f, 4, "Q of the treble" },
    { BLOCK_LOUDNESS, 6, 0.524f, 0.1f, 2, "dB for each phon" }, { BLOCK_LOUDNESS, 7, -0.648f, -12, 12, "offset of the meter" },
    { BLOCK_LOUDNESS, 8, 100, 0, 200, "part of the low gain" }, { BLOCK_LOUDNESS, 9, 100, 0, 200, "part of the middle gain" }, { BLOCK_LOUDNESS, 10, 100, 0, 200, "part of the treble gain" },
};
static void hidden() {
    int listed = 0, limits = 0, refused = 0, heard = 0;
    for (const Hidden& h : HIDDEN) {
        DspModule *a = make(h.type), *b = make(h.type);
        const auto value = [&] { float v = NAN; getHidden(*b, h.number, v); return v; };
        listed += value() == h.neutral;
        limits += setHidden(*b, h.number, -1e9f) && value() == h.lo && setHidden(*b, h.number, 1e9f) && value() == h.hi && setHidden(*b, h.number, h.neutral) && value() == h.neutral;
        refused += !setHidden(*b, h.number, NAN) && value() == h.neutral;
        // Settings with which every one of them has something to do, and one end of its range against the neutral value
        for (DspModule* m : { a, b }) {
            for (const Edit& e : edits(h.type)) e(*m);
            if (h.type == BLOCK_COMPANDER) { Compander& c = static_cast<Compander&>(*m); for (int k = 1; k < 5; k++) c.setKnee(k, false, 0, 0, 0); c.setMakeup(0); c.setKnee(0, true, -20, 0, 0); c.setRatioBelow(500); c.setRatioAbove(1000); c.setPregain(4096); }
            if (h.type == BLOCK_BASS_ENHANCER) { BassEnhancer& e = static_cast<BassEnhancer&>(*m); e.setStrength(100); e.setHighPass(60); }
            if (h.type == BLOCK_ISF) { IndexSelectableFilter& f = static_cast<IndexSelectableFilter&>(*m); f.setRmsWindowMs(10); f.setSlewMs(10); f.setLookahead(0); }     // down past thresholds within the test
            for (const Hidden& o : HIDDEN) if (o.type == h.type) setHidden(*m, o.number, o.neutral);
            if (h.type == BLOCK_BASS_ENHANCER && h.number == 6) setHidden(*m, 7, -12);        // the guard has something to do
            if ((h.type == BLOCK_COMPANDER && h.number == 4) || (h.type == BLOCK_DRC && h.number == 1)) setHidden(*m, h.number - 1, 1);        // only the exact level holds the peak
            if (h.type == BLOCK_COMPANDER && h.number == 4) static_cast<Compander*>(m)->setRms(false);
            if (h.type == BLOCK_DYNAMIC_BASS && h.number == 8) { DynamicBass& b = static_cast<DynamicBass&>(*m); b.setBoostFullThreshold(-3000); b.setNeutralThreshold(-2900); b.setClipFullThreshold(-2800); }
            if (h.type == BLOCK_CROSSOVER && h.number == 0) static_cast<Crossover*>(m)->setFilter(0, XOVER_LR24);
            if (h.type == BLOCK_CROSSOVER && h.number > 0) static_cast<Crossover*>(m)->setFilter(0, XOVER_LR48);
            if (h.type == BLOCK_LOUDNESS && h.number > 1) { Loudness& l = static_cast<Loudness&>(*m); l.setStrength(100); l.setFullScale(70); if (h.number == 6) { l.setMaxBoost(1); setHidden(*m, 0, 200); } }       // the largest boost is reached
            if (h.type == BLOCK_LEVELER) { Leveler& l = static_cast<Leveler&>(*m); l.setTime(1); l.setTarget(-20); if (h.number == 5) setHidden(*m, 3, 60); }        // the peaks are the limit, not the speed
            m->enable();
        }
        if (!sameSound(*a, *b)) continue;
        setHidden(*b, h.number, h.neutral == h.hi || (h.type == BLOCK_BASS_ENHANCER && (h.number == 2 || h.number == 11)) || (h.type == BLOCK_DYNAMIC_BASS && h.number == 1) || (h.type == BLOCK_LEVELER && (h.number == 1 || h.number == 2)) ? h.lo : h.hi);
        bool other = !sameSound(*a, *b);
        if (h.type == BLOCK_COMPANDER && h.number == 2) {           // only after a change
            static float x[2 * N], y[2 * N];
            for (int i = 0; i < 2 * N; i++) x[i] = y[i] = 0.1f;
            static_cast<Compander*>(a)->glideFrom(-20); static_cast<Compander*>(b)->glideFrom(-20);
            a->process(x, N); b->process(y, N); other = !other && memcmp(x, y, sizeof(x));
        }
        if (h.type == BLOCK_LEVELER && (h.number == 1 || h.number == 5)) {        // only for louder music after quiet one, and for a peak that is over
            static float x[2 * N], y[2 * N];
            for (DspModule* m : { a, b }) { static_cast<Leveler*>(m)->setTime(60); m->reset(); }
            for (int f = 0; f < 2100; f++) {
                for (int i = 0; i < 2 * N; i++) x[i] = y[i] = f ? (f < 1700 ? 0.03f : 0.3f) * (float)sin(0.04 * (f * N + i / 2)) : 0.9f;
                a->process(x, N); b->process(y, N); other |= memcmp(x, y, sizeof(x)) != 0;
            }
        }
        if (h.type == BLOCK_BASS_ENHANCER && h.number == 10) {      // only after a change
            static float x[2 * N], y[2 * N];
            for (int i = 0; i < 2 * N; i++) x[i] = y[i] = 0.1f * (float)sin(0.01 * (i / 2));
            static_cast<BassEnhancer*>(a)->setBalance(20); static_cast<BassEnhancer*>(b)->setBalance(20);
            a->process(x, N); b->process(y, N); other = !other && memcmp(x, y, sizeof(x));
        }
        if (other) heard++; else printf("      type %d, %s: does nothing\n", h.type, h.name);
        destroyBlock(a); destroyBlock(b);
    }
    const int all = sizeof(HIDDEN) / sizeof(Hidden);
    int more = 0; float v;
    for (uint8_t type : TYPES) { DspModule* m = make(type); int n = 0; while (getHidden(*m, n, v)) n++; for (const Hidden& h : HIDDEN) n -= h.type == type; more += n != 0 || setHidden(*m, 200, 1) || setHidden(*m, -1, 1); }
    check(listed == all && !more, "hidden parameters: these and no others, with their neutral values", listed);
    check(limits == all && refused == all, "hidden parameters: limited to their range", limits);
    check(heard == all, "hidden parameters: each one changes the sound", heard);

    // What they do
    const auto change = [](uint8_t type, int number, float to, std::vector<Edit> e, auto measure) {
        DspModule* m = make(type); for (const Edit& f : e) f(*m);
        const double was = measure(*m); setHidden(*m, number, to); const double is = measure(*m) - was; destroyBlock(m); return is;
    };
    const auto near = [](double is, double want, double off, const char* name) { check(fabs(is - want) <= off, name, (int)lround(is * 100)); };
    const auto sine = [](double hz, double db, double out = 0) { return [=](DspModule& m) { return gain(m, hz, db, out); }; };
    const std::vector<Edit> COMP = { EDIT(Compander, b.setThreshold(-40)), EDIT(Compander, b.setRatioAbove(100000)), EDIT(Compander, b.setRatioBelow(500)), EDIT(Compander, b.setAttackTime(0.01f)), EDIT(Compander, b.setReleaseTime(5000)) };
    near(change(BLOCK_COMPANDER, 1, 10, COMP, sine(1000, -10)), 20, 0.4, "compander: reduction limited to 10 dB instead of 30, 0.01 dB");
    near(change(BLOCK_COMPANDER, 0, 6, COMP, sine(1000, -70)), -18, 0.4, "compander: gain limited to 6 dB instead of 24");
    near(change(BLOCK_EXCITER, 1, 180, { EDIT(Exciter, b.setCutoffFreq(500)), EDIT(Exciter, b.setWet(100)) }, sine(8000, -50)), 20 * log10((1 + 1.5 * 1.8) / (1 + 1.5 * 0.9)), 0.1, "exciter: twice the drive");
    const std::vector<Edit> BASS = { EDIT(DynamicBass, b.setCutoffFreq(100)), EDIT(DynamicBass, b.setGainBoost(1000)) }, LOUD = { EDIT(DynamicBass, b.setCutoffFreq(100)), EDIT(DynamicBass, b.setBoostFullThreshold(-6000)), EDIT(DynamicBass, b.setNeutralThreshold(-5500)), EDIT(DynamicBass, b.setClipFullThreshold(-5000)), EDIT(DynamicBass, b.setGainBoost(1000)) };
    const std::vector<Edit> PUNCH = { BASS[0], BASS[1], EDIT(DynamicBass, b.setEnhanced(true)) };
    near(change(BLOCK_DYNAMIC_BASS, 0, 30, BASS, sine(60, -50)), -6, 0.1, "dynamic bass: quiet zone 30 % of the boost instead of 90");
    near(change(BLOCK_DYNAMIC_BASS, 1, 4, BASS, sine(60, -50)), -5, 0.1, "dynamic bass: quiet zone at most 4 dB instead of 9");
    near(change(BLOCK_DYNAMIC_BASS, 2, 100, PUNCH, sine(100, -50)), 6.5, 0.1, "dynamic bass: punch 100 % of the boost instead of 35");
    { const double at35 = change(BLOCK_DYNAMIC_BASS, 3, 80, LOUD, sine(35, -30)), at80 = change(BLOCK_DYNAMIC_BASS, 3, 80, LOUD, sine(80, -30)); check(at35 > 2 && at80 < -2, "dynamic bass: the protection moves up from 35 to 80 Hz", (int)lround(at80 * 100)); }
    near(change(BLOCK_BASS_ENHANCER, 3, -6, {}, sine(80, -50, 160)), -6, 0.05, "bass enhancer: harmonics 6 dB lower");
    near(change(BLOCK_BASS_ENHANCER, 2, 8, {}, sine(80, -50, 160)), -6, 0.05, "bass enhancer: raised by 6 dB less");
    { const auto quiet = [&](float gate) { DspModule* m = make(BLOCK_BASS_ENHANCER); setHidden(*m, 0, gate); const double a = gain(*m, 80, -62, 160), b = gain(*m, 80, -70, 160); return a > 0 && b < -40; };
      check(quiet(-70) && !quiet(-90), "bass enhancer: another gate"); }
    for (uint8_t type : { BLOCK_DYNAMIC_BASS, BLOCK_BASS_ENHANCER }) {
        DspModule* m = make(type);
        if (type == BLOCK_DYNAMIC_BASS) static_cast<DynamicBass*>(m)->setGainBoost(1500); else static_cast<BassEnhancer*>(m)->setStrength(100);
        float before = 0, after = 0; gain(*m, 70, -8, 0, &before); setHidden(*m, 7, -6); gain(*m, 70, -8, 0, &after);
        check(before > 0.9f && before <= 0.9951f && after > 0.45f && after <= 0.4988f, type == BLOCK_DYNAMIC_BASS ? "dynamic bass: nothing raised above a ceiling of -6 dB, 0.001" : "bass enhancer: nothing raised above a ceiling of -6 dB, 0.001", (int)lround(after * 1000));
    }
    // Constants of the algorithms
    const auto level = [](Compander& c) { return c.getGainDb(); };
    const std::vector<Edit> RIPPLE = { EDIT(Compander, b.setThreshold(-40)), EDIT(Compander, b.setRatioAbove(100000)), EDIT(Compander, b.setAttackTime(0.01f)), EDIT(Compander, b.setReleaseTime(50)), EDIT(Compander, b.setMakeup(0)), [](DspModule& m) { setHidden(m, 3, 1); } };
    const auto ripple = [&](DspModule& m) {         // of the gain while a sine of 30 Hz plays, dB
        static float x[2 * N]; m.setScratchpad(&g_pad); m.enable(); m.reset();
        float lo = 1e9f, hi = -1e9f;
        for (int t = 0; t < RATE; t += N) { for (int i = 0; i < N; i++) x[2 * i] = x[2 * i + 1] = 0.5f * (float)sin(2 * M_PI * 30 * (t + i) / RATE); m.process(x, N); if (t > RATE / 2) { const float g = level(static_cast<Compander&>(m)); lo = std::min(lo, g); hi = std::max(hi, g); } }
        return (double)(hi - lo); };
    { DspModule* m = make(BLOCK_COMPANDER); for (const Edit& e : RIPPLE) e(*m); const double usual = ripple(*m); setHidden(*m, 4, 1); const double early = ripple(*m); destroyBlock(m);
      check(usual < 0.05 && early > 1, "compander: with a peak held for 1 ms the gain follows the wave, 0.01 dB", (int)lround(early * 100)); }
    const std::vector<Edit> LR4 = { EDIT(Crossover, b.setFreq(0, 200)) }, LR8 = { LR4[0], EDIT(Crossover, b.setFilter(0, XOVER_LR48)) };
    near(change(BLOCK_CROSSOVER, 0, 1, LR4, sine(200, -20)), 6.02, 0.05, "crossover: Q 1 in place of 0.707, twice, at the corner of LR4");
    near(change(BLOCK_CROSSOVER, 2, 0.65328f, LR8, sine(200, -20)), -12.04, 0.05, "crossover: half of the second Q, twice, at the corner of LR8");
    near(change(BLOCK_CROSSOVER, 1, 1, LR4, sine(200, -20)), 0, 0, "crossover: those of LR8 are not in LR4");
    const std::vector<Edit> SOFT = { EDIT(Loudness, b.setFullScale(80)), EDIT(Loudness, b.setMaxBoost(20)), [](DspModule& m) { setHidden(m, 0, 200); } };       // at the level now within the three seconds
    { DspModule* m = make(BLOCK_LOUDNESS); for (const Edit& e : SOFT) e(*m); Loudness& l = static_cast<Loudness&>(*m); gain(*m, 1000, -20); const float was = l.getMomentary(), boost = l.getBoostDb(); setHidden(*m, 7, 5.352f); gain(*m, 1000, -20);
      check(fabsf(l.getMomentary() - was - 6) < 0.01f && fabsf(l.getBoostDb() - boost + 6 * 0.524f) < 0.1f, "loudness: another offset moves the meter and what is added", (int)lroundf((l.getMomentary() - was) * 100)); destroyBlock(m); }
    { DspModule* m = make(BLOCK_LOUDNESS); for (const Edit& e : SOFT) e(*m); for (int i : { 8, 9, 10 }) setHidden(*m, i, 0); near(gain(*m, 30, -20), 0, 0.001, "loudness: nothing is left with all gains at 0 %"); setHidden(*m, 8, 100); const double low = gain(*m, 30, -20), high = gain(*m, 8000, -20); check(low > 2 && fabs(high) < 0.05, "loudness: only the low gain", (int)lround(low * 100)); destroyBlock(m); }
    { const auto below = [&](float floor) { DspModule* m = make(BLOCK_BASS_ENHANCER); setHidden(*m, 12, floor); static_cast<BassEnhancer*>(m)->setStrength(0); static_cast<BassEnhancer*>(m)->setHighPass(200); const double is = gain(*m, 20, -20); destroyBlock(m); return is; };
      check(below(0.5f) - below(0.125f) > 6, "bass enhancer: more is left far below the corner", (int)lround((below(0.5f) - below(0.125f)) * 100)); }

    // A crossover that plays changes over like for another slope: no jump
    { static float x[2 * N], y[2 * N]; DspModule *a = make(BLOCK_CROSSOVER), *b = make(BLOCK_CROSSOVER); float most = 0, last = 0; bool later = false;
      for (DspModule* m : { a, b }) { m->part(0)->setScratchpad(&g_pad); LR4[0](*m); }
      for (int f = 0; f < 80; f++) { if (f == 40) setHidden(*b, 0, 3); for (int i = 0; i < N; i++) x[2 * i] = x[2 * i + 1] = y[2 * i] = y[2 * i + 1] = 0.5f * (float)sin(2 * M_PI * 150 * (f * N + i) / RATE); a->part(0)->process(x, N); b->part(0)->process(y, N);
          for (int i = 0; i < N; i++) { most = std::max(most, fabsf(y[2 * i] - last)); last = y[2 * i]; } if (f > 45) later |= memcmp(x, y, sizeof(x)) != 0; }
      check(later && most < 0.03f, "crossover: another Q while it plays, largest step in 1e-3", (int)lroundf(most * 1000)); destroyBlock(a); destroyBlock(b); }

    // init() for another sample rate keeps them, as it keeps the lookahead
    DspModule* m = make(BLOCK_BASS_ENHANCER); setHidden(*m, 0, -70); m->init(48000, 2); getHidden(*m, 0, v); check(v == -70, "hidden parameters: kept at a new sample rate", (int)v);
}

// Biquad or state-variable filters: another calculation of the same sound, and a change while it plays is not heard
static void forms() {
    int has = 0, bits = 0, back = 0; float apart = 0, click = 0;
    for (uint8_t type : TYPES) {
        DspModule *a = make(type), *b = make(type), *c = make(type);
        for (DspModule* m : { a, b, c }) {
            for (const Edit& e : edits(type)) e(*m);
            if (type == BLOCK_LEVELER) setHidden(*m, 4, 100);          // at the gain it wants within this time, which its filters decide
            m->setFilterForm(m == b ? FILTER_SVF : FILTER_BIQUAD);
            m->part(0)->setScratchpad(&g_pad); m->enable(); m->reset();
        }
        has += a->hasFilters() == filters(type) && b->filterForm() == (filters(type) ? FILTER_SVF : FILTER_BIQUAD);
        static float x[2 * N], y[2 * N], z[2 * N];
        uint32_t s = 1; double t = 0; float most = 0, step = 0; bool differs = false, same = true;
        for (int f = 0; f < 120; f++) {
            // The level goes up and down: the ISF is on its way from one preset to the next at some of the changes
            const float level = f % 40 < 20 ? 0.5f : 0.05f;
            if (f == 60) c->setFilterForm(FILTER_SVF);
            if (f == 85) c->setFilterForm(FILTER_BIQUAD);
            for (int i = 0; i < 2 * N; i++) {
                s = s * 1664525u + 1013904223u;
                x[i] = y[i] = z[i] = level * (0.2f * ((float)(s >> 16) / 65535.0f - 0.5f) + 0.6f * (float)sin(2 * M_PI * 45 * t));
                if (i & 1) t += 1.0 / RATE;
            }
            a->part(0)->process(x, N); b->part(0)->process(y, N); c->part(0)->process(z, N);
            differs |= memcmp(x, y, sizeof(x)) != 0;
            same &= f >= 60 || !memcmp(x, z, sizeof(x));
            for (int i = 0; i < 2 * N; i++) { most = std::max(most, fabsf(x[i] - y[i])); step = std::max(step, fabsf(x[i] - z[i])); }
        }
        // The 20 Hz high-pass of the EQ: as a biquad in float32 it is 1 % off at 45 Hz, that is all of the difference there. The
        // Bass Enhancer has such a high-pass, too, behind up to 24 dB of gain (its clicks: test_bassenh.cpp)
        if (type == BLOCK_BASS_ENHANCER && most < 2e-2f && step < 2e-2f) most = step = 0;
        if (most > 5e-3f || step > 2e-3f) printf("      type %d: %g apart, %g when changed\n", type, most, step);
        apart = std::max(apart, most); click = std::max(click, step);
        bits += differs == filters(type) && same;
        const Bytes r = rec(*b); setTo(*b, Bytes()); back += b->filterForm() == FILTER_BIQUAD && (r[2] >> 1) == filters(type);
        for (DspModule* m : { a, b, c }) destroyBlock(m);
    }
    check(has == sizeof(TYPES), "form of the filters: every effect that has some", has);
    check(bits == sizeof(TYPES), "form of the filters: used by all of them", bits);
    check(apart <= 5e-3f, "form of the filters: the same sound, largest difference in 1e-6", (int)(apart * 1e6f));
    check(click <= 2e-3f, "form of the filters: changed while it plays, largest difference in 1e-6", (int)(click * 1e6f));
    check(back == sizeof(TYPES), "form of the filters: in the record, biquad without one", back);

    // What was never used gets the form too: an ISF preset or a filter that is switched on later
    DspModule* m = make(BLOCK_ISF); IndexSelectableFilter& f = static_cast<IndexSelectableFilter&>(*m);
    m->setFilterForm(FILTER_SVF);
    for (int i = 0; i < 10; i++) isfPreset(f, i, -90 + 8 * i, 0);
    int svf = 0; for (int i = 0; i < 10; i++) svf += f.getPreset(i).filters.filterForm() == FILTER_SVF;
    m->init(48000, 2);
    for (int i = 0; i < 10; i++) svf += f.getPreset(i).filters.filterForm() == FILTER_SVF;
    check(svf == 20 && m->filterForm() == FILTER_SVF, "form of the filters: all ISF presets, also after a new sample rate", svf);
    destroyBlock(m);
}

int main() {
    heap();
    records();
    hidden();
    forms();
    factory();
    return fails ? 1 : 0;
}

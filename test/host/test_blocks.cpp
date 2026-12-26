// Effect blocks on the heap and their parameters as bytes (dsp_blocks.h): a block made from a record must sound exactly like
// the one the record was taken from, for every parameter of every effect.
#include <Arduino.h>
#include <functional>
#include <new>
#include <vector>
#include "effects/dsp_blocks.h"
#include "effects/dsp_pipeline.h"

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
static void isfPreset(IndexSelectableFilter& f, int i, float threshold, float pregain) {
    ISFPreset p;
    p.thresholdDb = (int16_t)(threshold * 256);
    p.filters.setPregain((int16_t)(pregain * 256));
    p.filters.setBand(i % 10, band(EQ_FILTER_TYPE_PEAKING, 300 + 100 * i, 1.0f, 4.0f));
    f.setPreset(i, p);
}

// One call of every setter
static std::vector<Edit> edits(uint8_t type) {
    std::vector<Edit> e;
    switch (type) {
        case BLOCK_VOLUME: e = { EDIT(VolumeControl, b.setGainDb(-1000)), EDIT(VolumeControl, b.setMute(true)), EDIT(VolumeControl, b.setMono(true)), EDIT(VolumeControl, b.setInvert(true)) }; break;
        case BLOCK_EQ: e = { EDIT(ParametricEQ, b.setPregain(-700)), EDIT(ParametricEQ, b.setBand(0, band(EQ_FILTER_TYPE_LOW_SHELF, 90, 0.8f, 5))),
                             EDIT(ParametricEQ, b.setBand(9, band(EQ_FILTER_TYPE_HIGH_PASS, 20, 0.7f, 0))), EDIT(ParametricEQ, b.setBand(4, band(EQ_FILTER_TYPE_PEAKING, 1000, 0.7071f, 0))) }; break;
        case BLOCK_COMPANDER: e = { EDIT(Compander, b.setThreshold(-31.5f)), EDIT(Compander, b.setRatioBelow(80)), EDIT(Compander, b.setRatioAbove(733)), EDIT(Compander, b.setAttackTime(3)),
                                    EDIT(Compander, b.setReleaseTime(77)), EDIT(Compander, b.setPregain(5000)), EDIT(Compander, b.setLookahead(2.35f)) }; break;
        case BLOCK_EXCITER: e = { EDIT(Exciter, b.setCutoffFreq(4100)), EDIT(Exciter, b.setDry(71)), EDIT(Exciter, b.setWet(44)) }; break;
        case BLOCK_DYNAMIC_BASS: e = { EDIT(DynamicBass, b.setCutoffFreq(95)), EDIT(DynamicBass, b.setGainBoost(840)), EDIT(DynamicBass, b.setEnhanced(true)), EDIT(DynamicBass, b.setBoostFullThreshold(-3100)),
                                       EDIT(DynamicBass, b.setNeutralThreshold(-1900)), EDIT(DynamicBass, b.setClipFullThreshold(-500)), EDIT(DynamicBass, b.setClipAttack(9)),
                                       EDIT(DynamicBass, b.setClipRelease(140)), EDIT(DynamicBass, b.setLookahead(4.05f)) }; break;
        case BLOCK_VIRTUAL_BASS: e = { EDIT(VirtualBass, b.setCrossoverFreq(120)), EDIT(VirtualBass, b.setIntensity(85)), EDIT(VirtualBass, b.setEvenMix(20)), EDIT(VirtualBass, b.setHarmonicGain(-350)),
                                       EDIT(VirtualBass, b.setFundamentalCut(60)) }; break;
        case BLOCK_DYNAMIC_EQ: e = { EDIT(DynamicEQ, b.setLowEnergyThreshold(-4500)), EDIT(DynamicEQ, b.setNormalEnergyThreshold(-2500)), EDIT(DynamicEQ, b.setHighEnergyThreshold(-900)), EDIT(DynamicEQ, b.setAttackTime(21)),
                                     EDIT(DynamicEQ, b.setReleaseTime(310)), EDIT(DynamicEQ, b.setLookahead(1.25f)), EDIT(DynamicEQ, b.getEqLow().setPregain(300)), EDIT(DynamicEQ, b.getEqHigh().setPregain(-300)),
                                     EDIT(DynamicEQ, b.getEqLow().setBand(2, band(EQ_FILTER_TYPE_PEAKING, 500, 1, 6))), EDIT(DynamicEQ, b.getEqHigh().setBand(9, band(EQ_FILTER_TYPE_HIGH_SHELF, 5000, 0.7f, -6))) }; break;
        case BLOCK_ISF: e = { EDIT(IndexSelectableFilter, b.setRmsWindowMs(120)), EDIT(IndexSelectableFilter, b.setSlewMs(90)), EDIT(IndexSelectableFilter, b.setLookahead(3.15f)), EDIT(IndexSelectableFilter, isfPreset(b, 0, -90, 1)),
                              EDIT(IndexSelectableFilter, isfPreset(b, 3, -40, 0)), EDIT(IndexSelectableFilter, isfPreset(b, 9, -20, -2)) }; break;
        case BLOCK_LEFTRIGHT_EQ: e = { EDIT(LeftRightEQ, b.getEqLeft().setPregain(200)), EDIT(LeftRightEQ, b.getEqRight().setPregain(-200)), EDIT(LeftRightEQ, b.setEqLeft(0, band(EQ_FILTER_TYPE_PEAKING, 700, 2, 3))),
                                       EDIT(LeftRightEQ, b.setEqRight(9, band(EQ_FILTER_TYPE_PEAKING, 2700, 2, -3))) }; break;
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
    return e;
}

static Bytes rec(DspModule& m) { Bytes r(BLOCK_RECORD_MAX); r.resize(packBlock(m, r.data(), r.size())); return r; }
static void  setTo(DspModule& m, const Bytes& r) { applyBlock(m, r.data(), r.size()); }
static DspModule* make(uint8_t type, uint8_t id = 0x20) { return createBlock(type, id, RATE); }

// Both from a clean state through the same noise: same samples?
static SharedScratchpad g_pad;
static bool sameSound(DspModule& a, DspModule& b) {
    static float x[2 * N], y[2 * N];
    a.setScratchpad(&g_pad); b.setScratchpad(&g_pad);
    a.reset(); b.reset();
    uint32_t s = 1;
    double t = 0;
    for (int f = 0; f < 60; f++) {
        const float level = f < 20 ? 0.6f : f < 40 ? 0.01f : 0.3f;
        for (int i = 0; i < 2 * N; i++) {
            s = s * 1664525u + 1013904223u;
            x[i] = y[i] = level * ((float)(s >> 16) / 65535.0f - 0.5f + 0.5f * (float)sin(2 * M_PI * 70 * t));
            if (i & 1) t += 1.0 / RATE;
        }
        a.process(x, N); b.process(y, N);
        if (memcmp(x, y, sizeof(x))) return false;
    }
    return true;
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
        case BLOCK_VIRTUAL_BASS: return builtin<VirtualBass>(id);
        case BLOCK_DYNAMIC_EQ:   return builtin<DynamicEQ>(id);
        case BLOCK_ISF:          return builtin<IndexSelectableFilter>(id);
        case BLOCK_LEFTRIGHT_EQ: return builtin<LeftRightEQ>(id);
        default:                 return builtin<DRC>(id);
    }
}

static void heap() {
    const HostHeap base = g_heap;
    int bad = 0;
    std::vector<DspModule*> all;
    for (uint8_t type = 1; type < BLOCK_TYPES; type++) {
        DspModule* m = make(type, 0x30 + type);
        if (!m || m->getBlockType() != type || m->getModuleId() != 0x30 + type || m->isEnabled() != (type == BLOCK_VOLUME)) bad++;
        all.push_back(m);
    }
    check(!bad && g_heap.blocks > base.blocks, "every type can be created: right type and ID, only volume is on", bad);
    for (DspModule* m : all) destroyBlock(m);
    check(g_heap.blocks == base.blocks && g_heap.bytes == base.bytes, "and gives all its memory back", (int)(g_heap.bytes - base.bytes));
    check(!make(0) && !make(BLOCK_TYPES) && g_heap.blocks == base.blocks, "unknown type: no block");
    bad = 0;
    for (uint8_t type = 1; type < BLOCK_TYPES; type++) {
        g_heap.internalFree = BLOCK_HEAP_RESERVE; if (make(type)) bad++;
        g_heap.internalFree = 20; if (make(type)) bad++;
        g_heap.internalFree = base.internalFree;
    }
    check(!bad && g_heap.blocks == base.blocks, "too little internal RAM left: no block, nothing lost", bad);
}

static void records() {
    int missing = 0, changed = 0, sound = 0, twice = 0, left = 0, longer = 0, n = 0, size = 0;
    for (uint8_t type = 1; type < BLOCK_TYPES; type++) {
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
            Bytes off = r; off[2] &= ~1;
            if (r.empty() || (i < list.size() && Bytes(off.begin() + 3, off.end()) == Bytes(r0.begin() + 3, r0.end()))) { missing++; printf("      type %d, edit %d is not in the record\n", type, (int)i); }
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
        if (type == BLOCK_VIRTUAL_BASS) { VirtualBass& b = static_cast<VirtualBass&>(*m); is(b.getCrossoverFreq() == 90 && b.getIntensity() == 60 && b.getEvenMix() == 50 && b.getHarmonicGain() == 0 && b.getFundamentalCut() == 0, "Virtual Bass"); }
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

int main() {
    heap();
    records();
    factory();
    return fails ? 1 : 0;
}

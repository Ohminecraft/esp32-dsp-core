/** @file preset_v20.cpp — see preset_v20.h */
#include "preset_v20.h"
#include <new>
#include <stddef.h>
#include <string.h>
#include "../../effects/dsp_blocks.h"

// ── The structs as they lie in the flash of the boards: never change them ───────────────────────────────────────────────
struct ISFBandData {
    uint8_t  enabled;
    uint8_t  type;
    uint16_t f0;
    int16_t  gain;               // Q8.8
    uint16_t Q;                  // Q6.10
};
struct ISFPresetData {
    int16_t     thresholdDb;     // Q8.8
    int16_t     pregainDb;       // Q8.8
    uint8_t     _pad;
    ISFBandData bands[MAX_EQ_BANDS];
};
struct ISFInstanceData {
    uint8_t       numPresets;
    uint8_t       _pad[1];
    int16_t       rmsMs;
    int16_t       slewMs;        // per index step
    int16_t       lookaheadMs10; // ms x 10
    int16_t       _pad2[1];
    ISFPresetData presets[ISF_MAX_PRESETS];
};

struct PresetData {
    uint16_t en_mask;            // bits: see DspPipeline::getEnableMask()
    int16_t  vol_db;             // Post Gain
    int16_t  pre_vol_db;
    int8_t   vol_mono;
    int8_t   pre_vol_mono;

    int16_t        preeq_pregainq88;
    EQFilterParams preeq_bands[3];

    float   cp_thresholdDb;
    int32_t cp_ratioBelow, cp_ratioAbove;
    int32_t cp_attackMs, cp_releaseMs, cp_pregainQ412;
    int32_t cp_lookaheadMs10;

    int32_t ex_cutoffFreq, ex_dry, ex_wet;

    int32_t db_cutoffFreq, db_gainBoost, db_enhanced;
    int32_t db_boostfullthreshold, db_neutralthreshold;
    int32_t db_clipfullthreshold, db_clipattack, db_cliprelease;
    int32_t db_lookaheadMs10;

    int32_t drc_mode, drc_crossoverflttype, drc_crossoverfreq[2], drc_Q[2];
    int32_t drc_thresholdDb[4], drc_ratio[4], drc_attackMs[4], drc_releaseMs[4], drc_pregain[4];   // dB x 100
    int32_t drc_lookaheadMs[4];

    int16_t        eq1_pregain_q88;
    EQFilterParams eq1_bands[MAX_EQ_BANDS];
    int16_t        eq2_pregain_q88;
    EQFilterParams eq2_bands[MAX_EQ_BANDS];

    int32_t deq_lowThresh, deq_normThresh, deq_highThresh;
    int32_t deq_attackMs, deq_releaseMs;
    int32_t deq_lookaheadMs10;
    int16_t deq_low_pregain_q88;
    EQFilterParams deq_low_bands[MAX_EQ_BANDS];
    int16_t deq_high_pregain_q88;
    EQFilterParams deq_high_bands[MAX_EQ_BANDS];

    int16_t        eql_pregain_q88;
    EQFilterParams eql_bands[MAX_EQ_BANDS];
    int16_t        eqr_pregain_q88;
    EQFilterParams eqr_bands[MAX_EQ_BANDS];

    ISFInstanceData isf1;
    ISFInstanceData isf2;

    int32_t vb_xoverHz, vb_intensity, vb_evenMix, vb_gainDb100, vb_fundCutHz;

    uint8_t valid;
};
static_assert(sizeof(PresetData) == 2636, "layout of the stored slots");

struct SubPresetData {
    uint8_t  en_mask;            // bits: see DspPipeline::getSubEnableMask()
    uint8_t  mute;
    int16_t  gain_db_q88;

    int32_t db_cutoffFreq, db_gainBoost, db_enhanced;
    int32_t db_boostfullthreshold, db_neutralthreshold;
    int32_t db_clipfullthreshold, db_clipattack, db_cliprelease;
    int32_t db_lookaheadMs10;

    int16_t        eq_pregain_q88;
    EQFilterParams eq_bands[MAX_EQ_BANDS];

    int32_t deq_lowThresh, deq_normThresh, deq_highThresh;
    int32_t deq_attackMs, deq_releaseMs;
    int32_t deq_lookaheadMs10;
    int16_t deq_low_pregain_q88;
    EQFilterParams deq_low_bands[MAX_EQ_BANDS];
    int16_t deq_high_pregain_q88;
    EQFilterParams deq_high_bands[MAX_EQ_BANDS];

    int32_t drc_mode, drc_crossoverflttype, drc_crossoverfreq[2], drc_Q[2];
    int32_t drc_thresholdDb[4], drc_ratio[4], drc_attackMs[4], drc_releaseMs[4], drc_pregain[4];
    int32_t drc_lookaheadMs[4];

    int32_t vb_xoverHz, vb_intensity, vb_evenMix, vb_gainDb100, vb_fundCutHz;

    uint8_t invert;              // the slots of v19 end before it
};
static_assert(sizeof(SubPresetData) == 516, "layout of the stored slots");

// ── Block records with the numbers of the structs. Order of the values: BlockParams in dsp_blocks.cpp ─────────────────────
struct RecordList {
    uint8_t *p, *rec = nullptr;
    explicit RecordList(uint8_t* out) : p(out) {}

    template <class T> void put(T v) { memcpy(p, &v, sizeof(T)); p += sizeof(T); }
    template <class... T> void i32(T... v) { (put<int32_t>(v), ...); }
    void open(uint8_t id, bool on) {
        rec = p;
        const uint8_t h[BLOCK_RECORD_HEADER] = { id, builtinType(id), (uint8_t)(on ? 1 : 0), 0, 0, 0 };
        memcpy(p, h, sizeof(h));
        p += sizeof(h);
    }
    void items(int n, int size) {               // after the head
        rec[3] = (uint8_t)(p - rec - BLOCK_RECORD_HEADER);
        rec[4] = (uint8_t)n;
        rec[5] = (uint8_t)size;
    }
    template <class B> void band(const B& b) {
        put<uint8_t>(b.enabled != 0); put<uint8_t>((uint8_t)b.type); put<uint16_t>(b.f0); put<int16_t>(b.gain); put<int16_t>((int16_t)b.Q);
    }

    void volume(uint8_t id, bool on, int16_t gain, bool mute, bool mono, bool invert) {
        open(id, on); put(gain); put<uint8_t>((mute ? 1 : 0) | (mono ? 2 : 0) | (invert ? 4 : 0)); items(0, 0);
    }
    void eq(uint8_t id, bool on, int16_t pregain, const EQFilterParams* b, int n) {
        open(id, on); put(pregain); items(n, 8);
        for (int i = 0; i < n; i++) band(b[i]);
    }
    template <class S> void dynamicBass(uint8_t id, bool on, const S& s) {
        open(id, on);
        i32(s.db_cutoffFreq, s.db_gainBoost, s.db_enhanced, s.db_boostfullthreshold, s.db_neutralthreshold,
            s.db_clipfullthreshold, s.db_clipattack, s.db_cliprelease);
        put((float)s.db_lookaheadMs10 / 10.0f);
        items(0, 0);
    }
    template <class S> void virtualBass(uint8_t id, bool on, const S& s) {
        open(id, on); i32(s.vb_xoverHz, s.vb_intensity, s.vb_evenMix, s.vb_gainDb100, s.vb_fundCutHz); items(0, 0);
    }
    template <class S> void dynamicEq(uint8_t id, bool on, const S& s) {
        open(id, on);
        i32(s.deq_lowThresh, s.deq_normThresh, s.deq_highThresh, s.deq_attackMs, s.deq_releaseMs);
        put((float)s.deq_lookaheadMs10 / 10.0f);
        put(s.deq_low_pregain_q88); put(s.deq_high_pregain_q88);
        items(MAX_EQ_BANDS, 16);
        for (int i = 0; i < MAX_EQ_BANDS; i++) { band(s.deq_low_bands[i]); band(s.deq_high_bands[i]); }
    }
    template <class S> void drc(uint8_t id, bool on, const S& s) {
        open(id, on);
        i32(s.drc_mode, s.drc_crossoverflttype, s.drc_crossoverfreq[0], s.drc_crossoverfreq[1], s.drc_Q[0], s.drc_Q[1]);
        items(4, 24);
        for (int i = 0; i < 4; i++) {
            put((float)s.drc_thresholdDb[i] / 100.0f);
            i32(s.drc_ratio[i], s.drc_attackMs[i], s.drc_releaseMs[i]);
            put((float)s.drc_pregain[i] / 100.0f);
            put((float)s.drc_lookaheadMs[i]);
        }
    }
    void isf(uint8_t id, bool on, const ISFInstanceData& s) {
        const int n = s.numPresets < ISF_MAX_PRESETS ? s.numPresets : ISF_MAX_PRESETS;
        open(id, on);
        i32(s.rmsMs > 0 ? s.rmsMs : ISF_DEFAULT_RMS_MS, s.slewMs > 0 ? s.slewMs : ISF_DEFAULT_SLEW_MS);
        put((float)s.lookaheadMs10 / 10.0f);
        items(n, 4 + 8 * MAX_EQ_BANDS);
        for (int i = 0; i < n; i++) {
            put(s.presets[i].thresholdDb); put(s.presets[i].pregainDb);
            for (const ISFBandData& b : s.presets[i].bands) band(b);
        }
    }
};
static const size_t RECORDS_MAX = 4 * (BLOCK_RECORD_HEADER + 3)                             // volumes
                                + (BLOCK_RECORD_HEADER + 2 + 3 * 8) + 3 * (BLOCK_RECORD_HEADER + 2 + 80)    // Pre EQ, EQ 1, EQ 2, Sub EQ
                                + (BLOCK_RECORD_HEADER + 28) + (BLOCK_RECORD_HEADER + 12)   // Compander, Exciter
                                + 2 * (BLOCK_RECORD_HEADER + 36) + 2 * (BLOCK_RECORD_HEADER + 20)           // Dynamic Bass, Virtual Bass
                                + 2 * (BLOCK_RECORD_HEADER + 28 + 160) + (BLOCK_RECORD_HEADER + 4 + 160)    // Dynamic EQ, Left/Right EQ
                                + 2 * (BLOCK_RECORD_HEADER + 24 + 96) + 2 * BLOCK_RECORD_MAX;               // DRC, ISF

// ── Slots ───────────────────────────────────────────────────────────────────────────────────────────────────────────────
static size_t get(nvs_handle_t h, const char* key, void* out, size_t cap) {
    size_t len = cap;
    return nvs_get_blob(h, key, out, &len) == ESP_OK ? len : 0;
}

bool savedByV20(nvs_handle_t slot) {
    size_t len = 0;
    for (const char* key : { "graph", "order", "sub" })
        if (nvs_get_blob(slot, key, nullptr, &len) == ESP_OK) return true;
    return false;
}

static void readGraph(nvs_handle_t slot, const DspPipeline& pipeline, DspGraph& g) {
    uint8_t blob[GRAPH_BLOB_MAX];
    const size_t size = get(slot, "graph", blob, sizeof(blob));
    bool use = size && graphUnpack(blob, size, g);

    // Chain orders next to the drawing: it is two plain chains. When the two differ, v20 saved the slot last.
    uint8_t ord[2][16], have[GRAPH_MAX_MODULES];
    const size_t n[2] = { get(slot, "order", ord[0], sizeof(ord[0])), get(slot, "suborder", ord[1], sizeof(ord[1])) };
    for (int sub = 0; sub < 2; sub++)
        if (n[sub] && use) use = pipeline.getOrder(g, sub, have) == n[sub] && memcmp(have, ord[sub], n[sub]) == 0;
    if (use) return;

    // There the sub always left the main chain after two blocks: MM Param Gain and Pre EQ
    pipeline.factoryGraph(g, savedByV20(slot) ? 2 : DspPipeline::CHAIN_FIXED_HEAD);
    for (int sub = 0; sub < 2; sub++)
        if (n[sub]) pipeline.setOrder(g, sub, ord[sub], n[sub]);        // a list that does not fit leaves the factory order
}

int readV20(nvs_handle_t slot, const DspPipeline& pipeline, DspGraph& g, std::unique_ptr<uint8_t[]>& records) {
    std::unique_ptr<PresetData> d(new (std::nothrow) PresetData);
    if (!d) return -1;
    if (get(slot, "blob", d.get(), sizeof(PresetData)) != sizeof(PresetData) || !d->valid) return 0;
    records.reset(new (std::nothrow) uint8_t[RECORDS_MAX]);
#ifdef USING_SUB_OUT
    std::unique_ptr<SubPresetData> s(new (std::nothrow) SubPresetData);
    if (!s) return -1;
#endif
    if (!records) return -1;
    readGraph(slot, pipeline, g);

    RecordList r(records.get());
    const auto on = [&](int bit) { return (d->en_mask >> bit & 1) != 0; };
    r.open(MODULE_ID_MMPARAM_GAIN, on(0)); r.items(0, 0);
    r.eq(MODULE_ID_PRE_EQ, on(1), d->preeq_pregainq88, d->preeq_bands, 3);
    r.volume(MODULE_ID_PRE_GAIN, on(2), d->pre_vol_db, false, d->pre_vol_mono != 0, false);
    r.volume(MODULE_ID_POST_GAIN, on(13), d->vol_db, false, d->vol_mono != 0, false);
    r.open(MODULE_ID_COMPANDER, on(3));
    r.put(d->cp_thresholdDb);
    r.i32(d->cp_ratioBelow, d->cp_ratioAbove, d->cp_attackMs, d->cp_releaseMs, d->cp_pregainQ412);
    r.put((float)d->cp_lookaheadMs10 / 10.0f);
    r.items(0, 0);
    r.open(MODULE_ID_EXCITER, on(4)); r.i32(d->ex_cutoffFreq, d->ex_dry, d->ex_wet); r.items(0, 0);
    r.dynamicBass(MODULE_ID_DYNAMIC_BASS, on(5), *d);
    r.virtualBass(MODULE_ID_VIRTUAL_BASS, on(14), *d);
    r.dynamicEq(MODULE_ID_DYNAMIC_EQ, on(6), *d);
    r.eq(MODULE_ID_EQ_DSP_1, on(9), d->eq1_pregain_q88, d->eq1_bands, MAX_EQ_BANDS);
    r.eq(MODULE_ID_EQ_DSP_2, on(10), d->eq2_pregain_q88, d->eq2_bands, MAX_EQ_BANDS);
    r.open(MODULE_ID_LEFTRIGHT_EQ, on(11));
    r.put(d->eql_pregain_q88); r.put(d->eqr_pregain_q88);
    r.items(MAX_EQ_BANDS, 16);
    for (int i = 0; i < MAX_EQ_BANDS; i++) { r.band(d->eql_bands[i]); r.band(d->eqr_bands[i]); }
    r.drc(MODULE_ID_DRC, on(12), *d);
    r.isf(MODULE_ID_ISF_1, on(7), d->isf1);
#ifndef USING_SUB_OUT
    r.isf(MODULE_ID_ISF_2, on(8), d->isf2);
#else
    // A slot from before the sub output has no "sub": its blocks get factory values, and ISF 2 is off
    memset(s.get(), 0, sizeof(SubPresetData));
    const size_t len = get(slot, "sub", s.get(), sizeof(SubPresetData));
    const bool   sub = len == sizeof(SubPresetData) || len == offsetof(SubPresetData, invert);
    const auto   subOn = [&](int bit) { return sub && (s->en_mask >> bit & 1); };
    r.isf(MODULE_ID_ISF_2, subOn(6), d->isf2);
    if (sub) {
        r.volume(MODULE_ID_SUB_GAIN, subOn(0), s->gain_db_q88, s->mute != 0, false, s->invert != 0);
        r.dynamicBass(MODULE_ID_SUB_DYNAMIC_BASS, subOn(1), *s);
        r.eq(MODULE_ID_SUB_EQ, subOn(2), s->eq_pregain_q88, s->eq_bands, MAX_EQ_BANDS);
        r.dynamicEq(MODULE_ID_SUB_DYNAMIC_EQ, subOn(3), *s);
        r.drc(MODULE_ID_SUB_DRC, subOn(4), *s);
        r.virtualBass(MODULE_ID_SUB_VIRTUAL_BASS, subOn(5), *s);
    }
#endif
    return (int)(r.p - records.get());
}

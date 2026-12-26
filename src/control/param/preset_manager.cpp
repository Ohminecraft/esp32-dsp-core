/**
 * @file preset_manager.cpp
 * @brief NVS preset storage — AutoEQ replaced by ISF1 + ISF2
 *
 * IMPORTANT: DSP_MODULE_COUNT changed from 11 → 12 (ISF2 added).
 * sizeof(PresetData) is different from old builds — old presets will
 * be automatically detected as incompatible and re-initialized.
 */

#include "preset_manager.h"
#include <stddef.h>
#include <memory>
#include <new>
#include "../../utils/debug_log.h"

#define TAG "PRESET"

// ─────────────────────────────────────────────────────────────────────────────
// Compact storage structs (NVS — no computed coefficients)
// ─────────────────────────────────────────────────────────────────────────────

struct ISFBandData {
    uint8_t  enabled;
    uint8_t  type;
    uint16_t f0;
    int16_t  gain;    // Q8.8
    uint16_t Q;       // Q6.10
};  // 8 bytes

struct ISFPresetData {
    int16_t     thresholdDb;   // Q8.8
    int16_t     pregainDb;     // Q8.8
    uint8_t     _pad;          // alignment
    ISFBandData bands[MAX_EQ_BANDS];
};  // 2+2+1+1+10*8 = 86 bytes

struct ISFInstanceData {
    uint8_t      numPresets;
    uint8_t      _pad[1];
    int16_t      rmsMs;          // RMS window ms
    int16_t      slewMs;         // slew time per index step ms
    int16_t      lookaheadMs10;  // lookahead ms×10 (e.g. 50 = 5.0ms); 0=disabled
    int16_t      _pad2[1];
    ISFPresetData presets[ISF_MAX_PRESETS];
};  // 1+1+2+2+2+2+10*86 = 870 bytes

// ─────────────────────────────────────────────────────────────────────────────
// PresetData — full NVS blob
// ─────────────────────────────────────────────────────────────────────────────

struct PresetData {
    // ── Basic ─────────────────────────────────────────────────────────────────
    uint16_t en_mask;       // Chain enable bits (now 12 bits for 12 modules)
    int16_t  vol_db;
    int16_t  pre_vol_db;
    int8_t   vol_mono;      // 0 = stereo, 1 = mono
    int8_t   pre_vol_mono;  // 0 = stereo, 1 = mono

    // ── Pre EQ ────────────────────────────────────────────────────────────────
    int16_t        preeq_pregainq88;
    EQFilterParams preeq_bands[3];

    // ── Compander ─────────────────────────────────────────────────────────────
    float cp_thresholdDb;
    int32_t cp_ratioBelow, cp_ratioAbove;
    int32_t cp_attackMs, cp_releaseMs, cp_pregainQ412;
    int32_t cp_lookaheadMs10; // ms × 10 (e.g. 50 = 5.0ms); 0 = disabled

    // ── Exciter ───────────────────────────────────────────────────────────────
    int32_t ex_cutoffFreq, ex_dry, ex_wet;

    // ── Dynamic Bass ──────────────────────────────────────────────────────────
    int32_t db_cutoffFreq, db_gainBoost, db_enhanced;
    int32_t db_boostfullthreshold, db_neutralthreshold;
    int32_t db_clipfullthreshold, db_clipattack, db_cliprelease;
    int32_t db_lookaheadMs10; // ms×10, 0=disabled

    // ── DRC ───────────────────────────────────────────────────────────────────
    int32_t drc_mode, drc_crossoverflttype, drc_crossoverfreq[2], drc_Q[2];
    int32_t drc_thresholdDb[4], drc_ratio[4], drc_attackMs[4], drc_releaseMs[4], drc_pregain[4];
    int32_t drc_lookaheadMs[4]; // per-band ms; index 0 = fullband

    // ── EQ1 / EQ2 ─────────────────────────────────────────────────────────────
    int16_t        eq1_pregain_q88;
    EQFilterParams eq1_bands[MAX_EQ_BANDS];
    int16_t        eq2_pregain_q88;
    EQFilterParams eq2_bands[MAX_EQ_BANDS];

    // ── Dynamic EQ ────────────────────────────────────────────────────────────
    int32_t deq_lowThresh, deq_normThresh, deq_highThresh;
    int32_t deq_attackMs, deq_releaseMs;
    int32_t deq_lookaheadMs10; // ms×10, 0=disabled
    int16_t deq_low_pregain_q88;
    EQFilterParams deq_low_bands[MAX_EQ_BANDS];
    int16_t deq_high_pregain_q88;
    EQFilterParams deq_high_bands[MAX_EQ_BANDS];

    // ── Left Right EQ ─────────────────────────────────────────────────────────
    int16_t        eql_pregain_q88;
    EQFilterParams eql_bands[MAX_EQ_BANDS];
    int16_t        eqr_pregain_q88;
    EQFilterParams eqr_bands[MAX_EQ_BANDS];

    // ── ISF (replaces AutoEQ) ─────────────────────────────────────────────────
    ISFInstanceData isf1;  // 866 bytes
    ISFInstanceData isf2;  // 866 bytes

    // ── Virtual Bass ──────────────────────────────────────────────────────────
    int32_t vb_xoverHz;      // 40..250
    int32_t vb_intensity;    // 0..100 %
    int32_t vb_evenMix;      // 0..100 %
    int32_t vb_gainDb100;    // 0.01 dB
    int32_t vb_fundCutHz;    // 0 = off, else 20..200

    bool valid;
};

// ─────────────────────────────────────────────────────────────────────────────
// Helper: default ISFInstanceData
// ─────────────────────────────────────────────────────────────────────────────

static void makeDefaultIsfInstance(ISFInstanceData& inst,
                                   bool withLoudnessCurve,
                                   int32_t sampleRate)
{
    memset(&inst, 0, sizeof(ISFInstanceData));
    inst.rmsMs          = ISF_DEFAULT_RMS_MS;
    inst.slewMs         = ISF_DEFAULT_SLEW_MS;
    inst.lookaheadMs10  = 0;

    if (!withLoudnessCurve) {
        // Flat passthrough — 1 preset at -96 dB threshold
        inst.numPresets = 1;
        inst.presets[0].thresholdDb = (int16_t)(-96.0f * 256.0f);
        inst.presets[0].pregainDb   = 0;
        return;
    }

    // ISF1: loudness-dependent bass EQ
    // 5 presets covering -50 to -10 dBFS
    // Quiet → heavy bass boost; Loud → less boost
    inst.numPresets = 5;

    struct CurvePoint { float threshDb; float bassGain; float presenceGain; };
    static const CurvePoint curve[5] = {
        { -96.0f,  +6.0f, +2.0f },  // Preset 0: very quiet
        { -50.0f,  +4.5f, +1.5f },  // Preset 1: quiet
        { -35.0f,  +3.0f, +1.0f },  // Preset 2: normal
        { -25.0f,  +1.5f,  0.0f },  // Preset 3: loud
        { -15.0f,   0.0f, -1.0f },  // Preset 4: very loud
    };

    for (int p = 0; p < 5; p++) {
        ISFPresetData& pd = inst.presets[p];
        pd.thresholdDb = (int16_t)(curve[p].threshDb * 256.0f);
        pd.pregainDb   = 0;

        // Band 0: Low shelf 80 Hz (bass boost)
        pd.bands[0].enabled = 1;
        pd.bands[0].type    = EQ_FILTER_TYPE_LOW_SHELF;
        pd.bands[0].f0      = 80;
        pd.bands[0].gain    = (int16_t)(curve[p].bassGain * 256.0f);
        pd.bands[0].Q       = 724;  // 0.707 * 1024

        // Band 1: Peaking 200 Hz (low-mid cleanup)
        pd.bands[1].enabled = 1;
        pd.bands[1].type    = EQ_FILTER_TYPE_PEAKING;
        pd.bands[1].f0      = 200;
        pd.bands[1].gain    = (int16_t)(-1.0f * 256.0f);  // slight cut
        pd.bands[1].Q       = 1448;  // ~1.414 * 1024

        // Band 2: Peaking 3kHz (presence)
        pd.bands[2].enabled = 1;
        pd.bands[2].type    = EQ_FILTER_TYPE_PEAKING;
        pd.bands[2].f0      = 3000;
        pd.bands[2].gain    = (int16_t)(curve[p].presenceGain * 256.0f);
        pd.bands[2].Q       = 1448;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Helper: copy ISFInstanceData → IndexSelectableFilter
// ─────────────────────────────────────────────────────────────────────────────

static void loadIsfInstance(IndexSelectableFilter& isf,
                             const ISFInstanceData& data,
                             int32_t sampleRate)
{
    isf.setRmsWindowMs(data.rmsMs  > 0 ? data.rmsMs  : ISF_DEFAULT_RMS_MS);
    isf.setSlewMs     (data.slewMs > 0 ? data.slewMs : ISF_DEFAULT_SLEW_MS);
    isf.setNumPresets (data.numPresets);
    isf.setLookahead  ((float)data.lookaheadMs10 / 10.0f);

    for (int p = 0; p < data.numPresets && p < ISF_MAX_PRESETS; p++) {
        const ISFPresetData& pd = data.presets[p];
        ISFPreset preset;
        preset.thresholdDb = pd.thresholdDb;
        preset.filters.setPregain(pd.pregainDb);
        for (int b = 0; b < MAX_EQ_BANDS; b++) {
            EQFilterParams params;
            params.enabled = pd.bands[b].enabled != 0;
            params.type    = pd.bands[b].type;
            params.f0      = pd.bands[b].f0;
            params.gain    = pd.bands[b].gain;
            params.Q       = pd.bands[b].Q;
            preset.filters.setBand(b, params);
        }
        isf.setPreset((uint8_t)p, preset, ISF_SET_ALL);
    }

}

// ─────────────────────────────────────────────────────────────────────────────
// Helper: copy IndexSelectableFilter → ISFInstanceData
// ─────────────────────────────────────────────────────────────────────────────

static void saveIsfInstance(ISFInstanceData& data,
                             IndexSelectableFilter& isf)
{
    data.rmsMs         = (int16_t)isf.getRmsWindowMs();
    data.slewMs        = (int16_t)isf.getSlewMs();
    data.lookaheadMs10 = (int16_t)(isf.getLookaheadMs() * 10.0f + 0.5f);
    data.numPresets = isf.getNumPresets();

    for (int p = 0; p < data.numPresets && p < ISF_MAX_PRESETS; p++) {
        const ISFPreset& preset = isf.getPreset((uint8_t)p);
        ISFPresetData& pd = data.presets[p];
        pd.thresholdDb = preset.thresholdDb;
        pd.pregainDb   = preset.filters.getPregain();
        for (int b = 0; b < MAX_EQ_BANDS; b++) {
            EQFilterParams currentBandPreset = preset.filters.getBandParams(b);
            pd.bands[b].enabled = currentBandPreset.enabled;
            pd.bands[b].type    = currentBandPreset.type;
            pd.bands[b].f0      = currentBandPreset.f0;
            pd.bands[b].gain    = currentBandPreset.gain;
            pd.bands[b].Q       = currentBandPreset.Q;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// init
// ─────────────────────────────────────────────────────────────────────────────

void PresetManager::init() {
    esp_err_t err = nvs_flash_init_partition("nvs2");
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase_partition("nvs2"));
        err = nvs_flash_init_partition("nvs2");
    }
    for (int i = 0; i < MAX_PRESET_SLOTS; i++) {
        if (!hasPreset(i)) saveDefault(i);
    }
    if (!hasMainMenuParam()) {
        static MainMenuParam mmparam;
        memset(&mmparam, 0, sizeof(MainMenuParam));
        nvs_handle_t nvs;
        nvs_open("main_menu_param", NVS_READWRITE, &nvs);
        mmparam.vol = 32;
        mmparam.bass = 50;
        mmparam.mid = 50;
        mmparam.treble = 50;
        nvs_set_blob(nvs, "blob", &mmparam, sizeof(MainMenuParam));
        nvs_commit(nvs);
        nvs_close(nvs);
    }
}

void PresetManager::saveCurrentSlotIndex(uint8_t slot) {
    if (slot >= MAX_PRESET_SLOTS) return;
    nvs_handle_t nvs;
    nvs_open("settings", NVS_READWRITE, &nvs);
    nvs_set_u8(nvs, "cur_slot_act", slot);
    nvs_commit(nvs);
    nvs_close(nvs);
}

uint8_t PresetManager::getCurrentSlotIndex() {
    nvs_handle_t nvs;
    uint8_t slot = 0;
    esp_err_t openErr = nvs_open("settings", NVS_READWRITE, &nvs);
    if (openErr == ESP_OK) {
        nvs_get_u8(nvs, "cur_slot_act", &slot);
        nvs_close(nvs);
    }
    if (slot >= MAX_PRESET_SLOTS) return 0;
    return slot;
}

// ─────────────────────────────────────────────────────────────────────────────
// saveDefault
// ─────────────────────────────────────────────────────────────────────────────

void PresetManager::saveDefault(uint8_t slot) {
    LOG_INFO(TAG, "Initializing default preset for slot %d", slot);

    static PresetData pd;
    memset(&pd, 0, sizeof(PresetData));
    pd.valid = true;

    // Chain: [0]=mainmenuParamGain enable, [1]=preEq enable,[2]=preGain enabled, [13]=postGain enabled
    pd.en_mask    = (1u << 0) | (1u << 2) | (1u << 1) | (1u << 13);
    pd.vol_db     = 0;
    pd.pre_vol_db = 0;
    pd.vol_mono   = 0;
    pd.pre_vol_mono = 0;

    // Compander defaults
    pd.cp_thresholdDb  = -20;
    pd.cp_ratioBelow   = 100;
    pd.cp_ratioAbove   = 400;
    pd.cp_attackMs     = 10;
    pd.cp_releaseMs    = 200;
    pd.cp_pregainQ412  = 4096;
    pd.cp_lookaheadMs10 = 0;  // disabled by default

    // Exciter defaults
    pd.ex_cutoffFreq = 3000;
    pd.ex_dry        = 100;
    pd.ex_wet        = 30;

    // Dynamic Bass defaults
    pd.db_cutoffFreq          = 60;
    pd.db_gainBoost           = 600;
    pd.db_clipattack          = 5;
    pd.db_cliprelease         = 200;
    pd.db_clipfullthreshold   = -800;
    pd.db_lookaheadMs10       = 0;
    pd.db_neutralthreshold    = -1600;
    pd.db_boostfullthreshold  = -2400;

    // DRC defaults
    pd.drc_mode             = DRC_MODE_FULLBAND;
    pd.drc_crossoverflttype = DRC_CF_BUTTERWORTH_1;
    pd.drc_crossoverfreq[0] = 120;
    pd.drc_crossoverfreq[1] = 6000;
    pd.drc_Q[0] = 724;
    pd.drc_Q[1] = 724;
    for (int i = 0; i < 4; i++) {
        pd.drc_thresholdDb[i] = -1500;
        pd.drc_ratio[i] = 400;
        pd.drc_attackMs[i] = 5;
        pd.drc_releaseMs[i] = 160;
        pd.drc_pregain[i] = 0;
        pd.drc_lookaheadMs[i] = 0;
    }

    // DynEQ defaults
    pd.deq_lowThresh  = -4000;
    pd.deq_normThresh = -2000;
    pd.deq_highThresh = -600;
    pd.deq_attackMs      = 10;
    pd.deq_releaseMs     = 100;
    pd.deq_lookaheadMs10 = 0;

    // EQ bands: all disabled defaults
    for (int b = 0; b < MAX_EQ_BANDS; b++) {
        EQFilterParams def;
        def.enabled = false;
        def.f0      = 1000;
        def.Q       = 724;
        def.gain    = 0;
        def.type    = 0;
        pd.eq1_bands[b] = pd.eq2_bands[b] =
        pd.deq_low_bands[b] = pd.deq_high_bands[b] =
        pd.eql_bands[b] = pd.eqr_bands[b] = def;
    }

    EQFilterParams preeqParam[3] = {
        { true,  EQ_FILTER_TYPE_LOW_SHELF, 80, 724, 0 },
        { true,  EQ_FILTER_TYPE_PEAKING, 1000, 724, 0 },
        { true,  EQ_FILTER_TYPE_HIGH_SHELF, 8000, 724, 0 }
    };

    for (int b = 0; b < 3; b++) {
        pd.preeq_bands[b] = preeqParam[b];
    }

    // ISF defaults:
    //   ISF1 = loudness-dependent bass curve (5 presets)
    //   ISF2 = flat passthrough (1 preset, ready for user customization)
    makeDefaultIsfInstance(pd.isf1, true,  DSP_SAMPLE_RATE_DEFAULT);
    makeDefaultIsfInstance(pd.isf2, false, DSP_SAMPLE_RATE_DEFAULT);
    
    pd.vb_xoverHz   = 90;
    pd.vb_intensity = 60;
    pd.vb_evenMix   = 50;
    pd.vb_gainDb100 = 0;
    pd.vb_fundCutHz = 0;

    String key = getSlotKey(slot);
    nvs_handle_t nvssave;
    nvs_open_from_partition("nvs2", key.c_str(), NVS_READWRITE, &nvssave);
    nvs_set_blob(nvssave, "blob", &pd, sizeof(PresetData));
    nvs_commit(nvssave);
    nvs_close(nvssave);
}


// ─────────────────────────────────────────────────────────────────────────────
// Sub-out chain preset data (only when USING_SUB_OUT)
// ─────────────────────────────────────────────────────────────────────────────
#ifdef USING_SUB_OUT

struct SubPresetData {
    uint8_t  en_mask;
    uint8_t  mute;
    int16_t  gain_db_q88;

    // Dynamic Bass
    int32_t db_cutoffFreq, db_gainBoost, db_enhanced;
    int32_t db_boostfullthreshold, db_neutralthreshold;
    int32_t db_clipfullthreshold, db_clipattack, db_cliprelease;
    int32_t db_lookaheadMs10;

    // EQ
    int16_t        eq_pregain_q88;
    EQFilterParams eq_bands[MAX_EQ_BANDS];

    // Dynamic EQ
    int32_t deq_lowThresh, deq_normThresh, deq_highThresh;
    int32_t deq_attackMs, deq_releaseMs;
    int32_t deq_lookaheadMs10;
    int16_t deq_low_pregain_q88;
    EQFilterParams deq_low_bands[MAX_EQ_BANDS];
    int16_t deq_high_pregain_q88;
    EQFilterParams deq_high_bands[MAX_EQ_BANDS];

    // DRC
    int32_t drc_mode, drc_crossoverflttype, drc_crossoverfreq[2], drc_Q[2];
    int32_t drc_thresholdDb[4], drc_ratio[4], drc_attackMs[4], drc_releaseMs[4], drc_pregain[4];
    int32_t drc_lookaheadMs[4];

    // Virtual Bass
    int32_t vb_xoverHz;      // 40..250
    int32_t vb_intensity;    // 0..100 %
    int32_t vb_evenMix;      // 0..100 %
    int32_t vb_gainDb100;    // 0.01 dB
    int32_t vb_fundCutHz;    // 0 = off, else 20..200

    // Added later: keep new fields AFTER this point (readSub() accepts blobs that end before it)
    uint8_t invert;          // sub polarity inverted
};

void PresetManager::captureSub(SubPresetData& sd, DspPipeline& pl) {
    memset(&sd, 0, sizeof(SubPresetData));
    sd.en_mask     = pl.getSubEnableMask();

    sd.vb_xoverHz   = pl.getSubVirtualBass().getCrossoverFreq();
    sd.vb_intensity = pl.getSubVirtualBass().getIntensity();
    sd.vb_evenMix   = pl.getSubVirtualBass().getEvenMix();
    sd.vb_gainDb100 = pl.getSubVirtualBass().getHarmonicGain();
    sd.vb_fundCutHz = pl.getSubVirtualBass().getFundamentalCut();

    sd.mute        = pl.getSubGain().isMuted() ? 1 : 0;
    sd.invert      = pl.getSubGain().isInverted() ? 1 : 0;
    sd.gain_db_q88 = pl.getSubGain()._gainDb;

    DynamicBass& db = pl.getSubDynamicBass();
    sd.db_cutoffFreq         = db.getCutoffFreq();
    sd.db_gainBoost          = db.getGainBoost();
    sd.db_enhanced           = db.getEnhanced();
    sd.db_clipfullthreshold  = db.getClipFullThresh();
    sd.db_neutralthreshold   = db.getNeutralThresh();
    sd.db_boostfullthreshold = db.getBoostFullThresh();
    sd.db_clipattack         = db.getClipAttack();
    sd.db_cliprelease        = db.getClipRelease();
    sd.db_lookaheadMs10      = (int32_t)(db._lookaheadMs * 10.0f + 0.5f);

    sd.eq_pregain_q88 = pl.getSubEq().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++) sd.eq_bands[i] = pl.getSubEq()._params[i];

    DynamicEQ& deq = pl.getSubDynamicEq();
    sd.deq_lowThresh  = deq._lowThreshDb;
    sd.deq_normThresh = deq._normalThreshDb;
    sd.deq_highThresh = deq._highThreshDb;
    sd.deq_attackMs      = deq._attackMs;
    sd.deq_releaseMs     = deq._releaseMs;
    sd.deq_lookaheadMs10 = (int32_t)(deq._lookaheadMs * 10.0f + 0.5f);
    sd.deq_low_pregain_q88  = deq.getEqLow().getPregain();
    sd.deq_high_pregain_q88 = deq.getEqHigh().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++) {
        sd.deq_low_bands[i]  = deq._eqLow._params[i];
        sd.deq_high_bands[i] = deq._eqHigh._params[i];
    }

    DRC& drc = pl.getSubDrc();
    sd.drc_mode             = (int32_t)drc._mode;
    sd.drc_crossoverflttype = drc._cfType;
    sd.drc_crossoverfreq[0] = drc._fc[0];
    sd.drc_crossoverfreq[1] = drc._fc[1];
    sd.drc_Q[0]             = drc._qLp;
    sd.drc_Q[1]             = drc._qHp;
    for (int b = 0; b < 4; b++) {
        sd.drc_thresholdDb[b] = drc._bands[b].thresholdDb * 100.0f;
        sd.drc_ratio[b]       = drc._bands[b].ratioX100;
        sd.drc_attackMs[b]    = drc._bands[b].attackMs;
        sd.drc_releaseMs[b]   = drc._bands[b].releaseMs;
        sd.drc_pregain[b]     = drc._bands[b].pregainIn * 100.0f;
        sd.drc_lookaheadMs[b] = (int32_t)(drc._bands[b].lookaheadMs + 0.5f);
    }
}

// Applies parameters first, enable flags last. Runs on the audio task (inside the preset job).
void PresetManager::applySub(const SubPresetData& sd, DspPipeline& pl) {
    DynamicBass& db = pl.getSubDynamicBass();
    db.setCutoffFreq(sd.db_cutoffFreq);
    db.setGainBoost(sd.db_gainBoost);
    db.setEnhanced(sd.db_enhanced);
    db.setBoostFullThreshold(sd.db_boostfullthreshold);
    db.setNeutralThreshold(sd.db_neutralthreshold);
    db.setClipFullThreshold(sd.db_clipfullthreshold);
    db.setClipAttack(sd.db_clipattack);
    db.setClipRelease(sd.db_cliprelease);
    db.setLookahead((float)sd.db_lookaheadMs10 / 10.0f);

    pl.getSubEq().setPregain(sd.eq_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++) pl.getSubEq().setBand(i, sd.eq_bands[i]);

    DynamicEQ& deq = pl.getSubDynamicEq();
    deq.setLowEnergyThreshold(sd.deq_lowThresh);
    deq.setNormalEnergyThreshold(sd.deq_normThresh);
    deq.setHighEnergyThreshold(sd.deq_highThresh);
    deq.setAttackTime(sd.deq_attackMs);
    deq.setReleaseTime(sd.deq_releaseMs);
    deq.setLookahead((float)sd.deq_lookaheadMs10 / 10.0f);
    deq.getEqLow().setPregain(sd.deq_low_pregain_q88);
    deq.getEqHigh().setPregain(sd.deq_high_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++) {
        deq.getEqLow().setBand(i, sd.deq_low_bands[i]);
        deq.getEqHigh().setBand(i, sd.deq_high_bands[i]);
    }

    DRC& drc = pl.getSubDrc();
    drc.setMode((DRCMode)sd.drc_mode);
    drc.setCrossoverType((DRCCrossoverType)sd.drc_crossoverflttype);
    drc.setCrossoverFreq(0, sd.drc_crossoverfreq[0]);
    drc.setCrossoverFreq(1, sd.drc_crossoverfreq[1]);
    drc.setCrossoverQ(0, sd.drc_Q[0]);
    drc.setCrossoverQ(1, sd.drc_Q[1]);
    for (int i = 0; i < 4; i++) {
        drc._bands[i].thresholdDb = (float)sd.drc_thresholdDb[i] / 100.0f;
        drc._bands[i].ratioX100   = sd.drc_ratio[i];
        drc._bands[i].attackMs    = sd.drc_attackMs[i];
        drc._bands[i].releaseMs   = sd.drc_releaseMs[i];
        drc._bands[i].pregainIn   = (float)sd.drc_pregain[i] / 100.0f;
        drc._bands[i].lookaheadMs = sd.drc_lookaheadMs[i];
    }

    pl.getSubGain().setGainDb(sd.gain_db_q88);
    pl.getSubGain().setMute(sd.mute != 0);
    pl.getSubGain().setInvert(sd.invert != 0);

    pl.getSubVirtualBass().setCrossoverFreq(sd.vb_xoverHz);
    pl.getSubVirtualBass().setIntensity(sd.vb_intensity);
    pl.getSubVirtualBass().setEvenMix(sd.vb_evenMix);
    pl.getSubVirtualBass().setHarmonicGain(sd.vb_gainDb100);
    pl.getSubVirtualBass().setFundamentalCut(sd.vb_fundCutHz);

    pl.applySubEnableMask(sd.en_mask);   // modules first, output switch last
}

// Factory state of the whole sub chain (same numbers saveDefault() uses for the main chain).
// Only the EQ is on (two 80 Hz low-pass sections); the output switch is off.
static void makeSubDefault(SubPresetData& sd) {
    memset(&sd, 0, sizeof(SubPresetData));
    sd.en_mask     = 0x04;          // bit2 = EQ only; bit0 (output) off
    sd.mute        = 0;
    sd.gain_db_q88 = 0;

    sd.db_cutoffFreq         = 60;
    sd.db_gainBoost          = 600;
    sd.db_enhanced           = 0;
    sd.db_clipfullthreshold  = -800;
    sd.db_neutralthreshold   = -1600;
    sd.db_boostfullthreshold = -2400;
    sd.db_clipattack         = 5;
    sd.db_cliprelease        = 200;
    sd.db_lookaheadMs10      = 0;

    EQFilterParams off = {};
    off.enabled = 0; off.type = 0; off.f0 = 1000; off.Q = 724; off.gain = 0;
    for (int b = 0; b < MAX_EQ_BANDS; b++) {
        sd.eq_bands[b] = off;
        sd.deq_low_bands[b] = off;
        sd.deq_high_bands[b] = off;
    }
    EQFilterParams lp = {};
    lp.enabled = 1; lp.type = EQ_FILTER_TYPE_LOW_PASS; lp.f0 = 80; lp.gain = 0;
    lp.Q = FLOAT_TO_Q_Q610(0.5412f);  sd.eq_bands[0] = lp;
    lp.Q = FLOAT_TO_Q_Q610(1.3066f);  sd.eq_bands[1] = lp;

    sd.deq_lowThresh  = -4000;
    sd.deq_normThresh = -2000;
    sd.deq_highThresh = -600;
    sd.deq_attackMs      = 10;
    sd.deq_releaseMs     = 100;
    sd.deq_lookaheadMs10 = 0;

    sd.drc_mode             = DRC_MODE_FULLBAND;
    sd.drc_crossoverflttype = DRC_CF_BUTTERWORTH_1;
    sd.drc_crossoverfreq[0] = 120;
    sd.drc_crossoverfreq[1] = 6000;
    sd.drc_Q[0] = 724;
    sd.drc_Q[1] = 724;
    for (int i = 0; i < 4; i++) {
        sd.drc_thresholdDb[i] = -1500;
        sd.drc_ratio[i]       = 400;
        sd.drc_attackMs[i]    = 5;
        sd.drc_releaseMs[i]   = 160;
        sd.drc_pregain[i]     = 0;
        sd.drc_lookaheadMs[i] = 0;
    }
    sd.vb_xoverHz = 90; sd.vb_intensity = 60; sd.vb_evenMix = 50; sd.vb_gainDb100 = 0; sd.vb_fundCutHz = 0;
}

// Slot without sub data (every preset saved before the sub tab existed, or never saved since): the
// WHOLE sub chain goes back to its factory state, parameters AND enable flags, so nothing from the
// previously loaded preset survives. Runs on the audio task inside the preset job.
void PresetManager::applySubNone(DspPipeline& pl) {
    static SubPresetData sd;          // the preset job is single-threaded; keeps ~500 B off the task stack
    makeSubDefault(sd);
    applySub(sd, pl);
}

bool PresetManager::readSub(uint8_t slot, SubPresetData& sd) {
    if (slot >= MAX_PRESET_SLOTS) return false;
    String key = getSlotKey(slot);
    nvs_handle_t h;
    if (nvs_open_from_partition("nvs2", key.c_str(), NVS_READONLY, &h) != ESP_OK) return false;
    memset(&sd, 0, sizeof(SubPresetData));
    size_t len = sizeof(SubPresetData);
    esp_err_t e = nvs_get_blob(h, "sub", &sd, &len);
    nvs_close(h);
    // Blobs saved before `invert` existed are shorter; the memset above left it 0 (not inverted)
    return e == ESP_OK && (len == sizeof(SubPresetData) || len == offsetof(SubPresetData, invert));
}

#endif // USING_SUB_OUT

// ─────────────────────────────────────────────────────────────────────────────
// savePreset
// ─────────────────────────────────────────────────────────────────────────────

bool PresetManager::savePreset(uint8_t slot, DspPipeline& pipeline) {
    if (slot >= MAX_PRESET_SLOTS) return false;

    // Make sure every queued parameter change has reached the modules before we snapshot them.
    // The graph is copied by the audio task, the only one that changes it.
    uint8_t graph[GRAPH_BLOB_MAX], ord[16], sord[16];
    size_t  graphN = 0, ordN = 0, sordN = 0;
    auto copyGraph = [&]() {
        const DspGraph* g = pipeline.getGraph();
        if (!g) return;
        graphN = graphPack(*g, graph);
        ordN   = pipeline.getOrder(*g, false, ord);
        sordN  = pipeline.getOrder(*g, true, sord);
    };
    if (_aq) _aq->runSync(copyGraph);
    else     copyGraph();

    g_inNvsSaving = true;

    static PresetData pd;
    memset(&pd, 0, sizeof(PresetData));
    pd.valid = true;

    // Enable mask (stable bit layout, see DspPipeline::getEnableMask)
    pd.en_mask    = pipeline.getEnableMask();
    pd.vol_db     = pipeline.getPostGain()._gainDb;
    pd.pre_vol_db = pipeline.getPreGain()._gainDb;
    pd.vol_mono   = pipeline.getPostGain().isMono() ? 1 : 0;
    pd.pre_vol_mono = pipeline.getPreGain().isMono() ? 1 : 0;

    pd.preeq_pregainq88 = pipeline.getPreEq().getPregain();
    for (int i = 0; i < 3; i++) {
        pd.preeq_bands[i] = pipeline.getPreEq()._params[i];
    }

    // Compander
    pd.cp_thresholdDb = pipeline.getCompander()._thresholdDb;
    pd.cp_ratioBelow  = pipeline.getCompander()._ratioBelowQ88;
    pd.cp_ratioAbove  = pipeline.getCompander()._ratioAboveQ88;
    pd.cp_attackMs    = pipeline.getCompander()._attackMs;
    pd.cp_releaseMs   = pipeline.getCompander()._releaseMs;
    pd.cp_pregainQ412 = pipeline.getCompander()._pregainQ412;
    pd.cp_lookaheadMs10 = (int32_t)(pipeline.getCompander()._lookaheadMs * 10.0f + 0.5f);

    // Exciter
    pd.ex_cutoffFreq = pipeline.getExciter()._fCut;
    pd.ex_dry        = pipeline.getExciter()._dry;
    pd.ex_wet        = pipeline.getExciter()._wet;

    // Dynamic Bass
    pd.db_cutoffFreq         = pipeline.getDynamicBass().getCutoffFreq();
    pd.db_gainBoost          = pipeline.getDynamicBass().getGainBoost();
    pd.db_enhanced           = pipeline.getDynamicBass().getEnhanced();
    pd.db_clipfullthreshold  = pipeline.getDynamicBass().getClipFullThresh();
    pd.db_neutralthreshold   = pipeline.getDynamicBass().getNeutralThresh();
    pd.db_boostfullthreshold = pipeline.getDynamicBass().getBoostFullThresh();
    pd.db_clipattack         = pipeline.getDynamicBass().getClipAttack();
    pd.db_cliprelease        = pipeline.getDynamicBass().getClipRelease();
    pd.db_lookaheadMs10      = (int32_t)(pipeline.getDynamicBass()._lookaheadMs * 10.0f + 0.5f);

    // DRC (fullband band[3])
    pd.drc_mode             = (int32_t)pipeline.getDrc()._mode;
    pd.drc_crossoverflttype = pipeline.getDrc()._cfType;
    pd.drc_crossoverfreq[0] = pipeline.getDrc()._fc[0];
    pd.drc_crossoverfreq[1] = pipeline.getDrc()._fc[1];
    pd.drc_Q[0]             = pipeline.getDrc()._qLp;
    pd.drc_Q[1]             = pipeline.getDrc()._qHp;

    for (int b = 0; b < 4; b++) {
        pd.drc_thresholdDb[b] = pipeline.getDrc()._bands[b].thresholdDb * 100.0f;
        pd.drc_ratio[b]       = pipeline.getDrc()._bands[b].ratioX100;
        pd.drc_attackMs[b]    = pipeline.getDrc()._bands[b].attackMs;
        pd.drc_releaseMs[b]   = pipeline.getDrc()._bands[b].releaseMs;
        pd.drc_pregain[b] = pipeline.getDrc()._bands[b].pregainIn * 100.0f;
        pd.drc_lookaheadMs[b] = (int32_t)(pipeline.getDrc()._bands[b].lookaheadMs + 0.5f);
    }

    // EQ1 / EQ2
    pd.eq1_pregain_q88 = pipeline.getEqDsp_1().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pd.eq1_bands[i] = pipeline.getEqDsp_1()._params[i];

    pd.eq2_pregain_q88 = pipeline.getEqDsp_2().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pd.eq2_bands[i] = pipeline.getEqDsp_2()._params[i];

    // DynEQ
    pd.deq_lowThresh  = pipeline.getDynamicEq()._lowThreshDb;
    pd.deq_normThresh = pipeline.getDynamicEq()._normalThreshDb;
    pd.deq_highThresh = pipeline.getDynamicEq()._highThreshDb;
    pd.deq_attackMs      = pipeline.getDynamicEq()._attackMs;
    pd.deq_releaseMs     = pipeline.getDynamicEq()._releaseMs;
    pd.deq_lookaheadMs10 = (int32_t)(pipeline.getDynamicEq()._lookaheadMs * 10.0f + 0.5f);

    pd.deq_low_pregain_q88  = pipeline.getDynamicEq().getEqLow().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pd.deq_low_bands[i] = pipeline.getDynamicEq()._eqLow._params[i];

    pd.deq_high_pregain_q88 = pipeline.getDynamicEq().getEqHigh().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pd.deq_high_bands[i] = pipeline.getDynamicEq()._eqHigh._params[i];

    // Left Right EQ
    pd.eql_pregain_q88 = pipeline.getLeftRightEq().getEqLeft().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pd.eql_bands[i] = pipeline.getLeftRightEq().getEqLeft()._params[i];

    pd.eqr_pregain_q88 = pipeline.getLeftRightEq().getEqRight().getPregain();
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pd.eqr_bands[i] = pipeline.getLeftRightEq().getEqRight()._params[i];

    // ISF
    saveIsfInstance(pd.isf1, pipeline.getIsf1());
    saveIsfInstance(pd.isf2, pipeline.getIsf2());


    pd.vb_xoverHz   = pipeline.getVirtualBass().getCrossoverFreq();
    pd.vb_intensity = pipeline.getVirtualBass().getIntensity();
    pd.vb_evenMix   = pipeline.getVirtualBass().getEvenMix();
    pd.vb_gainDb100 = pipeline.getVirtualBass().getHarmonicGain();
    pd.vb_fundCutHz = pipeline.getVirtualBass().getFundamentalCut();

    String key = getSlotKey(slot);
    nvs_handle_t nvssave;
    nvs_open_from_partition("nvs2", key.c_str(), NVS_READWRITE, &nvssave);
    nvs_set_blob(nvssave, "blob", &pd, sizeof(PresetData));
    {
        // Older firmware knows chain orders only: they are stored as long as the graph is two plain chains.
        if (graphN) nvs_set_blob(nvssave, "graph", graph, graphN);
        if (ordN)  nvs_set_blob(nvssave, "order", ord, ordN);
        else       nvs_erase_key(nvssave, "order");
#ifdef USING_SUB_OUT
        if (sordN) nvs_set_blob(nvssave, "suborder", sord, sordN);
        else       nvs_erase_key(nvssave, "suborder");
#endif
    }

#ifdef USING_SUB_OUT
    {
        static SubPresetData sd;
        captureSub(sd, pipeline);
        nvs_set_blob(nvssave, "sub", &sd, sizeof(SubPresetData));
    }
#endif
    nvs_commit(nvssave);
    nvs_close(nvssave);

    LOG_INFO(TAG, "Saved preset to slot %d", slot);

    g_inNvsSaving = false;

    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// loadPreset
// ─────────────────────────────────────────────────────────────────────────────

bool PresetManager::readSlot(uint8_t slot, PresetData& pd) {
    if (slot >= MAX_PRESET_SLOTS) return false;

    String key = getSlotKey(slot);
    nvs_handle_t nvsload;
    esp_err_t openErr = nvs_open_from_partition("nvs2", key.c_str(), NVS_READONLY, &nvsload);
    if (openErr != ESP_OK) {
        LOG_WARN(TAG, "Slot %d nvs_open failed (err=%d). Re-initializing.", slot, openErr);
        saveDefault(slot);
        return false;
    }

    memset(&pd, 0, sizeof(PresetData));
    size_t len = sizeof(PresetData);  // MUST be set to buffer capacity before nvs_get_blob
    esp_err_t getErr = nvs_get_blob(nvsload, "blob", &pd, &len);

    if (getErr != ESP_OK || len != sizeof(PresetData)) {
        nvs_close(nvsload);
        LOG_WARN(TAG, "Slot %d incompatible (err=%d, got %u, expected %u). Re-initializing.",
            slot, getErr, (unsigned)len, (unsigned)sizeof(PresetData));
        saveDefault(slot);
        return false;
    }

    nvs_close(nvsload);

    if (!pd.valid) {
        LOG_WARN(TAG, "Slot %d invalid flag.", slot);
        return false;
    }
    return true;
}

void PresetManager::applyPresetData(const PresetData& pd, DspPipeline& pipeline) {
    
    pipeline.getPostGain().setGainDb(pd.vol_db);
    pipeline.getPreGain().setGainDb(pd.pre_vol_db);
    pipeline.getPostGain().setMono(pd.vol_mono != 0);
    pipeline.getPreGain().setMono(pd.pre_vol_mono != 0);

    pipeline.getPreEq().setPregain(pd.preeq_pregainq88);
    for (int i = 0; i < 3; i++)
        pipeline.getPreEq().setBand(i, pd.preeq_bands[i]);

    pipeline.getCompander().setThreshold(pd.cp_thresholdDb);
    pipeline.getCompander().setRatioBelow(pd.cp_ratioBelow);
    pipeline.getCompander().setRatioAbove(pd.cp_ratioAbove);
    pipeline.getCompander().setAttackTime(pd.cp_attackMs);
    pipeline.getCompander().setReleaseTime(pd.cp_releaseMs);
    pipeline.getCompander().setPregain(pd.cp_pregainQ412);
    pipeline.getCompander().setLookahead((float)pd.cp_lookaheadMs10 / 10.0f);

    pipeline.getExciter().setCutoffFreq(pd.ex_cutoffFreq);
    pipeline.getExciter().setDry(pd.ex_dry);
    pipeline.getExciter().setWet(pd.ex_wet);

    pipeline.getDynamicBass().setCutoffFreq(pd.db_cutoffFreq);
    pipeline.getDynamicBass().setGainBoost(pd.db_gainBoost);
    pipeline.getDynamicBass().setEnhanced(pd.db_enhanced);
    pipeline.getDynamicBass().setBoostFullThreshold(pd.db_boostfullthreshold);
    pipeline.getDynamicBass().setNeutralThreshold(pd.db_neutralthreshold);
    pipeline.getDynamicBass().setClipFullThreshold(pd.db_clipfullthreshold);
    pipeline.getDynamicBass().setClipAttack(pd.db_clipattack);
    pipeline.getDynamicBass().setClipRelease(pd.db_cliprelease);
    pipeline.getDynamicBass().setLookahead((float)pd.db_lookaheadMs10 / 10.0f);

    pipeline.getEqDsp_1().setPregain(pd.eq1_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pipeline.getEqDsp_1().setBand(i, pd.eq1_bands[i]);

    pipeline.getEqDsp_2().setPregain(pd.eq2_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pipeline.getEqDsp_2().setBand(i, pd.eq2_bands[i]);

    pipeline.getDynamicEq().setLowEnergyThreshold(pd.deq_lowThresh);
    pipeline.getDynamicEq().setNormalEnergyThreshold(pd.deq_normThresh);
    pipeline.getDynamicEq().setHighEnergyThreshold(pd.deq_highThresh);
    pipeline.getDynamicEq().setAttackTime(pd.deq_attackMs);
    pipeline.getDynamicEq().setReleaseTime(pd.deq_releaseMs);
    pipeline.getDynamicEq().setLookahead((float)pd.deq_lookaheadMs10 / 10.0f);

    pipeline.getDynamicEq().getEqLow().setPregain(pd.deq_low_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pipeline.getDynamicEq().getEqLow().setBand(i, pd.deq_low_bands[i]);

    pipeline.getDynamicEq().getEqHigh().setPregain(pd.deq_high_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pipeline.getDynamicEq().getEqHigh().setBand(i, pd.deq_high_bands[i]);

    pipeline.getDrc().setMode((DRCMode)pd.drc_mode);
    pipeline.getDrc().setCrossoverType((DRCCrossoverType)pd.drc_crossoverflttype);
    pipeline.getDrc().setCrossoverFreq(0, pd.drc_crossoverfreq[0]);
    pipeline.getDrc().setCrossoverFreq(1, pd.drc_crossoverfreq[1]);
    pipeline.getDrc().setCrossoverQ(0, pd.drc_Q[0]);
    pipeline.getDrc().setCrossoverQ(1, pd.drc_Q[1]);

    for (int i = 0; i < 4; i++) {
        pipeline.getDrc()._bands[i].thresholdDb = (float)pd.drc_thresholdDb[i] / 100.0f;
        pipeline.getDrc()._bands[i].ratioX100 = pd.drc_ratio[i];
        pipeline.getDrc()._bands[i].attackMs = pd.drc_attackMs[i];
        pipeline.getDrc()._bands[i].releaseMs = pd.drc_releaseMs[i];
        pipeline.getDrc()._bands[i].pregainIn = (float)pd.drc_pregain[i] / 100.0f;
        pipeline.getDrc()._bands[i].lookaheadMs= pd.drc_lookaheadMs[i];
    }

    pipeline.getLeftRightEq().getEqLeft().setPregain(pd.eql_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pipeline.getLeftRightEq().setEqLeft(i, pd.eql_bands[i]);

    pipeline.getLeftRightEq().getEqRight().setPregain(pd.eqr_pregain_q88);
    for (int i = 0; i < MAX_EQ_BANDS; i++)
        pipeline.getLeftRightEq().setEqRight(i, pd.eqr_bands[i]);

    // ISF
    loadIsfInstance(pipeline.getIsf1(), pd.isf1, pipeline.getIsf1()._sampleRate);
    loadIsfInstance(pipeline.getIsf2(), pd.isf2, pipeline.getIsf2()._sampleRate);

    pipeline.getVirtualBass().setCrossoverFreq(pd.vb_xoverHz);
    pipeline.getVirtualBass().setIntensity(pd.vb_intensity);
    pipeline.getVirtualBass().setEvenMix(pd.vb_evenMix);
    pipeline.getVirtualBass().setHarmonicGain(pd.vb_gainDb100);
    pipeline.getVirtualBass().setFundamentalCut(pd.vb_fundCutHz);

    // Apply enable mask (stable bit layout, see DspPipeline::getEnableMask)
    pipeline.applyEnableMask(pd.en_mask);
}

size_t PresetManager::readKey(uint8_t slot, const char* name, uint8_t* out, size_t cap) {
    if (slot >= MAX_PRESET_SLOTS) return 0;
    String key = getSlotKey(slot);
    nvs_handle_t h;
    if (nvs_open_from_partition("nvs2", key.c_str(), NVS_READONLY, &h) != ESP_OK) return 0;
    size_t len = cap;
    esp_err_t e = nvs_get_blob(h, name, out, &len);
    nvs_close(h);
    return e == ESP_OK ? len : 0;
}

bool PresetManager::readGraph(uint8_t slot, const DspPipeline& pipeline, DspPipeline::GraphUpdate& u) {
    uint8_t blob[GRAPH_BLOB_MAX];
    const size_t blobN = readKey(slot, "graph", blob, sizeof(blob));
    bool use = blobN && graphUnpack(blob, blobN, u.graph);
    if (blobN && !use) LOG_WARN(TAG, "Slot %d: damaged effect graph", slot);

    // A chain order next to it: the slot is two plain chains. When the two differ, older firmware saved the slot last,
    // so the order counts.
    uint8_t ord[2][16], have[16];
    const size_t n[2] = { readKey(slot, "order", ord[0], sizeof(ord[0])), readKey(slot, "suborder", ord[1], sizeof(ord[1])) };
    for (int sub = 0; sub < 2; sub++)
        if (n[sub] && use) use = pipeline.getOrder(u.graph, sub, have) == n[sub] && memcmp(have, ord[sub], n[sub]) == 0;

    if (!use) {
        pipeline.factoryGraph(u.graph);             // a list that does not fit leaves the factory order
        for (int sub = 0; sub < 2; sub++)
            if (n[sub]) pipeline.setOrder(u.graph, sub, ord[sub], n[sub]);
    }
    const GraphResult r = pipeline.prepareGraph(u);
    if (r.err == GRAPH_OK) return true;
    LOG_WARN(TAG, "Slot %d: effect graph refused (error %d, block %d), using the factory graph", slot, (int)r.err, r.node);
    pipeline.factoryGraph(u.graph);
    return pipeline.prepareGraph(u).err == GRAPH_OK;
}

bool PresetManager::loadPreset(uint8_t slot, DspPipeline& pipeline,
                               PresetPostApplyFn post, void* postCtx, bool viaQueue) {
    // NVS read stays on the caller's (non-RT) task.
    static PresetData pd;
    if (!readSlot(slot, pd)) return false;
    std::unique_ptr<DspPipeline::GraphUpdate> graph(new (std::nothrow) DspPipeline::GraphUpdate);
    if (!graph) LOG_ERROR(TAG, "No memory for the effect graph of slot %d, keeping the current one", slot);
    else if (!readGraph(slot, pipeline, *graph)) graph.reset();
#ifdef USING_SUB_OUT
    static SubPresetData sd;
    const bool hasSub = readSub(slot, sd);
#endif
    const bool queued = viaQueue && _aq;
    if (queued && graph && !pipeline.isRunning(*graph)) {
        // Another graph: fade out before the new parameters, so that they are not heard on the old graph.
        pipeline.requestSilence();
        for (int ms = 0; ms < 60 && !pipeline.isSilent() && !_aq->audioIdlePublic(); ms += 2) delay(2);
    }

    // Everything that touches live DSP state runs on the audio task (when it is alive),
    // between two frames, as ONE job so the preset appears atomically.
    auto job = [&]() {
        if (graph) pipeline.useGraph(*graph);
        applyPresetData(pd, pipeline);
#ifdef USING_SUB_OUT
        if (hasSub) applySub(sd, pipeline);
        else        applySubNone(pipeline);
#endif
        if (post) post(postCtx, pipeline);
        currentpresetidx = slot;
    };
    if (queued) _aq->runSync(job);
    else        job();

    LOG_INFO(TAG, "Loaded preset from slot %d", slot);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// loadMainMenuParam/saveMainMenuParam
// ─────────────────────────────────────────────────────────────────────────────

void PresetManager::loadMainMenuParam(MainMenuParam* param) {
    if (!param) return;
    nvs_handle_t nvsload;
    esp_err_t openErr = nvs_open("main_menu_param", NVS_READONLY, &nvsload);
    if (openErr != ESP_OK) {
        LOG_WARN(TAG, "main_menu_param nvs_open failed (err=%d)", openErr);
        return;
    }

    size_t len = sizeof(MainMenuParam);  // buffer capacity, input to nvs_get_blob
    esp_err_t getErr = nvs_get_blob(nvsload, "blob", param, &len);
    nvs_close(nvsload);

    if (getErr != ESP_OK || len != sizeof(MainMenuParam)) {
        LOG_WARN(TAG, "main_menu_param read failed (err=%d, got %u, expected %u)",
            getErr, (unsigned)len, (unsigned)sizeof(MainMenuParam));
    }
}

void PresetManager::saveMainMenuParam(MainMenuParam* param) {
    if (!param) return;
    g_inNvsSaving = true;
    nvs_handle_t nvssave;
    esp_err_t openErr = nvs_open("main_menu_param", NVS_READWRITE, &nvssave);
    if (openErr == ESP_OK) {
        nvs_set_blob(nvssave, "blob", param, sizeof(MainMenuParam));
        nvs_commit(nvssave);
        nvs_close(nvssave);
    } else {
        LOG_WARN(TAG, "main_menu_param nvs_open failed (err=%d)", openErr);
    }
    g_inNvsSaving = false;
}

// ─────────────────────────────────────────────────────────────────────────────
// hasPreset / getSlotKey
// ─────────────────────────────────────────────────────────────────────────────

bool PresetManager::hasMainMenuParam() {
    size_t len;
    nvs_handle_t nvsload;
    nvs_open("main_menu_param", NVS_READONLY, &nvsload);
    nvs_get_blob(nvsload, "blob", NULL, &len);
    nvs_close(nvsload);
    return len == sizeof(MainMenuParam);
}

bool PresetManager::hasPreset(uint8_t slot) {
    if (slot >= MAX_PRESET_SLOTS) return false;
    String key = getSlotKey(slot);
    size_t len;
    nvs_handle_t nvsload;
    nvs_open_from_partition("nvs2", key.c_str(), NVS_READONLY, &nvsload);
    nvs_get_blob(nvsload, "blob", NULL, &len);
    nvs_close(nvsload);
    return len == sizeof(PresetData);
}

String PresetManager::getSlotKey(uint8_t slot) {
    return "preset_" + String(slot);
}
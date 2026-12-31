/**
 * @file preset_manager.cpp
 * @brief See preset_manager.h
 */

#include "preset_manager.h"
#include <memory>
#include <mutex>
#include <new>
#include <string.h>
#include "preset_v20.h"
#include "../../effects/dsp_blocks.h"
#include "../../utils/crc16.h"
#include "../../utils/debug_log.h"

#define TAG "PRESET"

#define PRESET_VERSION 1
#define PRESET_HEAD    6
// All slots of this size, and a copy while one is replaced, fit into the partition of the 16 MB table. That of the 4 MB table
// is one page smaller: there NVS may refuse to replace one of five full slots, which then keeps what it had.
#define PRESET_MAX     6000

typedef std::lock_guard<std::recursive_mutex> Hold;

// ─────────────────────────────────────────────────────────────────────────────
// Data of a preset
// ─────────────────────────────────────────────────────────────────────────────

static uint16_t presetCrc(const uint8_t* d, size_t n) { return blobCrc(d + 4, n - 4, blobCrc(d, 2)); }

/** What runs now, still without the checksum. Returns the length, 0: it does not fit. */
static size_t packPreset(const DspPipeline& pl, uint8_t* d) {
    const DspGraph* g = pl.getGraph();
    if (!g) return 0;
    const size_t graph = graphPack(*g, d + PRESET_HEAD);
    size_t n = PRESET_HEAD + graph;
    for (size_t i = 0; i < g->nNodes; i++) {
        DspModule* m = g->node[i].kind < BLOCK_TYPES ? pl.getModuleById(g->node[i].id) : nullptr;
        if (!m) continue;
        const size_t len = packBlock(*m, d + n, PRESET_MAX - n);
        if (!len) return 0;
        n += len;
    }
    d[0] = PRESET_VERSION; d[1] = 0;
    d[4] = (uint8_t)graph; d[5] = (uint8_t)(graph >> 8);
    return n;
}

/** Graph and block records of a stored preset. false: damaged, or from a later version. */
static bool unpackPreset(const uint8_t* d, size_t n, DspGraph& g, const uint8_t*& records, size_t& size) {
    if (n < PRESET_HEAD || d[0] != PRESET_VERSION || presetCrc(d, n) != (uint16_t)(d[2] | d[3] << 8)) return false;
    const size_t graph = d[4] | d[5] << 8;
    if (graph > n - PRESET_HEAD || !graphUnpack(d + PRESET_HEAD, graph, g)) return false;
    records = d + PRESET_HEAD + graph;
    size    = n - PRESET_HEAD - graph;
    return true;
}

/** Every block that exists: its record, or factory values. Audio task, between two blocks. */
static void applyRecords(DspPipeline& pl, const uint8_t* records, size_t size) {
    for (uint8_t id = 1; id < BLOCK_ID_PORT; id++) {
        DspModule* m = pl.getModuleById(id);
        if (!m) continue;
        const uint8_t* r = nullptr;
        size_t len = 0;
        for (size_t at = 0; !r && size - at >= BLOCK_RECORD_HEADER; at += len) {
            const uint8_t* q = records + at;
            len = BLOCK_RECORD_HEADER + q[3] + (size_t)q[4] * q[5];
            if (len > size - at) break;
            if (q[0] == id && q[1] == m->getBlockType()) r = q;
        }
        if (r) applyBlock(*m, r, len);
        else   resetBlock(*m);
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
    if (!hasMainMenuParam()) {
        MainMenuParam mm = {};
        saveMainMenuParam(&mm);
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

bool PresetManager::isStored(uint8_t slot) {
    nvs_handle_t nvs;
    if (slot >= MAX_PRESET_SLOTS || nvs_open_from_partition("nvs2", getSlotKey(slot).c_str(), NVS_READONLY, &nvs) != ESP_OK) return false;
    size_t n = 0;
    const bool there = nvs_get_blob(nvs, "preset", nullptr, &n) == ESP_OK || nvs_get_blob(nvs, "blob", nullptr, &n) == ESP_OK;       // "blob": older firmware
    nvs_close(nvs);
    return there;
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
// savePreset
// ─────────────────────────────────────────────────────────────────────────────

bool PresetManager::savePreset(uint8_t slot, DspPipeline& pipeline) {
    if (slot >= MAX_PRESET_SLOTS) return false;

    // Copied by the audio task between two blocks: after every command sent before, and none of them half done
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[PRESET_MAX]);
    size_t n = 0;
    if (data) {
        Hold lock(pipeline.graphLock());
        auto job = [&]() { n = packPreset(pipeline, data.get()); };
        onAudio(job, true);
    }
    if (!n) {
        LOG_ERROR(TAG, "Slot %d not saved: %s", slot, data ? "more blocks than a slot can hold" : "no memory");
        return false;
    }
    const uint16_t crc = presetCrc(data.get(), n);      // here: too slow for the audio task
    data[2] = (uint8_t)crc; data[3] = (uint8_t)(crc >> 8);

    g_inNvsSaving = true;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open_from_partition("nvs2", getSlotKey(slot).c_str(), NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_blob(nvs, "preset", data.get(), n);
        if (err == ESP_OK) err = nvs_commit(nvs);
        // What older firmware saved there would count more: only now it can go
        for (const char* key : { "graph", "order", "suborder", "sub", "blob" }) {
            if (err != ESP_OK) break;
            err = nvs_erase_key(nvs, key);
            if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_OK;
        }
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    g_inNvsSaving = false;

    if (err != ESP_OK) { LOG_ERROR(TAG, "Slot %d not saved: NVS error 0x%x (%u bytes)", slot, (unsigned)err, (unsigned)n); return false; }
    LOG_INFO(TAG, "Saved preset to slot %d (%u bytes)", slot, (unsigned)n);
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// loadPreset
// ─────────────────────────────────────────────────────────────────────────────

bool PresetManager::prepare(DspPipeline& pl, DspPipeline::GraphUpdate& u, uint8_t slot, bool viaQueue) {
    GraphResult r = pl.prepareGraph(u);
    if (r.err == GRAPH_ERR_MEMORY) {
        // The blocks of the preset in use may be in the way. Without them this one has the memory it was saved with.
        std::unique_ptr<DspPipeline::GraphUpdate> f(new (std::nothrow) DspPipeline::GraphUpdate);
        if (f) pl.factoryGraph(f->graph);
        if (f && pl.prepareGraph(*f).err == GRAPH_OK) {
            auto use = [&]() { pl.useGraph(*f); };
            onAudio(use, viaQueue);
            f.reset();
            for (int ms = 0; ms < 400 && pl.graphBusy(); ms += 2) {
                auto quiet = [&]() { pl.serviceGraph(true); };      // no sound, so nobody else switches
                if (viaQueue && _aq && !_aq->audioIdlePublic()) delay(2);
                else onAudio(quiet, viaQueue);
            }
            pl.freeRetired();
            r = pl.prepareGraph(u);
        }
    }
    if (r.err == GRAPH_OK) return true;
    LOG_WARN(TAG, "Slot %d: effect graph refused (error %d, block %d), using the factory graph", slot, (int)r.err, r.node);
    pl.factoryGraph(u.graph);
    return pl.prepareGraph(u).err == GRAPH_OK;
}

bool PresetManager::load(uint8_t slot, DspPipeline& pipeline, PresetPostApplyFn post, void* postCtx, bool viaQueue) {
    if (slot >= MAX_PRESET_SLOTS) return false;
    std::unique_ptr<DspPipeline::GraphUpdate> u(new (std::nothrow) DspPipeline::GraphUpdate);
    if (!u) { LOG_ERROR(TAG, "Slot %d not loaded: no memory", slot); return false; }

    // Reading and checking stays on the task of the caller
    std::unique_ptr<uint8_t[]> data;
    const uint8_t* records = nullptr;
    size_t size = 0;
    int    found = 0;                                   // 1: there is something, -1: no memory to read it
    auto readNew = [&](nvs_handle_t h) {
        size_t n = 0;
        if (nvs_get_blob(h, "preset", nullptr, &n) != ESP_OK || !n) return 0;
        data.reset(new (std::nothrow) uint8_t[n]);
        if (!data) return -1;
        if (nvs_get_blob(h, "preset", data.get(), &n) == ESP_OK && unpackPreset(data.get(), n, u->graph, records, size)) return 1;
        LOG_WARN(TAG, "Slot %d: damaged preset", slot);
        return 0;
    };
    auto readOld = [&](nvs_handle_t h) {
        const int n = readV20(h, pipeline, u->graph, data);
        records = data.get();
        size    = n > 0 ? (size_t)n : 0;
        return n > 0 ? 1 : n;
    };
    nvs_handle_t nvs;
    if (nvs_open_from_partition("nvs2", getSlotKey(slot).c_str(), NVS_READONLY, &nvs) == ESP_OK) {
        const bool old = savedByV20(nvs);
        if (old)            found = readOld(nvs);
        if (!found)         found = readNew(nvs);
        if (!found && !old) found = readOld(nvs);       // defaults of older firmware, or a slot from before chain orders
        nvs_close(nvs);
    }
    if (found < 0) { LOG_ERROR(TAG, "Slot %d not loaded: no memory", slot); return false; }
    if (!found) { pipeline.factoryGraph(u->graph); size = 0; }

    Hold lock(pipeline.graphLock());
    if (!prepare(pipeline, *u, slot, viaQueue)) { LOG_ERROR(TAG, "Slot %d not loaded: no effect graph", slot); return false; }
    if (viaQueue && _aq && !pipeline.isRunning(*u)) {
        // Another graph: fade out before the new parameters, so that they are not heard on the old graph.
        pipeline.requestSilence();
        for (int ms = 0; ms < 60 && !pipeline.isSilent() && !_aq->audioIdlePublic(); ms += 2) delay(2);
    }

    // Between two blocks, as ONE job, so the preset appears atomically
    auto job = [&]() {
        pipeline.useGraph(*u);
        applyRecords(pipeline, records, size);
        if (post) post(postCtx, pipeline);
        currentpresetidx = slot;
    };
    onAudio(job, viaQueue);

    LOG_INFO(TAG, "Loaded preset from slot %d%s", slot, found ? "" : " (empty: factory settings)");
    return true;
}

bool PresetManager::reinit(DspPipeline& pipeline, int32_t sampleRate, int32_t numChannels) {
    Hold lock(pipeline.graphLock());                    // before the queue, as everywhere
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[PRESET_MAX]);
    size_t n = 0;
    auto job = [&]() {
        // init() keeps the graph and its blocks, but not their values. The volume is in no preset
        n = data ? packPreset(pipeline, data.get()) : 0;
        const int16_t volume = pipeline.getMMParamGain().getGainDb();
        pipeline.init(sampleRate, numChannels);
        if (n) {
            const size_t head = PRESET_HEAD + (data[4] | data[5] << 8);
            applyRecords(pipeline, data.get() + head, n - head);
        } else {
            load(getCurrentSlotIndex(), pipeline, nullptr, nullptr, false);
        }
        pipeline.getMMParamGain().setGainDb(volume);
    };
    if (_aq) _aq->exclusive(job);
    else     job();
    if (n) LOG_INFO(TAG, "Graph and settings kept (%u bytes)", (unsigned)n);
    else   LOG_WARN(TAG, "Graph and settings not kept: %s", data ? "more blocks than a slot can hold" : "no memory");
    return n != 0;
}

// ─────────────────────────────────────────────────────────────────────────────
// loadMainMenuParam/saveMainMenuParam
// ─────────────────────────────────────────────────────────────────────────────

void applyMainMenuParam(void* ctx, DspPipeline& pl) {
    const MainMenuParam& mm = *static_cast<const MainMenuParam*>(ctx);
    applyMenuVolume(mm, pl);
    for (uint8_t i = 0; i < 3; i++) applyMenuTone(mm, i, pl);
}

void applyMenuVolume(const MainMenuParam& mm, DspPipeline& pl) {
    pl.getMMParamGain().setGainDb(FLOAT_TO_DB_Q8(mm.vol));
    pl.getMMParamGain().setMute(mm.vol <= MENU_VOLUME_MIN_DB);
}

void applyMenuTone(const MainMenuParam& mm, uint8_t tone, DspPipeline& pl) {
    EQFilterParams p = pl.getPreEq().getBandParams(tone);
    p.gain = FLOAT_TO_DB_Q8(mm.tone[tone]);
    pl.getPreEq().setBand(tone, p);
}

// Up to December 2026: volume 0..32 = silent..0 dB, bass, mid, treble 0..100 = -16..+16 dB
constexpr size_t OLD_MENU_BYTES = 4;

void PresetManager::loadMainMenuParam(MainMenuParam* param) {
    if (!param) return;
    *param = {};
    nvs_handle_t nvsload;
    esp_err_t openErr = nvs_open("main_menu_param", NVS_READONLY, &nvsload);
    if (openErr != ESP_OK) {
        LOG_WARN(TAG, "main_menu_param nvs_open failed (err=%d)", openErr);
        return;
    }

    union { MainMenuParam now; int8_t old[OLD_MENU_BYTES]; } b;
    size_t len = sizeof(b);  // buffer capacity, input to nvs_get_blob
    esp_err_t getErr = nvs_get_blob(nvsload, "blob", &b, &len);
    nvs_close(nvsload);

    if (getErr == ESP_OK && len == OLD_MENU_BYTES) {
        const int8_t* o = b.old;
        const MainMenuParam was = { MENU_VOLUME_MIN_DB + 2.0f * o[0], { 0.32f * (o[1] - 50), 0.32f * (o[2] - 50), 0.32f * (o[3] - 50) } };
        b.now = was;
    } else if (getErr != ESP_OK || len != sizeof(MainMenuParam)) {
        LOG_WARN(TAG, "main_menu_param read failed (err=%d, got %u, expected %u)",
            getErr, (unsigned)len, (unsigned)sizeof(MainMenuParam));
        return;
    }
    auto inside = [](float v, float low, float high) { return v == v ? constrain(v, low, high) : 0.0f; };
    param->vol = inside(b.now.vol, MENU_VOLUME_MIN_DB, 0.0f);
    for (int i = 0; i < 3; i++) param->tone[i] = inside(b.now.tone[i], -24.0f, 24.0f);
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

bool PresetManager::hasMainMenuParam() {
    size_t len = 0;
    nvs_handle_t nvsload;
    if (nvs_open("main_menu_param", NVS_READONLY, &nvsload) != ESP_OK) return false;
    nvs_get_blob(nvsload, "blob", NULL, &len);
    nvs_close(nvsload);
    return len == sizeof(MainMenuParam) || len == OLD_MENU_BYTES;
}

String PresetManager::getSlotKey(uint8_t slot) {
    return "preset_" + String(slot);
}

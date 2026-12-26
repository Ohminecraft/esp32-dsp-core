// Presets and the effect graph: slots of older firmware, a round trip, damaged data. Real PresetManager and pipeline on a
// fake NVS.
#include <Arduino.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#define private public
#define protected public
#include "control/param/preset_manager.h"
#undef private
#undef protected

HardwareSerial Serial, Serial0;
void logPrintf(Print*, const char*, ...) {}
volatile bool g_inNvsSaving = false;

// ── NVS ─────────────────────────────────────────────────────────────────────
typedef std::map<std::string, std::vector<uint8_t>> Space;
static std::map<std::string, Space> g_nvs;
static std::vector<std::string> g_open;                      // handle - 1 = index
static bool valid(nvs_handle_t h) { return h > 0 && h <= g_open.size(); }
esp_err_t nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) {
    if (mode == NVS_READONLY && !g_nvs.count(ns)) return ESP_ERR_NVS_NOT_FOUND;
    g_nvs[ns]; g_open.push_back(ns); *h = (nvs_handle_t)g_open.size(); return ESP_OK;
}
esp_err_t nvs_open_from_partition(const char*, const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) { return nvs_open(ns, mode, h); }
esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) {
    if (!valid(h)) return ESP_ERR_NVS_INVALID_HANDLE;
    Space& s = g_nvs[g_open[h - 1]];
    if (!s.count(key)) return ESP_ERR_NVS_NOT_FOUND;
    const std::vector<uint8_t>& v = s[key];
    if (out && *len < v.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    if (out) memcpy(out, v.data(), v.size());
    *len = v.size(); return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* d, size_t n) { if (!valid(h)) return ESP_ERR_NVS_INVALID_HANDLE; g_nvs[g_open[h - 1]][key].assign((const uint8_t*)d, (const uint8_t*)d + n); return ESP_OK; }
esp_err_t nvs_get_u8(nvs_handle_t h, const char* key, uint8_t* out) { size_t n = 1; return nvs_get_blob(h, key, out, &n); }
esp_err_t nvs_set_u8(nvs_handle_t h, const char* key, uint8_t v) { return nvs_set_blob(h, key, &v, 1); }
esp_err_t nvs_erase_key(nvs_handle_t h, const char* key) { return !valid(h) ? ESP_ERR_NVS_INVALID_HANDLE : g_nvs[g_open[h - 1]].erase(key) ? ESP_OK : ESP_ERR_NVS_NOT_FOUND; }
esp_err_t nvs_commit(nvs_handle_t) { return ESP_OK; }
void nvs_close(nvs_handle_t) {}
esp_err_t nvs_flash_init_partition(const char*) { return ESP_OK; }
esp_err_t nvs_flash_erase_partition(const char*) { return ESP_OK; }

static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  preset: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

typedef std::vector<uint8_t> Ids;
static DspPipeline* pl;
static PresetManager pm;
static Space& slot(int i) { return g_nvs["preset_" + std::to_string(i)]; }
static Ids order(bool sub) { uint8_t b[32]; const size_t n = pl->getOrder(*pl->getGraph(), sub, b); return Ids(b, b + n); }
static Ids reversed(Ids v) { return Ids(v.rbegin(), v.rend()); }
static bool same(const DspGraph& a, const DspGraph& b) { return !memcmp(&a, &b, sizeof(a)); }
static bool use(const DspGraph& g) {
    auto u = std::make_unique<DspPipeline::GraphUpdate>(); u->graph = g;
    if (pl->prepareGraph(*u).err != GRAPH_OK) return false;
    pl->useGraph(*u); pl->serviceGraph(true); return true;
}
// Dynamic Bass left out; where the sub is taken from: `sub` = module ID
static DspGraph drawing(uint8_t tapAfter) {
    DspGraph g; pl->factoryGraph(g);
    auto idOf = [&](uint8_t kind) { for (int i = 0; i < g.nNodes; i++) if (g.node[i].kind == kind) return g.node[i].id; return (uint8_t)0xFF; };
    const uint8_t gone = idOf(MODULE_ID_DYNAMIC_BASS); uint8_t src = 0;
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == gone) { src = g.wire[i].src; g.wire[i] = g.wire[--g.nWires]; g.wire[g.nWires] = {}; break; }
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].src == gone) g.wire[i].src = src;
    for (int i = 0; i < g.nWires; i++) if (g.wire[i].dst == idOf(GRAPH_KIND_MONO)) g.wire[i].src = idOf(tapAfter);
    g.node[4].x = 9;                                        // moved in the drawing
    return g;
}

int main() {
    pl = new (calloc(1, sizeof(DspPipeline))) DspPipeline;
    pl->init(48000, 2);
    pm.init();
    DspGraph factory; pl->factoryGraph(factory);
    const Ids m0 = order(false), s0 = order(true);

    // Slots written before there was a graph
    check(!slot(0).count("graph") && pm.loadPreset(0, *pl) && same(*pl->getGraph(), factory), "a slot without any order gets the factory graph");
    slot(1)["order"] = reversed(m0);
#ifdef USING_SUB_OUT
    slot(1)["suborder"] = reversed(s0);
#endif
    check(pm.loadPreset(1, *pl) && order(false) == reversed(m0) && order(true) == reversed(s0), "a slot of v20 keeps its chain order");
    slot(2)["order"] = Ids{ 1, 2, 3 };
    check(pm.loadPreset(2, *pl) && same(*pl->getGraph(), factory), "a wrong order gives the factory graph");

    // Two plain chains: saved for both kinds of firmware
    pm.loadPreset(1, *pl); pl->serviceGraph(true);
    DspGraph moved = *pl->getGraph(); moved.node[5].x = 7; use(moved);
    pl->getCompander().setThreshold(-33);
    check(pm.savePreset(3, *pl) && slot(3).count("graph") && slot(3)["order"] == reversed(m0), "plain chains: graph and order are stored");
    pm.loadPreset(0, *pl); pm.loadPreset(3, *pl);
    check(same(*pl->getGraph(), moved) && pl->getCompander()._thresholdDb == -33, "plain chains: read back with the drawing");
    const Ids blob = slot(3)["graph"];
    slot(3)["order"] = m0;
    check(pm.loadPreset(3, *pl) && order(false) == m0, "slot saved again by an older firmware: its order counts");

    // Something else than two chains
    const DspGraph d = drawing(MODULE_ID_EXCITER);
    check(use(d) && pl->getOrder(d, false, std::make_unique<uint8_t[]>(32).get()) == 0, "a block left out, another sub source: accepted");
    check(pm.savePreset(3, *pl) && !slot(3).count("order") && !slot(3).count("suborder"), "stored without an order: older firmware uses its default");
    pm.loadPreset(0, *pl); check(same(*pl->getGraph(), factory), "another preset brings its own graph");
    pm.loadPreset(3, *pl); check(same(*pl->getGraph(), d), "read back equal");
    pl->serviceGraph(true);
    for (int i = 0; i < 100 && pl->graphBusy(); i++) pl->serviceGraph(true);
    pm.loadPreset(3, *pl); check(!pl->graphBusy(), "the same graph again does not interrupt the sound");
    pl->init(96000, 2); check(same(*pl->getGraph(), d), "a new sample rate keeps the graph");
    slot(3)["order"] = reversed(m0);
    check(pm.loadPreset(3, *pl) && order(false) == reversed(m0), "older firmware saved over it: its order counts");

    // Bad data
    slot(4)["graph"] = blob; slot(4)["graph"][20] ^= 4;
    check(pm.loadPreset(4, *pl) && same(*pl->getGraph(), factory), "damaged graph: factory graph");
    DspGraph bad = factory; bad.nWires--; bad.wire[bad.nWires] = {};
    uint8_t b[GRAPH_BLOB_MAX]; const size_t n = graphPack(bad, b); slot(4)["graph"].assign(b, b + n);
    use(d);
    check(pm.loadPreset(4, *pl) && same(*pl->getGraph(), factory), "graph that breaks a rule: factory graph");

    // While music is playing: a fake audio task that needs three blocks to fade out
    AudioCmdQueue q; pm.setAudioQueue(&q);
    pm.savePreset(4, *pl); use(factory); for (int i = 0; i < 100 && pl->graphBusy(); i++) pl->serviceGraph(true);
    use(d); pm.savePreset(3, *pl); for (int i = 0; i < 100 && pl->graphBusy(); i++) pl->serviceGraph(true);
    std::atomic<bool> stop{ false };
    std::atomic<int> level{ 3 };
    std::thread audio([&] { while (!stop) {
        level = pl->graphBusy() ? std::max(0, level - 1) : 3; q.drain(); pl->serviceGraph(level == 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    } });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    int at = -1;                                            // level when the parameters were applied
    struct Ctx { std::atomic<int>* level; int* at; } ctx{ &level, &at };
    auto post = [](void* c, DspPipeline&) { *((Ctx*)c)->at = *((Ctx*)c)->level; };
    check(pm.loadPreset(0, *pl, post, &ctx) && at == 0, "playing, another graph: applied in silence");
    for (int i = 0; i < 500 && pl->graphBusy(); i++) delay(1);
    check(!pl->graphBusy() && same(*pl->getGraph(), factory), "playing: the sound comes back");
    check(pm.loadPreset(0, *pl, post, &ctx) && at == 3 && !pl->graphBusy(), "playing, same graph: no gap");
    stop = true; audio.join();
    return fails ? 1 : 0;
}

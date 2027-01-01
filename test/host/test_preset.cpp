// Presets (PresetManager behind the real command dispatcher): what is saved comes back with the drawing, the added blocks and
// the sound, whatever was loaded before; which data in a slot count; damaged data, full NVS, too little memory; loading while
// the sound runs.
//   test_preset <slots written by firmware v20, see test_slots.cpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include <Arduino.h>
#define private public
#define protected public
#include "fake_control.h"
#undef private
#undef protected
#include "edit_graph.h"
#include "effects/dsp_blocks.h"

static int fails = 0;
static void check(bool ok, const char* name, int value = 0) { printf("%s  preset: %s (%d)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static Space& slot(int i) { return g_nvs["preset_" + std::to_string(i)]; }
static bool same(const DspGraph& a, const DspGraph& b) { return !memcmp(&a, &b, sizeof(a)); }
static const DspGraph& now() { return *pl->getGraph(); }
static DspGraph factory() { DspGraph g; pl->factoryGraph(g); return g; }
static void settle() { for (int i = 0; i < 200 && pl->graphBusy(); i++) pl->serviceGraph(true); pl->freeRetired(); }
static bool use(const DspGraph& g) {
    auto u = std::make_unique<DspPipeline::GraphUpdate>(); u->graph = g;
    if (pl->prepareGraph(*u).err != GRAPH_OK) return false;
    pl->useGraph(*u); settle(); return true;
}
static bool ok(const Frames& all) { Bytes last; for (const Frame& f : all) if (f.cmd == CMD_ACK_RESPONSE) last = f.data; return last == Bytes{ 0 }; }
static bool save(int i) { return ok(send(CMD_SAVE_PRESET, MODULE_ID_SYSTEM, { (uint8_t)i })); }
static bool load(int i) { const bool r = ok(send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { (uint8_t)i })); settle(); return r; }

// Everything the device says about the settings of the blocks in the graph, without live values and the number of the preset.
// The switches are in the list of blocks.
static Frames state() {
    Frames v;
    for (Frame& f : Frames(send(CMD_GET_ALL_STATE))) {
        if (f.cmd == CMD_REPORT_ISF || f.cmd == CMD_GET_CURRENT_PRESET_INDEX || f.cmd == CMD_REPORT_ENABLE_MASK) continue;
        if (f.module != MODULE_ID_SYSTEM && f.cmd != CMD_REPORT_CHAIN_ORDER && !graphFindNode(now(), f.module)) continue;
        if (f.cmd == CMD_REPORT_BLOCKS) for (size_t i = 5; i < f.data.size(); i += 5) f.data[i] = f.data[i + 1] = 0;     // load
        v.push_back(f);
    }
    return v;
}
// What it says about one block
static Frames about(const Frames& all, uint8_t id) { Frames v; for (const Frame& f : all) if (f.module == id && f.cmd != CMD_REPORT_ENABLE_MASK && f.cmd != CMD_REPORT_CHAIN_ORDER) v.push_back(f); return v; }
static bool equal(const Frames& a, const Frames& b) {
    for (size_t i = 0; i < a.size() || i < b.size(); i++) {
        if (i < a.size() && i < b.size() && a[i] == b[i]) continue;
        for (const Frames* v : { &a, &b }) if (i < v->size()) { printf("      %02x %02x ", (*v)[i].cmd, (*v)[i].module); for (uint8_t x : (*v)[i].data) printf("%02x", x); printf("\n"); }
        return false;
    }
    return true;
}
static std::vector<DspModule*> blocks() { std::vector<DspModule*> v; for (int id = 1; id < 0x80; id++) if (DspModule* m = pl->getModuleById((uint8_t)id)) v.push_back(m); return v; }
// The same noise and bass from a clean start
static std::vector<float> sound() {
    for (DspModule* m : blocks()) {
        float quiet[2 * DSP_FRAME_SIZE] = {};
        m->setScratchpad(&pl->scratchpad);
        for (int i = 0; i < 8; i++) m->process(quiet, DSP_FRAME_SIZE);      // the filters of the exciter run 10 ms unused after a new dry level
        m->reset();
        // A flat EQ stops working after a second, which changes the last bit
        const auto awake = [](ParametricEQ& e) { e._flatRun = e._sampleRate; };
        if (m->getBlockType() == BLOCK_EQ) awake(static_cast<ParametricEQ&>(*m));
        if (m->getBlockType() == BLOCK_LEFTRIGHT_EQ) { auto& e = static_cast<LeftRightEQ&>(*m); awake(e.getEqLeft()); awake(e.getEqRight()); }
        if (m->getBlockType() == BLOCK_DYNAMIC_EQ) { auto& e = static_cast<DynamicEQ&>(*m); awake(e._eqLow); awake(e._eqHigh); }
    }
    for (GraphStep& s : pl->_prog[pl->_active].step) if (s.op == GRAPH_OP_GAIN || s.op == GRAPH_OP_ADD) { MixInput& m = *static_cast<MixInput*>(s.m); m.reset(); m._gain = m._target; }
#ifdef USING_SUB_OUT
    pl->_subWasActive = false;
#endif
    std::vector<float> out; Rng r{ 77 };
    for (int b = 0; b < 40; b++) {
        float x[2 * DSP_FRAME_SIZE]; const float a = b < 15 ? 0.7f : b < 25 ? 0.02f : 0.3f;
        for (int i = 0; i < 2 * DSP_FRAME_SIZE; i++) x[i] = a * (r.step(-500, 500, 0.001f) + 0.5f * sinf(0.008f * (float)(b * DSP_FRAME_SIZE + i / 2)));
        const float* m = pl->processFrame(x, DSP_FRAME_SIZE); out.insert(out.end(), m, m + 2 * DSP_FRAME_SIZE);
#ifdef USING_SUB_OUT
        const float* s = pl->processSub(DSP_FRAME_SIZE); if (s) out.insert(out.end(), s, s + 2 * DSP_FRAME_SIZE);
#endif
    }
    return out;
}
static bool equal(const std::vector<float>& a, const std::vector<float>& b) { return a.size() == b.size() && !memcmp(a.data(), b.data(), a.size() * sizeof(float)); }
// Settings of a board that was never used. `v20`: its default slots have other numbers in ISF bands that are off.
static bool fresh(bool v20 = false) {
    static Frames want; static std::vector<float> heard;
    if (want.empty()) { const auto keep = g_nvs; g_nvs.clear(); startDevice(); load(0); want = state(); heard = sound(); g_nvs = keep; return true; }
    return same(now(), factory()) && (v20 || equal(state(), want)) && equal(sound(), heard);
}

// Some built-in blocks out or somewhere else, some added ones in, many parameters
static void change(Rng& r) {
#ifdef USING_SUB_OUT
    static const uint8_t PLACES[] = { MODULE_ID_DRC, MODULE_ID_POST_GAIN, MODULE_ID_EQ_DSP_1, MODULE_ID_SUB_EQ, MODULE_ID_SUB_GAIN };
#else
    static const uint8_t PLACES[] = { MODULE_ID_DRC, MODULE_ID_POST_GAIN, MODULE_ID_EQ_DSP_1 };
#endif
    static const uint8_t OPTIONAL[] = { MODULE_ID_EXCITER, MODULE_ID_COMPANDER, MODULE_ID_EQ_DSP_2, MODULE_ID_ISF_1, MODULE_ID_LEFTRIGHT_EQ };
    DspGraph g = factory();
    for (uint8_t id : OPTIONAL) {
        if (r.pick(2)) continue;
        removeNode(g, id);
        if (r.pick(2)) insert(g, id, builtinType(id), PLACES[r.pick(sizeof(PLACES))]);
    }
    for (int i = r.pick(6); i > 0; i--) { const uint8_t id = 0x20 + r.pick(0x60); if (!graphFindNode(g, id)) insert(g, id, TYPES[r.pick(sizeof(TYPES))], PLACES[r.pick(sizeof(PLACES))]); }
    if (r.pick(2)) insertMixer(g, 0x90, MODULE_ID_POST_GAIN, MODULE_ID_PRE_GAIN, (int16_t)-r.pick(3000), (uint8_t)r.pick(4));
    for (int i = 0; i < g.nNodes; i++) { g.node[i].x = (uint8_t)r.pick(256); g.node[i].y = (uint8_t)r.pick(256); }
    for (int i = 0; i < g.nNodes; i++) if (!r.pick(6)) setName(g, g.node[i].id, &"abcdefghijklmnopqrstuvwxyz012345"[r.pick(32)]);
    if (!use(g)) { check(false, "a graph of the test was refused"); exit(1); }
    if (graphFindNode(g, 0x90)) for (int i = 0; i < 3; i++) if (!ok(send(CMD_SET_PARAM, 0x90, Bytes{ (uint8_t)(r.pick(2) + 16 * i) } + f32({ (float)r.pick(2) })))) check(false, "an input of a mixer was refused");
    static const uint8_t LIKE[BLOCK_TYPES] = { 0, MODULE_ID_POST_GAIN, MODULE_ID_EQ_DSP_1, MODULE_ID_COMPANDER, MODULE_ID_EXCITER, MODULE_ID_DYNAMIC_BASS, 0, MODULE_ID_DYNAMIC_EQ, MODULE_ID_ISF_1, MODULE_ID_LEFTRIGHT_EQ, MODULE_ID_DRC, MODULE_ID_EXCITER };
    for (int i = 0; i < g.nNodes; i++) {
        if (g.node[i].kind >= BLOCK_TYPES) continue;
        const uint8_t id = g.node[i].id;
        for (int k = 0; k < 12; k++) { const Command c = randomCommand(r, LIKE[g.node[i].kind]); send(c.cmd, id, c.data); }
        if (r.pick(3)) send(CMD_ENABLE_MODULE, id);
        if (r.pick(2)) send(CMD_SET_PARAM, id, Bytes{ PARAM_FILTER_FORM } + f32({ (float)r.pick(2) }));
        for (int k = 0; k < 4; k++) send(CMD_SET_PARAM, id, Bytes{ (uint8_t)(PARAM_HIDDEN + r.pick(8)) } + f32({ r.step(-120, 480, 0.25f) }));
        if (g.node[i].kind != BLOCK_ISF) continue;
        // The fixed level is for tests and not part of a preset. Presets below the highest one that nobody has set work too,
        // but are not reported until the next load.
        IndexSelectableFilter& f = static_cast<IndexSelectableFilter&>(*pl->getModuleById(id));
        f.setOverrideDb(IndexSelectableFilter::ISF_OVERRIDE_AUTO);
        for (uint8_t k = 0; k < f._numPresets; k++) if (!f._presets[k].valid) send(CMD_SET_ISF_PRESET, id, Bytes{ k } + f32({ -30, 0 }));
    }
    for (uint8_t id : { MODULE_ID_PRE_GAIN, MODULE_ID_POST_GAIN }) send(CMD_SET_PARAM, id, Bytes{ 1 } + f32({ 0 }));     // their mute is not part of a preset
}

static void roundTrip() {
    int back = 0, played = 0, again = 0, sizes = 0; size_t most = 0;
    const int N = 40;
    for (int i = 0; i < N; i++) {
        Rng r{ (uint32_t)(i + 1) * 7001u };
        change(r);
        const DspGraph g = now(); const Frames a = state(); const std::vector<float> heard = sound();
        if (!save(1)) continue;
        sizes += slot(1).size() == 1 && slot(1).count("preset"); most = std::max(most, slot(1)["preset"].size());
        change(r); const DspGraph g2 = now(); const Frames b = state(); save(2);
        load(1); back += same(now(), g) && equal(state(), a); played += equal(sound(), heard);
        load(2); back += same(now(), g2) && equal(state(), b);
        if (i % 4) continue;
        startDevice(); load(1); again += same(now(), g) && equal(state(), a) && equal(sound(), heard);
    }
    check(sizes == N, "one record per slot; the largest one in bytes", (int)most);
    check(back == 2 * N, "what was saved comes back, drawing and values", back);
    check(played == N, "and sounds the same, sample by sample", played);
    check(again == N / 4, "also after a restart", again);
}

static void empty() {
    g_nvs.clear(); startDevice();
    int written = 0; for (int i = 0; i < MAX_PRESET_SLOTS; i++) written += (int)slot(i).size();
    check(written == 0, "a new board: nothing is written at the start", written);
    Rng r{ 5 }; change(r);
    check(load(0) && fresh(), "an empty slot gives the factory settings");
    check(!ok(send(CMD_LOAD_PRESET, MODULE_ID_SYSTEM, { MAX_PRESET_SLOTS })) && !ok(send(CMD_SAVE_PRESET, MODULE_ID_SYSTEM, { MAX_PRESET_SLOTS })), "no such slot");
    load(3); int reported = -1; for (const Frame& f : Frames(send(CMD_GET_ALL_STATE))) if (f.cmd == CMD_GET_CURRENT_PRESET_INDEX) reported = f.data[0];
    check(reported == 3 && pm.getCurrentSlotIndex() == 3, "the slot in use is reported, and loaded again after a restart", reported);
}

// ── Slots of older firmware ──
static void older(const char* file) {
    FILE* f = fopen(file, "rb");
    if (!f || !readSlots(f)) { check(false, "slots of v20 in the file"); return; }
    fclose(f);
    const auto v20 = g_nvs;
    startDevice();
    int left = 0;
    for (int i = 1; i < MAX_PRESET_SLOTS; i++) {
        load(i);
        // The numbers of a DRC band and what it calculated from them belong together (v20 forgot to do that after a load)
        std::vector<DRC*> all = { &pl->getDrc() };
#ifdef USING_SUB_OUT
        all.push_back(&pl->getSubDrc());
#endif
        for (DRC* d : all) for (int b = 0; b < 4; b++) { const DRCBand was = d->_bands[b]; d->recalcBand(b); if (memcmp(&was, &d->_bands[b], sizeof(was))) left++; }
    }
    check(left == 0, "slots of v20: every DRC band works with the numbers of the preset", left);
    load(1); const Frames s = state(); const DspGraph g = now(); const std::vector<float> heard = sound();
    check(slot(1) == v20.at("preset_1") && save(1) && slot(1).size() == 1 && slot(1).count("preset"), "a load does not touch the slot, a save replaces it");
    load(2); load(1);
    check(equal(state(), s) && same(now(), g) && equal(sound(), heard), "a slot of v20 saved in the new form is still the same");

    // v20 again on the board
    const Space mine = slot(1), its = v20.at("preset_2");
    load(2); const Frames s2 = state();
    slot(1) = its; slot(1)["preset"] = mine.at("preset");
    load(1); check(equal(state(), s2), "v20 saved over it: its settings count");
    slot(1) = mine; slot(1)["blob"] = v20.at("preset_0").at("blob");
    load(1); check(equal(state(), s) && same(now(), g), "v20 only started and wrote its default into the slot: the preset counts");
    slot(1).erase("preset"); Rng r{ 6 }; change(r);
    load(1); check(fresh(true), "only that default: factory settings");
    slot(1) = its; slot(1)["blob"].pop_back(); slot(1)["preset"] = mine.at("preset");
    load(1); check(equal(state(), s), "the struct of another firmware: the preset counts");
    slot(1).erase("preset"); change(r);
    load(1); check(fresh(), "nothing else in the slot: factory settings");
    slot(1) = its; slot(1)["blob"][2632] = 0; change(r);
    load(1); check(fresh(), "a struct marked as not valid: factory settings");
#ifdef USING_SUB_OUT
    // v19 did not know the polarity of the sub: its struct ends before it
    slot(1) = its; slot(1)["sub"][512] = 1; load(1); const Frames inverted = about(state(), MODULE_ID_SUB_GAIN);
    slot(1)["sub"][512] = 0;                load(1); const Frames normal = state();
    slot(1)["sub"].resize(512); change(r);  load(1);
    check(equal(state(), normal) && about(state(), MODULE_ID_SUB_GAIN) != inverted, "a slot of v19: all of the sub, polarity normal");
    slot(1) = its; slot(1).erase("sub"); change(r); load(1);
    const Frames part = state();
    load(0); const Frames base = state();
    int kept = 0, reset = 0;
    static const uint8_t SUB[] = { MODULE_ID_SUB_DYNAMIC_BASS, MODULE_ID_SUB_EQ, MODULE_ID_SUB_DYNAMIC_EQ, MODULE_ID_SUB_DRC, MODULE_ID_SUB_GAIN };
    for (uint8_t id : SUB) reset += about(part, id) == about(base, id);
    for (uint8_t id : { MODULE_ID_COMPANDER, MODULE_ID_DRC, MODULE_ID_EQ_DSP_1 }) kept += about(part, id) == about(s2, id);
    check(reset == 5 && kept == 3, "a slot from before the sub output: factory settings for the sub, the rest as saved", reset * 10 + kept);
#endif

    // The first firmware with a graph: key "graph" next to the structs. This one is from there: Dynamic Bass left out, the
    // exciter moved, the sub taken after the exciter.
    slot(1) = its; slot(1).erase("order"); slot(1).erase("suborder");
#ifdef USING_SUB_OUT
    static const char* V1 =
        "0118170000008eb400800000010e0100020d020003010201040202020503090318820309070f020508050206090b02070a0602080b0702090c0a020a"
        "0d08020b0e09020c0f81020d1084030111110302121503031312030414130305150c0306161403071710030800010000000102000000020300000003"
        "0400000004050000001718000000050700000007080000000809000000090a0000000a0b0000000b0c0000000c0d0000000d0e0000000e0f00000005"
        "100000001011000000111200000012130000001314000000141500000015160000001617000000";
#else
    static const char* V1 =
        "01100f000000a27200800000010e0100020d02000301020104020202050309031081020e070f020508050206090b02070a0c02080b0602090c07020a"
        "0d0a020b0e08020c0f09020d000100000001020000000203000000030400000004050000000f10000000050700000007080000000809000000090a00"
        "00000a0b0000000b0c0000000c0d0000000d0e0000000e0f000000";
#endif
    Bytes blob; unsigned b; for (const char* p = V1; sscanf(p, "%2x", &b) == 1; p += 2) blob.push_back((uint8_t)b);
    slot(1)["graph"] = blob;
    load(1); const DspGraph d = now(); const Frames withGraph = state();
    check(!graphFindNode(d, MODULE_ID_DYNAMIC_BASS) && graphFindNode(d, MODULE_ID_EXCITER) && graphFindNode(d, MODULE_ID_EXCITER)->x == 90 && about(withGraph, MODULE_ID_DRC) == about(s2, MODULE_ID_DRC), "a drawing of the first graph firmware");
    slot(1) = its; slot(1)["graph"] = blob; load(1); check(equal(state(), s2), "with a chain order that differs: v20 saved last, its order counts");
    slot(1).erase("order"); slot(1).erase("suborder"); slot(1)["graph"][20] ^= 4; load(1);
    check(graphFindNode(now(), MODULE_ID_DYNAMIC_BASS) != nullptr, "a damaged drawing: the factory graph");
}

// ── Damaged data ──
static uint16_t crc(const uint8_t* d, size_t n, uint16_t c = 0xFFFF) {      // CRC-16/CCITT-FALSE
    while (n--) { c ^= (uint16_t)(*d++ << 8); for (int i = 0; i < 8; i++) c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1); }
    return c;
}
static void damaged() {
    g_nvs.clear(); startDevice();
    Rng r{ 11 }; change(r); save(1);
    const Bytes good = slot(1)["preset"];
    check(good[0] == 1 && (good[2] | good[3] << 8) == crc(good.data() + 4, good.size() - 4, crc(good.data(), 2)), "form of the data: version, CRC-16", (int)good.size());
    int taken = 0;
    for (size_t i = 0; i < good.size(); i += 1 + i / 40) { Bytes bad = good; bad[i] ^= (uint8_t)(1 << r.pick(8)); slot(1)["preset"] = bad; load(1); taken += !same(now(), factory()); }
    for (size_t n = 0; n < good.size(); n += 1 + n / 40) { slot(1)["preset"].assign(good.begin(), good.begin() + n); load(1); taken += !same(now(), factory()); }
    check(taken == 0 && fresh(), "a wrong bit or a missing end: factory settings", taken);
    const auto sum = [](Bytes& b) { const uint16_t c = crc(b.data() + 4, b.size() - 4, crc(b.data(), 2)); b[2] = (uint8_t)c; b[3] = (uint8_t)(c >> 8); };
    load(0); const Frames base = state();
    use(factory()); send(CMD_SET_PARAM, MODULE_ID_COMPANDER, Bytes{ 0 } + f32({ -33 })); save(1);
    Bytes other = slot(1)["preset"]; size_t at = 6 + (other[4] | other[5] << 8); while (other[at] != MODULE_ID_COMPANDER) at += 6 + other[at + 3] + other[at + 4] * other[at + 5];
    other[at + 1] = BLOCK_EXCITER; sum(other); slot(1)["preset"] = other; load(1);
    check(about(state(), MODULE_ID_COMPANDER) == about(base, MODULE_ID_COMPANDER), "a record for another type of block: factory values");
    // Right checksum around nonsense (a file somebody edited): any result, but no crash and no block that is lost
    const size_t heap = g_heap.blocks; int graphs = 0;
    for (int i = 0; i < 3000; i++) {
        Bytes bad = good;
        for (int k = 1 + r.pick(6); k > 0; k--) bad[4 + r.pick((int)bad.size() - 4)] = (uint8_t)r.pick(256);
        if (!r.pick(4)) bad.resize(6 + r.pick((int)bad.size() - 6));
        sum(bad); slot(1)["preset"] = bad; if (!load(1)) { printf("FAIL  preset: load refused\n"); fails++; break; }
        graphs += !same(now(), factory());
        if (i % 50 == 0) { float x[2 * DSP_FRAME_SIZE] = { 1, 1 }; pl->processFrame(x, DSP_FRAME_SIZE); }
    }
    slot(1)["preset"] = good; load(0);
    check(g_heap.blocks == heap && fresh(), "nonsense with a right checksum: no crash, nothing left behind; drawings that were taken", graphs);
}

// A preset saved while there was a Virtual Bass (built in, in the sub, added), with a record for each of them
static void virtualBass() {
    g_nvs.clear(); startDevice();
    Rng r{ 31 }; change(r);
    DspGraph g = factory(); insert(g, 0x25, BLOCK_COMPANDER, MODULE_ID_DRC); setName(g, 0x25, "after"); use(g);
    send(CMD_SET_PARAM, 0x25, Bytes{ 0 } + f32({ -41 })); send(CMD_ENABLE_MODULE, 0x25);
    save(1); load(1);
    const DspGraph want = now(); const Frames told = state(); const std::vector<float> heard = sound();
    const Bytes mine = slot(1)["preset"];
    const size_t size = mine[4] | mine[5] << 8;

    DspGraph old = want;
    insert(old, 0x0F, 6, MODULE_ID_DYNAMIC_EQ); insert(old, 0x20, 6, 0x25); setName(old, 0x20, "warm");
#ifdef USING_SUB_OUT
    insert(old, 0x15, 6, MODULE_ID_SUB_EQ);
#endif
    Bytes blob(GRAPH_BLOB_MAX); blob.resize(graphPack(old, blob.data()));
    Bytes data = Bytes{ 1, 0, 0, 0, (uint8_t)blob.size(), (uint8_t)(blob.size() >> 8) } + blob;
    for (uint8_t id : { 0x0F, 0x20, 0x15 }) { const int32_t v[5] = { 120, 85, 20, -350, 60 }; data = data + Bytes{ id, 6, 1, 20, 0, 0 } + Bytes((const uint8_t*)v, (const uint8_t*)(v + 5)); }
    data = data + Bytes(mine.begin() + 6 + size, mine.end());
    const uint16_t c = crc(data.data() + 4, data.size() - 4, crc(data.data(), 2)); data[2] = (uint8_t)c; data[3] = (uint8_t)(c >> 8);
    change(r); slot(1)["preset"] = data;
    check(load(1) && !graphFindNode(now(), 0x0F) && !graphFindNode(now(), 0x15) && !graphFindNode(now(), 0x20) && now().nNodes == want.nNodes && now().nWires == want.nWires, "virtual bass in a preset: left out of the drawing");
    check(equal(sound(), heard), "virtual bass in a preset: the rest sounds as it was saved");
    save(1); load(1);
    check(slot(1)["preset"].size() == mine.size() && equal(sound(), heard) && about(state(), 0x25) == about(told, 0x25), "virtual bass in a preset: saved again without it", (int)slot(1)["preset"].size());
}

// A preset with crossovers from before January 2027: type 15, a block for each side of one
static void oldCrossover() {
    g_nvs.clear(); startDevice();
    Rng r{ 33 }; change(r);
    const auto set = [](uint8_t id, uint8_t p, float v) { send(CMD_SET_PARAM, id, Bytes{ p } + f32({ v })); };
    DspGraph g = factory(); insert(g, 0x25, BLOCK_CROSSOVER, MODULE_ID_DRC, 2); setName(g, 0x25, "tops");
#ifdef USING_SUB_OUT
    insert(g, 0x26, BLOCK_CROSSOVER, MODULE_ID_SUB_EQ, 0);
#endif
    use(g);
    set(0x25, 2, 95); set(0x25, 6, 2); set(0x25, PARAM_HIDDEN + 1, 0.6f); set(0x26, 2, 70); set(0x26, PARAM_FILTER_FORM, 1); set(MODULE_ID_SUB_GAIN, 0, 0); send(CMD_ENABLE_MODULE, MODULE_ID_SUB_GAIN);
    save(1); load(1);
    const DspGraph want = now(); const Frames told = state(); const std::vector<float> heard = sound();
    const Bytes mine = slot(1)["preset"];

    DspGraph old = want; for (int i = 0; i < old.nWires; i++) old.wire[i].out = 0;
    for (int i = 0; i < old.nNodes; i++) if (old.node[i].kind == BLOCK_CROSSOVER) old.node[i].kind = 15;
    Bytes blob(GRAPH_BLOB_MAX); blob.resize(graphPack(old, blob.data()));
    Bytes data = Bytes{ 1, 0, 0, 0, (uint8_t)blob.size(), (uint8_t)(blob.size() >> 8) } + blob;
    for (size_t at = 6 + (mine[4] | mine[5] << 8), len; at < mine.size(); at += len) {
        const uint8_t* q = &mine[at]; len = 6 + q[3] + (size_t)q[4] * q[5];
        if (q[1] != BLOCK_CROSSOVER) { data = data + Bytes(q, q + len); continue; }
        const bool high = q[0] == 0x25;
        data = data + Bytes{ q[0], 15, q[2], (uint8_t)(high ? 18 : 6), 0, 0, high, high, (uint8_t)(high ? 95 : 70), 0, 0, 0 };
        if (high) data = data + f32({ 0.70711f, 0.6f, 1.30656f });             // the hidden ones came later
    }
    const uint16_t c = crc(data.data() + 4, data.size() - 4, crc(data.data(), 2)); data[2] = (uint8_t)c; data[3] = (uint8_t)(c >> 8);
    change(r); slot(1)["preset"] = data;
    check(load(1) && same(now(), want), "old crossovers in a preset: new ones, each wired from the output that it was");
    check(equal(sound(), heard) && equal(state(), told), "old crossovers in a preset: frequency, slope, form and hidden Q are kept");
    save(1); check(slot(1)["preset"] == mine, "old crossovers in a preset: saved as new ones");
    data[data.size() - 1] ^= 1; slot(1)["preset"] = data; load(1); check(same(now(), factory()), "old crossovers in a preset: damaged, factory");
}

static void noRoom() {
    g_nvs.clear(); startDevice();
    Rng r{ 21 }; change(r); save(1); load(1); const Frames s = state();
    change(r); g_nvsFree = 100;
    check(!save(1), "NVS full: the save is refused");
    g_nvsFree = 1000000; load(1); check(equal(state(), s), "and the old preset is still there");
    DspGraph g = factory(); for (int i = 0; i < 8; i++) insert(g, 0x20 + i, BLOCK_ISF, MODULE_ID_DRC);
    g_heap.internalFree += 200000; use(g);
    for (int i = 0; i < 8; i++) send(CMD_SET_ISF_PRESET, 0x20 + i, Bytes{ 9 } + f32({ -30, 0 }));
    check(!save(1), "more than a slot can hold: refused"); load(1); check(equal(state(), s), "nothing changed");
    g_heap.internalFree -= 200000;
}

static void memory() {
    g_nvs.clear(); startDevice(); load(0);
    DspGraph a = factory(), b = factory();
    for (int i = 0; i < 3; i++) { insert(a, 0x20 + i, BLOCK_DYNAMIC_EQ, MODULE_ID_DRC); insert(b, 0x30 + i, BLOCK_DYNAMIC_EQ, MODULE_ID_DRC); }
    use(a); save(1); use(b); save(2);
    const size_t with = g_heap.internalFree; use(factory()); const size_t without = g_heap.internalFree;
    const size_t keep = without - (BLOCK_HEAP_RESERVE + (without - with) + (without - with) / 2);
    g_heap.internalFree -= keep;                             // room for one of the two, not for both at once
    int right = 0;
    for (int i = 0; i < 4; i++) { load(1); right += same(now(), a); load(2); right += same(now(), b); }
    check(right == 8, "two presets that do not fit into the memory together: one after the other", right);
    load(0); const size_t less = without - with; g_heap.internalFree -= less;
    send(CMD_SET_PARAM, MODULE_ID_EXCITER, Bytes{ 2 } + f32({ 77 }));
    check(load(1) && same(now(), factory()) && pl->getExciter()._wet == 30, "not even one fits: the factory graph with the values of the preset");
    g_heap.internalFree += keep + less;
}

// ── While the sound runs: an audio task that needs three blocks to fade out ──
static void playing() {
    g_nvs.clear(); startDevice();
    DspGraph g = factory(); insert(g, 0x20, BLOCK_EQ, MODULE_ID_DRC); removeNode(g, MODULE_ID_EXCITER);
    use(g); send(CMD_SET_PARAM, MODULE_ID_COMPANDER, Bytes{ 0 } + f32({ -33 })); save(3); load(3);
    std::atomic<bool> stop{ false }; std::atomic<int> level{ 3 }, blocks{ 0 };
    const uint32_t stall = q.stallUs, patience = q.syncTimeoutUs;
    q.stallUs = q.syncTimeoutUs = 60000000;                     // on a busy computer this audio task can wait for its turn longer than one on a board ever does
    std::thread audio([&] { while (!stop) { level = pl->graphBusy() ? std::max(0, level - 1) : 3; q.drain(); pl->serviceGraph(level == 0); blocks++; std::this_thread::sleep_for(std::chrono::milliseconds(2)); } });
    while (blocks < 3) delay(1);
    int at = -1;                                             // level when the parameters were applied
    struct Ctx { std::atomic<int>* level; int* at; } ctx{ &level, &at };
    const auto post = [](void* c, DspPipeline&) { *((Ctx*)c)->at = *((Ctx*)c)->level; };
    const auto back = [&] { for (int i = 0; i < 1000 && pl->graphBusy(); i++) delay(1); return !pl->graphBusy(); };
    check(pm.loadPreset(0, *pl, post, &ctx) && at == 0 && back() && same(now(), factory()), "playing, another graph: applied in silence, then the sound comes back");
    check(pm.loadPreset(0, *pl, post, &ctx) && at == 3 && !pl->graphBusy(), "playing, same graph: no gap");
    check(pm.loadPreset(3, *pl, post, &ctx) && at == 0 && back() && same(now(), g) && pl->getCompander().getKnee(0).level == -33, "playing: a preset with an added block");
    send(CMD_SET_PARAM, MODULE_ID_COMPANDER, Bytes{ 0 } + f32({ -12 })); save(4); load(0); back(); load(4); back();
    check(pl->getCompander().getKnee(0).level == -12, "a save waits for the commands before it");
    stop = true; audio.join();
    q.stallUs = stall; q.syncTimeoutUs = patience;
}

// ── The source changes its sample rate: what runs goes on, saved or not ──
static void rates() {
    g_nvs.clear(); startDevice(); load(0);                                      // slot 1 is the one in use, and empty
    const int N = 20; int stays = 0, volume = 0, sounds = 0, other = 0, back = 0, said = 0;
    for (int i = 0; i < N; i++) {
        Rng r{ (uint32_t)(i + 1) * 9001u };
        change(r); pl->getMMParamGain().setGainDb(-12 * 256);
        const DspGraph g = now(); const Frames a = state(); const std::vector<float> heard = sound();
        pm.savePreset(1, *pl);                                                  // only to compare: the slot in use stays 1
        said += pm.reinit(*pl, 96000, 2); settle();
        stays += same(now(), g) && equal(state(), a); volume += pl->getMMParamGain().getGainDb() == -12 * 256;
        const std::vector<float> high = sound(); pm.loadPreset(1, *pl); settle(); sounds += equal(sound(), high); other += !equal(high, heard);
        for (int fs : { 44100, 96000, 44100, 48000 }) pm.reinit(*pl, fs, 2);
        settle(); back += same(now(), g) && equal(state(), a) && equal(sound(), heard) && pl->getMMParamGain().getGainDb() == -12 * 256;
        pl->getMMParamGain().setGainDb(0);
    }
    check(stays == N && said == N, "new sample rate: drawing and values stay, although nobody saved them", stays);
    check(volume == N, "new sample rate: the volume stays", volume);
    check(sounds == N && other > N / 2, "new sample rate: sounds like the same settings from a slot", sounds);     // some of them are silent at every rate
    check(back == N, "through all rates and back: the same, sample by sample", back);
    pl->getPreGain().setMute(true); pm.reinit(*pl, 96000, 2); check(pl->getPreGain().isMuted(), "new sample rate: a mute stays"); pl->getPreGain().setMute(false);

    // More blocks than the copy can hold: the preset, as before
    load(0); send(CMD_SET_PARAM, MODULE_ID_COMPANDER, Bytes{ 0 } + f32({ -33 })); save(0); const Frames s = state();
    DspGraph g = factory(); for (int i = 0; i < 8; i++) insert(g, 0x20 + i, BLOCK_ISF, MODULE_ID_DRC);
    g_heap.internalFree += 200000; use(g);
    for (int i = 0; i < 8; i++) send(CMD_SET_ISF_PRESET, 0x20 + i, Bytes{ 9 } + f32({ -30, 0 }));
    const bool kept = pm.reinit(*pl, 48000, 2); settle(); check(!kept && equal(state(), s), "new sample rate, too much to keep: the preset in use again");
    g_heap.internalFree -= 200000;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_heap.internalFree = 1000000;
    fresh();
    empty();
    roundTrip();
    older(argc > 1 ? argv[1] : "");
    damaged();
    virtualBass();
    oldCrossover();
    noRoom();
    memory();
    rates();
    playing();
    return fails ? 1 : 0;
}

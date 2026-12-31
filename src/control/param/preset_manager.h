/**
 * @file preset_manager.h
 * @brief NVS-based preset storage — save/load DSP configurations
 *
 * A slot is one namespace of the partition "nvs2" with one key, "preset": the effect graph and one record per block in it.
 *   [version][0][CRC-16 of the rest][length of the graph u16][graph, see graphPack()][block records, see dsp_blocks.h]
 * Slots of older firmware (preset_v20.h) are read too; saving over one replaces it. While an old slot and the new key are
 * both there, older firmware was on the board in between: what the user saved with it counts.
 */

#ifndef PRESET_MANAGER_H
#define PRESET_MANAGER_H

#include <nvs.h>
#include <nvs_flash.h>
#include "config.h"
#include "../../effects/dsp_pipeline.h"
#include "../../utils/audio_cmd_queue.h"

extern volatile bool g_inNvsSaving;

/** Optional hook executed inside the same audio-task job right after a preset is applied. */
typedef void (*PresetPostApplyFn)(void* ctx, DspPipeline& pipeline);

/** Volume and tone of the device itself, in dB. Their range and steps: SystemControl. */
struct MainMenuParam {
    float vol;                          // MENU_VOLUME_MIN_DB = silent
    float tone[3];                      // bass, mid, treble
};
#define MENU_VOLUME_MIN_DB (-64.0f)

/** The two parts of applyMainMenuParam(). */
void applyMenuVolume(const MainMenuParam& mm, DspPipeline& pl);
void applyMenuTone(const MainMenuParam& mm, uint8_t tone, DspPipeline& pl);

/** Volume and tone of the TFT menu, laid over a preset: MM Param Gain and the gains of the first three Pre EQ bands.
 *  `mm` = MainMenuParam (a PresetPostApplyFn). Only for builds with a TFT or the panel (panel.h): without them nobody can change these values. */
void applyMainMenuParam(void* mm, DspPipeline& pl);

class PresetManager {
public:
    void init();

    /**
     * Save current pipeline state to NVS slot.
     * @param slot 0..MAX_PRESET_SLOTS-1
     * @param pipeline Reference to the DSP pipeline to save
     * @return true if save was successful, false otherwise
     */
    bool savePreset(uint8_t slot, DspPipeline& pipeline);

    /**
     * Load preset from NVS slot into pipeline. A slot nobody saved gives the factory settings.
     * @param slot 0..MAX_PRESET_SLOTS-1
     * @param pipeline Reference to the DSP pipeline to load into
     * @return false: no such slot, or no memory; nothing changed
     */
    bool loadPreset(uint8_t slot, DspPipeline& pipeline,
                    PresetPostApplyFn post = nullptr, void* postCtx = nullptr) { return load(slot, pipeline, post, postCtx, true); }

    /**
     * While the audio task is parked: make the pipeline ready for another sample rate. What runs goes on with its graph, its
     * values and its volume, saved or not. Commands that come in meanwhile wait.
     * @return false: no memory to keep it, or too much; the current slot was loaded again
     */
    bool reinit(DspPipeline& pipeline, int32_t sampleRate, int32_t numChannels);

    /** Route live-DSP mutations through the Core0->audio-task queue (see audio_cmd_queue.h). */
    void setAudioQueue(AudioCmdQueue* q) { _aq = q; }

    /**
     * Save the current preset slot index.
     * @param slot 0..MAX_PRESET_SLOTS-1
     */
    void saveCurrentSlotIndex(uint8_t slot);

    /** Did anybody save a preset there? */
    bool isStored(uint8_t slot);

    /**
     * Get the current preset slot index.
     * @return Current preset slot index (0..MAX_PRESET_SLOTS-1)
     */
    uint8_t getCurrentSlotIndex();

    /**
     * Get the current preset slot index (const version).
     * @return Current preset slot index (0..MAX_PRESET_SLOTS-1)
     */
    const uint8_t getCurrentPresetIndex() const { return currentpresetidx; };

    /**
     * Check if the main menu parameter has been saved.
     * @return true if main menu parameter exists, false otherwise
     */
    bool hasMainMenuParam();

    /**
     * Load main menu parameter from NVS, also as older firmware stored it. 0 dB for everything if there is none.
     * @param param Pointer to MainMenuParam structure to load into
     */
    void loadMainMenuParam(MainMenuParam* param);

    /**
     * Save main menu parameter to NVS.
     * @param param Pointer to MainMenuParam structure to save
     */
    void saveMainMenuParam(MainMenuParam* param);


private:
    uint8_t currentpresetidx = 0;
    AudioCmdQueue* _aq = nullptr;

    /** Run f() on the audio task between two blocks, or (viaQueue = false, while it is parked) here. */
    template <class F> void onAudio(F& f, bool viaQueue) { if (viaQueue && _aq) _aq->runSync(f); else f(); }
    bool   load(uint8_t slot, DspPipeline& pipeline, PresetPostApplyFn post, void* postCtx, bool viaQueue);
    /** Check, compile and create what the graph of a preset needs. If need be: without the blocks in use now, or the factory graph. */
    bool   prepare(DspPipeline& pl, DspPipeline::GraphUpdate& u, uint8_t slot, bool viaQueue);
    String getSlotKey(uint8_t slot);
};

#endif // PRESET_MANAGER_H

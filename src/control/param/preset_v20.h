/**
 * @file preset_v20.h
 * @brief Preset slots of older firmware: up to v20, and the first one with an effect graph
 *
 * They hold one struct for the main blocks (key "blob") and one for the sub blocks ("sub"), and what runs as chain orders
 * ("order", "suborder") or as a drawing ("graph"). They come out in today's form: a graph and block records (dsp_blocks.h).
 */
#ifndef PRESET_V20_H
#define PRESET_V20_H

#include <memory>
#include <nvs.h>
#include "../../effects/dsp_pipeline.h"

/** Did the user save this slot with such firmware? At its start it also writes a "blob" with its defaults into empty slots. */
bool   savedByV20(nvs_handle_t slot);
/** Returns the length of the block records. 0: no slot of such firmware, -1: no memory. */
int    readV20(nvs_handle_t slot, const DspPipeline& pipeline, DspGraph& g, std::unique_ptr<uint8_t[]>& records);

#endif // PRESET_V20_H

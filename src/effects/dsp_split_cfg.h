/**
 * @file dsp_split_cfg.h
 * @brief Build options of the dual-core DSP pipeline (see dsp_split.h).
 *
 * Every option can be overridden in config.h or with a -D build flag. To build the old single-core
 * firmware (for comparison): #define DISABLE_DUAL_CORE_DSP
 */
#ifndef DSP_SPLIT_CFG_H
#define DSP_SPLIT_CFG_H

#include "config.h"
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"      // CONFIG_IDF_TARGET_*: every file must see the same answer (class layout depends on it)
#endif

#ifndef DSP_DUAL_CORE
  #if !defined(DISABLE_DUAL_CORE_DSP) && defined(CONFIG_IDF_TARGET_ESP32S3)
    #define DSP_DUAL_CORE 1
  #else
    #define DSP_DUAL_CORE 0     // classic ESP32: not enough internal RAM to spare, keep one core
  #endif
#endif

// DspPipeline::processFrame() and processSub(). With a split, DspSplit also runs the graph on one core: no buffers of their own for it
#if !DSP_DUAL_CORE || defined(DSP_SPLIT_HOST)
  #define DSP_PLAIN_PATH 1
#else
  #define DSP_PLAIN_PATH 0
#endif

#ifndef DSP_WORKER_CORE
#define DSP_WORKER_CORE       0
#endif
#ifndef DSP_WORKER_PRIORITY
// Above all others, also above the Wi-Fi driver (configMAX_PRIORITIES - 2): that one calibrates the radio in its task when it starts, busy for
// longer than the DMA buffers last, and the audio task waits for the worker. The worker needs a part of each block period, Wi-Fi gets the rest.
#define DSP_WORKER_PRIORITY   (configMAX_PRIORITIES - 1)
#endif
#ifndef DSP_WORKER_STACK_SIZE
#define DSP_WORKER_STACK_SIZE 4096    // blocks need less than 1.2 KB (from the frame sizes in the machine code); [PERF] Stack says what is left
#endif
#ifndef DSP_CORE0_WEIGHT_PCT
#define DSP_CORE0_WEIGHT_PCT  110     // a cycle on core 0 counts as 1.1 (it has Wi-Fi etc. to run as well)
#endif
#ifndef DSP_CORE0_CAP_PCT
#define DSP_CORE0_CAP_PCT     75      // never plan more than this share of a frame period on core 0
#endif

#endif

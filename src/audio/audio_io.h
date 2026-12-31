/**
 * @file audio_io.h
 * @brief Full-duplex audio I/O — single I2S port, QCC5125 as master clock.
 *
 * Clock topology (single-domain, zero drift):
 *
 *   QCC5125 (MASTER)
 *       ├── BCLK ──────────────────────────────┐
 *       │                          ESP32-S3    │    PCM5102A
 *       ├── LRCK ──────────────►  I2S_NUM_0    │    (SLAVE)
 *       │                         (SLAVE FD)   │
 *       └── DOUT ──────────────►  DIN          │
 *                                 DOUT ─────────────► DIN
 *                                 BCLK ────────┘──► BCK
 *                                 LRCK ───────────► LCK
 *
 * Both RX (from QCC5125) and TX (to PCM5102A) share the same
 * I2S_NUM_0 port in full-duplex slave mode. QCC5125 drives all
 * clocks — no independent ESP32 PLL clock for audio output.
 * This eliminates the TX/RX inter-domain drift that caused
 * audio glitches after ~30 minutes of playback.
 *
 * Second input (USING_AUX_IN): an ADC that is a slave of the same BCLK and LRCK, its data on I2S_AUX_DATA_IN_PIN, read by the
 * RX half of the port of the sub output. One clock for all of it, so nothing has to be resampled. An ADC that needs a system
 * clock as well (PCM1808) must get it from the source too. Its DMA buffers take 16 KB of internal RAM, so it is only open while
 * the effect graph has an AUX IN: useAux().
 *
 * API mirrors the old AudioInput + AudioOutput split:
 *   readFrame()  — read one DSP frame from QCC5125
 *   writeFrame() — write one DSP frame to PCM5102A
 *   reinit()     — update DMA sizing on sample-rate change (no clock reconfig needed)
 *   deinit()     — disable + delete channel pair
 */

#ifndef AUDIO_IO_H
#define AUDIO_IO_H

#include <stdint.h>
#include <stddef.h>
#include "driver/i2s_std.h"
//#include "driver/i2s.h" // testing with old API
#include "config.h"
#include "pin_config.h"
#include "dsp_types.h"
#include "utils/debug_log.h"

// ---------------------------------------------------------------------------
// AudioIO
// ---------------------------------------------------------------------------

class AudioIO {
public:
    // ── Lifecycle ──────────────────────────────────────────────────────────

    /** First thing in setup(): holds the data lines to the DACs low until init(). They float after a reset, and the source
     *  may give a clock before the ESP32 is ready: the DACs then play what the open lines pick up. */
    static void quietLines() {
        pinMode(I2S_IN_OUT_DATA_OUT_PIN, OUTPUT);
        digitalWrite(I2S_IN_OUT_DATA_OUT_PIN, LOW);
#if I2S_SUB_DATA_OUT_PIN >= 0
        pinMode(I2S_SUB_DATA_OUT_PIN, OUTPUT);
        digitalWrite(I2S_SUB_DATA_OUT_PIN, LOW);
#endif
    }

    /**
     * @brief Initialize full-duplex I2S in slave mode.
     * @param sampleRate   Nominal rate (Hz) — used only for DMA buffer sizing.
     * @param numChannels  Must be 2 (stereo).
     */
    void init(int32_t sampleRate, int32_t numChannels);

    /**
     * @brief Update DMA buffer sizing after AudioSync detects a new rate.
     *        Does NOT touch clock config — clock comes from QCC5125.
     * @param sampleRate   New rate in Hz (44100 / 48000 / 96000).
     */
    void reinit(int32_t sampleRate);

#ifdef USING_AUX_IN
    /** Opens or closes the second input with the next reinit(). */
    void useAux(bool on)   { _wantAux = on; }
    bool wantsAux() const  { return _wantAux; }
    bool auxOpen() const   { return _rxAuxHandle != nullptr; }      // false after reinit() although it was asked for: no memory
#endif

    /**
     * @brief Disable and delete both channels.
     */
    void deinit();

    // ── Hot path ───────────────────────────────────────────────────────────

    /**
     * @brief Read one DSP frame from QCC5125 into a float buffer.
     * @param buffer      Output float buffer (interleaved stereo).
     * @param numSamples  Frames to read (not samples — divide by numChannels).
     * @return Number of frames read, or 0 on timeout/error.
     */
    size_t readFrame(float* __restrict buffer, size_t numSamples);

    /**
     * @brief Write one DSP frame to PCM5102A from a float buffer.
     * @param buffer      Input float buffer (interleaved stereo).
     * @param numSamples  Frames to write.
     * @return Number of frames written, or 0 on timeout/error.
     */
    size_t writeFrame(const float* __restrict buffer, size_t numSamples);

#ifdef USING_AUX_IN
    /** One block of the second input (interleaved stereo). Never waits: call it after each readFrame() that got a block. The two
     *  ports end their blocks at different times, so one block is kept in reserve. false: closed or nothing there, the buffer is silent. */
    bool readAux(float* __restrict buffer, size_t numSamples);
    uint32_t getAuxMisses() const { return _auxMiss; }      // how often a block did not come in time
#endif

    // ── Diagnostics ────────────────────────────────────────────────────────

#ifdef USING_SUB_OUT
    /**
     * @brief Write one DSP frame to the sub DAC (I2S_OUTPUT_SUB_PORT).
     * @param buffer      Input float buffer (interleaved stereo). SUB_OUT_CHANNELS 1: only the left
     *                    channel is used, the DAC gets it on both.
     * @param numSamples  Frames to write.
     * @return Frames written, or 0 on timeout/error. Call after writeFrame() each audio loop.
     */
    size_t writeSub(const float* __restrict buffer, size_t numSamples);
    uint32_t getSubWriteTimeouts() const { return _subWriteTimeouts; }
#endif

    // DMA periods that went by while audio was running but no block had been handed over in time. Counted by
    // the I2S driver: a TX miss is one period of silence at the DAC, an RX overflow is one block of input lost.
    uint32_t getTxMisses()    const { return _txMiss; }
    uint32_t getSubTxMisses() const { return _subMiss; }
    uint32_t getRxOverflows() const { return _rxOvf; }
    void holdTx()  { _txLive = false; _subLive = false; }   // audio stopped on purpose: do not count
    void holdSub() { _subLive = false; }                    // sub output switched off

    // Output fade, audio task only. Main and sub fade in and out together at every start, stop and mute: a jump at the
    // DAC is a pop. At full level the samples are not touched.
    void setOutputOn(bool on, bool quick = false)           // direction of the fade from the next block on; quick: 512 frames
        { _outputOn = on; _fadeStep = quick ? 4 : 1; }
    void cutOutput()                                        // the clock stopped: silent now, the next block fades in
        { _fadePos = 0; _silentBlocks = DSP_DMA_BUFFER_COUNT + 1; }
    bool silent() const { return !_outputOn && _fadePos == 0; }                    // the next block will be silent
    bool outputDrained() const { return _silentBlocks > DSP_DMA_BUFFER_COUNT; }    // faded out, and only silence is queued

    uint32_t getReadTimeouts()  const { return _readTimeouts;  }
    uint32_t getWriteTimeouts() const { return _writeTimeouts; }
    uint32_t getClipSamples()   const { return _clipSamples;   }   // samples hard-clipped at the DAC stage
    uint32_t getNanSamples()    const { return _nanSamples;    }   // NaN samples replaced by 0 at the DAC stage
    void     resetTimeouts()          { _readTimeouts = _writeTimeouts = 0; }

private:
    void initI2S();
    bool openSecondPort(bool aux);
    void closeSecondPort();

    static bool onTxMiss(i2s_chan_handle_t, i2s_event_data_t*, void* self);
    static bool onSubMiss(i2s_chan_handle_t, i2s_event_data_t*, void* self);
    static bool onRxOverflow(i2s_chan_handle_t, i2s_event_data_t*, void* self);

    volatile uint32_t _txMiss = 0, _subMiss = 0, _rxOvf = 0;     // written by the I2S ISR
    volatile bool     _txLive = false, _subLive = false;         // written by the audio task

    i2s_chan_handle_t _rxHandle = nullptr;
    i2s_chan_handle_t _txHandle = nullptr;
    i2s_chan_handle_t _txSubHandle = nullptr;
#ifdef USING_AUX_IN
    i2s_chan_handle_t _rxAuxHandle = nullptr;
    enum : uint8_t { AUX_START, AUX_WAIT, AUX_READY, AUX_RUNS };        // RUNS: the block before this one was there
    uint8_t  _auxState = AUX_START;                 // audio task, and reinit() while it is parked
    bool     _wantAux  = false;
    volatile uint32_t _auxMiss = 0;
#endif

    int32_t  _sampleRate  = DSP_SAMPLE_RATE_DEFAULT;
    int32_t  _numChannels = 2;

    // Timeout counters — incremented on ESP_ERR_TIMEOUT, never in ISR
    uint32_t _readTimeouts  = 0;
    uint32_t _writeTimeouts = 0;
#ifdef USING_SUB_OUT
    uint32_t _subWriteTimeouts = 0;
#endif
    // Output-stage diagnostics (written only by the audio task)
    volatile uint32_t _clipSamples = 0;
    volatile uint32_t _nanSamples  = 0;

    // Output fade
    static constexpr int FADE_FRAMES = 2048;                // 21 ms at 96 kHz, 46 ms at 44.1 kHz
    void fadeBlock(int32_t* buf, size_t frames, size_t channels) const;
    bool _outputOn     = false;
    int  _fadePos      = 0;                                 // 0 = silent .. FADE_FRAMES = full level
    int  _fadeStep     = 1;                                 // change per frame
    int  _fadeFrom     = 0;                                 // _fadePos at the first frame of the block being written
    int  _silentBlocks = DSP_DMA_BUFFER_COUNT + 1;          // written in a row, counted up to here

    // Static DMA scratch buffers — avoids 3KB stack allocation per call
    // Only accessed from audioTask (single-threaded hot path)
    static int32_t s_rxBuf[DSP_FRAME_SAMPLES];
    static int32_t s_txBuf[DSP_FRAME_SAMPLES];
    #if defined(USING_SUB_OUT) && !defined(USING_SUB_OUT_ASYNC)
    static int32_t s_txSubBuf[DSP_FRAME_SIZE * SUB_OUT_CHANNELS];
    #endif
    static const int32_t s_zeroBuf[DSP_FRAME_SAMPLES]; // zeros for the DMA buffers after a start, in the flash
};

#endif
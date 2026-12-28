/**
 * @file audio_io.cpp
 * @brief Full-duplex audio I/O implementation — see audio_io.h for topology.
 */

#include "audio_io.h"

#include <string.h>
#include "driver/gpio.h"

#if defined(USING_AUX_IN) && defined(USE_MASTER_MODE)
#error "USING_AUX_IN: the second input runs on the clock of the source, there is none with USE_MASTER_MODE"
#endif

static const char* TAG = "AudioIO";

// Rate the I2S clock is set up for. As a slave the port samples BCLK/WS with a module clock of 8 x BCLK of this rate, and
// it needs at least 8 x the real BCLK (bclk_div in driver/i2s_std.h). The source changes its rate 1.5-2 s before AudioSync
// reports it: set up for 48 kHz with 96 kHz coming in, only 4 x was left and the samples were garbled. So always use the
// fastest supported rate; a slower source just gets more margin.
static uint32_t clockSetupRate(int32_t sampleRate) {
#if defined(USE_MASTER_MODE)
    return (uint32_t)sampleRate;
#else
    (void)sampleRate;
    return 96000;
#endif
}

// ---------------------------------------------------------------------------
// Static buffer definitions
// ---------------------------------------------------------------------------

int32_t AudioIO::s_rxBuf[DSP_FRAME_SAMPLES];
int32_t AudioIO::s_txBuf[DSP_FRAME_SAMPLES];
#if defined(USING_SUB_OUT) && !defined(USING_SUB_OUT_ASYNC)
int32_t AudioIO::s_txSubBuf[DSP_FRAME_SIZE * SUB_OUT_CHANNELS];
#endif
int32_t AudioIO::s_zeroBuf[DSP_FRAME_SAMPLES] = {0}; // all-zero buffer for underrun muting

// ---------------------------------------------------------------------------
// Deadline counters (I2S ISR)
// ---------------------------------------------------------------------------

bool IRAM_ATTR AudioIO::onTxMiss(i2s_chan_handle_t, i2s_event_data_t*, void* self) {
    AudioIO* io = static_cast<AudioIO*>(self);
    if (io->_txLive) io->_txMiss = io->_txMiss + 1;
    return false;
}
bool IRAM_ATTR AudioIO::onSubMiss(i2s_chan_handle_t, i2s_event_data_t*, void* self) {
    AudioIO* io = static_cast<AudioIO*>(self);
    if (io->_subLive) io->_subMiss = io->_subMiss + 1;
    return false;
}
bool IRAM_ATTR AudioIO::onRxOverflow(i2s_chan_handle_t, i2s_event_data_t*, void* self) {
    AudioIO* io = static_cast<AudioIO*>(self);
    if (io->_txLive) io->_rxOvf = io->_rxOvf + 1;
    return false;
}

// ---------------------------------------------------------------------------
// Init / Deinit
// ---------------------------------------------------------------------------

void AudioIO::init(int32_t sampleRate, int32_t numChannels) {
    _sampleRate  = sampleRate;
    _numChannels = numChannels;
    initI2S();
}

void AudioIO::reinit(int32_t sampleRate) {
    if (sampleRate <= 0) return;
    _sampleRate = sampleRate;

    // Slave mode: QCC5125 drives BCLK/LRCK, the clock setup is the same for every rate (clockSetupRate).
    // Stopping and starting the channels drops the blocks of the old rate.
    i2s_std_clk_config_t clk = {};
    clk.sample_rate_hz = clockSetupRate(_sampleRate);
    clk.clk_src        = I2S_CLK_SRC_DEFAULT;  // unused in slave, but required by API
    clk.mclk_multiple  = I2S_MCLK_MULTIPLE_256;

    size_t bytesTxLoaded    = 0;
    size_t bytesSubTxLoaded = 0;
    
    i2s_channel_disable(_rxHandle);
    i2s_channel_disable(_txHandle);
    if (_txSubHandle) i2s_channel_disable(_txSubHandle);
    #ifdef USING_AUX_IN
    if (_rxAuxHandle) i2s_channel_disable(_rxAuxHandle);
    _auxState = AUX_START;
    // All channels are started together below: with the second port alone the sub would be out of step with the mains
    if (_wantAux != auxOpen()) {
        closeSecondPort();
        if (!openSecondPort(_wantAux)) {
            LOG_WARN(TAG, "Second input: not enough memory");
            closeSecondPort();
            if (!openSecondPort(false)) closeSecondPort();
        }
        if (auxOpen()) LOG_INFO(TAG, "Second input: DIN=GPIO%d", I2S_AUX_DATA_IN_PIN);
        else           LOG_INFO(TAG, "Second input: closed");
    }
    #endif

    // Zeros into every DMA buffer: the ring starts again at the first one, and buffers that were not sent before the stop
    // still hold old audio.
    for (int i = 0; i < DSP_DMA_BUFFER_COUNT; i++) {
        i2s_channel_preload_data(_txHandle, s_zeroBuf, sizeof(s_zeroBuf), &bytesTxLoaded);
        #ifdef USING_SUB_OUT
        if (_txSubHandle) i2s_channel_preload_data(_txSubHandle, s_zeroBuf, DSP_FRAME_SIZE * SUB_OUT_CHANNELS * sizeof(int32_t), &bytesSubTxLoaded);
        #endif
    }

    i2s_channel_reconfig_std_clock(_rxHandle, &clk);
    i2s_channel_reconfig_std_clock(_txHandle, &clk);
    if (_txSubHandle) i2s_channel_reconfig_std_clock(_txSubHandle, &clk);
    #ifdef USING_AUX_IN
    if (_rxAuxHandle) i2s_channel_reconfig_std_clock(_rxAuxHandle, &clk);
    #endif

    i2s_channel_enable(_rxHandle);
    i2s_channel_enable(_txHandle);
    if (_txSubHandle) i2s_channel_enable(_txSubHandle);
    #ifdef USING_AUX_IN
    if (_rxAuxHandle) i2s_channel_enable(_rxAuxHandle);
    #endif

    /*
    i2s_stop(I2S_INPUT_OUTPUT_FULL_PORT);
    i2s_zero_dma_buffer(I2S_INPUT_OUTPUT_FULL_PORT);

    i2s_set_clk(
        I2S_INPUT_OUTPUT_FULL_PORT,
        (uint32_t)_sampleRate,
        I2S_BITS_PER_SAMPLE_32BIT,
        I2S_CHANNEL_STEREO
    );

    i2s_start(I2S_INPUT_OUTPUT_FULL_PORT);
    */

    LOG_INFO(TAG, "Reinit Clock: %ld Hz", (long)_sampleRate);
}

void AudioIO::deinit() {
    if (_rxHandle) {
        i2s_channel_disable(_rxHandle);
        i2s_del_channel(_rxHandle);
        _rxHandle = nullptr;
    }
    if (_txHandle) {
        i2s_channel_disable(_txHandle);
        i2s_del_channel(_txHandle);
        _txHandle = nullptr;
    }
    if (_txSubHandle) i2s_channel_disable(_txSubHandle);
    #ifdef USING_AUX_IN
    if (_rxAuxHandle) i2s_channel_disable(_rxAuxHandle);
    #endif
    closeSecondPort();

    //i2s_driver_uninstall(I2S_INPUT_OUTPUT_FULL_PORT);
    //i2s_driver_uninstall(I2S_OUTPUT_SUB_PORT);
}

static i2s_chan_config_t channelConfig(int port) {
    i2s_chan_config_t cfg = {};
    cfg.id            = port;
    #if defined(USE_MASTER_MODE)
    cfg.role          = I2S_ROLE_MASTER;
    #else
    cfg.role          = I2S_ROLE_SLAVE;             // Input audio (input must drive clock)
    #endif
    cfg.dma_desc_num  = DSP_DMA_BUFFER_COUNT;       // DMA ring buffer has 8 descriptors (buffers)
    cfg.dma_frame_num = DSP_FRAME_SIZE;
    cfg.auto_clear    = true;                       // zero-fill TX on underrun → no noise
    return cfg;
}

// Format, clock and clock pins, the same for both ports. The data pins are those of the first one.
static i2s_std_config_t stdConfig(int32_t sampleRate) {
    // ── Slot config ───────────────────────────────────────────────────────
    // Philips/I2S standard, 32-bit frame, stereo.
    // QCC5125 outputs 24-bit MSB in a 32-bit frame (8 LSBs = 0) — matches.
    // PCM5102A accepts standard Philips I2S — matches.
    i2s_std_config_t std_cfg = {};
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_32BIT,
        I2S_SLOT_MODE_STEREO
    );

    // ── GPIO config ───────────────────────────────────────────────────────
    // BCLK and WS are inputs (driven by I2S input).
    // DOUT goes to PCM5102A DIN.
    // DIN comes from I2S input DOUT.
    // MCLK: PCM5102A does not need MCLK (uses BCK-derived internal clock).
    //       Set to UNUSED unless your PCM5102A board requires it.
    #if defined(USE_MASTER_MODE)
    std_cfg.gpio_cfg.mclk = (gpio_num_t)I2S_IN_OUT_MCLK_PIN;
    #else
    std_cfg.gpio_cfg.mclk = I2S_GPIO_UNUSED;
    #endif
    std_cfg.gpio_cfg.bclk = (gpio_num_t)I2S_IN_OUT_BCK_PIN;      // shared BCLK from I2S input
    std_cfg.gpio_cfg.ws   = (gpio_num_t)I2S_IN_OUT_WS_PIN;       // shared LRCK from I2S input
    std_cfg.gpio_cfg.din  = (gpio_num_t)I2S_IN_OUT_DATA_IN_PIN;     // I2S DOUT → ESP32 DIN
    std_cfg.gpio_cfg.dout = (gpio_num_t)I2S_IN_OUT_DATA_OUT_PIN;    // ESP32 DOUT → PCM5102A DIN
    std_cfg.gpio_cfg.invert_flags.mclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.bclk_inv = false;
    std_cfg.gpio_cfg.invert_flags.ws_inv   = false;

    // ── Clock config ──────────────────────────────────────────────────────
    // Slave: sets the module clock that samples BCLK/WS, see clockSetupRate(). mclk_multiple is for the master only.
    std_cfg.clk_cfg.sample_rate_hz = clockSetupRate(sampleRate);
    std_cfg.clk_cfg.clk_src        = I2S_CLK_SRC_DEFAULT;
    std_cfg.clk_cfg.mclk_multiple  = I2S_MCLK_MULTIPLE_256;
    return std_cfg;
}

// The port of the sub output, which the second input shares. Leaves the channels stopped. false: no memory, closeSecondPort()
// has to follow.
bool AudioIO::openSecondPort(bool aux) {
    i2s_chan_handle_t *tx = nullptr, *rx = nullptr;
    #ifdef USING_SUB_OUT
    tx = &_txSubHandle;
    #endif
    #ifdef USING_AUX_IN
    if (aux) rx = &_rxAuxHandle;
    #endif
    if (!tx && !rx) return true;
    const i2s_chan_config_t chan_cfg = channelConfig(I2S_OUTPUT_SUB_PORT);
    if (i2s_new_channel(&chan_cfg, tx, rx) != ESP_OK) {
        if (tx) *tx = nullptr;
        if (rx) *rx = nullptr;
        return false;
    }
    i2s_std_config_t std_cfg = stdConfig(_sampleRate);              // same clock pins and format, other data lines
    std_cfg.gpio_cfg.din  = I2S_GPIO_UNUSED;                        // never claim the DIN pin of the first port
    std_cfg.gpio_cfg.dout = I2S_GPIO_UNUSED;
    #ifdef USING_SUB_OUT
    std_cfg.gpio_cfg.dout = (gpio_num_t)I2S_SUB_DATA_OUT_PIN;       // separate DOUT pin for sub out (-1 = not connected yet)
    #endif
    #ifdef USING_AUX_IN
    if (aux) {
        std_cfg.gpio_cfg.din = (gpio_num_t)I2S_AUX_DATA_IN_PIN;
        if (i2s_channel_init_std_mode(_rxAuxHandle, &std_cfg) != ESP_OK) return false;
        gpio_pulldown_en((gpio_num_t)I2S_AUX_DATA_IN_PIN);          // no ADC connected: silence, not what the open line picks up
    }
    #endif
    #ifdef USING_SUB_OUT
    #if SUB_OUT_CHANNELS == 1
    std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
        I2S_DATA_BIT_WIDTH_32BIT,
        I2S_SLOT_MODE_MONO
    );
    std_cfg.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;                 // the mono default is LEFT only: the DAC's right output stayed silent
    #endif
    if (i2s_channel_init_std_mode(_txSubHandle, &std_cfg) != ESP_OK) return false;
    i2s_event_callbacks_t subCbs = {};
    subCbs.on_send_q_ovf = onSubMiss;                               // before the channel is enabled
    i2s_channel_register_event_callback(_txSubHandle, &subCbs, this);
    #endif
    return true;
}

// Both channels must have been stopped.
void AudioIO::closeSecondPort() {
    if (_txSubHandle) i2s_del_channel(_txSubHandle);
    _txSubHandle = nullptr;
    #ifdef USING_AUX_IN
    if (_rxAuxHandle) i2s_del_channel(_rxAuxHandle);
    _rxAuxHandle = nullptr;
    #endif
    #if I2S_SUB_DATA_OUT_PIN >= 0
    pinMode(I2S_SUB_DATA_OUT_PIN, OUTPUT);                          // nobody drives the line to the DAC now, see quietLines()
    digitalWrite(I2S_SUB_DATA_OUT_PIN, LOW);
    #endif
}

void AudioIO::initI2S() {
    // Single port, slave role, full-duplex: both handles in one call → IDF allocates a full-duplex pair on the same port
    const i2s_chan_config_t chan_cfg = channelConfig(I2S_INPUT_OUTPUT_FULL_PORT);
    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &_txHandle, &_rxHandle));

    // RX and TX share BCLK/WS pins — init_std_mode on each handle sets
    // the direction-specific registers while keeping the shared clock pins.
    const i2s_std_config_t std_cfg = stdConfig(_sampleRate);
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(_rxHandle, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(_txHandle, &std_cfg));
    ESP_ERROR_CHECK(openSecondPort(false) ? ESP_OK : ESP_ERR_NO_MEM);       // the second input comes with useAux()

    // Deadline counters: must be registered before the channels are enabled
    i2s_event_callbacks_t rxCbs = {};
    rxCbs.on_recv_q_ovf = onRxOverflow;
    i2s_channel_register_event_callback(_rxHandle, &rxCbs, this);
    i2s_event_callbacks_t txCbs = {};
    txCbs.on_send_q_ovf = onTxMiss;
    i2s_channel_register_event_callback(_txHandle, &txCbs, this);

    // Enable RX first so DMA starts filling before TX drains
    ESP_ERROR_CHECK(i2s_channel_enable(_rxHandle));
    ESP_ERROR_CHECK(i2s_channel_enable(_txHandle));
    #ifdef USING_SUB_OUT
    ESP_ERROR_CHECK(i2s_channel_enable(_txSubHandle));
    #endif


    
/*
    i2s_config_t i2s_config = {};
    i2s_config.mode = (i2s_mode_t)(I2S_MODE_SLAVE | I2S_MODE_TX | I2S_MODE_RX);
    i2s_config.sample_rate = (uint32_t)_sampleRate;
    i2s_config.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    i2s_config.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    i2s_config.communication_format = I2S_COMM_FORMAT_I2S;
    i2s_config.intr_alloc_flags = 0;
    i2s_config.dma_buf_count = 7;
    i2s_config.dma_buf_len = DSP_FRAME_SIZE;
    i2s_config.use_apll = false;
    i2s_config.tx_desc_auto_clear = true;
    i2s_config.fixed_mclk = 0;

    i2s_driver_install(I2S_INPUT_OUTPUT_FULL_PORT, &i2s_config, 0, nullptr);

     // GPIO config

    i2s_pin_config_t pin_config = {};
    pin_config.mck_io_num = I2S_PIN_NO_CHANGE;
    pin_config.bck_io_num = (gpio_num_t)I2S_IN_OUT_BCK_PIN;      // shared BCLK from QCC5125
    pin_config.ws_io_num  = (gpio_num_t)I2S_IN_OUT_WS_PIN;       // shared LRCK from QCC5125
    pin_config.data_out_num = (gpio_num_t)I2S_IN_OUT_DATA_OUT_PIN;    // ESP32 DOUT → PCM5102A DIN
    pin_config.data_in_num  = (gpio_num_t)I2S_IN_OUT_DATA_IN_PIN;     // QCC5125 DOUT → ESP32 DIN

    i2s_set_pin(I2S_INPUT_OUTPUT_FULL_PORT, &pin_config);

    i2s_set_clk(I2S_INPUT_OUTPUT_FULL_PORT, (uint32_t)_sampleRate, I2S_BITS_PER_SAMPLE_32BIT, I2S_CHANNEL_STEREO);
*/

#if defined(USE_MASTER_MODE)
    LOG_INFO(TAG, "Init: full-duplex master on I2S_NUM_0, %ld Hz", (long)_sampleRate);
    LOG_INFO(TAG, "  BCLK=GPIO%d  WS=GPIO%d  MCLK=GPIO%d  DIN=GPIO%d  DOUT=GPIO%d",
             I2S_IN_OUT_BCK_PIN, I2S_IN_OUT_WS_PIN, I2S_IN_OUT_MCLK_PIN, I2S_IN_OUT_DATA_IN_PIN, I2S_IN_OUT_DATA_OUT_PIN);
#else
    LOG_INFO(TAG, "Init: full-duplex slave on I2S_NUM_0, %ld Hz", (long)_sampleRate);
    LOG_INFO(TAG, "  BCLK=GPIO%d  WS=GPIO%d  DIN=GPIO%d  DOUT=GPIO%d",
             I2S_IN_OUT_BCK_PIN, I2S_IN_OUT_WS_PIN, I2S_IN_OUT_DATA_IN_PIN, I2S_IN_OUT_DATA_OUT_PIN);
#endif
}

// ---------------------------------------------------------------------------
// Read — hot path
// ---------------------------------------------------------------------------

size_t IRAM_ATTR AudioIO::readFrame(float* __restrict buffer, size_t numSamples) {
    const size_t totalSamples = numSamples * (size_t)_numChannels;
    if (totalSamples > DSP_FRAME_SAMPLES) return 0;

    size_t bytesRead = 0;
    
    esp_err_t err = i2s_channel_read(
        _rxHandle, s_rxBuf,
        totalSamples * sizeof(int32_t),
        &bytesRead,
        pdMS_TO_TICKS(15)
    );
    
   //esp_err_t err = i2s_read(I2S_INPUT_OUTPUT_FULL_PORT, s_rxBuf, totalSamples * sizeof(int32_t), &bytesRead, pdMS_TO_TICKS(100));

    if (err == ESP_ERR_TIMEOUT) {
        _readTimeouts++;
        return 0;
    }
    if (err != ESP_OK) return 0;

    const size_t samplesRead = bytesRead / sizeof(int32_t);
    for (size_t i = 0; i < samplesRead; i++) {
        buffer[i] = (float)s_rxBuf[i] * (1.0f / 2147483648.0f);
    }

    return bytesRead / (sizeof(int32_t) * (size_t)_numChannels);
}

// ---------------------------------------------------------------------------
// Second input — hot path
// ---------------------------------------------------------------------------

#ifdef USING_AUX_IN
bool IRAM_ATTR AudioIO::readAux(float* __restrict buffer, size_t numSamples) {
    if (numSamples > DSP_FRAME_SIZE) return false;
    const size_t samples = numSamples * 2;
    size_t bytes = 0;
    if (!auxOpen()) {
    } else if (_auxState == AUX_START) {               // take out what has piled up, then let two blocks come
        for (int i = 0; i < DSP_DMA_BUFFER_COUNT && i2s_channel_read(_rxAuxHandle, s_rxBuf, sizeof(s_rxBuf), &bytes, 0) == ESP_OK; i++) {}
        _auxState = AUX_WAIT;
    } else if (_auxState == AUX_WAIT) {
        _auxState = AUX_READY;
    } else if (i2s_channel_read(_rxAuxHandle, s_rxBuf, samples * sizeof(int32_t), &bytes, 0) == ESP_OK) {
        for (size_t i = 0; i < samples; i++) buffer[i] = (float)s_rxBuf[i] * (1.0f / 2147483648.0f);
        _auxState = AUX_RUNS;
        return true;
    } else {
        if (_auxState == AUX_RUNS) _auxMiss = _auxMiss + 1;
        _auxState = AUX_START;
    }
    memset(buffer, 0, samples * sizeof(float));
    return false;
}
#endif

// ---------------------------------------------------------------------------
// Output fade — only while the level changes or is zero
// ---------------------------------------------------------------------------

void AudioIO::fadeBlock(int32_t* buf, size_t frames, size_t channels) const {
    int pos = _fadeFrom;
    for (size_t i = 0; i < frames; i++) {
        if (_outputOn) { pos += _fadeStep; if (pos > FADE_FRAMES) pos = FADE_FRAMES; }
        else           { pos -= _fadeStep; if (pos < 0) pos = 0; }
        const float t = (float)pos * (1.0f / FADE_FRAMES);
        const float g = t * t * (3.0f - 2.0f * t);          // no corner at either end
        for (size_t c = 0; c < channels; c++, buf++) *buf = (int32_t)((float)*buf * g);
    }
}

// ---------------------------------------------------------------------------
// Write — hot path
// ---------------------------------------------------------------------------

size_t IRAM_ATTR AudioIO::writeFrame(const float* __restrict buffer, size_t numSamples) {
    const size_t totalSamples = numSamples * (size_t)_numChannels;
    if (totalSamples > DSP_FRAME_SAMPLES) return 0;

    // Inline clamp: no libm call per sample, and NaN is mapped to 0.
    // (The previous fmin(fmax()) form turned a NaN into a full-scale -1.0 sample.)
    uint32_t clips = 0, nans = 0;
    for (size_t i = 0; i < totalSamples; i++) {
        float v = buffer[i];
        if (v != v) {                       // NaN
            v = 0.0f; nans++;
        } else if (v > 0.9999999f) {
            v = 0.9999999f; clips++;
        } else if (v < -0.9999999f) {
            v = -0.9999999f; clips++;
        }
        s_txBuf[i] = (int32_t)(v * 2147483648.0f);
    }
    if (clips) _clipSamples = _clipSamples + clips;
    if (nans)  _nanSamples  = _nanSamples + nans;

    _fadeFrom = _fadePos;
    if (!_outputOn || _fadeFrom < FADE_FRAMES) {
        fadeBlock(s_txBuf, numSamples, (size_t)_numChannels);
        const int n = (int)numSamples * _fadeStep;
        if (_outputOn) _fadePos = (_fadePos + n < FADE_FRAMES) ? _fadePos + n : FADE_FRAMES;
        else           _fadePos = (_fadePos > n) ? _fadePos - n : 0;
    }
    if (_outputOn || _fadeFrom > 0)                 _silentBlocks = 0;
    else if (_silentBlocks <= DSP_DMA_BUFFER_COUNT) _silentBlocks++;

    size_t bytesWritten = 0;
    esp_err_t err = i2s_channel_write(
        _txHandle, s_txBuf,
        totalSamples * sizeof(int32_t),
        &bytesWritten,
        pdMS_TO_TICKS(15)
    );

    //esp_err_t err = i2s_write(I2S_INPUT_OUTPUT_FULL_PORT, s_txBuf, totalSamples * sizeof(int32_t), &bytesWritten, pdMS_TO_TICKS(100));

    if (err == ESP_ERR_TIMEOUT) {
        _writeTimeouts++;
        return 0;
    }
    if (err != ESP_OK) return 0;
    _txLive = true;

    return bytesWritten / (sizeof(int32_t) * (size_t)_numChannels);
}

#ifdef USING_SUB_OUT
size_t IRAM_ATTR AudioIO::writeSub(const float* __restrict buffer, size_t numSamples) {
    if (!_txSubHandle || numSamples > DSP_FRAME_SIZE) return 0;

    const size_t totalSamples = numSamples * SUB_OUT_CHANNELS;
    for (size_t i = 0; i < totalSamples; i++) {
        float v = buffer[DSP_NUM_CHANNELS / SUB_OUT_CHANNELS * i];
        if (v != v)               v = 0.0f;          // NaN -> silence
        else if (v >  0.9999999f) v =  0.9999999f;
        else if (v < -0.9999999f) v = -0.9999999f;
        #ifdef USING_SUB_OUT_ASYNC
        s_txBuf[i] = (int32_t)(v * 2147483648.0f);
        #else
        s_txSubBuf[i] = (int32_t)(v * 2147483648.0f);
        #endif
    }

    if (!_outputOn || _fadeFrom < FADE_FRAMES) {            // same fade as the main block just written
        #ifdef USING_SUB_OUT_ASYNC
        fadeBlock(s_txBuf, numSamples, SUB_OUT_CHANNELS);
        #else
        fadeBlock(s_txSubBuf, numSamples, SUB_OUT_CHANNELS);
        #endif
    }

    size_t bytesWritten = 0;
    esp_err_t err = i2s_channel_write(
        _txSubHandle,
        #ifdef USING_SUB_OUT_ASYNC
        s_txBuf,
        #else
        s_txSubBuf,
        #endif
        totalSamples * sizeof(int32_t),
        &bytesWritten,
        pdMS_TO_TICKS(15)
    );
    if (err == ESP_ERR_TIMEOUT) {
        _subWriteTimeouts++;
        return 0;
    }
    if (err != ESP_OK) return 0;
    _subLive = true;
    return bytesWritten / (sizeof(int32_t) * SUB_OUT_CHANNELS);
}
#endif
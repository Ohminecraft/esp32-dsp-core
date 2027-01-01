/**
 * @file spectrum.h
 * @brief How loud the music is over the frequency, for the home page: one smooth line instead of bars
 *
 * The audio task only stores the samples, the display task calculates. Each point is the energy of 1/3 octave around it, so pink noise
 * is a level line, and neighbours share most of their band. Two FFTs of 1024 points, L and R at once in each: of the last 21 ms for the
 * highs, and for the lows of the last 85 ms at a quarter of the rate, since 1/3 octave is only 12 Hz wide at 50 Hz.
 */
#ifndef SPECTRUM_H
#define SPECTRUM_H

#include "display.h"

#ifdef HAS_DISPLAY

#include <atomic>
#include <stddef.h>

class Spectrum {
public:
    static constexpr int   POINTS = 161;                    // 20 Hz to 20 kHz, as MenuCurve::freqAt()
    static constexpr float SILENT = -112.0f;                // dB. 0: a sine at full scale in both channels
    static constexpr float QUIET = -48.0f;                  // loudest() is never below it, or the noise between two songs would fill the page

    /** 52 KB in the PSRAM. false: there is none. */
    bool begin();
    bool there() const { return _w; }
    bool busy() const { return _want.load(std::memory_order_relaxed); }
    /** Display task: whether somebody looks at it. */
    void want(bool on);
    /** Audio task, every block: what goes into the effects. Interleaved stereo; b: the second input or nullptr. */
    void feed(const float* a, const float* b, size_t frames, uint32_t fs);
    /** Display task: the line dt ms after the last one, in 1/64 dB. It goes up fast and comes down slowly. */
    void update(uint32_t dt, int16_t* db);
    /** Display task: the highest point of the line in the last seconds, dB. So the page can show a quiet source as high as a loud one. */
    float loudest() const { return _top; }

private:
    static constexpr uint32_t N = 1024, RING = 8192;        // points of an FFT; frames that are kept: 85 ms, and as much again until they are read
    struct Work {
        int16_t ring[2 * RING];
        float   z[2 * N], window[N], turn[N];
        float   high[N / 2], low[N / 2];                    // energy by bin
        float   to[POINTS], db[POINTS], line[POINTS];       // now; as it goes up and down; as it is drawn
    };
    void fft();
    void energy(float* to);
    void measure(uint32_t at);
    void follow(uint32_t dt);

    Work* _w = nullptr;
    std::atomic<bool>     _want{false};
    std::atomic<uint32_t> _at{0};                           // frames that were stored
    std::atomic<uint32_t> _rate{48000};                     // of them: 96 kHz is halved
    uint32_t _seen = 0, _idleMs = 0, _topMs = 0;
    float    _top = QUIET;                                  // _topMs: since the music was as loud as that
    bool     _slow = true;                                  // the next picture measures the lows anew: in 85 ms two pictures are enough
};

extern Spectrum g_spectrum;

#endif // HAS_DISPLAY
#endif // SPECTRUM_H

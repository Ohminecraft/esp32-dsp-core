/**
 * @file bass_enhancer.cpp
 * @brief Bass Enhancer, see bass_enhancer.h
 *
 * Per frame: 3 second-order and 8 first-order filters for each channel, and about 40 other operations; with lookahead 4 values into
 * the delay line and 4 out of it. No function of the maths library in process(), and two divisions per CHUNK.
 */

#include "bass_enhancer.h"
#include "dsp_pipeline.h"
#include <math.h>
#include <string.h>
#include <complex>

static int32_t limited(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

void BassEnhancer::init(int32_t sampleRate, int32_t numChannels) {
    DspModule::init(sampleRate, numChannels);
    const float fs = (float)sampleRate, chunks = fs / (float)CHUNK;
    _averageCoef = calc_envelope_coeff_f(chunks, AVERAGE_MS);
    _raiseCoef   = calc_envelope_coeff_f(chunks, RAISE_MS);
    _changeCoef  = calc_envelope_coeff_f(chunks, CHANGE_MS);
    _meterCoef   = calc_envelope_coeff_f(chunks, METER_MS);
    if (!_ring) _ring = (float*)PSRAM_MALLOC(LATE_MAX * 4 * sizeof(float));      // without memory: no lookahead
    design();
    targets();
    setLookahead(_lookaheadMs);
    reset();
}

void BassEnhancer::reset() {
    for (Biquad* f : { &_split, &_directHp, &_raisedHp }) f->reset();
    for (Channel& c : _ch) { c = Channel(); c.n = _maxN; }
    if (_ring) memset(_ring, 0, _late * 4 * sizeof(float));
    _at = 0;
    _bass = _toBass; _high = _toHigh; _note = _toNote; _even = _toEven;
    _raise = _awake = _average = _peak = 0.0f;
    _guard = 1.0f;
}

// ─── Parameters ──────────────────────────────────────────────────────────────

void BassEnhancer::setStrength (int32_t percent) { _strength   = limited(percent, 0, 100); targets(); }
void BassEnhancer::setHarmonics(int32_t percent) { _harmonics  = limited(percent, 0, 100); targets(); }
void BassEnhancer::setBalance  (int32_t percent) { _balance    = limited(percent, 0, 100); targets(); }
void BassEnhancer::setLowPass  (int32_t hz)      { _lowPassHz  = limited(hz, 40, 400); design(); targets(); }
void BassEnhancer::setHighPass (int32_t hz)      { _highPassHz = limited(hz, 20, 200); design(); targets(); }
void BassEnhancer::setCrossover(int32_t hz)      { _xoverHz    = limited(hz, 40, 500); design(); }

void BassEnhancer::setLookahead(float ms) {
    _lookaheadMs = fminf(fmaxf(ms, 0.0f), 5.0f);                                // NaN: 0
    int late = _ring ? (int)(_lookaheadMs * 0.001f * (float)_sampleRate + 0.5f) : 0;
    if (late > LATE_MAX) late = LATE_MAX;
    if (late == _late) return;
    _late = late;
    if (_late) {
        memset(_ring, 0, _late * 4 * sizeof(float));
        _yieldCoef = 1.0f - expf(-3.0f * (float)CHUNK / (float)_late);          // 95 % of the way when the note is there
    }
    _at = 0;
}

// Corners that belong to the two parameters
static float lowCorner (int32_t highPassHz) { return 8.0f + 0.79f * (float)highPassHz; }
static float highCorner(int32_t lowPassHz)  { return 8.0f + 1.03f * (float)lowPassHz; }

void BassEnhancer::targets() {
    const float low = lowCorner(_highPassHz), x = low / 115.0f;
    _toBass    = (float)_balance * 0.02f;
    _toHigh    = 2.0f - _toBass;
    _toNote    = 1.0f - (float)_harmonics * 0.01f;
    _toEven    = (float)_harmonics * 0.01f * HARM_GAIN * powf(10.0f, _harmDb / 20.0f);
    _reach     = powf(10.0f, (0.635f * (float)_strength - 55.1f) / 20.0f) * x * expf(1.0f - x);     // a little less for corners far from 115 Hz
}

void BassEnhancer::design() {
    const float fs = (float)_sampleRate, low = lowCorner(_highPassHz), high = highCorner(_lowPassHz);
    const float g = tanf((float)M_PI * (float)_xoverHz / fs);
    auto onePole = [fs](float hz) { return 1.0f - expf(-2.0f * (float)M_PI * hz / fs); };

    _split.designAllPass((float)_xoverHz, 1.0f, fs);
    _directHp.designHighPassFloor(low, 1.0f, FLOOR, fs);
    _raisedHp.designHighPassFloor(low, 1.0f, FLOOR, fs);
    _splitCoef = g / (1.0f + g);
    _lowCoef   = onePole(low);
    _halfCoef  = onePole(0.5f * low);
    _highCoef  = onePole(high);

    const float ratio = low / high, chunks = fs / (float)CHUNK;
    _maxRaise = powf(10.0f, _maxRaiseDb / 20.0f) * (1.0f + ratio) * (1.0f + ratio);
    _perKnee  = low / KNEE;
    _riseStep = RISE * _risePercent * 0.01f / (low * chunks);
    _fallStep = FALL * _fallPercent * 0.01f * low / chunks;
    // How far the peaks of a steady sine stay above the level it is brought to: they take away what rises in between. And 0.4 dB
    const float part = _riseStep / _fallStep;
    _far = sqrtf(1.1f * (1.0f + 1.6f * powf(part, 2.0f / 3.0f) + 0.6f * part));

    _silence   = powf(10.0f, _gateDb / 20.0f);
    _maxN      = 1.0f / sqrtf(_silence);
    _startCoef = calc_envelope_coeff_f(chunks, _startMs);
    _guardCoef = calc_envelope_coeff_f(fs, _guardMs);
    _ceiling   = HEADROOM_CEIL * powf(10.0f, _ceilingDb / 20.0f);

    // At the middle: high-pass at the lower corner and twice the low-pass at the upper one, against the high-pass at the upper one
    const float middle = sqrtf(low * high);
    const std::complex<float> l(0.0f, middle / low), h(0.0f, middle / high);
    const std::complex<float> share = l / (1.0f + l) / (h * (1.0f + h));
    _shareRe = share.real();
    _shareIm = share.imag();
}

void BassEnhancer::useFilterForm() {
    for (Biquad* f : { &_split, &_directHp, &_raisedHp }) f->setForm(_filterForm);
    design();
}

float BassEnhancer::getLevelDb() const { return fast_linear_to_db(_peak > 1.6e-5f ? _peak : 1.6e-5f); }        // -96
float BassEnhancer::getBoostDb() const {
    const float re = 1.0f - _raise * _shareRe, im = _raise * _shareIm;
    return 10.0f * log10f(re * re + im * im);
}

// ─── Audio ───────────────────────────────────────────────────────────────────

void IRAM_ATTR BassEnhancer::process(float* __restrict samples, size_t numSamples) {
    if (!_enabled || !_scratchpad || _numChannels != 2 || numSamples == 0 || numSamples > DSP_FRAME_SIZE) return;
    const int n = (int)numSamples;
    static constexpr float PER = 1.0f / (float)CHUNK;
    float* const highL = _scratchpad->buf1;  float* const highR = highL + n;    // above the crossover
    float* const lowL  = _scratchpad->buf2;  float* const lowR  = lowL + n;     // below it, then the direct way
    float* const upL   = _scratchpad->buf3;  float* const upR   = upL + n;      // what is raised
    Channel left = _ch[0], right = _ch[1];

    // Crossover: half the sum and half the difference of the two all-passes
    for (int i = 0; i < n; i++) { lowL[i] = samples[2 * i]; lowR[i] = samples[2 * i + 1]; }
    _split.processPlanar(lowL, lowR, n);
    {
        const float g = _splitCoef;
        float sl = left.split, sr = right.split;
        for (int i = 0; i < n; i++) {
            const float xl = samples[2 * i], xr = samples[2 * i + 1];
            const float vl = g * (xl - sl), vr = g * (xr - sr);
            const float al = vl + sl, ar = vr + sr;                             // low-pass of 1st order: the all-pass is 2 x it - input
            sl = al + vl;
            sr = ar + vr;
            const float bl = 0.5f * lowL[i], br = 0.5f * lowR[i], cl = al - 0.5f * xl, cr = ar - 0.5f * xr;
            highL[i] = bl - cl;  highR[i] = br - cr;
            lowL[i]  = bl + cl;  lowR[i]  = br + cr;
        }
        left.split = sl; right.split = sr;
    }

    float raise = _raise, note = _note, square = _even;
    const int late = _late;
    int at = _at;
    for (int from = 0; from < n; from += CHUNK) {
        const int to = from + CHUNK < n ? from + CHUNK : n;

        // Level of the bass
        float peakL = 0.0f, peakR = 0.0f, sum = 0.0f;
        for (int i = from; i < to; i++) {
            const float al = fast_abs(lowL[i]), ar = fast_abs(lowR[i]);
            if (al > peakL) peakL = al;
            if (ar > peakR) peakR = ar;
            sum += al + ar;
        }
        const float peak = peakL > peakR ? peakL : peakR;
        _peak    = peak > _peak ? peak : _peak + _meterCoef * (peak - _peak);
        _average += _averageCoef * (sum * (0.5f * PER) - _average);
        _awake   += _startCoef * ((_average > _silence ? 1.0f : 0.0f) - _awake);
        if (_awake < 1e-4f) _awake = 0.0f;

        // Levelling. When it falls, the new value is in the equation for itself: stable at any level
        auto follow = [this, late](float now, float level) {
            if (late && level * now * now > _far * _far) now = _far * fast_rsqrt(level);
            const float part = now * _perKnee, speed = part > 1.0f ? part : 1.0f;
            const float fall = _fallStep * speed;
            const float to   = level * now * now > 1.0f ? (now + fall) / (1.0f + fall * level * now) : now + _riseStep * speed;
            return to < _maxN ? to : _maxN;
        };
        const float nextL = follow(left.n, peakL), nextR = follow(right.n, peakR);
        const float reached = _reach * (nextL < nextR ? nextL : nextR);         // the louder channel counts
        const float target  = _maxRaise * (reached < 1.0f ? reached : 1.0f) * _awake;
        const float raiseStep = (late && target < raise ? _yieldCoef : _raiseCoef) * (target - raise) * PER;
        const float noteStep = _changeCoef * (_toNote - note) * PER, squareStep = _changeCoef * (_toEven - square) * PER;
        const float stepL = (nextL - left.n) * PER, stepR = (nextR - right.n) * PER;

        // The level is known, now the sound has to wait
        if (late) {
            float* slot = _ring + 4 * at;
            for (int i = from; i < to; i++) {
                const float a = slot[0], b = slot[1], c = slot[2], d = slot[3];
                slot[0] = lowL[i]; slot[1] = lowR[i]; slot[2] = highL[i]; slot[3] = highR[i];
                lowL[i] = a; lowR[i] = b; highL[i] = c; highR[i] = d;
                slot += 4;
                if (++at == late) { at = 0; slot = _ring; }
            }
        }

        // Bass above the lower corner, and its square
        float evenL[CHUNK], evenR[CHUNK];
        {
            const float low = _lowCoef, half = _halfCoef;
            float bl = left.band, el = left.even1, fl = left.even2, gl = left.n, br = right.band, er = right.even1, fr = right.even2, gr = right.n;
            for (int i = from; i < to; i++) {
                bl += low * (lowL[i] - bl);     br += low * (lowR[i] - br);
                const float xl = lowL[i] - bl,  xr = lowR[i] - br;
                el += half * (xl - el);         er += half * (xr - er);
                fl += half * (el - fl);         fr += half * (er - fr);
                gl += stepL;                    gr += stepR;
                const float vl = fl * gl,       vr = fr * gr;
                upL[i] = xl;                    upR[i] = xr;
                evenL[i - from] = vl * vl;      evenR[i - from] = vr * vr;
            }
            left.band = bl;  left.even1 = el;  left.even2 = fl;  left.n = nextL;
            right.band = br; right.even1 = er; right.even2 = fr; right.n = nextR;
        }
        // Mixed, raised, and nothing above the upper corner
        {
            const float low = _lowCoef, high = _highCoef;
            float sl = left.square, tl = left.up1, ul = left.up2, sr = right.square, tr = right.up1, ur = right.up2;
            for (int i = from; i < to; i++) {
                const float ql = evenL[i - from], qr = evenR[i - from];
                raise += raiseStep; note += noteStep; square += squareStep;
                sl += low * (ql - sl);          sr += low * (qr - sr);
                const float even = raise * square, first = raise * note;
                tl += high * (first * upL[i] + even * (ql - sl) - tl);
                tr += high * (first * upR[i] + even * (qr - sr) - tr);
                ul += high * (tl - ul);         ur += high * (tr - ur);
                upL[i] = ul;                    upR[i] = ur;
            }
            left.square = sl;  left.up1 = tl;  left.up2 = ul;
            right.square = sr; right.up1 = tr; right.up2 = ur;
        }
    }
    _raise = raise; _note = note; _even = square; _at = at;

    // The direct way begins at the upper corner
    {
        const float high = _highCoef;
        float dl = left.direct, dr = right.direct;
        for (int i = 0; i < n; i++) {
            dl += high * (lowL[i] - dl);        dr += high * (lowR[i] - dr);
            lowL[i] -= dl;                      lowR[i] -= dr;
        }
        left.direct = dl; right.direct = dr;
    }
    _ch[0] = left; _ch[1] = right;
    _directHp.processPlanar(lowL, lowR, n);
    _raisedHp.processPlanar(upL, upR, n);

    // What is raised never takes the sum above full scale, or above what the balance makes of it. Both channels get the same: the
    // image does not move. Below the crossover the bass is turned round against the high part, as the crossover needs it.
    const float most = _toBass > _toHigh ? _toBass : _toHigh, rail = _ceiling * (most > 1.0f ? most : 1.0f);
    float guard = _guard, bass = _bass, high = _high;
    for (int from = 0; from < n; from += CHUNK) {
        const int   to = from + CHUNK < n ? from + CHUNK : n;
        const float bassStep = _changeCoef * (_toBass - bass) * PER, highStep = _changeCoef * (_toHigh - high) * PER;
        for (int i = from; i < to; i++) {
            bass += bassStep; high += highStep;
            const float l = high * highL[i] - bass * lowL[i], r = high * highR[i] - bass * lowR[i];
            const float addL = bass * upL[i], addR = bass * upR[i];
            const float needL = boost_headroom_scale(l, addL, rail), needR = boost_headroom_scale(r, addR, rail);
            guard = headroom_guard_step(guard, needL < needR ? needL : needR, _guardCoef);
            samples[2 * i]     = l + guard * addL;
            samples[2 * i + 1] = r + guard * addR;
        }
    }
    _guard = guard; _bass = bass; _high = high;
}

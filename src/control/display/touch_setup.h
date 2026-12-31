/**
 * @file touch_setup.h
 * @brief Where a finger is on a resistive touch panel. It measures voltages, and which place has which differs from panel to panel: the
 *        finger touches a cross near each corner once, the rest is calculated and stored ("sys", key "touch").
 *
 * Knows no bus, no pins and no clock. Display task only.
 */
#ifndef TOUCH_SETUP_H
#define TOUCH_SETUP_H

#include "display.h"

#ifdef HAS_DISPLAY

class TouchSetup {
public:
    struct Point { int x, y; };
    enum Result : uint8_t { GOES_ON, DONE, AGAIN };
    static constexpr int CROSSES = 4;

    /** Pixels of the picture: top left, top right, bottom right, bottom left. */
    static Point cross(int i);

    void load();
    /** false: the crosses have never been touched. */
    bool known() const { return _known; }
    Point place(int rawX, int rawY) const;

    /** The first cross. A finger that is on the panel now does not count. What was known stays until all four fit. */
    void start();
    /** Each reading of the panel from then on. DONE: calculated and stored. AGAIN: they do not fit together, the first one again. */
    Result finger(bool down, int rawX, int rawY);
    int  step() const { return _step; }
    bool held() const { return _n >= SKIP + FEW; }          // long enough, the finger can go

private:
    static constexpr int SKIP = 2, FEW = 5, MANY = 15;      // readings: while the finger lands, needed, used
    bool fit();
    void store() const;

    float   _m[6] = {};                                     // x = m0 * rawX + m1 * rawY + m2, y with the other three
    bool    _known = false, _wait = false;
    int     _step = 0, _n = 0;
    int16_t _x[MANY], _y[MANY];
    Point   _raw[CROSSES] = {};
};

#endif // HAS_DISPLAY
#endif // TOUCH_SETUP_H

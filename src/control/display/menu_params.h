/**
 * @file menu_params.h
 * @brief What the TFT menu can show and change of an effect: name, range and step of every parameter, by block type.
 *
 * The page of a block is made from this table, so built-in and added blocks of one type share it, those of the sub too. Names and
 * ranges are those of the app. The hidden parameters and the form of the filters are left to the CLI.
 *
 * Every task that uses it but the audio task holds DspPipeline::graphLock(): blocks can be deleted at any time.
 */
#ifndef MENU_PARAMS_H
#define MENU_PARAMS_H

#include <stddef.h>
#include <stdint.h>

#include "dsp_types.h"

class DspPipeline;

/** A block or a mixer, or a part of one. */
struct Place {
    uint8_t id    = 0;
    uint8_t group = 0;          // from 1: one of several EQs (Left/Right EQ: left, right; Dynamic EQ: low, high), or a preset of an ISF
    uint8_t item  = 0;          // from 1: a band, a point of the curve, an input of a mixer
    bool operator==(const Place& p) const { return id == p.id && group == p.group && item == p.item; }
    bool operator!=(const Place& p) const { return !(*this == p); }
};

struct MenuParam {
    enum Grows : uint8_t { EVEN, FINE, COARSE };            // the step: always the same, or larger for larger values

    const char* name;
    const char* unit;
    float       low, high, step;
    uint8_t     digits;                                     // behind the point
    Grows       grows;
    const char* const* names;                               // a choice: what 0, 1, 2 .. `high` are called
    float (*get)(DspPipeline& pl, Place at);
    void  (*set)(DspPipeline& pl, Place at, float v);       // only on the audio task. nullptr: a reading, shown while the block runs
    bool  (*there)(DspPipeline& pl, Place at);              // nullptr: always

    bool  isSwitch() const;
    /** The value after `steps` steps, always a multiple of the step. */
    float turned(float v, int steps) const;
    /** 0..1: where a value is between the ends, as the ear or the hand divides it. */
    float place(float v) const;
    void  print(float v, char* out, size_t size) const;
};

/** One row on the page of a block. */
struct MenuEntry {
    enum Kind : uint8_t { PARAM, OPEN, ADD, REMOVE } kind;  // OPEN: a part with a page of its own. ADD, REMOVE: the last preset of an ISF
    const MenuParam* param;
    Place to;
};

struct MenuParams {
    static constexpr size_t MAX_ENTRIES = 24, MAX_NAME = 40;

    /** BlockType, GRAPH_KIND_MIXER, or 0: nothing with this ID is in the graph. */
    static uint8_t kindOf(DspPipeline& pl, uint8_t id);
    /** Does the place still exist? */
    static bool    exists(DspPipeline& pl, Place at);
    /** The rows of a page. Returns how many. */
    static size_t  entries(DspPipeline& pl, Place at, MenuEntry* out);
    /** What it is called: the name the user gave the block, else that of its type with its number. */
    static void    title(DspPipeline& pl, Place at, char* out, size_t size);
    /** The same in a list, and what it is set to in a few words. Returns whether it is on. */
    static bool    row(DspPipeline& pl, Place at, char* name, size_t nameSize, char* value, size_t valueSize);
    /** Has a switch: all but Pre Gain, Post Gain and mixers. */
    static bool    hasSwitch(DspPipeline& pl, uint8_t id);

    static const char* bandType(int type);
    /** Band at.item of the EQ that at.id and at.group mean. */
    static const EQFilterParams& band(DspPipeline& pl, Place at);
    static float   pregain(DspPipeline& pl, Place at);      // of that EQ, dB

    /** On the audio task: one preset more, or the last one less. */
    static void    addPreset(DspPipeline& pl, uint8_t id);
    static void    removePreset(DspPipeline& pl, uint8_t id);
};

/** Minus sign and as many digits as asked for. */
void menuNumber(float v, int digits, bool plus, char* out, size_t size);

#endif // MENU_PARAMS_H

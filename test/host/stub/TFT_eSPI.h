// A TFT that remembers the texts of the last picture
#pragma once
#include <Arduino.h>
#include <string>
#include <vector>
#define PROGMEM
enum { TL_DATUM, TC_DATUM, TR_DATUM, ML_DATUM, MC_DATUM, MR_DATUM, BL_DATUM, BC_DATUM, BR_DATUM };
struct GFXglyph { uint32_t bitmapOffset; uint8_t width, height, xAdvance; int8_t xOffset, yOffset; };
struct GFXfont { uint8_t* bitmap; GFXglyph* glyph; uint16_t first, last; uint8_t yAdvance; };

struct TFT_eSPI {
    void init() {}
    void setRotation(int) {}
    void fillScreen(uint16_t) {}
    int  width()  { return 320; }
    int  height() { return 240; }
    void fillRect(int, int, int, int, uint16_t) {}
    void drawRect(int, int, int, int, uint16_t) {}
    void fillRoundRect(int, int, int, int, int, uint16_t) {}
    void drawRoundRect(int, int, int, int, int, uint16_t) {}
    void fillCircle(int, int, int, uint16_t) {}
    void drawCircle(int, int, int, uint16_t) {}
    void drawLine(int, int, int, int, uint16_t) {}
    void drawFastHLine(int, int, int, uint16_t) {}
    void drawFastVLine(int, int, int, uint16_t) {}
    void drawPixel(int, int, uint16_t) {}
    void drawXBitmap(int, int, const uint8_t*, int, int, uint16_t) {}
    void setTextColor(uint16_t) {}
    void setTextColor(uint16_t, uint16_t) {}
    void setTextDatum(int) {}
    void setTextSize(int) {}
    void setTextFont(int) {}
    void setFreeFont(const GFXfont*) {}
    int  textWidth(const char* s) { return 6 * (int)strlen(s); }
    void drawString(const char* s, int, int) { texts.push_back(s); }
    void drawCentreString(const char* s, int, int, int) { rows.push_back(s); }

    std::vector<std::string> texts, rows;       // rows: only the list of effects writes them
};
struct TFT_eSprite : TFT_eSPI {
    explicit TFT_eSprite(TFT_eSPI*) {}
    void setColorDepth(int) {}
    void* createSprite(int, int) { return this; }
    void fillSprite(uint16_t) { texts.clear(); rows.clear(); }
    void pushSprite(int, int) {}
};

// Bitmap fonts for the e-ink screen (eink_font.c, made by tools/gen-eink-font.py).
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t         line;       // dots from one line's top to the next
    uint8_t         baseline;   // dots from a line's top to its baseline
    uint8_t         first, last;
    const uint8_t  *width;      // each glyph's advance, which is also its bitmap's width
    const uint16_t *offset;     // where each glyph's bitmap starts in bits
    const uint8_t  *bits;
} eink_font_t;

extern const eink_font_t eink_font_small;   // 14 dots a line
extern const eink_font_t eink_font_body;    // 18
extern const eink_font_t eink_font_title;   // 24
extern const eink_font_t eink_font_big;     // 40, digits and capitals only: the pairing code

// Drawing on the e-ink screen's picture: 250 x 122 dots, rows from the top, most
// significant bit first, 1 = black (the layout eink213_show takes, and nuvoxel.com's
// label renderer sends). Plain C with no ESP-IDF, so test/host draws the same pages.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "eink_font.h"

#define GFX_W        250
#define GFX_H        122
#define GFX_STRIDE   ((GFX_W + 7) / 8)
#define GFX_BYTES    (GFX_STRIDE * GFX_H)

// The controller's memory (SSD1680): a line of 16 bytes for each of the 250 dots across,
// the first line at the picture's right edge, a line's first bit at the picture's top.
#define GFX_RAM_STRIDE 17      // 136 bits: the panel shows bits 8..129 of each line
#define GFX_RAM_BYTES  (GFX_RAM_STRIDE * GFX_W)

void gfx_clear(uint8_t *fb);
void gfx_pixel(uint8_t *fb, int x, int y, bool black);
bool gfx_get(const uint8_t *fb, int x, int y);
void gfx_fill(uint8_t *fb, int x, int y, int w, int h, bool black);
void gfx_invert(uint8_t *fb, int x, int y, int w, int h);
void gfx_frame(uint8_t *fb, int x, int y, int w, int h);

// Text: y is the top of the line (font->line dots high). Characters the font lacks are
// drawn as "?". Returns the x after the text.
int  gfx_text_width(const eink_font_t *f, const char *s);
int  gfx_text(uint8_t *fb, const eink_font_t *f, int x, int y, const char *s, bool black);
// The text cut short with "..." to fit max_w dots.
int  gfx_text_fit(uint8_t *fb, const eink_font_t *f, int x, int y, int max_w, const char *s, bool black);
// Right-aligned so that it ends at x_right.
void gfx_text_right(uint8_t *fb, const eink_font_t *f, int x_right, int y, const char *s, bool black);
void gfx_text_center(uint8_t *fb, const eink_font_t *f, int x, int w, int y, const char *s, bool black);

// Words wrapped into lines of at most max_w dots; a word longer than a line is broken.
// The last line that fits ends in "..." when there is more. Returns the lines used.
#define GFX_LINE_MAX 96
int  gfx_wrap(const eink_font_t *f, const char *s, int max_w, char lines[][GFX_LINE_MAX], int max_lines);
// Wrapped and drawn; returns the y under the last line.
int  gfx_paragraph(uint8_t *fb, const eink_font_t *f, int x, int y, int max_w, int max_lines, const char *s, bool black);

// A QR code of text, as large as fits a square of max_side dots (with its quiet zone),
// at x, y. Returns the side drawn, 0 when it did not fit.
int  gfx_qr(uint8_t *fb, const char *text, int x, int y, int max_side);
int  gfx_qr_side(const char *text, int max_side);     // the side gfx_qr would draw

// UTF-8 to what the fonts have: accents dropped from Latin letters, a few signs
// spelled out ("×" as "x", "·" as "-"), anything else "?".
void gfx_ascii(char *dst, size_t n, const char *utf8);

// The picture in the controller's layout (GFX_RAM_BYTES; 1 = white there). Each memory
// line has 128 bits for the panel's 122 dots; first_bit is the bit of the picture's top
// row: 0 as Elecrow's driver and GxEPD2 have it (0 to 6).
void gfx_to_ram(const uint8_t *fb, uint8_t *ram, int first_bit);

// CRC-32 (zlib's, as esp_rom_crc32_le(0, ...)) of a picture; never 0.
uint32_t gfx_hash(const uint8_t *fb);

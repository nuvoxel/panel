// What a slot's two sensors say of the spool in it: its color, and roughly how much filament is left.
// Pure: test/shelf.
//
// Color. Of the white LED's light the sensor sees, most comes back from the slot itself, and how much
// differs per slot. What an empty slot returns is taken off the reading of a spool and off that of the
// white paper, which both have it in them.
//
// Amount. The sensor looks at the filament from behind, level with the spool's middle, so its distance is a
// straight line in how deep the filament lies under the rim. Every spool and slot goes the same way.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define SL_NOISE   15                            // counts a channel, from one reading to the next
#define SL_SIGNAL  (3 * SL_NOISE)                // less than this over the empty slot is no color

// empty[1] 0: not known, and the light stays as it was read. False: too little to be a color.
static inline bool sl_over(const uint32_t light[4], const uint32_t empty[4], uint32_t out[4])
{
    uint32_t most = 0;
    for (int i = 0; i < 4; i++) {
        out[i] = !empty[1] ? light[i] : light[i] > empty[i] ? light[i] - empty[i] : 0;
        if (i < 3 && out[i] > most) most = out[i];
    }
    return !empty[1] || most >= SL_SIGNAL;
}
// The white paper in the same terms. False (and zeros): not taught, or the paper was hardly seen.
static inline bool sl_white(const uint32_t white[3], const uint32_t empty[4], uint32_t out[3])
{
    bool ok = white[0];
    for (int i = 0; i < 3; i++) {
        out[i] = !empty[1] ? white[i] : white[i] > empty[i] ? white[i] - empty[i] : 0;
        if (empty[1] && out[i] < SL_SIGNAL) ok = false;
    }
    if (!ok) memset(out, 0, sizeof(out[0]) * 3);
    return ok;
}

// ── how much is left, in percent ──
// From SP_MSG_LEFT: mm from the rim to the filament = (reading - the slot's zero) / LEFT_PER_MM. One slope for all of
// them, one zero per slot, and nothing for any kind of spool. Fitted to 22 readings of 7 spools measured with a tape
// or by their own gauge, in 8 slots: 3 to 4 mm off, 8 at most. A dark spool that is also low reads too full.
typedef struct { int16_t zero; uint16_t known; } left_cal_t;      // what it would read of a spool wound up to its rim
#define LEFT_RIM       100.0f                    // mm, from a spool's middle to its rim
#define LEFT_PER_MM    18.6f                     // thousandths of a step
#define LEFT_G_MM2     0.2057f                   // grams in a ring of 1 mm2 as wide as a spool: 400 g from 39.95 to 59.4 mm
#define LEFT_NO        (-1)
// It always says something: a slot nobody measured is taken for the average one, and a spool that says nothing of
// its core or its weight for the most common one.
#define LEFT_ZERO      (-90)
#define LEFT_CORE      800                       // tenths of a mm
static inline float left_gap(int reading, const left_cal_t *c)
{
    float mm = (reading - (c->known ? c->zero : LEFT_ZERO)) / LEFT_PER_MM;
    return mm < 0 ? 0 : mm > LEFT_RIM ? LEFT_RIM : mm;
}
// core: its diameter in tenths of a mm, grams: of filament when new, full: across its filament when new, in tenths of
// a mm, as read from a new one (left_across). Each 0 for not known. Makers wind 1 kg to different depths, so full says
// more than the grams do.
static inline int left_across(int reading, const left_cal_t *c) { return (int)((LEFT_RIM - left_gap(reading, c)) * 20 + 0.5f); }
static inline int left_percent(int reading, const left_cal_t *c, uint16_t core, uint16_t grams, uint16_t full)
{
    if (core < 400 || core > 1300) core = LEFT_CORE;
    if (grams < 700 || grams > 1100) grams = 1000;
    float k = core / 20.0f, r = LEFT_RIM - left_gap(reading, c), f = full / 20.0f, all = grams / LEFT_G_MM2;
    if (f > k + 5 && f <= LEFT_RIM) all = f * f - k * k;
    float p = r <= k ? 0 : (r * r - k * k) * 100 / all;
    return p > 100 ? 100 : (int)(p + 0.5f);
}
// As it is shown: to 5 below 30, to 10 above, never 0. was: what is shown now, kept until it is clearly another.
static inline int left_about(int p, int was)
{
    int step = p < 30 ? 5 : 10, now = (p + step / 2) / step * step;
    if (p < 0) return LEFT_NO;
    if (was > 0 && p >= was - step / 2 - 2 && p <= was + step / 2 + 2) return was;
    return now < 5 ? 5 : now;
}

// ── what nuvoxel.com is told of it ──
// A percent shown from the distance goes to the spool's record there, and nuvoxel.com decides whether it is better
// than what it has: than an AMS's reading or a scale's only when clearly under it (left_used). Only once it has been shown this long without
// changing. The one shown moves a step at a time and holds against a point or two of noise (left_about), so this is
// told once per step and never per reading; a spool just put in reads a few before it settles.
// It is never under 5, so no spool is used up by it.
#define LEFT_TELL_MS   60000
static inline bool left_steady(int shown, uint32_t for_ms) { return shown > 0 && for_ms >= LEFT_TELL_MS; }
// Filament only goes down. So a spool whose record is an AMS's reading or a scale's, and whose distance says clearly
// less, was used since: the distance is shown and told, and nuvoxel.com writes it. About the same or more, and the
// record stays. The margin, in percent, is how far off the distance sensor can be in a slot that was measured:
// make it smaller when the sensor is better. nuvoxel.com has the same one (SHELF_USED_MARGIN).
#define LEFT_USED_MARGIN 15
static inline bool left_used(int shown, int record) { return shown > 0 && record - shown > LEFT_USED_MARGIN; }

// ── a spool still in its cardboard box ──
// It stands as near as a full spool, and a full beige or gold one looks the same. So it is sure only when the
// tag's color is one that cannot look like cardboard: gray, black, white, green, blue, purple or red.
// It is only said, and changes no amount: cardboard stands at the rim, which reads as 100 like any other.
#define LEFT_BOX_MM    5                         // from the rim
static inline float sl_linear(uint8_t v) { float c = v / 255.0f; return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static inline bool sl_unlike_cardboard(uint8_t r8, uint8_t g8, uint8_t b8)
{
    float r = sl_linear(r8), g = sl_linear(g8), b = sl_linear(b8);
    if (r8 < 40 && g8 < 40 && b8 < 40) return true;
    return g < 0.3f * r || g > 1.1f * r || b > 0.9f * r;
}
static inline bool sl_in_box(const uint32_t light[4], const uint32_t white[3], const uint32_t empty[4], uint8_t r, uint8_t g, uint8_t b)
{
    static const uint32_t usual[3] = {67, 163, 177};        // a white spool, for a slot nobody showed white
    uint32_t v[4], w[3];
    if (!empty[1] || !sl_over(light, empty, v) || v[0] < 6 * SL_NOISE || !sl_unlike_cardboard(r, g, b)) return false;
    if (!sl_white(white, empty, w)) memcpy(w, usual, sizeof(w));
    float red = (float)v[0] / w[0], gr = (float)v[1] / w[1] / red, br = (float)v[2] / w[2] / red;
    return gr > 0.5f && gr < 0.85f && br > 0.25f && br < 0.55f;
}

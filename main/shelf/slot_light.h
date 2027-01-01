// What a slot's two sensors say of the spool in it: its color, and roughly how much filament is left.
// Pure: test/shelf.
//
// Color. Of the white LED's light the sensor sees, most comes back from the slot itself, and how much
// differs per slot. What an empty slot returns is taken off the reading of a spool and off that of the
// white paper, which both have it in them.
//
// Amount. The sensor looks at the filament from behind, so a fuller spool is nearer. For a 1 kg spool:
// 113 mm from the sensor to its middle (103 to 119 on six spools), 92 mm of radius when full, 40 when
// empty: about 21 to 73 mm. That error is most of a step, so there are only four of them.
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

// ── how much is left ──
typedef enum { LEFT_NONE = 0, LEFT_LOW, LEFT_HALF, LEFT_PLENTY, LEFT_FULL } left_t;
#define LEFT_MM_MIN   10                         // nearer than any 1 kg spool or its box
#define LEFT_MM_MAX   77                         // the fine range ends at 80: a dark spool reads that however full it is
#define LEFT_HOLD_MM  2                          // this far past a limit before it changes
#define LEFT_READINGS 5                          // averaged; as many bad ones in a row and nothing is said

// 80 is the end of the fine range. What is beyond comes from the coarse one, 70 mm a step: clear filament.
static inline bool left_trusted(uint16_t mm) { return mm >= LEFT_MM_MIN && mm <= LEFT_MM_MAX; }
static inline left_t left_at(int mm) { return mm <= 26 ? LEFT_FULL : mm <= 35 ? LEFT_PLENTY : mm <= 45 ? LEFT_HALF : LEFT_LOW; }
static inline left_t left_step(int mm, left_t was)
{
    left_t now = left_at(mm);
    if (was == LEFT_NONE || now == was) return now;
    left_t held = left_at(now < was ? mm - LEFT_HOLD_MM : mm + LEFT_HOLD_MM);
    return now < was ? (held >= was ? was : now) : (held <= was ? was : now);
}
typedef struct { uint16_t sum; uint8_t n, bad, step; } left_sense_t;      // step: left_t
static inline void left_feed(left_sense_t *l, uint16_t mm)
{
    if (!left_trusted(mm)) {
        l->sum = l->n = 0;
        if (l->bad < LEFT_READINGS && ++l->bad == LEFT_READINGS) l->step = LEFT_NONE;
        return;
    }
    l->bad = 0;
    l->sum += mm;
    if (++l->n < LEFT_READINGS) return;
    l->step = (uint8_t)left_step((l->sum + LEFT_READINGS / 2) / LEFT_READINGS, (left_t)l->step);
    l->sum = l->n = 0;
}
// The distances are those of a 1 kg spool. grams 0: its tag does not say, and most are.
static inline bool left_fits(uint16_t grams) { return !grams || (grams >= 900 && grams <= 1100); }

// ── a spool still in its cardboard box ──
// It stands as near as a full spool, and a full beige or gold one looks the same. So it is sure only when the
// tag's color is one that cannot look like cardboard: gray, black, white, green, blue, purple or red.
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

// What the halo round the Panel's edge says on a shelf that has no machine. Pure: test/shelf.
// A spool put in: gray runs round while its tag is read, then one sweep in the spool's own color.
#pragma once
#include <string.h>
#include "halo.h"
#include "shelf.h"

#define SH_READ_MS  10000             // this long after it went in, a spool whose tag says nothing is left at that
#define SH_SWEEP_MS 1200

typedef struct {
    bool     started;
    uint8_t  was[SLOTS_MAX];          // slot_state_t
    bool     due[SLOTS_MAX];          // went in, and its color was not shown yet
    uint32_t at[SLOTS_MAX];
} sh_state_t;
typedef struct { halo_pattern_t p; halo_rgb_t a; bool sweep; halo_rgb_t c; } sh_out_t;

static inline sh_out_t shelf_halo(sh_state_t *s, const shelf_view_t *v, bool question, uint32_t now)
{
    sh_out_t o = {.p = HALO_SOLID, .a = {40, 40, 40}};      // at rest, as an idle machine
    bool finding = false, reading = false, lost = !v->power;
    for (int i = 0; i < v->bays; i++) lost |= !v->bay[i].online;
    for (int i = 0; i < v->bays * 2 && i < SLOTS_MAX; i++) {
        const shelf_slot_t *k = &v->slot[i];
        // A board back from an update or a restart has its spools already: only empty to full is one put in.
        if (s->started && k->state == SL_FULL && s->was[i] == SL_EMPTY) { s->due[i] = true; s->at[i] = now; }
        if (k->state != SL_FULL) s->due[i] = false;
        if (k->state != SL_OFFLINE || !s->started) s->was[i] = k->state;
        if (s->due[i] && k->has_color && !o.sweep) { s->due[i] = false; o.sweep = true; o.c = (halo_rgb_t){k->r, k->g, k->b}; }
        if (s->due[i] && now - s->at[i] > SH_READ_MS) s->due[i] = false;
        reading |= s->due[i];
        finding |= k->located;
    }
    s->started = true;
    // Black would not show.
    if (o.sweep && o.c.r < 40 && o.c.g < 40 && o.c.b < 40) o.c = (halo_rgb_t){60, 60, 60};
    if (v->working)    { o.p = HALO_CHASE;   o.a = (halo_rgb_t){0, 60, 255}; }      // programming a board
    else if (lost)     { o.p = HALO_BREATHE; o.a = (halo_rgb_t){255, 140, 0}; }     // amber: it needs somebody
    else if (finding)  { o.p = HALO_BREATHE; o.a = (halo_rgb_t){255, 255, 255}; }   // with the slot's own light
    else if (question) { o.p = HALO_BREATHE; o.a = (halo_rgb_t){255, 140, 0}; }
    else if (reading)  { o.p = HALO_CHASE;   o.a = (halo_rgb_t){120, 120, 120}; }
    return o;
}

// A color as LEDs need it. They are linear and screens are not: without this purple is blue, and red pink.
// Its strongest part stays as it is, so a dark color still shows.
static inline halo_rgb_t tape_color(halo_rgb_t c)
{
    unsigned m = c.r > c.g ? c.r : c.g;
    if (c.b > m) m = c.b;
    if (!m) return c;
    return (halo_rgb_t){(uint8_t)((c.r * c.r + m / 2) / m), (uint8_t)((c.g * c.g + m / 2) / m), (uint8_t)((c.b * c.b + m / 2) / m)};
}

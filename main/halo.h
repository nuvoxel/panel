// FillaPanel — the backbox-poe 24-LED halo ring as a machine-state light.
//
// The LED plumbing (RMT via led_strip, GPIO48 LDO domain, brightness cap, the
// chase renderer) is adapted from mmkeypad's halo.c (github.com/nuvoxel/MMKeypad,
// Apache-2.0). What it SHOWS is new: one pattern + color at a time, chosen by
// panel_model from the machine state (see docs/FILLA-PANEL.md "Halo states").
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    HALO_OFF = 0,
    HALO_SOLID,     // steady color
    HALO_BREATHE,   // slow whole-ring breathe (waiting for a person)
    HALO_CHASE,     // comet running round the ring (busy / connecting)
    HALO_BLINK,     // hard 2 Hz blink (alarm)
    HALO_SPLIT,     // half ring color A, half color B (tool change: bit to load / bit coming out)
} halo_pattern_t;

typedef struct { uint8_t r, g, b; } halo_rgb_t;

void halo_init(void);

// Show a pattern. `b` is only used by HALO_SPLIT. Safe from any task.
void halo_show(halo_pattern_t p, halo_rgb_t a, halo_rgb_t b);

// The shelf's own, in place of halo_show's while `on` (a Panel with a shelf and no machine).
void halo_shelf(bool on, halo_pattern_t p, halo_rgb_t a);

// One-time sweep over whatever is showing, then back to it: a `c`-colored wipe
// once round the ring with a white head, which then fades out over the last
// quarter of `ms`. halo_show() during a sweep is kept and shown when it ends.
// The boot splash uses it. Safe from any task.
void halo_sweep(halo_rgb_t c, uint32_t ms);

// What the ring is showing now (for /api/v1/info's "halo" block).
void halo_get(halo_pattern_t *p, halo_rgb_t *a, halo_rgb_t *b, uint8_t *brightness);
const char *halo_pattern_name(halo_pattern_t p);

// Overall brightness 0..100 (further capped by HALO_BRIGHT_SCALE in board.h).
void halo_set_brightness(uint8_t pct);

// NuVoxel Panel — screen and light preferences, set on the Settings screen and
// kept in NVS (namespace "fp_ui"). Read from any task; set from the UI task.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t brightness;     // screen, 10..100 %
    uint8_t dim_after;      // index into PREFS_DIM_AFTER_MIN (0 = never)
    uint8_t idle_level;     // index into PREFS_IDLE_PCT (0 = screen off)
    bool    flipped;        // landscape upside down
    uint8_t halo;           // halo ring brightness, 0..100 %
    uint8_t main_screen;    // main_screen_t: what a Panel with a shelf and a machine shows
} prefs_t;

#define PREFS_DIM_AFTER_N 5
#define PREFS_IDLE_N      4
extern const uint16_t PREFS_DIM_AFTER_MIN[PREFS_DIM_AFTER_N];   // 0, 1, 5, 15, 30
extern const uint8_t  PREFS_IDLE_PCT[PREFS_IDLE_N];             // 0, 5, 10, 25

void prefs_init(void);              // after nvs_flash_init
void prefs_get(prefs_t *out);
void prefs_set(const prefs_t *p);   // saves and keeps a copy

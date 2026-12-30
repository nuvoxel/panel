// How a rack's slots are named, and laid out on a screen. The cards stand as the slots do: as many
// in a row as the rack has across. They are as large as fit, and never smaller than can be read
// and touched. A rack with more slots shows them all as mini cards (its color and material; touch
// one for the rest) while a finger can still hit one; a bigger one scrolls, beside a map of all of it.
// Pure: test/shelf.
#pragma once
#include <stdbool.h>
#include <stdio.h>

#define RACK_ACROSS     4        // slots, until the owner says
#define RACK_ACROSS_MAX 12
#define RACK_NARROW_W   106      // the least a card can be when that shows whole rows
#define RACK_MIN_W      150      // and when rows do not fit anyway
#define RACK_MIN_H      122      // name of the slot, material, two lines of name
#define RACK_GAP        10
#define RACK_MINI_W     58       // 7 mm on the 4.3" screen
#define RACK_MINI_H     90
#define RACK_MINI_GAP   6
#define RACK_MAP_W      74
#define RACK_PEEK       24       // how much of the next card shows, which says there is more
typedef struct { int cols, rows, w, h, gap, map_x; bool scrolls, mini; } rack_layout_t;    // map_x: where the map starts, when it scrolls

// Slot n (from 1), as nuvoxel.com names bins: a letter for the row, from the top, and a number across.
static inline const char *slot_name(int n, int across, char t[8])
{
    if (across < 1) across = RACK_ACROSS;
    snprintf(t, 8, "%c%u", 'A' + (n - 1) / across % 26, (unsigned char)((n - 1) % across + 1));
    return t;
}

// n slots in an area aw x ah, with a gap left and right and below.
static inline rack_layout_t rack_layout(int n, int across, int aw, int ah)
{
    rack_layout_t r = {0};
    if (n <= 0) return r;
    if (across < 1) across = RACK_ACROSS;
    r.cols = n < across ? n : across;
    r.rows = (n + r.cols - 1) / r.cols;
    r.gap = RACK_GAP;
    r.w = (aw - RACK_GAP * (r.cols + 1)) / r.cols;
    r.h = (ah - RACK_GAP * r.rows) / r.rows;
    if (r.w >= RACK_NARROW_W && r.h >= RACK_MIN_H) return r;
    int mw = (aw - RACK_MINI_GAP * (r.cols + 1)) / r.cols, mh = (ah - RACK_MINI_GAP * r.rows) / r.rows;
    if (mw >= RACK_MINI_W && mw < RACK_NARROW_W && mh >= RACK_MINI_H) {      // wider ones have room for words: let them scroll
        r.w = mw; r.h = mw < 80 && mh > 130 ? 130 : mh; r.gap = RACK_MINI_GAP; r.mini = true;
        return r;
    }
    r.scrolls = true;
    r.map_x = aw - RACK_MAP_W;
    r.w = (r.map_x - RACK_GAP * (r.cols + 1)) / r.cols;
    if (r.w < RACK_NARROW_W) {
        int fit = (r.map_x - RACK_GAP - RACK_PEEK) / (RACK_MIN_W + RACK_GAP);
        r.w = (r.map_x - RACK_GAP - RACK_PEEK) / (fit < 1 ? 1 : fit) - RACK_GAP;
    }
    if (r.h < RACK_MIN_H) {
        int fit = (ah - RACK_PEEK) / (RACK_MIN_H + RACK_GAP);
        r.h = (ah - RACK_PEEK) / (fit < 1 ? 1 : fit) - RACK_GAP;
    }
    return r;
}

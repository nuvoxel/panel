// How a rack's slots are named, and laid out on a screen. The cards stand as the slots do: as many
// in a row as the rack has across. They are as large as fit, and never smaller than can be read
// and touched. A rack with more slots shows them all as mini cards (its color and material; touch
// one for the rest) while a finger can still hit one; a bigger one scrolls, beside a map of all of it.
// Pure: test/shelf.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

// Slot n (from 1) of a rack nobody described: a letter for the row, from the top, and a number across.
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

// ── the rack it is in, as nuvoxel.com describes it ──
// Which board serves which bay, and what the bay's two slots are called there. Until the owner
// has said, the slots stand and are named in the order the boards are wired.
#define RACK_BAYS     24
#define RACK_COLS_MAX 48
#define RACK_ROWS_MAX 48
typedef struct { uint32_t board; uint8_t col, row; char at[2][8]; } rack_bay_t;           // col: of its left slot; row: from the top
typedef struct { uint8_t cols, rows, n; char name[40]; rack_bay_t bay[RACK_BAYS]; } rack_map_t;   // cols 0: not described

// Where each slot stands on the screen (its cell, counted along the rows) and what it is called.
// Only the part of the rack that has boards is shown: a rack being fitted out bay by bay is not
// mostly empty. Boards nobody placed yet come under it.
typedef struct { int cols, cells; uint16_t cell[RACK_BAYS * 2]; char at[RACK_BAYS * 2][8]; } rack_placed_t;
static inline void rack_place(const rack_map_t *m, const uint32_t *board, int n, int across, rack_placed_t *o)
{
    memset(o, 0, sizeof(*o));
    if (n > RACK_BAYS) n = RACK_BAYS;
    const rack_bay_t *in[RACK_BAYS] = {0};
    int c0 = 255, c1 = 0, r0 = 255, r1 = 0, placed = 0;
    for (int i = 0; m->cols && i < n; i++) {
        for (int k = 0; k < m->n && k < RACK_BAYS && !in[i]; k++) if (m->bay[k].board == board[i]) in[i] = &m->bay[k];
        const rack_bay_t *b = in[i];
        if (!b) continue;
        for (int k = 0; k < i; k++) if (in[k] && in[k]->row == b->row && in[k]->col <= b->col + 1 && b->col <= in[k]->col + 1) in[i] = NULL;    // taken
        if (!in[i]) continue;
        placed++;
        if (b->col < c0) c0 = b->col;
        if (b->col + 1 > c1) c1 = b->col + 1;
        if (b->row < r0) r0 = b->row;
        if (b->row > r1) r1 = b->row;
    }
    if (!placed) {
        o->cols = across < 1 ? RACK_ACROSS : across;
        if (o->cols > n * 2) o->cols = n * 2;
        o->cells = n * 2;
        for (int i = 0; i < n * 2; i++) { o->cell[i] = (uint16_t)i; slot_name(i + 1, across, o->at[i]); }
        return;
    }
    o->cols = c1 - c0 + 1;
    int rows = r1 - r0 + 1, extra = 0;
    for (int i = 0; i < n; i++)
        for (int s = 0; s < 2; s++) {
            if (in[i]) {
                o->cell[i * 2 + s] = (uint16_t)((in[i]->row - r0) * o->cols + in[i]->col - c0 + s);
                memcpy(o->at[i * 2 + s], in[i]->at[s], 7);
            } else {
                o->cell[i * 2 + s] = (uint16_t)(rows * o->cols + extra++);
                snprintf(o->at[i * 2 + s], 8, "New %u", (unsigned char)extra);
            }
        }
    o->cells = (rows + (extra + o->cols - 1) / o->cols) * o->cols;
}

// Which of a Panel's two jobs its screen shows: the shelf, or the machine. The owner picks the
// main one (Settings > Display); a button on each leads to the other for a while. Pure: test/host.
#pragma once
#include <stdbool.h>

typedef enum { MAIN_AUTO = 0,        // the shelf, and the machine while it runs a job
               MAIN_SHELF, MAIN_MACHINE, MAIN_N } main_screen_t;
typedef enum { PEEK_NONE = 0, PEEK_SHELF, PEEK_MACHINE } peek_t;
typedef struct { peek_t peek; bool needed; } main_state_t;     // peek: the other one, asked for by hand

// True: the shelf. need: the machine waits for a person (tool change, alarm); busy: it runs a
// job; away: nobody touched the screen for a while.
static inline bool main_is_shelf(main_state_t *s, main_screen_t pick, bool shelf, bool need, bool busy, bool away)
{
    if (away || (need && !s->needed)) s->peek = PEEK_NONE;      // a new need is seen whatever was asked for
    s->needed = need;
    if (!shelf) return false;
    if (s->peek != PEEK_NONE) return s->peek == PEEK_SHELF;
    if (need) return false;
    return pick == MAIN_SHELF || (pick == MAIN_AUTO && !busy);
}

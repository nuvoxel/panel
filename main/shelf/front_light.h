// What the lights along the front of the shelf say: nothing, unless somebody is looking for a spool or
// putting one away. Pure: test/shelf.
//
// Putting away is for one spool, when its owner asked. The slot it goes in is lit until it is there. Put in
// another slot, that one is red for a while, and if it stays it lives there now: nothing is said of it later.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define FL_SLOTS      48
#define PUT_UIDS      8
#define PUT_S         180            // how long it goes on when nobody says
#define PUT_S_MAX     600
#define PUT_TAG_MS    10000          // a spool with a tag, in its slot, whose tag says nothing by then: it is the one
#define PUT_PLAIN_MS  2000           // one without a tag: time for another spool's tag to speak up
#define PUT_STAYS_MS  20000          // left in the wrong slot this long, it lives there
#define PUT_GREEN_MS  2500
#define PUT_FULL_MS   6000           // how long it says that there is no room

typedef enum { PUT_OFF = 0, PUT_GO, PUT_WRONG, PUT_DONE, PUT_NO_ROOM } put_step_t;
typedef enum { PS_OFFLINE = 0, PS_EMPTY, PS_FULL } put_state_t;                  // as slot_state_t
typedef struct {
    uint8_t state;                   // put_state_t
    bool    off;                     // not used
    bool    tagged;                  // a tag is known to be in it
    bool    ours, other;             // and it is this spool's; it is surely another's. Neither: not known yet
} put_slot_t;
typedef struct {
    uint8_t  step;                   // put_step_t
    bool     tagged;                 // the spool has a tag
    int      slot, wrong;            // from 1: where it goes (0: not known yet), and where it is instead (0: it is not)
    uint32_t end, since;
    uint32_t came[FL_SLOTS];         // when something was put in, since this began. 0: not
    uint8_t  was[FL_SLOTS];
} put_t;

// The empty slot nearest to this one, 0: none.
static inline int put_near(const put_slot_t *s, int n, int slot)
{
    int best = 0, d = 0;
    for (int i = 1; i <= n; i++) {
        if (s[i - 1].state != PS_EMPTY || s[i - 1].off) continue;
        int k = !slot ? i : i > slot ? i - slot : slot - i;
        if (!best || k < d) { best = i; d = k; }
    }
    return best;
}
static inline void put_to(put_t *p, const put_slot_t *s, int n, uint32_t now)
{
    bool away = false;                                       // a slot that does not answer may be an empty one
    for (int i = 0; i < n; i++) away |= s[i].state == PS_OFFLINE && !s[i].off;
    p->slot = put_near(s, n, p->slot);
    p->step = PUT_GO;
    if (!p->slot && !away) { p->step = PUT_NO_ROOM; p->end = now + PUT_FULL_MS; }
}
// slot: where it is recorded, 0 nowhere. Full with something else, an empty one near it.
static inline void put_start(put_t *p, bool tagged, int slot, const put_slot_t *s, int n, uint32_t now, int seconds)
{
    memset(p, 0, sizeof(*p));
    if (n > FL_SLOTS) n = FL_SLOTS;
    p->tagged = tagged;
    p->step = PUT_GO;
    p->end = now + (uint32_t)(seconds <= 0 ? PUT_S : seconds > PUT_S_MAX ? PUT_S_MAX : seconds) * 1000;
    p->slot = slot >= 1 && slot <= n ? slot : 0;
    for (int i = 0; i < n; i++) p->was[i] = s[i].state;
    const put_slot_t *t = p->slot ? &s[slot - 1] : NULL;
    if (t && t->state == PS_FULL && t->ours) p->came[slot - 1] = now | 1;      // it is there already
    else if (!t || t->state != PS_EMPTY || t->off) put_to(p, s, n, now);
}
// The boards were numbered again: the slots may be others. slot: where it goes now, 0 that board is gone.
static inline void put_moved(put_t *p, int slot)
{
    memset(p->came, 0, sizeof(p->came));
    memset(p->was, PS_OFFLINE, sizeof(p->was));
    p->slot = slot;
    p->wrong = 0;
    if (p->step == PUT_WRONG) p->step = PUT_GO;
}
// True once: the spool is in the slot it was to go in.
static inline bool put_run(put_t *p, const put_slot_t *s, int n, uint32_t now)
{
    if (p->step == PUT_OFF) return false;
    if ((int32_t)(now - p->end) >= 0) { p->step = PUT_OFF; return false; }
    if (p->step == PUT_DONE || p->step == PUT_NO_ROOM) return false;
    if (n > FL_SLOTS) n = FL_SLOTS;
    for (int i = 0; i < n; i++) {
        if (s[i].state == PS_OFFLINE) continue;
        if (s[i].state == PS_EMPTY) p->came[i] = 0;
        else if (p->was[i] == PS_EMPTY) p->came[i] = now | 1;
        p->was[i] = s[i].state;
    }
    if (p->slot > n) p->slot = 0;
    if (!p->slot) put_to(p, s, n, now);
    if (p->step == PUT_NO_ROOM) return false;
    const put_slot_t *t = p->slot ? &s[p->slot - 1] : NULL;
    if (t && p->came[p->slot - 1] && t->state == PS_FULL) {
        bool late = (int32_t)(now - p->came[p->slot - 1]) >= (p->tagged ? PUT_TAG_MS : PUT_PLAIN_MS);
        if (t->ours || (late && !t->tagged)) {
            p->step = PUT_DONE;
            p->wrong = 0;
            p->end = now + PUT_GREEN_MS;
            return true;
        }
        if (t->other || (t->tagged && (late || !p->tagged))) put_to(p, s, n, now);      // somebody put another one there
        if (p->step == PUT_NO_ROOM) return false;
    }
    int wrong = 0;
    for (int i = 0; i < n; i++) if (i + 1 != p->slot && p->came[i] && s[i].state == PS_FULL && s[i].ours) wrong = i + 1;
    if (wrong && wrong != p->wrong) p->since = now;
    p->wrong = wrong;
    p->step = wrong ? PUT_WRONG : PUT_GO;
    if (wrong && now - p->since >= PUT_STAYS_MS) p->step = PUT_OFF;
    return false;
}

// ── each slot's light ──
typedef enum { FL_OFF = 0, FL_FIND, FL_GO, FL_WRONG, FL_RIGHT, FL_TEST } front_t;
static inline front_t front_of(const put_t *p, int slot, bool located, bool test)
{
    if (test) return FL_TEST;
    if (p->step == PUT_DONE && slot == p->slot) return FL_RIGHT;
    if (p->step == PUT_WRONG && slot == p->wrong) return FL_WRONG;
    if ((p->step == PUT_GO || p->step == PUT_WRONG) && slot == p->slot) return FL_GO;
    return located ? FL_FIND : FL_OFF;
}
// A 5 V 4 A supply feeds seven bays with all of their 14 slots at 12%. However many are lit, no more than that.
#define FL_MOST    60                // percent, for one slot
#define FL_BUDGET  (14 * 12)
#define FL_TEST_PCT 25
static inline int front_pct(int lit) { int p = lit > 0 ? FL_BUDGET / lit : 0; return p > FL_MOST ? FL_MOST : p; }
// lit: how many slots are. tick: tenths of a second; a slot somebody looks for blinks.
static inline void front_rgb(front_t f, int lit, int tick, uint8_t c[3])
{
    uint8_t v = (uint8_t)(255 * (f == FL_TEST ? FL_TEST_PCT : front_pct(lit)) / 100);
    if (f == FL_OFF || (f == FL_FIND && tick % 6 >= 4)) v = 0;
    c[0] = f == FL_RIGHT ? 0 : v;
    c[1] = f == FL_WRONG ? 0 : v;
    c[2] = f == FL_RIGHT || f == FL_WRONG ? 0 : v;
}

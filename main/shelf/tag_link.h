// Putting a tag on a spool, one at a time: which spool is this, is it to be moved from another, and the
// tag on the spool's other side. Only decides: shelf_core.c tells it what is in the slot and carries out
// what it asks for (lk_next), shelf_ui.c draws it. No ESP-IDF: test/shelf runs it on a computer.
// Nothing is ever written to a tag.
#pragma once
#include "tag_item.h"

#define LK_SIDE_MS     60000     // to turn the spool around
#define LK_LATE_MS     20000     // and this much more while a tag that was read is looked up
#define LK_AWAY_MS     25000     // the spool is gone this long: it is not coming back
#define LK_IDLE_MS     120000    // nobody answered a question
#define LK_SAID_MS     20000     // how long a reason stays
#define LK_DONE_MS     5000
#define LK_WAIT_MS     90000     // no answer to a request, not even that it failed

typedef enum {
    LK_IDLE = 0,
    LK_ASKING,       // getting the spools it could be
    LK_CHOICES,      // which spool is this?
    LK_LINKING,      // nuvoxel.com is being told
    LK_ON_OTHER,     // the tag is on the spool "other": move it?
    LK_SURE,         // the other side's tag names another filament: add it all the same?
    LK_SIDE,         // turn it around, to add the other side
    LK_DONE,         // both sides are on it
    LK_FAILED,       // why says it
} lk_state_t;

typedef struct {
    lk_state_t   state;
    int          slot;           // from 1; 0: its board is not there now
    bool         second;         // it is about the other side's tag
    char         uid[17];        // the tag it is about
    spool_item_t item, other;
    char         why[96];        // LK_FAILED; what was wrong with the tag just read in LK_SIDE, or with what was asked in LK_CHOICES, or ""
    bool         busy;           // LK_CHOICES: another page or filter was asked for; what is here stays until it comes
    item_page_t  page;           // LK_CHOICES
} lk_view_t;

// A tag that is read in the slot.
typedef struct {
    char    uid[17];
    uint8_t use;                 // tag_use_t
    bool    known;               // nuvoxel.com has answered for it
    bool    twice;               // the same ID is in another slot too
    spool_item_t is;             // the spool it is on; or what its contents say, with no id
} lk_tag_t;
#define LK_TAGS 6
typedef struct {
    bool     here;               // there is a spool in the slot
    uint8_t  clash;              // tag_clash_t (shelf.h)
    lk_tag_t in;                 // the tag that is the slot's, uid "" none
    int      n;
    lk_tag_t tag[LK_TAGS];       // all that can only be this spool's
} lk_see_t;

typedef struct {
    enum { LKA_NONE = 0, LKA_CHOICES, LKA_LINK } what;
    uint32_t seq;
    char     uid[17], item[40];  // item "": take the tag off
    bool     move;
    char     brand[40], color[40];   // LKA_CHOICES: the filters' keys, "" all; the first one wanted, from 0
    uint16_t from;
    uint32_t board;              // LKA_CHOICES: shelf_core.c fills these in
    uint8_t  side;
} lk_act_t;
typedef enum { LA_OK = 0, LA_ON_OTHER, LA_CHANGING, LA_NO_ITEM, LA_NOT_YET, LA_NO_ANSWER } lk_said_t;   // NOT_YET: nuvoxel.com does not have this
typedef struct {
    lk_act_t     to;
    lk_said_t    said;
    bool         has_item;
    spool_item_t item;           // the spool it is on now; LA_ON_OTHER: the one that has it
    item_page_t  page;
} lk_answer_t;

typedef struct {
    lk_view_t v;
    uint32_t  version;           // changes with v
    uint32_t  since, away, until, seq;
    char      first[17], skip[17];       // the first side's tag; one the owner said no to, or that cannot be used
    lk_act_t  act;
} lk_t;

void lk_offer(lk_t *l, int slot, const char *uid, uint32_t now);                       // which spool is this?
void lk_link(lk_t *l, int slot, const char *uid, const char *item, bool move, uint32_t now);   // item "": take it off
void lk_side(lk_t *l, int slot, const char *uid, const spool_item_t *item, uint32_t now);      // add the other side
void lk_fail(lk_t *l, int slot, const char *why, uint32_t now);
void lk_pick(lk_t *l, const char *item, uint32_t now);         // one of the choices
void lk_brand(lk_t *l, const char *key, uint32_t now);         // only the choices of this brand, "" all; from the first again
void lk_color(lk_t *l, const char *key, uint32_t now);
void lk_page(lk_t *l, int from, uint32_t now);                 // the choices from this one on
void lk_yes(lk_t *l, uint32_t now);
void lk_no(lk_t *l, uint32_t now);                             // no, not now, skip, close
void lk_slot(lk_t *l, int slot);                               // it is called this now
void lk_answer(lk_t *l, const lk_answer_t *a, uint32_t now);
void lk_tick(lk_t *l, const lk_see_t *see, uint32_t now);
bool lk_next(lk_t *l, lk_act_t *out);                          // what to ask nuvoxel.com, once each
extern const char LK_CHANGING_ID[];
const char *lk_state_word(lk_state_t s);                       // in the local API

// Which of a bay's two slots a tag is in. One antenna serves both, so the reader cannot
// say. What can: only one slot is full, one was just filled, or the tag was in that slot
// before. A tag that stops answering while its slot stays full is still there. When none of these decides, the slot stays unknown rather than guessed. Plain C.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SM_TAGS        4
#define SM_FILL_MS     30000   // a tag seen this soon after a slot was filled belongs to it
#define SM_PASS_MS     3000    // a spool carried past the antenna answers for less than this
#define SM_QUIET_MS    10000   // a tag read on the way in can be silent at rest. Another one answering this long, with no other full slot, took its place
#define SM_ROLL_MS     5000    // a tag heard only on the way in, silent before its slot filled, belongs to the slot that fills this soon after
#define SM_WRONG_MS    5000    // a tag still answering this long after its slot emptied was put in the wrong one

typedef struct {
    bool     used, present, kept;   // kept: from before a restart
    uint8_t  uid[8], len;
    int8_t   slot;             // 0 left, 1 right, -1 not known
    uint32_t seen;             // when it first answered
} sm_tag_t;
typedef struct {
    bool     occ[2], known[2];
    uint32_t filled[2], emptied[2];   // when it last changed; 0: before we were watching
    sm_tag_t tag[SM_TAGS];
    uint32_t began;                   // when both slots were first heard of
    uint32_t left;                    // when a tag whose slot was not known last went away
    uint8_t  roll[8], roll_len;       // heard and gone again without a slot, and when
    uint32_t roll_at;
    uint8_t  was[2][8], was_len[2];   // the tag each slot held when it was last saved
} slot_map_t;

void sm_init(slot_map_t *m);
void sm_remember(slot_map_t *m, int slot, const uint8_t *uid, uint8_t len);   // from before a restart
// Each returns true if what is in the slots changed. now: milliseconds, never 0.
bool sm_slot(slot_map_t *m, int slot, bool occupied, uint32_t now);
bool sm_tag(slot_map_t *m, const uint8_t *uid, uint8_t len, uint32_t now);
bool sm_gone(slot_map_t *m, const uint8_t *uid, uint8_t len, uint32_t now);
void sm_drop(slot_map_t *m, const uint8_t *uid, uint8_t len, uint32_t now);   // it is in another bay
bool sm_tick(slot_map_t *m, uint32_t now);
const sm_tag_t *sm_in(const slot_map_t *m, int slot);     // the tag in a slot, or NULL
const sm_tag_t *sm_unplaced(const slot_map_t *m);         // a tag in the bay whose slot is not known
#ifdef __cplusplus
}
#endif

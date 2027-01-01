// Is there a spool in this slot? From the distance sensor behind it. Plain C.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SS_NONE        0xFFFF        // no target in range
#define SS_DEFAULT_MM  200           // closer than this is a spool, until the slot is taught (one reads about 140)
#define SS_SAMPLES     4             // readings in a row before a slot changes, when they are sure
#define SS_SAMPLES_FAR 10            // filled, by readings beyond SS_SURE_MM: an empty slot gives one now and then
#define SS_SAMPLES_NONE 24           // emptied, by no reading at all (about 1.5 s): dark and clear spools give back little light
#define SS_SURE_MM     100

typedef struct { uint16_t empty_mm, full_mm; } ss_cal_t;        // 0: not taught
typedef struct { uint16_t near_mm, far_mm, sure_mm; bool occupied; uint8_t run, sure; bool known; } slot_sense_t;   // run: readings that say otherwise; sure: those of them that are sure

// Returns false (and uses the default limit) if the two taught distances are too close
// to tell apart, or the wrong way round.
bool ss_init(slot_sense_t *s, const ss_cal_t *cal);
// What a slot nobody taught can start from: the usual full distance of those somebody did (the
// middle one, so that one taught wrongly does not count), and the nearest empty one when that is
// near. False when none was taught full.
bool ss_learn(const ss_cal_t *taught, int n, ss_cal_t *out);
// One reading. True when `occupied` changed, or was decided for the first time.
bool ss_feed(slot_sense_t *s, uint16_t mm);
// Its spool looks gone: read again as fast as the sensor can, so that an empty slot shows at once.
// Not the other way round, where a hand reaching past would count as a spool.
static inline bool ss_leaving(const slot_sense_t *s) { return s->known && s->occupied && s->run; }
#ifdef __cplusplus
}
#endif

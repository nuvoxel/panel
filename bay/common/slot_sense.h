// Is there a spool in this slot? From the distance sensor behind it. Plain C.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SS_NONE        0xFFFF        // no target in range
#define SS_DEFAULT_MM  200           // closer than this is a spool, until the slot is taught (one reads about 140)
#define SS_SAMPLES     4             // readings in a row before a slot changes

typedef struct { uint16_t empty_mm, full_mm; } ss_cal_t;        // 0: not taught
typedef struct { uint16_t near_mm, far_mm; bool occupied; uint8_t run; bool known; } slot_sense_t;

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

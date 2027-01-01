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
#define SS_GONE        0xFFFE        // next to no light comes back from where a spool would be
// The light that comes back from where a spool is, over that from farther away, as the sensor counts it. Its own
// distance can't tell a dark spool from an empty slot: both read 80 or 140. Measured on 8 slots: empty at most 4200,
// a black spool with a third left at least 12500.
#define SS_LIGHT_BINS  7
#define SS_LIGHT_AT    {4, 5, 6, 20, 24, 28, 32}     // the sensor's results to read: where a spool is, then farther away
#define SS_LIGHT_LOW   6000
#define SS_LIGHT_HIGH  7500          // between the two a slot stays as it was

typedef struct { uint16_t empty_mm, full_mm; } ss_cal_t;        // 0: not taught
typedef struct { uint16_t near_mm, far_mm, sure_mm; bool occupied; uint8_t run, sure; bool known; } slot_sense_t;   // run: readings that say otherwise; sure: those of them that are sure

// Returns false (and uses the default limit) if the two taught distances are too close
// to tell apart, or the wrong way round.
bool ss_init(slot_sense_t *s, const ss_cal_t *cal);
// What a slot nobody taught can start from: the usual full distance of those somebody did (the
// middle one, so that one taught wrongly does not count), and the nearest empty one when that is
// near. False when none was taught full.
bool ss_learn(const ss_cal_t *taught, int n, ss_cal_t *out);
// What to make of a distance (SS_NONE: the sensor gave none), given the light: the same, SS_GONE, or for a spool
// whose distance it did not get, one in the slot.
uint16_t ss_judge(const slot_sense_t *s, uint16_t mm, const uint16_t light[SS_LIGHT_BINS]);
// One reading. True when `occupied` changed, or was decided for the first time.
bool ss_feed(slot_sense_t *s, uint16_t mm);
// Its spool looks gone: read again as fast as the sensor can, so that an empty slot shows at once.
// Not the other way round, where a hand reaching past would count as a spool.
static inline bool ss_leaving(const slot_sense_t *s) { return s->known && s->occupied && s->run; }

// How far the spool is, finer than the sensor says itself: where the light that came back is centered in its results,
// less where the light that went straight to its own reference is. About 70 mm a step.
#define SS_FINE_BINS   20
#define SS_FINE_AT     {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 16, 20, 24, 28, 32, 36}   // the last six: with nothing there
#define SS_FINE_REF    128           // the same of the reference, from here on
#define SS_FINE_WEAK   2000          // a peak lower than this says nothing
#define SS_STILL       15            // one reading can be 10 mm off: the middle one of so many is told
// In thousandths of a step. False: too little light.
bool ss_center(const uint16_t back[SS_FINE_BINS], const uint16_t ref[SS_FINE_BINS], int16_t *out);
typedef struct { int16_t v[SS_STILL]; uint8_t n; } ss_still_t;
// True when that made enough: *out is the middle one, and it starts over.
bool ss_still(ss_still_t *s, int16_t v, int16_t *out);
#ifdef __cplusplus
}
#endif

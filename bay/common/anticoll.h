// Telling apart tags that answer at once. A loop stands between two spools, so two tags
// in its field is the normal case. Plain C: the reader supplies one question, "who has an
// id that starts with these bits?", and this asks it until every tag has been named alone.
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef enum { AC_NONE = 0, AC_ONE, AC_COLLISION } ac_answer_t;

// Ask for ids starting with the first `bits` bits of `prefix` (least significant bit of
// byte 0 first, as both ISO 14443-3 and ISO 15693 count).
//   AC_ONE:       `id` is the whole id.
//   AC_COLLISION: more than one answered. If the reader knows where they first differ,
//                 id holds the bits before that and *known how many; else leave *known.
typedef ac_answer_t (*ac_ask_t)(void *ctx, const uint8_t *prefix, int bits, uint8_t id[8], int *known);

// Finds up to `max` ids of `total` bits (32 or 64), 8 bytes each in out. Asks at most
// `budget` questions. Returns how many it found.
int ac_find(ac_ask_t ask, void *ctx, int total, uint8_t (*out)[8], int max, int budget);

#ifdef __cplusplus
}
#endif

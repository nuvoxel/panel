// See slot_sense.h.
#include "slot_sense.h"

#define MIN_GAP 15

bool ss_init(slot_sense_t *s, const ss_cal_t *cal)
{
    bool ok = true;
    uint32_t mid = SS_DEFAULT_MM, band = 10;
    if (cal && cal->full_mm && cal->empty_mm) {
        if (cal->empty_mm == SS_NONE) mid = cal->full_mm + 40u;
        else if (cal->empty_mm >= cal->full_mm + MIN_GAP) {
            mid = (cal->empty_mm + cal->full_mm) / 2u;
            band = (cal->empty_mm - cal->full_mm) / 8u;
        } else ok = false;
    } else if (cal && cal->full_mm) mid = cal->full_mm + 40u;
    else if (cal && cal->empty_mm && cal->empty_mm != SS_NONE) {
        // Only the empty distance: something clearly nearer than the far wall is a spool.
        mid = cal->empty_mm * 3u / 4u;
    }
    if (band > 15) band = 15;
    if (mid <= band) mid = band + 1;
    s->near_mm = (uint16_t)(mid - band);
    s->far_mm = (uint16_t)(mid + band);
    s->occupied = false;
    s->known = false;
    s->run = 0;
    return ok;
}

bool ss_feed(slot_sense_t *s, uint16_t mm)
{
    // Between the two limits it stays what it was.
    bool now = mm == SS_NONE ? false : s->occupied ? mm < s->far_mm : mm < s->near_mm;
    if (s->known && now == s->occupied) { s->run = 0; return false; }
    if (!s->known && s->run && now != s->occupied) s->run = 0;
    s->occupied = s->known ? s->occupied : now;
    if (++s->run < SS_SAMPLES) return false;
    s->occupied = now;
    s->known = true;
    s->run = 0;
    return true;
}

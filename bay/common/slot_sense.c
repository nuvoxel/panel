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
    s->sure_mm = ok && cal && cal->full_mm ? s->near_mm : SS_SURE_MM;      // taught: every reading counts
    s->occupied = false;
    s->known = false;
    s->run = s->sure = 0;
    return ok;
}

// The sensor packs a count in 16 bits: 6 of exponent, 10 of value.
static uint32_t count(uint16_t v)
{
    uint32_t e = v >> 10, m = v & 1023;
    return !e ? m : e > 20 ? UINT32_MAX / 8 : (1024 + m) << (e - 1);
}

uint16_t ss_judge(const slot_sense_t *s, uint16_t mm, const uint16_t light[SS_LIGHT_BINS])
{
    uint32_t near = (count(light[0]) + count(light[1]) + count(light[2])) / 3, far = 0;
    for (int i = 3; i < SS_LIGHT_BINS; i++) far += count(light[i]) / 4;
    if (!far) return mm;                                    // never so: it was not read
    uint32_t over = near > far ? near - far : 0;
    if (over >= (s->known && s->occupied ? SS_LIGHT_LOW : SS_LIGHT_HIGH)) return mm == SS_NONE ? 140 : mm;
    return mm == SS_NONE ? SS_NONE : SS_GONE;               // none: it may be blinded, so that takes longer
}

bool ss_feed(slot_sense_t *s, uint16_t mm)
{
    // Between the two limits it stays what it was.
    bool now = mm == SS_NONE ? false : s->occupied ? mm < s->far_mm : mm < s->near_mm;
    if (s->known && now == s->occupied) { s->run = s->sure = 0; return false; }
    if (!s->known && s->run && now != s->occupied) s->run = s->sure = 0;
    s->occupied = s->known ? s->occupied : now;
    s->run++;
    if (!s->known || (now ? mm < s->sure_mm : mm != SS_NONE)) s->sure++;
    if (s->sure < SS_SAMPLES && s->run < (now ? SS_SAMPLES_FAR : SS_SAMPLES_NONE)) return false;
    s->occupied = now;
    s->known = true;
    s->run = s->sure = 0;
    return true;
}

bool ss_learn(const ss_cal_t *taught, int n, ss_cal_t *out)
{
    int full = 0;
    ss_cal_t o = {.empty_mm = SS_NONE};
    for (int i = 0; i < n; i++) if (taught[i].full_mm) full++;
    if (!full) return false;
    // The middle one: as many below it as above, without sorting the caller's list.
    for (int i = 0; i < n && !o.full_mm; i++) {
        int less = 0, same = 0;
        if (!taught[i].full_mm) continue;
        for (int k = 0; k < n; k++) if (taught[k].full_mm) { less += taught[k].full_mm < taught[i].full_mm; same += taught[k].full_mm == taught[i].full_mm; }
        if (less <= (full - 1) / 2 && less + same > (full - 1) / 2) o.full_mm = taught[i].full_mm;
    }
    // A wall just behind the spools matters. A far one does not: half way to it is no limit.
    for (int i = 0; i < n; i++) {
        uint16_t e = taught[i].empty_mm;
        if (e >= o.full_mm + MIN_GAP && e < o.full_mm + 80 && e < o.empty_mm) o.empty_mm = e;
    }
    *out = o;
    return true;
}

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

// part / sum in thousandths, in 32 bits.
static uint32_t ratio(uint32_t part, uint32_t sum)
{
    uint32_t r = part % sum, whole = part / sum;
    for (; sum > 4000000; sum >>= 1) r >>= 1;
    return whole * 1000 + r * 1000 / sum;
}
// Where a pulse is: the center of what lies in a window around that center itself, found by going round. The window
// fades over one result at each end, so nothing jumps when the pulse moves: the tops of most pulses are flat, and a
// window set by the tallest result moved a whole result between two readings of the same spool. It ends 2 to 3 results
// behind the center: what comes back later than that is not from the filament's surface.
static bool center(const uint16_t v[SS_FINE_BINS], int32_t *out)
{
    enum { PEAKS = 14, FIRST = 1, LAST = 10, NEAR = 3500, FAR = 3000, ROUNDS = 8 };
    uint32_t p[PEAKS], base = 0, sum = 0, part = 0, c;
    int top = FIRST;
    for (int i = PEAKS; i < SS_FINE_BINS; i++) base += count(v[i]) / (SS_FINE_BINS - PEAKS);
    for (int i = 0; i < PEAKS; i++) {
        uint32_t n = count(v[i]);
        p[i] = n > base ? n - base : 0;
        if (p[i] > 500000) return false;                    // never so, and it would not fit below
        if (i > FIRST && i <= LAST && p[i] > p[top]) top = i;
    }
    if (p[top] < SS_FINE_WEAK) return false;
    // It starts from what stands above half the tallest: that too moves without a jump.
    for (int i = FIRST; i <= LAST; i++) if (p[i] > p[top] / 2) { sum += p[i] - p[top] / 2; part += (p[i] - p[top] / 2) * (uint32_t)i; }
    c = ratio(part, sum);
    for (int n = 0; n < ROUNDS; n++) {
        int from = c > NEAR ? (int)((c - NEAR) / 1000) : 0;
        sum = part = 0;
        for (int i = from; i < PEAKS; i++) {
            int32_t d = i * 1000 - (int32_t)c, w = d < 0 ? NEAR + d : FAR - d;
            if (w <= 0) continue;
            uint32_t a = p[i] * (uint32_t)((w > 1000 ? 1000 : w) * 256 / 1000);
            sum += a;
            part += a * (uint32_t)(i - from);
        }
        if (!sum) return false;
        c = (uint32_t)from * 1000 + ratio(part, sum);
    }
    *out = (int32_t)c;
    return true;
}
bool ss_center(const uint16_t back[SS_FINE_BINS], const uint16_t ref[SS_FINE_BINS], int16_t *out)
{
    int32_t a, b;
    if (!center(back, &a) || !center(ref, &b)) return false;
    *out = (int16_t)(a - b);
    return true;
}
bool ss_still(ss_still_t *s, int16_t v, int16_t *out)
{
    int i = s->n++;
    for (; i && s->v[i - 1] > v; i--) s->v[i] = s->v[i - 1];        // kept in order
    s->v[i] = v;
    if (s->n < SS_STILL) return false;
    *out = s->v[SS_STILL / 2];
    s->n = 0;
    return true;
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

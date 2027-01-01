// The parts both firmwares share, without hardware.
#include "check.h"
#include "../../bay/common/anticoll.h"
#include "../../bay/common/shelf_proto.h"
#include "../../bay/common/slot_map.h"
#include "../../bay/common/slot_sense.h"
#include <stdlib.h>
#include <string.h>
int g_fail, g_run;

static void t_messages(void)
{
    static uint8_t in[SP_MSG_MAX], buf[SP_MSG_MAX];
    for (int i = 0; i < SP_MSG_MAX; i++) in[i] = (uint8_t)rand();
    int sizes[] = {0, 1, 3, 4, 10, 101, 782, SP_MSG_MAX};
    for (unsigned k = 0; k < sizeof(sizes) / sizeof(*sizes); k++) {
        for (int lose = -1; lose < 3; lose++) {
            sp_tx_t t; sp_rx_t r = {.buf = buf, .cap = sizeof(buf)};
            sp_tx_begin(&t, SP_MSG_TAG, in, (uint16_t)sizes[k]);
            uint8_t d[8]; int n, frames = 0, done = 0;
            while ((n = sp_tx_next(&t, d)) > 0) if (frames++ != lose) done += sp_rx_frame(&r, d, n);
            if (lose >= 0 && lose < frames) CHECK(done == 0);
            else { CHECK(done == 1); CHECK(r.len == sizes[k] && !memcmp(buf, in, r.len) && r.type == SP_MSG_TAG); }
        }
    }
    // A flipped bit; then a good message straight after a broken one.
    sp_tx_t t; sp_rx_t r = {.buf = buf, .cap = sizeof(buf)};
    uint8_t d[8]; int n, i = 0, done = 0;
    sp_tx_begin(&t, 1, in, 40);
    while ((n = sp_tx_next(&t, d)) > 0) { if (i++ == 2) d[3] ^= 4; done += sp_rx_frame(&r, d, n); }
    CHECK(done == 0);
    sp_tx_begin(&t, 1, in, 40);
    while ((n = sp_tx_next(&t, d)) > 0) done += sp_rx_frame(&r, d, n);
    CHECK(done == 1);
    // Longer than the receiver has room for.
    sp_rx_t s = {.buf = buf, .cap = 20};
    sp_tx_begin(&t, 1, in, 40); done = 0;
    while ((n = sp_tx_next(&t, d)) > 0) done += sp_rx_frame(&s, d, n);
    CHECK(done == 0);

    sp_state_t a = {.flags = 0x1D, .sensors = 0x3F, .mm = {87, SP_MM_NONE}, .tags = 2, .fw = 9}, b;
    sp_state_pack(&a, d); sp_state_unpack(d, &b);
    CHECK(a.flags == b.flags && a.mm[0] == b.mm[0] && a.mm[1] == b.mm[1] && b.tags == 2 && b.fw == 9);
    sp_hello_t h = {.uid = 0xDEADBEEF, .proto = 1, .fw = 2, .flags = 1, .reset = 3}, g;
    sp_hello_pack(&h, d); sp_hello_unpack(d, &g);
    CHECK(g.uid == h.uid && g.proto == 1 && g.fw == 2 && g.flags == 1 && g.reset == 3);
    for (int kind = 0; kind < 64; kind++) CHECK(SP_KIND(SP_ID(kind, 24)) == kind && SP_NODE(SP_ID(kind, 24)) == 24);
}

typedef struct { uint8_t id[4][8]; int n, total, asked; int hint; } field_t;
static int bit(const uint8_t *p, int i) { return (p[i / 8] >> (i % 8)) & 1; }
static ac_answer_t ask(void *ctx, const uint8_t *prefix, int bits, uint8_t id[8], int *known)
{
    field_t *f = ctx; f->asked++;
    int hit[4], n = 0;
    for (int i = 0; i < f->n; i++) {
        int ok = 1;
        for (int b = 0; b < bits; b++) if (bit(prefix, b) != bit(f->id[i], b)) ok = 0;
        if (ok) hit[n++] = i;
    }
    if (!n) return AC_NONE;
    memcpy(id, f->id[hit[0]], 8);
    if (n == 1) return AC_ONE;
    if (f->hint) {
        int b = bits, same = 1;
        while (same) { for (int i = 1; i < n; i++) if (bit(f->id[hit[i]], b) != bit(f->id[hit[0]], b)) same = 0; if (same) b++; }
        *known = f->hint == 1 ? b : rand() % 80;       // 2: a reader that makes positions up
        if (f->hint == 2) for (int i = 0; i < 8; i++) id[i] = (uint8_t)rand();
    }
    return AC_COLLISION;
}
static void t_anticollision(void)
{
    for (int run = 0; run < 3000; run++) {
        field_t f = {.n = run % 5, .total = run & 1 ? 64 : 32, .hint = run % 2};
        for (int i = 0; i < f.n; i++) {
            for (int k = 0; k < f.total / 8; k++) f.id[i][k] = (uint8_t)rand();
            if (run % 3 == 0) { f.id[i][0] = 0x88; f.id[i][1] = 0x04; f.id[i][2] = 0x11; }   // NTAGs start alike
        }
        uint8_t out[4][8];
        int n = ac_find(ask, &f, f.total, out, 4, 400);
        CHECK(n == f.n);
        for (int i = 0; i < f.n; i++) { int s = 0; for (int k = 0; k < n; k++) s += !memcmp(out[k], f.id[i], 8); CHECK(s == 1); }
        if (f.n < 2) CHECK(f.asked == 1);              // the usual case costs one question
        if (f.hint && f.n == 2) CHECK(f.asked <= 3);
    }
    field_t f = {.n = 2, .total = 32, .hint = 2, .id = {{1, 2, 3, 4}, {1, 2, 3, 5}}};
    uint8_t out[4][8];
    CHECK(ac_find(ask, &f, 32, out, 4, 100) <= 4);     // ends, whatever the reader says
    CHECK(f.asked <= 100);
}

static void feed(slot_sense_t *s, uint16_t mm, int n) { while (n--) ss_feed(s, mm); }
static void t_sense(void)
{
    slot_sense_t s;
    CHECK(ss_init(&s, NULL));
    int changes = 0;
    for (int i = 0; i < 10; i++) changes += ss_feed(&s, SS_NONE);
    CHECK(changes == 1 && s.known && !s.occupied);      // says "empty" once at the start
    feed(&s, 30, SS_SAMPLES - 1); CHECK(!s.occupied);
    feed(&s, SS_NONE, 1); feed(&s, 30, SS_SAMPLES - 1); CHECK(!s.occupied);   // a flicker is not a spool
    feed(&s, 30, 1); CHECK(s.occupied);
    feed(&s, SS_DEFAULT_MM + 5, 20); CHECK(s.occupied);               // between the limits: stays
    CHECK(!ss_leaving(&s)); feed(&s, SS_NONE, 1); CHECK(ss_leaving(&s)); feed(&s, 30, 1); CHECK(!ss_leaving(&s) && s.occupied);   // only while it looks gone
    feed(&s, SS_DEFAULT_MM + 20, SS_SAMPLES); CHECK(!s.occupied && !ss_leaving(&s)); feed(&s, 30, 1); CHECK(!ss_leaving(&s)); feed(&s, SS_NONE, 1);
    ss_cal_t c = {.empty_mm = 60, .full_mm = 20};
    CHECK(ss_init(&s, &c)); feed(&s, 58, 5); CHECK(s.known && !s.occupied); feed(&s, 22, 5); CHECK(s.occupied);
    ss_cal_t bad = {.empty_mm = 30, .full_mm = 28}; CHECK(!ss_init(&s, &bad));
    ss_cal_t far = {.empty_mm = SS_NONE, .full_mm = 90}; CHECK(ss_init(&s, &far));
    feed(&s, 92, 5); CHECK(s.occupied); feed(&s, SS_NONE, SS_SAMPLES_NONE - 1); CHECK(s.occupied); feed(&s, SS_NONE, 1); CHECK(!s.occupied);
    // A dark spool now and then gives nothing back; one taken out reads far away, and that is quick.
    ss_init(&s, NULL); feed(&s, 80, 5); CHECK(s.occupied);
    for (int i = 0; i < 20; i++) { feed(&s, SS_NONE, 15); feed(&s, 80, 1); CHECK(s.occupied); }
    feed(&s, SS_NONE, 3); feed(&s, 280, SS_SAMPLES); CHECK(!s.occupied);
    // An empty slot that reads 140 for a moment stays empty; a spool at 140 takes longer to count than one near.
    feed(&s, 140, SS_SAMPLES_FAR - 1); CHECK(!s.occupied); feed(&s, 210, 1); feed(&s, 140, SS_SAMPLES_FAR); CHECK(s.occupied);

    // The light decides where the distance can't: as read from the sensor, for an empty slot, a black spool a third full and a beige one.
#define PK(c) (uint16_t)((c) < 2048 ? 1 << 10 | ((c) - 1024) : (c) < 4096 ? 2 << 10 | ((c) / 2 - 1024) : (c) < 8192 ? 3 << 10 | ((c) / 4 - 1024) : (c) < 16384 ? 4 << 10 | ((c) / 8 - 1024) : (c) < 32768 ? 5 << 10 | ((c) / 16 - 1024) : 6 << 10 | ((c) / 32 - 1024))
#define LIGHT(n, f) {PK(n), PK(n), PK(n), PK(f), PK(f), PK(f), PK(f)}
    const uint16_t bare[] = LIGHT(12800, 8400), dark[] = LIGHT(20400, 8400), pale[] = LIGHT(46000, 8800), edge[] = LIGHT(15200, 8400), not[7] = {0}, sun[] = LIGHT(52000, 40000);
    ss_init(&s, NULL);
    CHECK(ss_judge(&s, 80, bare) == SS_GONE && ss_judge(&s, 140, bare) == SS_GONE && ss_judge(&s, SS_NONE, bare) == SS_NONE);
    CHECK(ss_judge(&s, 80, dark) == 80 && ss_judge(&s, 30, pale) == 30 && ss_judge(&s, SS_NONE, dark) == 140 && ss_judge(&s, 80, sun) == 80);
    CHECK(ss_judge(&s, 80, not) == 80 && ss_judge(&s, SS_NONE, not) == SS_NONE);          // the light was not read: as before
    for (int i = 0; i < 40; i++) ss_feed(&s, ss_judge(&s, i % 3 ? 80 : 140, bare));
    CHECK(s.known && !s.occupied);                                                           // an empty slot that reads 80
    for (int i = 0; i < SS_SAMPLES_FAR; i++) ss_feed(&s, ss_judge(&s, i % 2 ? SS_NONE : 80, dark));
    CHECK(s.occupied);                                                                       // a dark spool, half of it unread
    for (int i = 0; i < 40; i++) ss_feed(&s, ss_judge(&s, 80, edge));
    CHECK(s.occupied);                                                                       // between the two: stays
    for (int i = 0; i < SS_SAMPLES; i++) ss_feed(&s, ss_judge(&s, 80, bare));
    CHECK(!s.occupied);                                                                      // and taken out: at once
    for (int i = 0; i < 40; i++) ss_feed(&s, ss_judge(&s, 80, edge));
    CHECK(!s.occupied);

    // What other slots were taught, for one nobody taught.
    ss_cal_t o, none[2] = {{0, 0}, {900, 0}}; CHECK(!ss_learn(none, 2, &o));
    ss_cal_t open[4] = {{1610, 140}, {SS_NONE, 150}, {0, 0}, {1200, 130}};     // the wall is far: just behind the spool
    CHECK(ss_learn(open, 4, &o) && o.full_mm == 140 && o.empty_mm == SS_NONE);
    CHECK(ss_init(&s, &o)); feed(&s, 150, 5); CHECK(s.occupied); feed(&s, 400, 5); CHECK(!s.occupied);
    ss_cal_t wrong[3] = {{1610, 900}, {1610, 140}, {1610, 145}};               // one taught with nothing in it
    CHECK(ss_learn(wrong, 3, &o) && o.full_mm == 145);
    ss_cal_t near[2] = {{190, 140}, {200, 140}}; CHECK(ss_learn(near, 2, &o) && o.empty_mm == 190);
    CHECK(ss_init(&s, &o)); feed(&s, 185, 5); CHECK(!s.occupied); feed(&s, 142, 5); CHECK(s.occupied);
}

static const uint8_t A[4] = {1, 1, 1, 1}, B[4] = {2, 2, 2, 2}, A2[4] = {1, 1, 1, 9};
static bool in(slot_map_t *m, int s, const uint8_t *u)
{ const sm_tag_t *t = sm_in(m, s); return u ? t && !memcmp(t->uid, u, 4) : !t; }
static void t_map(void)
{
    slot_map_t m;
    uint32_t t = 1000;
    sm_init(&m); sm_slot(&m, 0, false, t); sm_slot(&m, 1, false, t);
    // One spool, then another beside it.
    sm_slot(&m, 1, true, t += 1000); sm_tag(&m, A, 4, t += 900);
    CHECK(in(&m, 1, A) && in(&m, 0, NULL));
    sm_slot(&m, 0, true, t += 60000); sm_tag(&m, B, 4, t += 900);
    CHECK(in(&m, 0, B) && in(&m, 1, A));
    // A weak read does not empty a slot; taking the spool does.
    CHECK(!sm_gone(&m, A, 4, t += 100)); CHECK(in(&m, 1, A));
    sm_slot(&m, 1, false, t += 100); CHECK(in(&m, 1, NULL) && in(&m, 0, B));
    // The tag goes first, or the slot does.
    sm_slot(&m, 0, false, t += 100); CHECK(in(&m, 0, NULL)); sm_gone(&m, B, 4, t += 1500); sm_tick(&m, t += 9000);
    CHECK(!sm_unplaced(&m));
    // The tag is read before the distance settles.
    sm_tag(&m, A, 4, t += 1000); CHECK(sm_unplaced(&m)); sm_slot(&m, 0, true, t += 300); CHECK(in(&m, 0, A) && !sm_unplaced(&m));

    // Switched on with both full: nothing says which is which, so it does not guess.
    sm_init(&m); sm_slot(&m, 0, true, t); sm_slot(&m, 1, true, t);
    sm_tag(&m, A, 4, t += 100); CHECK(sm_unplaced(&m)); sm_tag(&m, B, 4, t += 100);
    CHECK(in(&m, 0, NULL) && in(&m, 1, NULL) && sm_unplaced(&m));
    // Taking one out answers it for both.
    sm_slot(&m, 0, false, t += 60000); sm_gone(&m, A, 4, t += 1500); CHECK(in(&m, 1, B)); CHECK(!sm_unplaced(&m));

    // Both full and only one tag read. Its spool is taken out: the other must not get its id.
    sm_init(&m); sm_slot(&m, 0, true, t += 1000); sm_slot(&m, 1, true, t); sm_tag(&m, A, 4, t += 100); CHECK(sm_unplaced(&m));
    sm_slot(&m, 1, false, t += 60000); CHECK(in(&m, 0, NULL)); sm_tick(&m, t += 1000); CHECK(in(&m, 0, NULL));
    sm_gone(&m, A, 4, t += 500); sm_tick(&m, t += 9000); CHECK(in(&m, 0, NULL) && !sm_unplaced(&m));
    // The same, but the other spool was taken: it goes on answering, so it is in the slot left.
    sm_init(&m); sm_slot(&m, 0, true, t += 1000); sm_slot(&m, 1, true, t); sm_tag(&m, A, 4, t += 100);
    sm_slot(&m, 1, false, t += 60000); sm_tick(&m, t += 1000); CHECK(in(&m, 0, NULL)); CHECK(sm_tick(&m, t += 5000)); CHECK(in(&m, 0, A));
    // A spool with no tag read is in slot 0. Another, carried past it to slot 1, is not slot 0's.
    sm_init(&m); sm_slot(&m, 0, true, t += 1000); sm_slot(&m, 1, false, t);
    sm_tag(&m, A, 4, t += 60000); CHECK(in(&m, 0, NULL)); sm_tick(&m, t += 1000); CHECK(in(&m, 0, NULL));
    sm_slot(&m, 1, true, t += 500); CHECK(in(&m, 1, A) && in(&m, 0, NULL));
    // Rolled past the antenna and silent at rest, and gone before the distance settled: it is still the one that went in.
    { slot_map_t k; uint32_t u = 1000; sm_init(&k); sm_slot(&k, 0, false, u); sm_slot(&k, 1, false, u);
      sm_tag(&k, A, 4, u += 60000); sm_gone(&k, A, 4, u += 1600); sm_slot(&k, 1, true, u += 900); CHECK(in(&k, 1, A) && in(&k, 0, NULL)); sm_tick(&k, u += 60000); CHECK(in(&k, 1, A));
      // The same with another spool beside it. And once: the next one without a tag is not it again.
      sm_tag(&k, B, 4, u += 60000); sm_gone(&k, B, 4, u += 1600); sm_slot(&k, 0, true, u += 900); CHECK(in(&k, 0, B) && in(&k, 1, A));
      sm_slot(&k, 0, false, u += 9000); CHECK(in(&k, 0, NULL)); sm_slot(&k, 0, true, u += 1000); CHECK(in(&k, 0, NULL) && in(&k, 1, A));
      // Too long ago, or another one answers now.
      sm_slot(&k, 0, false, u += 9000); sm_tag(&k, B, 4, u += 9000); sm_gone(&k, B, 4, u += 1600); sm_slot(&k, 0, true, u += 9000); CHECK(in(&k, 0, NULL));
      sm_slot(&k, 0, false, u += 9000); sm_tag(&k, B, 4, u += 9000); sm_gone(&k, B, 4, u += 1600); sm_tag(&k, A2, 4, u += 500); sm_slot(&k, 0, true, u += 500); CHECK(in(&k, 0, A2));
      // Heard on its way out, from a slot nobody knew what was in: what goes in next is another spool.
      sm_init(&k); sm_slot(&k, 0, true, u); sm_slot(&k, 1, false, u); sm_tag(&k, A, 4, u += 60000); sm_slot(&k, 0, false, u += 500); sm_gone(&k, A, 4, u += 1600); sm_slot(&k, 0, true, u += 1500); CHECK(in(&k, 0, NULL));
      // And the one that left its own slot.
      sm_init(&k); sm_slot(&k, 0, false, u); sm_slot(&k, 1, false, u); sm_slot(&k, 0, true, u += 60000); sm_tag(&k, A, 4, u += 300); sm_slot(&k, 0, false, u += 60000); sm_gone(&k, A, 4, u += 1600); sm_slot(&k, 0, true, u += 1500); CHECK(in(&k, 0, NULL));
      // It is in another bay by now.
      sm_init(&k); sm_slot(&k, 0, false, u); sm_slot(&k, 1, false, u); sm_tag(&k, A, 4, u += 60000); sm_gone(&k, A, 4, u += 1600); sm_drop(&k, A, 4, u += 100); sm_slot(&k, 0, true, u += 900); CHECK(in(&k, 0, NULL)); }
    // Only carried past. And one that stays is slot 0's after all.
    sm_slot(&m, 1, false, t += 60000); sm_gone(&m, A, 4, t += 1500); sm_tag(&m, B, 4, t += 60000); sm_gone(&m, B, 4, t += 2000); sm_tick(&m, t += 9000); CHECK(in(&m, 0, NULL));
    sm_tag(&m, B, 4, t += 1000); CHECK(sm_tick(&m, t += 3500)); CHECK(in(&m, 0, B));
    // One put in after the other left shows at once.
    sm_init(&m); sm_slot(&m, 0, false, t += 1000); sm_slot(&m, 1, true, t); sm_slot(&m, 1, false, t += 60000);
    sm_slot(&m, 0, true, t += 500); sm_tag(&m, B, 4, t += 300); CHECK(in(&m, 0, B));
    // The same after a restart, when it knew.
    // Read on its way in, then silent. The next spool's tag passes by: it is not in the first one's slot, however long ago that filled.
    sm_init(&m); sm_slot(&m, 0, false, t += 1000); sm_slot(&m, 1, false, t);
    sm_slot(&m, 0, true, t += 1000); sm_tag(&m, A, 4, t += 300); CHECK(in(&m, 0, A)); sm_gone(&m, A, 4, t += 2000); CHECK(in(&m, 0, A));
    sm_tag(&m, B, 4, t += 4000); CHECK(in(&m, 0, A)); sm_tick(&m, t += 900); CHECK(in(&m, 0, A)); sm_slot(&m, 1, true, t += 100); CHECK(in(&m, 0, A) && in(&m, 1, B));
    sm_gone(&m, B, 4, t += 2000); sm_tick(&m, t += 60000); CHECK(in(&m, 0, A) && in(&m, 1, B));
    // Both silent: the other side of one of them answering changes nothing.
    sm_tag(&m, A2, 4, t += 1000); sm_tick(&m, t += 30000); CHECK(in(&m, 0, A) && in(&m, 1, B)); sm_gone(&m, A2, 4, t += 1000);
    // One goes, and comes back.
    sm_slot(&m, 1, false, t += 1000); CHECK(in(&m, 1, NULL) && in(&m, 0, A)); sm_tag(&m, B, 4, t += 5000); sm_slot(&m, 1, true, t += 500); CHECK(in(&m, 1, B) && in(&m, 0, A));
    // The other slot empty, and a tag that stays: the spool was changed and the sensor missed it.
    sm_slot(&m, 1, false, t += 9000); sm_gone(&m, B, 4, t += 1500); sm_tag(&m, A2, 4, t += 9000); sm_tick(&m, t += 9000); CHECK(in(&m, 0, A)); sm_tick(&m, t += 1500); CHECK(in(&m, 0, A2));
    // The first spool has no tag, and was put in a while before.
    sm_init(&m); sm_slot(&m, 0, false, t += 1000); sm_slot(&m, 1, false, t); sm_slot(&m, 0, true, t += 1000);
    sm_tag(&m, B, 4, t += 7000); sm_slot(&m, 1, true, t += 800); CHECK(in(&m, 1, B) && in(&m, 0, NULL));
    // After a restart a silent one is still there, and one whose slot is empty is not.
    sm_init(&m); sm_remember(&m, 0, A, 4); sm_remember(&m, 1, B, 4); sm_slot(&m, 0, true, t += 1000); sm_slot(&m, 1, false, t);
    CHECK(in(&m, 0, A) && in(&m, 1, NULL)); sm_tag(&m, A, 4, t += 500); CHECK(in(&m, 0, A) && !sm_unplaced(&m));
    sm_init(&m); sm_remember(&m, 0, B, 4); sm_remember(&m, 1, A, 4);
    sm_slot(&m, 0, true, t); sm_slot(&m, 1, true, t); sm_tag(&m, A, 4, t += 100); sm_tag(&m, B, 4, t += 100);
    CHECK(in(&m, 0, B) && in(&m, 1, A));

    // Put in the wrong slot (the tag was slow): found out when that slot empties.
    sm_init(&m); sm_slot(&m, 0, true, t); sm_slot(&m, 1, false, t);
    sm_slot(&m, 1, true, t += 1000); sm_tag(&m, A, 4, t += 100); CHECK(in(&m, 1, A));   // really slot 0's
    sm_slot(&m, 1, false, t += 60000); CHECK(!sm_tick(&m, t += 1000)); CHECK(sm_tick(&m, t += 6000)); CHECK(in(&m, 0, A));

    // A Bambu spool has a tag on each side. The second one never pushes out the first.
    sm_init(&m); sm_slot(&m, 0, true, t += 1000); sm_slot(&m, 1, false, t);
    sm_tag(&m, A, 4, t += 100); sm_tag(&m, A2, 4, t += 100); CHECK(in(&m, 0, A) && in(&m, 1, NULL));

    // Swapping both at once: each is matched as it arrives.
    sm_init(&m); sm_slot(&m, 0, false, t); sm_slot(&m, 1, false, t);
    sm_slot(&m, 0, true, t += 1000); sm_tag(&m, A, 4, t += 500); sm_slot(&m, 1, true, t += 500); sm_tag(&m, B, 4, t += 500);
    CHECK(in(&m, 0, A) && in(&m, 1, B));
}

// A pulse as the sensor shows most of them: up over two results, flat for one and a half, down over three. at: from
// where it starts to rise, in thousandths of a result.
static int flat_top(int at, int height)
{
    if (at <= -2000 || at >= 4500) return 0;
    return at < 0 ? height / 2000 * (at + 2000) : at <= 1500 ? height : height / 3000 * (4500 - at);
}
// How far a spool is, from what the sensor gave for three of them.
static void t_fine(void)
{
    static const uint16_t V[3][2][SS_FINE_BINS] = {
        {{4289, 4273, 5571, 6489, 6689, 6676, 6415, 5868, 5345, 5035, 4855, 4775, 4657, 4453, 4168, 4409, 4138, 4197, 4394, 4257},
         {4442, 4482, 5622, 6199, 6299, 6223, 5843, 5339, 4955, 4956, 4948, 4883, 4852, 4814, 4771, 4676, 4656, 4527, 4540, 4646}},
        {{4160, 4240, 4680, 6230, 6609, 6676, 6590, 6215, 5574, 5025, 4536, 4340, 4180, 4120, 4300, 4300, 4100, 4024, 4200, 4024},
         {4618, 4604, 5791, 6250, 6355, 6280, 5916, 5406, 5174, 5048, 5129, 5005, 4947, 4936, 4873, 4731, 4710, 4618, 4667, 4610}},
        {{4176, 4096, 4128, 4844, 5174, 5283, 5155, 4769, 4241, 4225, 4129, 4129, 4225, 4257, 4257, 4065, 4177, 4241, 4113, 4241},
         {4634, 4588, 5441, 6165, 6327, 6328, 6043, 5474, 5124, 4978, 4958, 4929, 4872, 4922, 4832, 4651, 4710, 4701, 4654, 4538}}};
    static const int want[3] = {268, 867, 616};
    int16_t v;
    for (int i = 0; i < 3; i++) { CHECK(ss_center(V[i][0], V[i][1], &v)); if (abs(v - want[i]) > 15) printf("  %d: %d\n", i, v); CHECK(abs(v - want[i]) <= 15); }
    // A pulse with a flat top, as most are, moved a thousandth of a result at a time over two and a half of them: the
    // answer follows it and never jumps, also where the tallest result becomes the next one. With light behind it too.
    for (int tail = 0; tail < 2; tail++) {
        int was = 0, first = 0, tops = 0, top_was = 0, worst = 0;
        for (int x = 3500; x <= 6000; x++) {
            uint16_t back[SS_FINE_BINS], ref[SS_FINE_BINS];
            static const uint8_t at[SS_FINE_BINS] = SS_FINE_AT;
            int top = 0, tallest = 0;
            for (int k = 0; k < SS_FINE_BINS; k++) {
                int a = flat_top(at[k] * 1000 - x, 40000) + (tail ? flat_top((at[k] * 1000 - x - 3500) / 2, 6000) : 0), b = flat_top(at[k] * 1000 - 4300, 26000);
                back[k] = PK(8000 + a); ref[k] = PK(4100 + b);
                if (a > tallest) { tallest = a; top = k; }
            }
            CHECK(ss_center(back, ref, &v));
            if (x == 3500) first = v; else { if (abs(v - was) > worst) worst = abs(v - was); tops += top != top_was; }
            was = v; top_was = top;
        }
        if (worst > 12 || abs(was - first - 2500) > 150) printf("  tail %d: worst step %d, moved %d\n", tail, worst, was - first);
        CHECK(worst <= 12 && tops >= 2 && abs(was - first - 2500) <= 150);
    }
    uint16_t dark[SS_FINE_BINS] = {0}, all[SS_FINE_BINS];
    CHECK(!ss_center(dark, V[0][1], &v) && !ss_center(V[0][0], dark, &v));
    for (int i = 0; i < 20000; i++) { for (int k = 0; k < SS_FINE_BINS; k++) all[k] = (uint16_t)rand(); ss_center(all, V[0][1], &v); }      // whatever it is, no fault
    for (int k = 0; k < SS_FINE_BINS; k++) all[k] = k < 14 ? 0xFFFF : 0;
    CHECK(!ss_center(all, V[0][1], &v));
    ss_still_t s = {0};
    for (int round = 0; round < 3; round++) for (int i = 0; i < SS_STILL; i++) {
        bool done = ss_still(&s, (int16_t)(i % 5 == 4 ? (i & 1 ? 9000 : -9000) : 300 + (i * 7) % 10), &v);
        CHECK(done == (i == SS_STILL - 1)); if (done) CHECK(v >= 300 && v < 310);
    }
}

int main(void)
{
    t_messages(); t_anticollision(); t_sense(); t_map(); t_fine();
    printf("common: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

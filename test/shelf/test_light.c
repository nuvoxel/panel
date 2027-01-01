// What a slot's sensors say of its spool (main/shelf/slot_light.h), with readings of a real shelf in the dark.
#include "check.h"
#include <stdlib.h>
#include "slot_light.h"
int g_fail, g_run;
static const uint32_t A1[4] = {433, 1116, 932}, A2[4] = {441, 1217, 1052}, A3[4] = {789, 1958, 2063}, A4[4] = {428, 1021, 805},
                      A5[4] = {495, 1196, 1025}, A6[4] = {424, 1068, 928}, A7[4] = {454, 1152, 947}, A8[4] = {399, 913, 749}, NOT[4] = {0};
static const uint32_t GRAY_BOX[4] = {1028, 2153, 1662}, BEIGE[4] = {586, 1450, 1245}, ORANGE[4] = {849, 1975, 2051}, PURPLE[4] = {455, 1083, 897},
                      BROWN[4] = {507, 1215, 1040}, BLACK[4] = {421, 1062, 929}, GOLD_BOX[4] = {507, 1230, 1003}, YELLOW[4] = {437, 975, 773}, WHITE[4] = {500, 1279, 1109};
static left_t after(left_sense_t *l, uint16_t mm, int n) { while (n--) left_feed(l, mm); return (left_t)l->step; }

int main(void)
{
    uint32_t v[4], w[3];
    CHECK(sl_over(PURPLE, A4, v) && v[0] == 27 && v[1] == 62 && v[2] == 92);
    CHECK(sl_over(ORANGE, A3, v) && v[0] == 60 && v[1] == 17 && v[2] == 0);                  // never below none
    CHECK(sl_over(BEIGE, A2, v) && sl_over(YELLOW, A8, v) && sl_over(GRAY_BOX, A1, v) && sl_over(GOLD_BOX, A7, v));
    CHECK(!sl_over(BROWN, A5, v) && !sl_over(BLACK, A6, v) && !sl_over(A1, A1, v));          // no more than noise
    CHECK(sl_over(BLACK, NOT, v) && v[0] == 421 && v[2] == 929);                              // not known: as before
    CHECK(sl_white(WHITE, A1, w) && w[0] == 67 && w[1] == 163 && w[2] == 177);
    CHECK(sl_white(WHITE, NOT, w) && w[0] == 500); CHECK(!sl_white(NOT, A1, w) && !sl_white(NOT, NOT, w) && !w[0]);
    CHECK(!sl_white(WHITE, A3, w) && !w[0] && !w[1]);      // below the slot's own

    // Distances with the amount on record: 95, 70, 21, 23, 10 and 15 percent.
    CHECK(left_at(29) == LEFT_PLENTY && left_at(30) == LEFT_PLENTY && left_at(48) == LEFT_LOW && left_at(60) == LEFT_LOW && left_at(64) == LEFT_LOW && left_at(67) == LEFT_LOW);
    CHECK(left_at(16) == LEFT_FULL && left_at(25) == LEFT_FULL && left_at(40) == LEFT_HALF);
    // The steps against a 1 kg spool, its middle anywhere the six were found.
    for (int mid = 103; mid <= 119; mid++) for (int p = 0; p <= 100; p++) {
        left_t l = left_at((int)lround(mid - sqrt(40 * 40 + p / 100.0 * (92 * 92 - 40 * 40))));
        CHECK(l != LEFT_FULL || p >= 60); CHECK(l != LEFT_PLENTY || p >= 40); CHECK(l != LEFT_HALF || (p >= 25 && p <= 80)); CHECK(l != LEFT_LOW || p <= 57);
    }
    // At a limit it stays what it was; well past it, it changes, and back.
    CHECK(left_step(27, LEFT_FULL) == LEFT_FULL && left_step(28, LEFT_FULL) == LEFT_FULL && left_step(29, LEFT_FULL) == LEFT_PLENTY);
    CHECK(left_step(26, LEFT_PLENTY) == LEFT_PLENTY && left_step(24, LEFT_PLENTY) == LEFT_FULL && left_step(67, LEFT_FULL) == LEFT_LOW && left_step(16, LEFT_LOW) == LEFT_FULL);
    left_sense_t l = {0};
    CHECK(after(&l, 35, 4) == LEFT_NONE && after(&l, 35, 1) == LEFT_PLENTY); for (int i = 0; i < 200; i++) { left_feed(&l, (uint16_t)(34 + i % 4)); CHECK(l.step == LEFT_PLENTY); }

    // Readings that say nothing: the end of the fine range, the coarse one, nothing in range, too near.
    static const uint16_t bad[] = {78, 79, 80, 140, 210, 280, 350, 0xFFFF, 0, 5};
    for (unsigned i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        CHECK(!left_trusted(bad[i])); l = (left_sense_t){0}; CHECK(after(&l, bad[i], 50) == LEFT_NONE);
        after(&l, 30, 5); CHECK(after(&l, bad[i], 4) == LEFT_PLENTY); CHECK(after(&l, bad[i], 1) == LEFT_NONE);      // one now and then is nothing
    }
    l = (left_sense_t){0}; for (int i = 0; i < 60; i++) left_feed(&l, i % 3 ? 77 : 80); CHECK(l.step == LEFT_NONE);        // a dark one at the edge
    CHECK(left_trusted(70) && left_trusted(16));

    // In its box: sure only when the tag's color cannot look like cardboard.
    CHECK(sl_in_box(GRAY_BOX, NOT, A1, 90, 90, 92) && sl_in_box(GRAY_BOX, WHITE, A1, 90, 90, 92)); CHECK(sl_in_box(GRAY_BOX, WHITE, A1, 0, 0, 0) && sl_in_box(GRAY_BOX, NOT, A1, 255, 255, 255) && sl_in_box(GRAY_BOX, NOT, A1, 0, 174, 66) && sl_in_box(GRAY_BOX, NOT, A1, 188, 9, 0));
    CHECK(!sl_in_box(GRAY_BOX, NOT, A1, 231, 206, 181) && !sl_in_box(GRAY_BOX, NOT, A1, 228, 189, 104) && !sl_in_box(GRAY_BOX, NOT, A1, 54, 33, 17));      // beige, gold, brown
    CHECK(!sl_in_box(GRAY_BOX, NOT, NOT, 90, 90, 92));                                        // what the slot returns is not known
    CHECK(!sl_in_box(GOLD_BOX, NOT, A7, 228, 189, 104) && !sl_in_box(GOLD_BOX, NOT, A7, 90, 90, 92));      // too little light to be sure
    CHECK(!sl_in_box(BEIGE, NOT, A2, 231, 206, 181) && !sl_in_box(WHITE, NOT, A1, 255, 255, 255) && !sl_in_box(PURPLE, NOT, A4, 94, 67, 183) && !sl_in_box(BLACK, NOT, A6, 0, 0, 0));
    left_cal_t c = {-100, 900}, none = {0, 0}, odd = {-100, 300};
    // In percent: what a tape, a spool's own gauge or a printer said, and the same read behind it, set to a slot of -100 to 900.
    static const struct { int16_t r; uint16_t core; int p, off; } Q[] = {{260, 799, 100, 5}, {493, 799, 40, 5}, {483, 799, 40, 6}, {442, 799, 40, 16}, {511, 820, 40, 5}, {527, 820, 40, 5}, {880, 820, 23, 5}, {865, 820, 23, 5}, {900, 820, 21, 5}};
    for (unsigned i = 0; i < sizeof(Q) / sizeof(*Q); i++) { int p = left_percent(Q[i].r, &c, Q[i].core, 0, 0); if (abs(p - Q[i].p) > Q[i].off) printf("  %u: %d\n", i, p); CHECK(abs(p - Q[i].p) <= Q[i].off); }
    left_cal_t typical = LEFT_TYPICAL;                                                     // never without an answer: what is not known is taken for the usual
    CHECK(left_percent(500, &none, 799, 0, 0) == left_percent(500, &typical, 799, 0, 0) && left_percent(500, &odd, 799, 0, 0) == left_percent(500, &typical, 799, 0, 0) && left_percent(500, &none, 799, 0, 0) >= 30);
    CHECK(left_percent(500, &c, 0, 0, 0) == left_percent(500, &c, LEFT_CORE, 1000, 0) && left_percent(500, &c, 300, 0, 0) == left_percent(500, &c, LEFT_CORE, 1000, 0) && left_percent(500, &c, 799, 250, 0) == left_percent(500, &c, 799, 1000, 0) && left_percent(500, &c, 799, 3000, 0) == left_percent(500, &c, 799, 1000, 0));
    CHECK(left_percent(50, &c, 799, 0, 0) == 100 && left_percent(-32768, &c, 799, 0, 0) == 100 && left_percent(1000, &c, 799, 0, 0) == left_percent(900, &c, 799, 0, 0) && left_percent(32767, &c, 799, 0, 0) == left_percent(900, &c, 799, 0, 0) && left_percent(900, &c, 799, 0, 0) > 0);
    // A new one that is wound less deep than others reads as half full: once that is known to be its full, it is 100, and less from there.
    // A size from a tape measure, wider than the sensor can tell: a new one still reads as full, and half as about half.
    CHECK(left_percent(50, &c, 799, 1000, 1800) == 100 && left_percent(50, &c, 799, 1000, 2000) == 100 && left_percent(700, &c, 799, 1000, 1800) > 20 && left_percent(700, &c, 799, 1000, 1800) < 70);
    uint16_t new = (uint16_t)left_across(600, &c); CHECK(new > 1000 && new < 1300 && left_percent(600, &c, 0, 1000, 0) < 60 && left_percent(600, &c, 0, 1000, new) == 100 && left_percent(300, &c, 0, 1000, new) == 100);
    CHECK(left_percent(800, &c, 0, 1000, new) < 80 && left_percent(800, &c, 0, 1000, new) > left_percent(800, &c, 0, 1000, 0) && left_percent(600, &c, 799, 1000, 810) == left_percent(600, &c, 799, 1000, 0));
    CHECK(left_rough(LEFT_FULL) == 100 && left_rough(LEFT_PLENTY) == 70 && left_rough(LEFT_HALF) == 40 && left_rough(LEFT_LOW) == 20 && left_rough(LEFT_NONE) == LEFT_NO);
    for (int r = 101, was = 101; r < 960; r++) { int p = left_percent(r, &c, 799, 1000, 0); CHECK(p >= 0 && p <= was); was = p; }       // never more with the filament farther
    CHECK(left_percent(890, &c, 1000, 850, 0) < left_percent(890, &c, 799, 1000, 0));
    CHECK(left_about(0, 0) == 5 && left_about(22, 0) == 20 && left_about(23, 0) == 25 && left_about(44, 0) == 40 && left_about(97, 0) == 100 && left_about(LEFT_NO, 40) == LEFT_NO);
    CHECK(!left_steady(40, 0) && !left_steady(40, LEFT_TELL_MS - 1) && left_steady(40, LEFT_TELL_MS) && left_steady(5, LEFT_TELL_MS * 10) && !left_steady(0, LEFT_TELL_MS) && !left_steady(LEFT_NO, LEFT_TELL_MS));
    CHECK(left_used(30, 50) && left_used(34, 50) && !left_used(35, 50) && !left_used(50, 50) && !left_used(70, 50) && left_used(20, 100) && !left_used(20, 35) && !left_used(0, 50) && !left_used(LEFT_NO, 50));
    CHECK(left_about(46, 40) == 40 && left_about(47, 40) == 40 && left_about(48, 40) == 50 && left_about(33, 40) == 40 && left_about(32, 40) == 30 && left_about(24, 20) == 20 && left_about(25, 20) == 25);
    printf("light: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

// What a slot's sensors say of its spool (main/shelf/slot_light.h), with readings of a real shelf in the dark.
#include "check.h"
#include <stdlib.h>
#include "slot_light.h"
int g_fail, g_run;
static const uint32_t A1[4] = {433, 1116, 932}, A2[4] = {441, 1217, 1052}, A3[4] = {789, 1958, 2063}, A4[4] = {428, 1021, 805},
                      A5[4] = {495, 1196, 1025}, A6[4] = {424, 1068, 928}, A7[4] = {454, 1152, 947}, A8[4] = {399, 913, 749}, NOT[4] = {0};
static const uint32_t GRAY_BOX[4] = {1028, 2153, 1662}, BEIGE[4] = {586, 1450, 1245}, ORANGE[4] = {849, 1975, 2051}, PURPLE[4] = {455, 1083, 897},
                      BROWN[4] = {507, 1215, 1040}, BLACK[4] = {421, 1062, 929}, GOLD_BOX[4] = {507, 1230, 1003}, YELLOW[4] = {437, 975, 773}, WHITE[4] = {500, 1279, 1109};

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

    // In its box: sure only when the tag's color cannot look like cardboard.
    CHECK(sl_in_box(GRAY_BOX, NOT, A1, 90, 90, 92) && sl_in_box(GRAY_BOX, WHITE, A1, 90, 90, 92)); CHECK(sl_in_box(GRAY_BOX, WHITE, A1, 0, 0, 0) && sl_in_box(GRAY_BOX, NOT, A1, 255, 255, 255) && sl_in_box(GRAY_BOX, NOT, A1, 0, 174, 66) && sl_in_box(GRAY_BOX, NOT, A1, 188, 9, 0));
    CHECK(!sl_in_box(GRAY_BOX, NOT, A1, 231, 206, 181) && !sl_in_box(GRAY_BOX, NOT, A1, 228, 189, 104) && !sl_in_box(GRAY_BOX, NOT, A1, 54, 33, 17));      // beige, gold, brown
    CHECK(!sl_in_box(GRAY_BOX, NOT, NOT, 90, 90, 92));                                        // what the slot returns is not known
    CHECK(!sl_in_box(GOLD_BOX, NOT, A7, 228, 189, 104) && !sl_in_box(GOLD_BOX, NOT, A7, 90, 90, 92));      // too little light to be sure
    CHECK(!sl_in_box(BEIGE, NOT, A2, 231, 206, 181) && !sl_in_box(WHITE, NOT, A1, 255, 255, 255) && !sl_in_box(PURPLE, NOT, A4, 94, 67, 183) && !sl_in_box(BLACK, NOT, A6, 0, 0, 0));
    // One line for every spool and slot. What a tape said, and what the board read of it: three with firmware 46, set to a slot of -100.
    static const struct { int16_t zero, r; float mm; uint16_t core, full; } T[] = {{-100, 48, 10, 1010, 1800}, {-100, 232, 20, 799, 1600}, {-100, 380, 26, 0, 1480}};
    for (unsigned i = 0; i < sizeof(T) / sizeof(*T); i++) {
        const left_cal_t z = {T[i].zero, 1};
        CHECK(fabsf(left_gap(T[i].r, &z) - T[i].mm) <= 3); CHECK(left_about(left_percent(T[i].r, &z, T[i].core, 1000, T[i].full), 0) == 100);      // all three are new
    }
    const left_cal_t c = {-100, 1}, none = {0}, usual = {LEFT_ZERO, 1}, at0 = {0, 1};
    CHECK(fabsf(left_gap(-100 + 186, &c) - 10) < 0.01f && fabsf(left_gap(-100 + 930, &c) - 50) < 0.01f);
    CHECK(left_gap(-32768, &c) == 0 && left_gap(32767, &c) == LEFT_RIM);
    // The same step is as many mm wherever the spool stands and however full it is, up to the rim.
    for (int r = -99; r < 1700; r++) CHECK(fabsf(left_gap(r + 1, &c) - left_gap(r, &c) - 1 / LEFT_PER_MM) < 0.001f);
    for (int r = 0; r < 900; r++) CHECK(left_gap(r, &at0) == left_gap(r - 100, &c));
    // Never without an answer: what is not known is taken for the usual. A zero of 0 is one that is known.
    CHECK(left_percent(500, &none, 799, 0, 0) == left_percent(500, &usual, 799, 0, 0) && left_percent(500, &none, 799, 0, 0) != left_percent(500, &at0, 799, 0, 0));
    CHECK(left_percent(500, &c, 0, 0, 0) == left_percent(500, &c, LEFT_CORE, 1000, 0) && left_percent(500, &c, 300, 0, 0) == left_percent(500, &c, LEFT_CORE, 1000, 0) && left_percent(500, &c, 799, 250, 0) == left_percent(500, &c, 799, 1000, 0) && left_percent(500, &c, 799, 3000, 0) == left_percent(500, &c, 799, 1000, 0));
    // From full to an empty core, with no stop on the way.
    CHECK(left_percent(-32768, &c, 799, 0, 0) == 100 && left_percent(32767, &c, 799, 0, 0) == 0 && left_percent(-100 + 1118, &c, 799, 0, 0) <= 1);
    for (int r = -100, was = 100; r < 1100; r++) { int p = left_percent(r, &c, 799, 1000, 0); CHECK(p >= 0 && p <= was && was - p <= 1); was = p; }
    // 400 g by its own gauge, 20 mm of filament on a 79 mm core.
    CHECK(abs(left_percent(-100 + (int)(40.6f * LEFT_PER_MM), &c, 799, 1000, 0) - 40) <= 2);
    // A new one that is wound less deep than others is full when that is known, and less from there. Any size a tape says will do.
    for (int mm = 2; mm < 50; mm++) CHECK(left_percent(-100 + (int)(mm * LEFT_PER_MM), &c, 799, 1000, (uint16_t)(2000 - mm * 20)) >= 99);
    uint16_t new = (uint16_t)left_across(600, &c); CHECK(new > 1200 && new < 1300 && left_percent(600, &c, 0, 1000, 0) < 60 && left_percent(600, &c, 0, 1000, new) == 100 && left_percent(300, &c, 0, 1000, new) == 100);
    CHECK(left_percent(800, &c, 0, 1000, new) < 80 && left_percent(800, &c, 0, 1000, new) > left_percent(800, &c, 0, 1000, 0) && left_percent(600, &c, 799, 1000, 810) == left_percent(600, &c, 799, 1000, 0));
    CHECK(left_percent(700, &c, 1000, 850, 0) < left_percent(700, &c, 799, 1000, 0));
    CHECK(left_about(0, 0) == 5 && left_about(22, 0) == 20 && left_about(23, 0) == 25 && left_about(44, 0) == 40 && left_about(97, 0) == 100 && left_about(LEFT_NO, 40) == LEFT_NO);
    CHECK(!left_steady(40, 0) && !left_steady(40, LEFT_TELL_MS - 1) && left_steady(40, LEFT_TELL_MS) && left_steady(5, LEFT_TELL_MS * 10) && !left_steady(0, LEFT_TELL_MS) && !left_steady(LEFT_NO, LEFT_TELL_MS));
    CHECK(left_used(30, 50) && left_used(34, 50) && !left_used(35, 50) && !left_used(50, 50) && !left_used(70, 50) && left_used(20, 100) && !left_used(20, 35) && !left_used(0, 50) && !left_used(LEFT_NO, 50));
    CHECK(left_about(46, 40) == 40 && left_about(47, 40) == 40 && left_about(48, 40) == 50 && left_about(33, 40) == 40 && left_about(32, 40) == 30 && left_about(24, 20) == 20 && left_about(25, 20) == 25);
    printf("light: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

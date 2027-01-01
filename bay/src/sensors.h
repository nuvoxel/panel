// The two sensors of each slot: distance (Sharp GP2AP03VT00F) and color (Lite-On LTR-381RGB-01).
#pragma once
#include <stdint.h>
void sensors_begin();
bool tof_ok(int slot);
bool color_ok(int slot);
// Call often. True when a new distance is in *mm (SS_NONE: nothing in range).
bool tof_poll(int slot, uint16_t *mm);
void tof_hurry(int slot, bool on);         // read it without a pause
void tof_raw(int slot, uint8_t *status, uint8_t *coarse, uint8_t *fine);     // the last reading as the chip gave it
// Blink the white lights of some slots (bit 0 left, bit 1 right), so that somebody can find them.
// Distances are read while they are dark, and a color is measured with them off.
void white_blink(uint8_t slots, uint8_t seconds);
void white_poll();                         // call often
void white_off();                          // now, until the next white_poll
bool white_blinking(bool *lit);
// For trying the sensors out: hold the white lights lit, and read distances all the same.
void white_test(uint8_t slots, uint8_t seconds);
bool white_testing();
// Lit minus unlit: r, g, b, ir. Takes about half a second. dark: what it read unlit.
bool color_read(int slot, uint32_t rgbi[4], uint32_t dark[4]);

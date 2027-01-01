// The two sensors of each slot: distance (Sharp GP2AP03VT00F) and color (Lite-On LTR-381RGB-01).
#pragma once
#include <stdint.h>
#include "slot_sense.h"
void sensors_begin();
bool tof_ok(int slot);
bool color_ok(int slot);
// Call often. True when a new distance is in *mm (SS_NONE: nothing in range).
bool tof_poll(int slot, uint16_t *mm);
bool tof_light(int slot, uint16_t v[SS_LIGHT_BINS]);      // of the reading tof_poll just gave
bool tof_after_fine(int slot);                           // the reading just given followed those: not to be believed
void tof_fine(int slot);                                  // work out from the reading it just gave how far it is, a little at a time
bool tof_fine_poll(int slot, int16_t *out);               // true once that is done: as ss_center
void tof_hurry(int slot, bool on);         // read it without a pause
void tof_raw(int slot, uint8_t *status, uint8_t *coarse, uint8_t *fine);     // the last reading as the chip gave it
// For finding out what it can do. look: all of the next reading, in tof_looked (SP_MSG_TOF) when it is there.
// set: one register until tof_reset or a restart, to a value Sharp's own demo has for it: false for any other,
// since some of them set the laser, which has to stay Class 1.
void tof_look(int slot);
const uint8_t *tof_looked();
bool tof_set(int slot, uint8_t reg, uint8_t value);
void tof_reset(int slot);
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
// how: 0x00 to 0x44, resolution << 4 | gain. laser: what it sees of the distance sensor's, instead of the white light.
bool color_try(int slot, uint8_t how, bool laser, uint32_t lit[4], uint32_t dark[4]);
bool color_read(int slot, uint32_t rgbi[4], uint32_t dark[4]);

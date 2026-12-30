// The two sensors of each slot: distance (Sharp GP2AP03VT00F) and color (Lite-On LTR-381RGB-01).
#pragma once
#include <stdint.h>
void sensors_begin();
bool tof_ok(int slot);
bool color_ok(int slot);
// Call often. True when a new distance is in *mm (SS_NONE: nothing in range).
bool tof_poll(int slot, uint16_t *mm);
void tof_raw(int slot, uint8_t *status, uint8_t *coarse, uint8_t *fine);     // the last reading as the chip gave it
// Lit minus unlit: r, g, b, ir. Takes about half a second.
bool color_read(int slot, uint32_t rgbi[4]);

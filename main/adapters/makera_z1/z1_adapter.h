// FillaPanel — Makera Z1 adapter: frame taps into panel_model.
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

// Called by z1_bridge.c with every whole frame observed in each direction.
void z1_on_machine_frame(uint8_t type, const uint8_t *p, size_t n);   // Z1 -> host app
void z1_on_host_frame(uint8_t type, const uint8_t *p, size_t n);      // host app -> Z1

// A file transfer (0xB0-0xB6) is in progress or just ended: no polling.
bool z1_transfer_active(void);

#include "z1_status.h"
// The last status report's state, program progress (P:), unit mode (1 inch, 0 mm,
// -1 unknown) and active tool (-1 none or not yet reported).
void z1_last_status(z1_state_t *state, bool *playing, int *inch, int *tool);
// The last status report says laser mode (M321).
bool z1_last_laser_mode(void);
// Machine diagnostics, from the bridge's poll task while the screen is open: ends a
// laser pulse that has gone on too long.
void z1_diag_tick(void);

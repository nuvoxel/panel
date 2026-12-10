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

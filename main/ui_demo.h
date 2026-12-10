// FillaPanel — UI demo mode (menuconfig → FillaPanel → Screen → UI demo).
// Cycles every screen with made-up machine data so the screens and the halo can
// be checked on the bench without a machine. Off by default.
#pragma once
#include "machine_adapter.h"
void ui_demo_start(const machine_adapter_t *adapter);

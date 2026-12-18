// The CrowPanel 2.13's controls: a three-way dial on the right edge (up, down, press)
// with a button above it (MENU on the board) and one below (EXIT). Pins from Elecrow's
// schematic (CrowPanel ESP32 Display-2.13(E) Inch V1.2: nets IO1_EXIT, IO2_MENU,
// IO4_DOWN, IO5_CONF, IO6_UP, each pulled up, low when pressed) and its 2.13_key
// example. Seen from the front with the dial on the right, MENU is the top button.
#pragma once
#include <stdbool.h>
#include "eink_ui.h"

// Start reading them; each event is handed to on_key (from the keys task).
bool eink_keys_start(void (*on_key)(ui_ev_t ev));

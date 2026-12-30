// FillaPanel — the screens (LVGL). See docs/FILLA-PANEL.md §5.
#pragma once
#include "lvgl.h"
#include "machine_adapter.h"
void ui_start(lv_display_t *disp, const machine_adapter_t *adapter);
void ui_bench(const char *what);     // bench builds only: see ui.c

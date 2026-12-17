// NuVoxel Panel for the ESP32-S3 CYD — screen, touch and backlight.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

lv_display_t *bsp_cyd_start(void);       // LVGL runs from here on; the backlight is still off
void bsp_cyd_backlight(uint8_t pct);     // 0-100
void bsp_cyd_flip(bool flipped);         // landscape, upside down; under the LVGL lock

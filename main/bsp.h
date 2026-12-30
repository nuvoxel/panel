// FillaPanel — board support API (ws43). Adapted from mmkeypad's bsp.h (Apache-2.0).
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
#include "driver/i2c_master.h"

// Shared I2C master bus (GT911 touch; the carrier's Qwiic header is on it too).
i2c_master_bus_handle_t bsp_i2c_bus(void);

// Backlight duty 0..100 %.
void bsp_set_backlight(uint8_t pct);

// Acquire the GPIO39-48 LDO domain (needed by the halo on GPIO48). Idempotent.
void bsp_io_ldo_start(void);

// Bring up DSI panel + GT911 + esp_lvgl_port. Returns the LVGL display. All LVGL
// calls from other tasks must be wrapped in lvgl_port_lock()/lvgl_port_unlock().
lv_display_t *bsp_display_start(void);      // NULL: there is no screen, and no LVGL
bool bsp_has_display(void);
const char *bsp_touch_chip(void);           // "911", "" none; anything else: a screen this cannot drive yet
bool bsp_i2c_there(uint8_t address);        // something answers there on the board's I2C (its Qwiic connector too)

// Redraws since boot: how many, and how long each took from render start to the end
// of the flush (ms). For GET /api/v1/mem ("display"): a slower render shows here.
typedef struct { uint32_t frames, over16ms, over33ms; float avg_ms, max_ms; } bsp_render_stats_t;
void bsp_render_stats(bsp_render_stats_t *out);
#include <stdint.h>
bool bsp_drawing_ok(void);                  // false: the pixel engine stopped once, and the processor draws
const uint8_t *bsp_framebuffer(void);       // what the glass shows: portrait, BGR; NULL without a screen

// 0 landscape, 1 portrait, 2 landscape flipped, 3 portrait flipped. Under the LVGL lock.
void bsp_apply_orientation(uint8_t orient);

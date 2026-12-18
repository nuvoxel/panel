// NuVoxel Relay — what the shared Panel sources ask for and this board does not have:
// a screen's light ring, Ethernet, Bluetooth, PSRAM task stacks and a wired machine.
#include "sdkconfig.h"
#include "relay.h"
#include "halo.h"
#include "eth.h"
#include "lp.h"
#include "gamepad.h"
#include "memstat.h"
#include "psram_task.h"
#include "machine_adapter.h"
#include "fiq_report.h"
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"

void halo_show(halo_pattern_t p, halo_rgb_t a, halo_rgb_t b) { (void)p; (void)a; (void)b; }
void halo_sweep(halo_rgb_t c, uint32_t ms) { (void)c; (void)ms; }

esp_netif_t *eth_netif(void) { return NULL; }

#if !CONFIG_BT_NIMBLE_ENABLED      // a Panel with Bluetooth has the real ones (lp.c)
void lp_info(lp_info_t *out) { memset(out, 0, sizeof(*out)); }
void lp_print_job(const char *job_id)
{
    char b[160];
    snprintf(b, sizeof(b), "{\"jobId\":\"%.60s\",\"status\":\"failed\",\"errorMessage\":\"This " RELAY_PRODUCT " has no label printer of its own\"}", job_id);
    fiq_report_publish("print/status", b, 1, false);
}
#endif
#if CONFIG_FILLA_PANEL_SCREEN_320          // a Panel (cyd/): no light ring, the rest is real
void halo_set_brightness(uint8_t pct) { (void)pct; }
void halo_get(halo_pattern_t *p, halo_rgb_t *a, halo_rgb_t *b, uint8_t *br) { *p = 0; *a = *b = (halo_rgb_t){0}; *br = 0; }
const char *halo_pattern_name(halo_pattern_t p) { (void)p; return "none"; }
#else
void gamepad_info(gamepad_info_t *out) { memset(out, 0, sizeof(*out)); }
bool gamepad_local(void) { return false; }

// No /api/v1/mem here: the marks go to the log, for a test on a board.
void memstat_mark(const char *stage)
{
    ESP_LOGI("mem", "%s: internal %u free, %u largest, %u lowest; psram %u free", stage,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}
#endif

// A Panel with PSRAM (cyd/) has the real one (psram_task.c). A Relay keeps every stack
// internal, PSRAM or not: its tasks open TLS and write flash.
#if !CONFIG_SPIRAM || !CONFIG_FILLA_PANEL_SCREEN_320
BaseType_t psram_task_create(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                             UBaseType_t prio, TaskHandle_t *out, BaseType_t core)
{
    return xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, core);
}
#endif

#if !CONFIG_FILLA_PANEL_SCREEN_320
const machine_adapter_t g_machine_adapter = {
    .id = "relay", .display_name = "Relay", .fiq_protocol = "", .consumable = PM_CONSUMABLE_FILAMENT,
};
#endif

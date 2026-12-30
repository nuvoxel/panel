// NuVoxel Panel — screen and light preferences. See prefs.h.
#include "prefs.h"
#include "main_screen.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "prefs";
#define NS "fp_ui"

const uint16_t PREFS_DIM_AFTER_MIN[PREFS_DIM_AFTER_N] = {0, 1, 5, 15, 30};
const uint8_t  PREFS_IDLE_PCT[PREFS_IDLE_N] = {0, 5, 10, 25};

static SemaphoreHandle_t s_mx;
static prefs_t s_p = {
    .brightness = 80,
    .dim_after = 0,
    .idle_level = 2,
#if CONFIG_FILLA_PANEL_ORIENT_LANDSCAPE_FLIPPED
    .flipped = true,
#else
    .flipped = false,
#endif
    .halo = 60,
};

void prefs_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v;
        if (nvs_get_u8(h, "bright", &v) == ESP_OK && v >= 10 && v <= 100) s_p.brightness = v;
        if (nvs_get_u8(h, "dim_after", &v) == ESP_OK && v < PREFS_DIM_AFTER_N) s_p.dim_after = v;
        if (nvs_get_u8(h, "idle_lvl", &v) == ESP_OK && v < PREFS_IDLE_N) s_p.idle_level = v;
        if (nvs_get_u8(h, "flipped", &v) == ESP_OK) s_p.flipped = v != 0;
        if (nvs_get_u8(h, "halo", &v) == ESP_OK && v <= 100) s_p.halo = v;
        if (nvs_get_u8(h, "main", &v) == ESP_OK && v < MAIN_N) s_p.main_screen = v;
        nvs_close(h);
    }
    ESP_LOGI(TAG, "screen %u%%, dim after %u min to %u%%, %s; halo %u%%", s_p.brightness,
             PREFS_DIM_AFTER_MIN[s_p.dim_after], PREFS_IDLE_PCT[s_p.idle_level],
             s_p.flipped ? "flipped" : "upright", s_p.halo);
}

void prefs_get(prefs_t *out)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_p;
    xSemaphoreGive(s_mx);
}

void prefs_set(const prefs_t *p)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_p = *p;
    xSemaphoreGive(s_mx);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) { ESP_LOGW(TAG, "could not save"); return; }
    nvs_set_u8(h, "bright", p->brightness);
    nvs_set_u8(h, "dim_after", p->dim_after);
    nvs_set_u8(h, "idle_lvl", p->idle_level);
    nvs_set_u8(h, "flipped", p->flipped);
    nvs_set_u8(h, "halo", p->halo);
    nvs_set_u8(h, "main", p->main_screen);
    nvs_commit(h);
    nvs_close(h);
}

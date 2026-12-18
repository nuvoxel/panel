// See shelf_label.h.
#include "shelf_label.h"
#include "sdkconfig.h"
#if CONFIG_NUVOXEL_RELAY_EINK213
#include <stdio.h>
#include <stdlib.h>
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "eink213.h"
#include "fiq_report.h"

static const char *TAG = "shelf";

#define CHECK_MS     (5 * 60 * 1000)     // nuvoxel.com says when to look; this is for a missed word
#define RETRY_MS     (30 * 1000)
#define SETTLE_MS    1500                // several changes at once are one redraw
#define DPI          130                 // 250 dots across 48.6 mm

static TaskHandle_t s_task;
static volatile bool s_screen;

// What is on the screen, kept over a restart so that starting up does not flash it.
static uint32_t shown_load(void)
{
    nvs_handle_t h;
    uint32_t v = 0;
    if (nvs_open("shelf", NVS_READONLY, &h) == ESP_OK) { nvs_get_u32(h, "shown", &v); nvs_close(h); }
    return v;
}

static void shown_save(uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open("shelf", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_u32(h, "shown", v);
    nvs_commit(h);
    nvs_close(h);
}

// Returns how long to wait before looking again.
static int update(uint32_t *shown)
{
    char path[112];
    snprintf(path, sizeof(path), "/api/v1/label/render?kind=shelf&format=raw&width=%d&height=%d&dpi=%d",
             EINK213_W, EINK213_H, DPI);
    uint8_t *bits = malloc(EINK213_BYTES + 1);        // one more, to notice a longer answer
    if (!bits) return RETRY_MS;
    size_t n = 0;
    int wait = CHECK_MS;
    int status = fiq_report_http_get(path, bits, EINK213_BYTES + 1, &n);
    if (status != 200) {
        ESP_LOGW(TAG, "no label (HTTP %d)", status);
        // No answer, or the server is in trouble: soon. Refused: that will not change by itself.
        if (status == 0 || status >= 500) wait = RETRY_MS;
    } else if (n != EINK213_BYTES) {
        // A server without shelf labels answers with a spool label of another size.
        ESP_LOGW(TAG, "a label of %u bytes does not fit this screen", (unsigned)n);
    } else {
        uint32_t crc = esp_rom_crc32_le(0, bits, n);
        if (!crc) crc = 1;                            // 0 is "nothing shown yet"
        if (crc != *shown) {
            if (eink213_show(bits)) {
                *shown = crc;
                shown_save(crc);
                ESP_LOGI(TAG, "label drawn");
            } else {
                *shown = 0;                           // half a picture may be on it
                wait = RETRY_MS;
            }
        }
    }
    free(bits);
    return wait;
}

static void shelf_task(void *arg)
{
    (void)arg;
    s_screen = eink213_init();
    if (!s_screen) { s_task = NULL; vTaskDelete(NULL); return; }
    fiq_report_caps_changed();
    uint32_t shown = shown_load();
    for (;;) {
        // Until it is paired and online there is nothing to ask for; what it last showed stays.
        int wait = fiq_report_registered() && fiq_report_connected() ? update(&shown) : 2000;
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait))) {
            vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));
            ulTaskNotifyTake(pdTRUE, 0);
        }
    }
}

void shelf_label_start(void)
{
    xTaskCreate(shelf_task, "shelf", 8192, NULL, 2, &s_task);
}

void shelf_label_refresh(void)
{
    if (s_task) xTaskNotifyGive(s_task);
}

void shelf_label_caps(cJSON *caps)
{
    if (!s_screen) return;
    cJSON *d = cJSON_AddObjectToObject(caps, "display");
    cJSON_AddBoolToObject(d, "detected", true);
    cJSON_AddStringToObject(d, "kind", "eink");
    cJSON_AddStringToObject(d, "chip", "SSD1680");
    cJSON_AddStringToObject(d, "interface", "SPI");
    cJSON_AddNumberToObject(d, "width", EINK213_W);
    cJSON_AddNumberToObject(d, "height", EINK213_H);
}
#endif

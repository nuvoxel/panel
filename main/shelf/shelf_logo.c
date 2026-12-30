// The logos of the brands on the screen, from nuvoxel.com, ready to draw. On a task of its own, so
// that a slow answer never keeps a tag waiting for its keys. Kept in PSRAM until a restart.
#include "shelf.h"
#include "logo_cache.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fiq_report.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "psram_task.h"

static const char *TAG = "logo";
typedef char brand_t[24];
static QueueHandle_t s_q;
static SemaphoreHandle_t s_mx;                              // for s_c and the pixels in it
static EXT_RAM_BSS_ATTR logo_cache_t s_c;

static uint32_t now_s(void) { return (uint32_t)(esp_timer_get_time() / 1000000); }

static void task(void *arg)
{
    (void)arg;
    static EXT_RAM_BSS_ATTR uint8_t buf[SHELF_LOGO_BYTES + 1];  // one more, to notice a longer answer
    for (brand_t b;;) {
        if (xQueueReceive(s_q, b, portMAX_DELAY) != pdTRUE) continue;
        char path[LOGO_PATH];
        size_t n = 0;
        logo_path(b, SHELF_LOGO_W, SHELF_LOGO_H, path);
        int st = fiq_report_http_get(path, buf, sizeof(buf), &n);
        logo_answer_t a = logo_answer(st, n, SHELF_LOGO_BYTES);
        xSemaphoreTake(s_mx, portMAX_DELAY);
        logo_t *l = logo_find(&s_c, b);                     // still there: one that was asked for is not replaced
        if (l) {
            if (a == LOGO_GOT && !l->px) l->px = heap_caps_malloc(SHELF_LOGO_BYTES, MALLOC_CAP_SPIRAM);
            if (a == LOGO_GOT && l->px) memcpy(l->px, buf, SHELF_LOGO_BYTES);
            else if (a == LOGO_GOT) a = LOGO_NO_ANSWER;
            logo_answered(&s_c, l, a, now_s());
        }
        xSemaphoreGive(s_mx);
        ESP_LOGI(TAG, "%s: %s (HTTP %d)", b, a == LOGO_GOT ? "got it" : a == LOGO_HAS_NONE ? "none" : "no answer", st);
    }
}

uint32_t shelf_logo(const char *brand, bool ask, uint32_t have, uint8_t *px)
{
    if (!s_q) {                                             // the first time: most Panels have no shelf
        if (!ask) return 0;
        if (!s_mx) s_mx = xSemaphoreCreateMutex();
        QueueHandle_t q = xQueueCreate(LOGO_KEPT, sizeof(brand_t));
        if (!s_mx || !q) { if (q) vQueueDelete(q); return 0; }
        s_q = q;
        if (psram_task(task, "shelf_logo", 12288, NULL, 1, NULL) != pdPASS) { s_q = NULL; vQueueDelete(q); return 0; }   // never writes flash
    }
    bool ready = ask && cloud_ready();
    uint32_t now = now_s(), stamp = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    logo_t *l = ask ? logo_use(&s_c, brand, now) : logo_find(&s_c, brand);
    if (l) {
        if (ready && logo_due(l, now)) {
            brand_t b;
            memcpy(b, l->brand, sizeof(b));
            l->asked = xQueueSend(s_q, b, 0) == pdTRUE;
        }
        stamp = l->stamp;
        if (px && stamp && stamp != have) memcpy(px, l->px, SHELF_LOGO_BYTES);
    }
    xSemaphoreGive(s_mx);
    return stamp;
}

// Asks nuvoxel.com which spool a tag could be on, and puts it on one (tag_link.h says when). On a task of
// its own, so that a slow answer never keeps a tag waiting for its keys. Started by the first question.
#include "shelf.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fiq_report.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "psram_task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "tags";
#define ANSWER_MAX (32 * 1024)                              // the largest page nuvoxel.com sends is under this; PSRAM
static QueueHandle_t s_q, s_out;                            // lk_act_t in, lk_answer_t * out

static lk_said_t said_of(int status, const cJSON *o)
{
    const char *e = cJSON_GetStringValue(cJSON_GetObjectItem(o, "error"));
    if (status >= 200 && status < 300) return o ? LA_OK : LA_NO_ANSWER;
    if (e && !strcmp(e, "changing_id")) return LA_CHANGING;
    if (e && !strcmp(e, "no_item")) return LA_NO_ITEM;
    if (e && !strcmp(e, "on_other")) return LA_ON_OTHER;
    return status == 404 || status == 405 ? LA_NOT_YET : LA_NO_ANSWER;
}

static void ask(lk_answer_t *a, uint8_t *buf)
{
    size_t n = 0;
    int st;
    if (a->to.what == LKA_CHOICES) {
        char path[200];                                     // the keys are only letters, digits and "-"
        snprintf(path, sizeof(path), "/api/v1/shelf/tag-choices?uid=%s&board=%08lx&side=%d&from=%u&brand=%s&color=%s", a->to.uid, (unsigned long)a->to.board, a->to.side, a->to.from, a->to.brand, a->to.color);
        st = fiq_report_http_get(path, buf, ANSWER_MAX, &n);
    } else {
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "uid", a->to.uid);
        if (a->to.item[0]) {
            cJSON_AddStringToObject(b, "itemId", a->to.item);
            cJSON_AddBoolToObject(b, "move", a->to.move);
        } else cJSON_AddNullToObject(b, "itemId");
        char *body = cJSON_PrintUnformatted(b);
        cJSON_Delete(b);
        st = body ? fiq_report_http_post("/api/v1/shelf/tags", body, buf, ANSWER_MAX, &n) : 0;
        cJSON_free(body);
    }
    cJSON *o = n && n < ANSWER_MAX ? cJSON_ParseWithLength((char *)buf, n) : NULL;
    a->said = said_of(st, o);
    if (a->to.what == LKA_CHOICES) {
        if (a->said == LA_OK && !page_read(o, &a->page)) a->said = LA_NO_ANSWER;
    } else {
        a->has_item = item_read(cJSON_GetObjectItem(o, "item"), &a->item);
        if (a->said == LA_ON_OTHER && !a->has_item) a->said = LA_NO_ANSWER;
    }
    cJSON_Delete(o);
    ESP_LOGI(TAG, "%s %s: HTTP %d, %d of %d spools", a->to.what == LKA_CHOICES ? "choices for" : a->to.item[0] ? "link" : "take off", a->to.uid, st, a->page.n, a->page.total);
}

static void task(void *arg)
{
    (void)arg;
    for (lk_act_t j;;) {
        if (xQueueReceive(s_q, &j, portMAX_DELAY) != pdTRUE) continue;
        lk_answer_t *a = heap_caps_calloc(1, sizeof(*a), MALLOC_CAP_SPIRAM);
        uint8_t *buf = heap_caps_malloc(ANSWER_MAX, MALLOC_CAP_SPIRAM);
        if (a) { a->to = j; a->said = LA_NO_ANSWER; }
        if (a && buf) ask(a, buf);
        free(buf);
        if (a) xQueueSend(s_out, &a, portMAX_DELAY);         // without one the shelf stops waiting by itself
    }
}

bool tags_ask(const lk_act_t *a)
{
    if (!s_q) {
        QueueHandle_t q = xQueueCreate(4, sizeof(lk_act_t));
        if (!s_out) s_out = xQueueCreate(4, sizeof(lk_answer_t *));
        if (!q || !s_out) { if (q) vQueueDelete(q); return false; }
        s_q = q;
        if (psram_task(task, "shelf_tags", 12288, NULL, 3, NULL) != pdPASS) { s_q = NULL; vQueueDelete(q); return false; }   // never writes flash
    }
    return xQueueSend(s_q, a, 0) == pdTRUE;
}
lk_answer_t *tags_answer(void)
{
    lk_answer_t *a = NULL;
    return s_out && xQueueReceive(s_out, &a, 0) == pdTRUE ? a : NULL;
}

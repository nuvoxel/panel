// Asks nuvoxel.com which spool a tag could be on, and puts it on one (tag_link.h says when). On a task of
// its own, so that a slow answer never keeps a tag waiting for its keys. Started by the first question.
#include "shelf.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fiq_report.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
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
        const bool what = a->to.what == LKA_CONTENTS;
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "uid", a->to.uid);
        if (a->to.use[0]) cJSON_AddStringToObject(b, "for", a->to.use);
        if (a->to.replace) cJSON_AddTrueToObject(b, "replace");
        if (a->to.item[0]) {
            cJSON_AddStringToObject(b, "itemId", a->to.item);
            if (!what) cJSON_AddBoolToObject(b, "move", a->to.move);
        } else cJSON_AddNullToObject(b, "itemId");
        char *body = cJSON_PrintUnformatted(b);
        cJSON_Delete(b);
        st = body ? fiq_report_http_post(what ? "/api/v1/shelf/tags/contents" : "/api/v1/shelf/tags", body, buf, ANSWER_MAX, &n) : 0;
        cJSON_free(body);
    }
    cJSON *o = n && n < ANSWER_MAX ? cJSON_ParseWithLength((char *)buf, n) : NULL;
    a->said = said_of(st, o);
    if (a->to.what == LKA_CHOICES) {
        if (a->said == LA_OK && !page_read(o, &a->page)) a->said = LA_NO_ANSWER;
    } else if (a->to.what == LKA_CONTENTS) {
        if (a->said == LA_OK && !contents_read(o, &a->contents)) a->said = LA_NO_ANSWER;
    } else {
        a->has_item = item_read(cJSON_GetObjectItem(o, "item"), &a->item);
        if (a->said == LA_ON_OTHER && !a->has_item) a->said = LA_NO_ANSWER;
    }
    cJSON_Delete(o);
    ESP_LOGI(TAG, "%s %s: HTTP %d, %d of %d spools", a->to.what == LKA_CHOICES ? "choices for" : a->to.what == LKA_CONTENTS ? "contents for" : a->to.item[0] ? "link" : "take off", a->to.uid, st, a->page.n, a->page.total);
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

// ── putting a spool away ────────────────────────────────────────────────────
// nuvoxel.com knows where it is recorded and what its tags are, and answers as it would say it over MQTT.
static char s_put_said[96];
static volatile uint32_t s_put_ver;
static SemaphoreHandle_t s_put_mx;
static volatile bool s_put_busy;
static void put_say(const char *t)
{
    xSemaphoreTake(s_put_mx, portMAX_DELAY);
    strlcpy(s_put_said, t, sizeof(s_put_said));
    s_put_ver++;
    xSemaphoreGive(s_put_mx);
}
uint32_t shelf_put_version(void) { return s_put_ver; }
void shelf_put_said(char *out, int n)
{
    out[0] = 0;
    if (!s_put_mx) return;
    xSemaphoreTake(s_put_mx, portMAX_DELAY);
    strlcpy(out, s_put_said, (size_t)n);
    xSemaphoreGive(s_put_mx);
}
#define PUT_ANSWER 2048
static void put_task(void *arg)
{
    char *item = arg, t[96];
    size_t n = 0;
    uint8_t *buf = heap_caps_malloc(PUT_ANSWER, MALLOC_CAP_SPIRAM);
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "itemId", item);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    int st = buf && body ? fiq_report_http_post("/api/v1/shelf/put-away", body, buf, PUT_ANSWER, &n) : 0;
    cJSON_free(body);
    cJSON *o = n && n < PUT_ANSWER ? cJSON_ParseWithLength((char *)buf, n) : NULL;
    const char *at = cJSON_GetStringValue(cJSON_GetObjectItem(o, "at")), *why = cJSON_GetStringValue(cJSON_GetObjectItem(o, "error"));
    const cJSON *go = cJSON_GetObjectItem(o, "putAway");
    if (st == 200 && cJSON_IsObject(go)) {
        shelf_message("put-away", go);
        if (at) { snprintf(t, sizeof(t), "Put it in %s. Its light is on", at); put_say(t); }
        else put_say("Put it where the light is on");
    } else put_say(why && *why && st != 404 && st < 500 ? why : st == 404 || st == 405 ? "nuvoxel.com cannot do this yet" : "nuvoxel.com did not answer. Try again");
    cJSON_Delete(o);
    free(buf);
    free(item);
    s_put_busy = false;
    vTaskDelete(NULL);
}
void shelf_put_ask(const char *item)                        // only the screen's task
{
    if (s_put_busy) return;
    if (!s_put_mx) s_put_mx = xSemaphoreCreateMutex();
    char *i = strdup(item);
    if (!i || !s_put_mx) { free(i); return; }
    s_put_busy = true;
    put_say("Asking nuvoxel.com where it goes");
    if (psram_task(put_task, "shelf_put", 10240, i, 3, NULL) != pdPASS) { s_put_busy = false; free(i); put_say("Busy. Try again"); }   // never writes flash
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

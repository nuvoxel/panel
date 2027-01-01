// What the shelf asks nuvoxel.com, as the paired device it is (fiq_report.c). The keys of
// a tag are derived on the server from its UID, used once, and kept nowhere.
#include "shelf.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "fiq_report.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "panel_model.h"
#include "psram_task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "cloud";
typedef struct { uint8_t kind, node, set, slot; uint32_t card; sp_tag_t tag; uint8_t *data; int n; cloud_color_t color; } job_t;
static QueueHandle_t s_jobs, s_results;

bool cloud_ready(void)
{
    if (!fiq_report_connected()) return false;
    panel_model_t *m = panel_model_lock();
    bool paired = !m->fiq_code[0];
    panel_model_unlock();
    return paired;
}

static void hex(const uint8_t *p, int n, char *out) { for (int i = 0; i < n; i++) sprintf(out + i * 2, "%02X", p[i]); out[n * 2] = 0; }

static int nibble(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static cJSON *post(const char *path, const char *body, int *status)
{
    const size_t cap = 24 * 1024;
    uint8_t *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (!buf) return NULL;
    size_t n = 0;
    *status = fiq_report_http_post(path, body, buf, cap - 1, &n);
    cJSON *o = *status >= 200 && *status < 300 && n < cap ? cJSON_ParseWithLength((char *)buf, n) : NULL;
    memset(buf, 0, cap);
    free(buf);
    return o;
}

static void keys(const job_t *j, cloud_result_t *r)
{
    char body[32], u[9];
    int st = 0;
    hex(j->tag.uid, 4, u);
    snprintf(body, sizeof(body), "{\"uid\":\"%s\"}", u);
    cJSON *o = post("/api/v1/tags/keys", body, &st);
    const cJSON *sets = cJSON_GetObjectItem(o, "sets");
    const cJSON *a = cJSON_GetObjectItem(cJSON_IsArray(sets) ? cJSON_GetArrayItem(sets, j->set) : j->set == 0 ? o : NULL, "keyA");
    r->ok = cJSON_GetArraySize(a) == 16;
    for (int s = 0; r->ok && s < 16; s++) {
        const char *h = cJSON_GetStringValue(cJSON_GetArrayItem(a, s));
        if (!h || strlen(h) != 12) { r->ok = false; break; }
        for (int i = 0; i < 6; i++) {
            int hi = nibble(h[i * 2]), lo = nibble(h[i * 2 + 1]);
            if (hi < 0 || lo < 0) r->ok = false;
            r->keys[s * 6 + i] = (uint8_t)(hi << 4 | lo);
        }
    }
    r->more = cJSON_GetArraySize(sets) > j->set + 1;
    if (!r->ok) ESP_LOGW(TAG, "no keys for %s (set %d): HTTP %d", u, j->set, st);
    cJSON_Delete(o);
}

static uint16_t num(const cJSON *o, const char *k, double times)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    double d = cJSON_IsNumber(v) ? v->valuedouble * times + 0.5 : 0;
    return d > 0 && d < 65535 ? (uint16_t)d : 0;
}

static void tag_info(const cJSON *p, spool_info_t *f)
{
    static const char *const month[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    f->nozzle_min = num(p, "nozzleTempMin", 1);
    f->nozzle_max = num(p, "nozzleTempMax", 1);
    f->bed = num(p, "bedTemp", 1);
    f->dry = num(p, "dryingTemp", 1);
    f->dry_hours = num(p, "dryingTime", 1);
    f->grams = num(p, "spoolNetWeight", 1);
    f->meters = num(p, "filamentLengthM", 1);
    f->diameter = num(p, "filamentDiameter", 100);
    const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(p, "brand"));
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItem(p, "format"));
    if (!s && kind && !strcmp(kind, "bambu_mifare")) s = "Bambu Lab";       // only its own spools have these
    if (s) strlcpy(f->brand, s, sizeof(f->brand));
    if ((s = cJSON_GetStringValue(cJSON_GetObjectItem(p, "colorName")))) strlcpy(f->color, s, sizeof(f->color));
    s = cJSON_GetStringValue(cJSON_GetObjectItem(p, "variantId"));
    if (s) strlcpy(f->code, s, sizeof(f->code));
    int y, m, d;                                            // 2024_05_17_10_23
    if ((s = cJSON_GetStringValue(cJSON_GetObjectItem(p, "productionDate"))) && sscanf(s, "%4d%*c%2d%*c%2d", &y, &m, &d) == 3 &&
        y >= 2000 && y < 2100 && m >= 1 && m <= 12 && d >= 1 && d <= 31)
        snprintf(f->made, sizeof(f->made), "%s %d, %d", month[m - 1], d, y);
}

static void scan(const job_t *j, cloud_result_t *r)
{
    const sp_tag_t *t = &j->tag;
    char u[17];
    int st = 0;
    hex(t->uid, t->uid_len, u);
    cJSON *b = cJSON_CreateObject(), *n = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "stationId", fiq_report_hardware_id());
    cJSON_AddStringToObject(b, "firmwareVersion", esp_app_get_description()->version);
    cJSON_AddStringToObject(b, "sku", CONFIG_FILLA_PANEL_FIQ_SKU);
    cJSON_AddItemToObject(b, "nfc", n);
    cJSON_AddBoolToObject(n, "present", t->uid_len > 0);
    if (t->uid_len) {
        cJSON_AddStringToObject(n, "uid", u);
        cJSON_AddNumberToObject(n, "uidLength", t->uid_len);
        cJSON_AddNumberToObject(n, "tagType", t->type);
    }
    if (j->color.have) {
        static const char *const ch[4] = {"r", "g", "b", "ir"};
        cJSON *c = cJSON_AddObjectToObject(b, "color");
        cJSON_AddStringToObject(c, "sensor", "ltr381");
        cJSON_AddNumberToObject(c, "channelCount", 4);
        cJSON *a = cJSON_AddArrayToObject(c, "channels");
        for (int i = 0; i < 4; i++) {
            cJSON_AddItemToArray(a, cJSON_CreateNumber(j->color.light[i]));
            cJSON_AddNumberToObject(c, ch[i], j->color.light[i]);
        }
        if (j->color.white[0]) {
            cJSON *w = cJSON_AddObjectToObject(c, "white");
            for (int i = 0; i < 3; i++) cJSON_AddNumberToObject(w, ch[i], j->color.white[i]);
        }
    }
    if (j->n > 0) {
        char *h = malloc((size_t)j->n * 2 + 1);
        if (h) { hex(j->data, j->n, h); cJSON_AddStringToObject(n, "rawData", h); free(h); }
        if (t->type == SP_TAG_MIFARE_CLASSIC) {
            cJSON_AddNumberToObject(n, "sectorsRead", t->units);
            cJSON_AddNumberToObject(n, "sectorOk", t->ok);
        } else cJSON_AddNumberToObject(n, "pagesRead", t->units);
    }
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    cJSON *o = body ? post("/api/v1/scan", body, &st) : NULL;
    cJSON_free(body);
    r->ok = o != NULL;
    const char *s;
    if ((s = cJSON_GetStringValue(cJSON_GetObjectItem(o, "itemName")))) text_copy(r->name, sizeof(r->name), s);
    if ((s = cJSON_GetStringValue(cJSON_GetObjectItem(o, "material")))) strlcpy(r->material, s, sizeof(r->material));
    if ((s = cJSON_GetStringValue(cJSON_GetObjectItem(o, "colorHex")))) {
        if (*s == '#') s++;
        bool good = strlen(s) >= 6;
        for (int i = 0; good && i < 6; i++) good = nibble(s[i]) >= 0;
        if (good) {
            r->has_color = true;
            r->r = (uint8_t)(nibble(s[0]) << 4 | nibble(s[1]));
            r->g = (uint8_t)(nibble(s[2]) << 4 | nibble(s[3]));
            r->b = (uint8_t)(nibble(s[4]) << 4 | nibble(s[5]));
        }
    }
    const cJSON *parsed = cJSON_GetObjectItem(o, "nfcParsedData");
    tag_info(parsed, &r->info);
    r->use = tag_use(o);
    spool_item_t *on = heap_caps_malloc(sizeof(*on), MALLOC_CAP_SPIRAM);
    if (on && r->use == TU_LINKED && item_read(cJSON_GetObjectItem(o, "item"), on)) {
        const char *m = cJSON_GetStringValue(cJSON_GetObjectItem(parsed, "material"));
        strlcpy(r->item, on->id, sizeof(r->item));
        r->core = on->core;
        r->full = on->full;
        r->net = on->net;
        r->presumed = on->presumed;
        r->measured = on->measured;
        if (on->percent >= 0) { r->has_left = true; r->left = (uint8_t)on->percent; }
        item_info(on, m ? m : "", &r->info);
        if (!r->name[0]) strlcpy(r->name, on->name, sizeof(r->name));
        if (!r->material[0]) strlcpy(r->material, on->material, sizeof(r->material));
        if (!r->has_color && on->has_color) { r->has_color = true; r->r = on->r; r->g = on->g; r->b = on->b; }
    }
    free(on);
    // What the catalog calls them, for a tag that does not say.
    if (!r->info.brand[0] && (s = cJSON_GetStringValue(cJSON_GetObjectItem(o, "brand")))) strlcpy(r->info.brand, s, sizeof(r->info.brand));
    if (!r->info.color[0] && (s = cJSON_GetStringValue(cJSON_GetObjectItem(o, "colorName")))) strlcpy(r->info.color, s, sizeof(r->info.color));
    if (r->has_color) clear_color(r->info.color, &r->r, &r->g, &r->b);
    if (r->ok) ESP_LOGI(TAG, "%s: %s %s", u[0] ? u : "no tag", r->material, r->name);
    else ESP_LOGW(TAG, "scan of %s: HTTP %d", u, st);
    cJSON_Delete(o);
}

static void task(void *arg)
{
    (void)arg;
    for (job_t j;;) {
        if (xQueueReceive(s_jobs, &j, portMAX_DELAY) != pdTRUE) continue;
        cloud_result_t r = {.kind = j.kind, .node = j.node, .len = j.tag.uid_len, .card = j.card, .slot = j.slot};
        memcpy(r.uid, j.tag.uid, 8);
        if (j.kind == CR_KEYS) keys(&j, &r);
        else scan(&j, &r);
        free(j.data);
        xQueueSend(s_results, &r, portMAX_DELAY);
        memset(&r, 0, sizeof(r));
    }
}

void cloud_start(void)
{
    s_jobs = xQueueCreate(SLOTS_MAX, sizeof(job_t));
    s_results = xQueueCreate(8, sizeof(cloud_result_t));
    psram_task(task, "shelf_cloud", 12288, NULL, 3, NULL);      // never writes flash
}

bool cloud_ask_keys(uint8_t node, const uint8_t uid[4], uint8_t set)
{
    job_t j = {.kind = CR_KEYS, .node = node, .set = set, .tag.uid_len = 4};
    memcpy(j.tag.uid, uid, 4);
    return xQueueSendToFront(s_jobs, &j, 0) == pdTRUE;          // a card is waiting for these
}

bool cloud_ask_scan(const sp_tag_t *t, const uint8_t *data, int n, const cloud_color_t *color, uint32_t card, uint8_t slot)
{
    job_t j = {.kind = CR_SCAN, .n = n, .card = card, .slot = slot};
    if (t) j.tag = *t;
    if (color) j.color = *color;
    if (n > 0) {
        if (!(j.data = malloc((size_t)n))) return false;
        memcpy(j.data, data, (size_t)n);
    }
    if (xQueueSend(s_jobs, &j, 0) == pdTRUE) return true;
    free(j.data);
    return false;
}

bool cloud_result(cloud_result_t *out) { return xQueueReceive(s_results, out, 0) == pdTRUE; }

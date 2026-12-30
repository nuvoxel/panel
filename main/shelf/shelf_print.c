// A label for the spool in a slot, on any of the owner's label printers: this Panel's own,
// or one another Panel or a Scan is connected to. nuvoxel.com knows them all, draws the label
// in the owner's template and gives it to whichever device reaches the printer (which may be
// this one). Needs nuvoxel.com, as drawing a label always did.
#include "shelf.h"
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "../fiq_report.h"
#include "../psram_task.h"

typedef struct { bool print; char printer[40]; char *label; } job_t;
static QueueHandle_t s_q;
static SemaphoreHandle_t s_mx;
static EXT_RAM_BSS_ATTR shelf_printer_t s_list[SHELF_PRINTERS];
static int s_n = -1;
static char s_said[96];
static volatile uint32_t s_ver;

static void say(const char *t)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_said, t, sizeof(s_said));
    s_ver++;
    xSemaphoreGive(s_mx);
}
uint32_t shelf_print_version(void) { return s_ver; }
void shelf_print_said(char *out, int n)
{
    if (!s_mx) { out[0] = 0; return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(out, s_said, (size_t)n);
    xSemaphoreGive(s_mx);
}
int shelf_printers(shelf_printer_t *out)
{
    if (!s_mx) return -1;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = s_n;
    if (n > 0) memcpy(out, s_list, sizeof(*out) * (size_t)n);
    xSemaphoreGive(s_mx);
    return n;
}

static EXT_RAM_BSS_ATTR uint8_t s_buf[8192];
static cJSON *answer(size_t n) { return n < sizeof(s_buf) ? cJSON_ParseWithLength((char *)s_buf, n) : NULL; }
static const char *str(const cJSON *o, const char *k) { const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(o, k)); return s ? s : ""; }

static void list(void)
{
    size_t n = 0;
    int st = fiq_report_http_get("/api/v1/print/printers", s_buf, sizeof(s_buf), &n);
    cJSON *o = st == 200 ? answer(n) : NULL, *p;
    const cJSON *a = cJSON_GetObjectItem(o, "printers");
    if (!cJSON_IsArray(a)) {
        say(st == 404 ? "nuvoxel.com cannot do this yet" : "nuvoxel.com did not answer. Try again");
        cJSON_Delete(o);
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_n = 0;
    cJSON_ArrayForEach(p, a) {
        if (s_n == SHELF_PRINTERS) break;
        shelf_printer_t *q = &s_list[s_n];
        if (!str(p, "id")[0] || strlen(str(p, "id")) >= sizeof(q->id)) continue;
        strlcpy(q->id, str(p, "id"), sizeof(q->id));
        strlcpy(q->name, str(p, "name"), sizeof(q->name));
        strlcpy(q->detail, str(p, "detail"), sizeof(q->detail));
        q->ready = cJSON_IsTrue(cJSON_GetObjectItem(p, "ready"));
        s_n++;
    }
    s_said[0] = 0;
    s_ver++;
    xSemaphoreGive(s_mx);
    cJSON_Delete(o);
}

static void print(const job_t *j)
{
    char path[96], id[40], why[96];
    size_t n = 0;
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "printerId", j->printer);
    cJSON_AddItemToObject(b, "label", cJSON_Parse(j->label));
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    int st = body ? fiq_report_http_post("/api/v1/print/jobs", body, s_buf, sizeof(s_buf), &n) : 0;
    cJSON_free(body);
    cJSON *o = answer(n);
    strlcpy(id, str(o, "jobId"), sizeof(id));
    strlcpy(why, str(o, "error"), sizeof(why));
    cJSON_Delete(o);
    if (st != 200 || !id[0]) { say(why[0] ? why : "nuvoxel.com did not answer. Try again"); return; }
    snprintf(path, sizeof(path), "/api/v1/print/jobs?id=%s", id);
    for (int i = 0; i < 20; i++) {                             // about 40 s: a sleeping printer has to wake
        vTaskDelay(pdMS_TO_TICKS(2000));
        if (fiq_report_http_get(path, s_buf, sizeof(s_buf), &n) != 200 || !(o = answer(n))) continue;
        bool done = !strcmp(str(o, "status"), "done"), failed = !strcmp(str(o, "status"), "failed");
        if (done) say("Label printed");
        if (failed) say(str(o, "error")[0] ? str(o, "error") : "The label did not print");
        cJSON_Delete(o);
        if (done || failed) return;
    }
    say("Sent. The printer has not said that it printed");
}

static void task(void *arg)
{
    (void)arg;
    for (job_t j;;) {
        if (xQueueReceive(s_q, &j, portMAX_DELAY) != pdTRUE) continue;
        if (j.print) print(&j); else list();
        cJSON_free(j.label);
    }
}

static bool ask(job_t *j)
{
    if (!s_q) {                                                // the first time: most Panels never print from here
        s_mx = xSemaphoreCreateMutex();
        s_q = xQueueCreate(4, sizeof(job_t));
        psram_task(task, "shelf_print", 12288, NULL, 3, NULL); // never writes flash
    }
    return xQueueSend(s_q, j, 0) == pdTRUE;
}
void shelf_printers_ask(void) { job_t j = {0}; if (ask(&j)) say("Looking for your label printers"); }

void shelf_print(const shelf_slot_t *s, const char *printer)
{
    char t[16];
    job_t j = {.print = true};
    cJSON *l = cJSON_CreateObject();
#define TEXT(k, v) do { if ((v)[0]) cJSON_AddStringToObject(l, k, v); } while (0)
#define NUM(k, v) do { if (v) cJSON_AddNumberToObject(l, k, v); } while (0)
    TEXT("material", s->material[0] ? s->material : s->name);
    TEXT("brand", s->info.brand);
    TEXT("productName", s->name);
    TEXT("colorName", s->info.color);
    TEXT("location", s->label);
    snprintf(t, sizeof(t), "#%02X%02X%02X", s->r, s->g, s->b);
    if (s->has_color) TEXT("colorHex", t);
    NUM("nozzleTempMin", s->info.nozzle_min);
    NUM("nozzleTempMax", s->info.nozzle_max);
    NUM("bedTemp", s->info.bed);
    snprintf(t, sizeof(t), "%dg", s->info.grams);
    if (s->info.grams) TEXT("weight", t);
#undef TEXT
#undef NUM
    j.label = cJSON_PrintUnformatted(l);
    cJSON_Delete(l);
    strlcpy(j.printer, printer, sizeof(j.printer));
    if (j.label && ask(&j)) say("Printing the label");
    else { cJSON_free(j.label); say("Still printing. Try again in a moment"); }
}

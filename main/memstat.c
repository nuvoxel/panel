// FillaPanel — where the panel's RAM goes. See memstat.h.
#include "memstat.h"
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_private/freertos_debug.h"
#include "sdkconfig.h"
#include "bsp.h"
#if CONFIG_FILLA_PANEL_MEM_TRACE
#include "esp_heap_trace.h"
#endif

static const char *TAG = "mem";

// ── boot marks ───────────────────────────────────────────────────────────────
#define MAX_MARKS 24
typedef struct {
    const char *stage;
    uint32_t ms;
    uint32_t internal, largest, dma, psram;
} mark_t;
static mark_t s_marks[MAX_MARKS];
static int s_nmarks;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

void memstat_mark(const char *stage)
{
    mark_t m = {
        .stage = stage,
        .ms = (uint32_t)(esp_timer_get_time() / 1000),
        .internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
        .largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        .dma = heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
        .psram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
    };
    taskENTER_CRITICAL(&s_mux);
    if (s_nmarks < MAX_MARKS) s_marks[s_nmarks++] = m;
    taskEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "%s: internal %u free, %u largest, dma %u, psram %u", stage,
             (unsigned)m.internal, (unsigned)m.largest, (unsigned)m.dma, (unsigned)m.psram);
}

// ── report ───────────────────────────────────────────────────────────────────
static const char *where(const void *p)
{
    if (!p) return "?";
    if (esp_ptr_external_ram(p)) return "psram";
    if (esp_ptr_internal(p)) return "internal";
    return "other";
}

static void add_caps(cJSON *o, const char *name, uint32_t caps)
{
    multi_heap_info_t i;
    heap_caps_get_info(&i, caps);
    cJSON *h = cJSON_AddObjectToObject(o, name);
    cJSON_AddNumberToObject(h, "total", heap_caps_get_total_size(caps));
    cJSON_AddNumberToObject(h, "free", i.total_free_bytes);
    cJSON_AddNumberToObject(h, "largest", i.largest_free_block);
    cJSON_AddNumberToObject(h, "minEver", i.minimum_free_bytes);
    cJSON_AddNumberToObject(h, "used", i.total_allocated_bytes);
    cJSON_AddNumberToObject(h, "usedBlocks", i.allocated_blocks);
}

// Internal heap regions, walked: what each one holds and how it is used.
#define MAX_REGIONS 12
typedef struct { intptr_t start, end; uint32_t used, free, used_blocks, small; } region_t;
typedef struct { region_t r[MAX_REGIONS]; int n; } regions_t;

static bool walk_cb(walker_heap_into_t h, walker_block_info_t b, void *user)
{
    regions_t *rs = user;
    region_t *r = NULL;
    for (int i = 0; i < rs->n; i++) if (rs->r[i].start == h.start) { r = &rs->r[i]; break; }
    if (!r) {
        if (rs->n >= MAX_REGIONS) return false;
        r = &rs->r[rs->n++];
        r->start = h.start; r->end = h.end;
    }
    if (b.used) { r->used += b.size; r->used_blocks++; if (b.size <= 256) r->small += b.size; }
    else r->free += b.size;
    return true;
}

cJSON *memstat_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *hp = cJSON_AddObjectToObject(o, "heap");
    add_caps(hp, "internal", MALLOC_CAP_INTERNAL);
    add_caps(hp, "dma", MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    add_caps(hp, "psram", MALLOC_CAP_SPIRAM);

    regions_t *rs = heap_caps_calloc(1, sizeof(*rs), MALLOC_CAP_SPIRAM);
    if (rs) {
        heap_caps_walk(MALLOC_CAP_INTERNAL, walk_cb, rs);
        cJSON *ra = cJSON_AddArrayToObject(o, "internalRegions");
        for (int i = 0; i < rs->n; i++) {
            cJSON *r = cJSON_CreateObject();
            char a[24];
            snprintf(a, sizeof(a), "0x%08x-0x%08x", (unsigned)rs->r[i].start, (unsigned)rs->r[i].end);
            cJSON_AddStringToObject(r, "range", a);
            cJSON_AddBoolToObject(r, "dma", esp_ptr_dma_capable((void *)rs->r[i].start));
            cJSON_AddNumberToObject(r, "used", rs->r[i].used);
            cJSON_AddNumberToObject(r, "free", rs->r[i].free);
            cJSON_AddNumberToObject(r, "usedBlocks", rs->r[i].used_blocks);
            cJSON_AddNumberToObject(r, "usedInBlocksUpTo256", rs->r[i].small);
            cJSON_AddItemToArray(ra, r);
        }
        heap_caps_free(rs);
    }

    bsp_render_stats_t rs_;
    bsp_render_stats(&rs_);
    cJSON *dp = cJSON_AddObjectToObject(o, "display");
    cJSON_AddNumberToObject(dp, "frames", rs_.frames);
    cJSON_AddNumberToObject(dp, "avgMs", rs_.avg_ms);
    cJSON_AddBoolToObject(dp, "engineOk", bsp_drawing_ok());
    cJSON_AddNumberToObject(dp, "maxMs", rs_.max_ms);
    cJSON_AddNumberToObject(dp, "over16ms", rs_.over16ms);
    cJSON_AddNumberToObject(dp, "over33ms", rs_.over33ms);

    cJSON *ma = cJSON_AddArrayToObject(o, "marks");
    mark_t marks[MAX_MARKS];
    int n;
    taskENTER_CRITICAL(&s_mux);
    n = s_nmarks;
    memcpy(marks, s_marks, sizeof(marks));
    taskEXIT_CRITICAL(&s_mux);
    for (int i = 0; i < n; i++) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "stage", marks[i].stage);
        cJSON_AddNumberToObject(m, "ms", marks[i].ms);
        cJSON_AddNumberToObject(m, "internal", marks[i].internal);
        cJSON_AddNumberToObject(m, "internalLargest", marks[i].largest);
        cJSON_AddNumberToObject(m, "dma", marks[i].dma);
        cJSON_AddNumberToObject(m, "psram", marks[i].psram);
        cJSON_AddItemToArray(ma, m);
    }

    // Tasks: stack size, the least ever free, and where the stack lives.
    UBaseType_t cap = uxTaskGetNumberOfTasks() + 4;
    TaskSnapshot_t *snap = heap_caps_calloc(cap, sizeof(*snap), MALLOC_CAP_SPIRAM);
    if (snap) {
        UBaseType_t tcb_sz = 0;
        UBaseType_t nt = uxTaskGetSnapshotAll(snap, cap, &tcb_sz);
        cJSON *ta = cJSON_AddArrayToObject(o, "tasks");
        uint32_t tot_int = 0, tot_ext = 0;
        for (UBaseType_t i = 0; i < nt; i++) {
            TaskHandle_t t = (TaskHandle_t)snap[i].pxTCB;
            uint8_t *base = pxTaskGetStackStart(t);
            uint32_t size = (base && snap[i].pxEndOfStack) ? (uint32_t)((uint8_t *)snap[i].pxEndOfStack - base) + 4 : 0;
            cJSON *e = cJSON_CreateObject();
            cJSON_AddStringToObject(e, "name", pcTaskGetName(t));
            cJSON_AddNumberToObject(e, "prio", uxTaskPriorityGet(t));
            cJSON_AddNumberToObject(e, "core", xTaskGetCoreID(t) == tskNO_AFFINITY ? -1 : (int)xTaskGetCoreID(t));
            cJSON_AddNumberToObject(e, "stack", size);
            cJSON_AddNumberToObject(e, "minFree", uxTaskGetStackHighWaterMark(t));
            cJSON_AddStringToObject(e, "stackIn", where(base));
            cJSON_AddStringToObject(e, "tcbIn", where(t));
            cJSON_AddItemToArray(ta, e);
            if (esp_ptr_external_ram(base)) tot_ext += size; else tot_int += size;
        }
        cJSON_AddNumberToObject(o, "stacksInternal", tot_int);
        cJSON_AddNumberToObject(o, "stacksPsram", tot_ext);
        heap_caps_free(snap);
    }
    return o;
}

// ── allocation trace (bench builds only) ─────────────────────────────────────
#if CONFIG_FILLA_PANEL_MEM_TRACE
#define TRACE_RECORDS 16000
static heap_trace_record_t *s_records;

void memstat_trace_start(void)
{
    s_records = heap_caps_calloc(TRACE_RECORDS, sizeof(heap_trace_record_t), MALLOC_CAP_SPIRAM);
    if (!s_records || heap_trace_init_standalone(s_records, TRACE_RECORDS) != ESP_OK ||
        heap_trace_start(HEAP_TRACE_LEAKS) != ESP_OK) {
        ESP_LOGE(TAG, "allocation trace did not start");
        return;
    }
    ESP_LOGW(TAG, "allocation trace on (%d records in PSRAM): bench build", TRACE_RECORDS);
}

esp_err_t memstat_trace_send(httpd_req_t *req)
{
    heap_trace_summary_t sum = {0};
    heap_trace_summary(&sum);
    char line[64 + CONFIG_HEAP_TRACING_STACK_DEPTH * 12];
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    int l = snprintf(line, sizeof(line), "# count %u capacity %u overflowed %u allocs %u frees %u\n",
                     (unsigned)sum.count, (unsigned)sum.capacity, (unsigned)sum.has_overflowed,
                     (unsigned)sum.total_allocations, (unsigned)sum.total_frees);
    httpd_resp_send_chunk(req, line, l);
    size_t n = heap_trace_get_count();
    for (size_t i = 0; i < n; i++) {
        heap_trace_record_t r;
        if (heap_trace_get(i, &r) != ESP_OK || !r.address || r.freed) continue;
        l = snprintf(line, sizeof(line), "%08x %u %s", (unsigned)(uintptr_t)r.address, (unsigned)r.size,
                     esp_ptr_external_ram(r.address) ? "P" : (esp_ptr_dma_capable(r.address) ? "D" : "I"));
        for (int d = 0; d < CONFIG_HEAP_TRACING_STACK_DEPTH && r.alloced_by[d]; d++)
            l += snprintf(line + l, sizeof(line) - l, " %08x", (unsigned)(uintptr_t)r.alloced_by[d]);
        line[l++] = '\n';
        if (httpd_resp_send_chunk(req, line, l) != ESP_OK) return ESP_FAIL;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}
#else
void memstat_trace_start(void) {}

esp_err_t memstat_trace_send(httpd_req_t *req)
{
    httpd_resp_set_status(req, "404 Not Found");
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, "allocation trace not built in (CONFIG_FILLA_PANEL_MEM_TRACE)\n");
}
#endif

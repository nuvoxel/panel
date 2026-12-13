// FillaPanel — task stacks in PSRAM. See psram_task.h.
#include "psram_task.h"
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "psram_task";

// Tasks created inside ESP-IDF components that are safe with a PSRAM stack: none of
// them maps flash (no OTA, no esp_partition_mmap). Checked against IDF v5.5 and
// esp_hosted 2.12; a name that is not here keeps an internal stack.
static const char *const k_idf_tasks[] = {
    "mqtt_task",                     // esp-mqtt (nuvoxel.com, each Bambu printer)
    "nimble_host",                   // NimBLE host (gamepad, label printer)
    "tiT",                           // lwIP TCP/IP
    "emac_rx",                       // Ethernet RX
    "sys_evt",                       // default event loop
    "console_repl",                  // serial console (update/reboot only set flags or spawn)
    "sdio_read", "sdio_write", "sdio_process_rx", "sdio_rx_buf", "rpc_rx", "rpc_tx",   // esp_hosted (C6)
};

// Every task whose stack and TCB were allocated here, so vTaskDelete() can free them.
#define MAX_TASKS 48
static TaskHandle_t s_tasks[MAX_TASKS];
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static bool track(TaskHandle_t t)
{
    bool ok = false;
    taskENTER_CRITICAL(&s_mux);
    for (int i = 0; i < MAX_TASKS && !ok; i++) if (!s_tasks[i]) { s_tasks[i] = t; ok = true; }
    taskEXIT_CRITICAL(&s_mux);
    return ok;
}

static bool untrack(TaskHandle_t t)
{
    bool found = false;
    taskENTER_CRITICAL(&s_mux);
    for (int i = 0; i < MAX_TASKS && !found; i++) if (s_tasks[i] == t) { s_tasks[i] = NULL; found = true; }
    taskEXIT_CRITICAL(&s_mux);
    return found;
}

// The new task waits here until it is tracked, so even one that ends at once is
// freed through vTaskDeleteWithCaps rather than leaking a static stack and TCB.
typedef struct { TaskFunction_t fn; void *arg; volatile bool go; } start_t;

static void trampoline(void *p)
{
    start_t *s = p;
    while (!s->go) vTaskDelay(1);
    TaskFunction_t fn = s->fn;
    void *arg = s->arg;
    heap_caps_free(s);
    fn(arg);
    vTaskDelete(NULL);   // a FreeRTOS task must not return
}

BaseType_t __real_xTaskCreatePinnedToCore(TaskFunction_t fn, const char *const name, const uint32_t stack,
                                          void *const arg, UBaseType_t prio, TaskHandle_t *const out,
                                          const BaseType_t core);
void __real_vTaskDelete(TaskHandle_t t);

static bool create_ext(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                       UBaseType_t prio, TaskHandle_t *out, BaseType_t core)
{
    start_t *s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
    if (!s) return false;
    s->fn = fn;
    s->arg = arg;
    TaskHandle_t t = NULL;
    if (xTaskCreatePinnedToCoreWithCaps(trampoline, name, stack, s, prio, &t, core,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        heap_caps_free(s);
        return false;
    }
    if (!track(t)) ESP_LOGW(TAG, "%s: table full, its stack leaks if it is ever deleted", name);
    if (out) *out = t;
    s->go = true;
    return true;
}

BaseType_t psram_task_create(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                             UBaseType_t prio, TaskHandle_t *out, BaseType_t core)
{
    if (create_ext(fn, name, stack, arg, prio, out, core)) return pdPASS;
    ESP_LOGW(TAG, "%s: no PSRAM for its %u-byte stack, using internal RAM", name, (unsigned)stack);
    return __real_xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, core);
}

// ── link-time wraps (-Wl,--wrap=...) ─────────────────────────────────────────
BaseType_t __wrap_xTaskCreatePinnedToCore(TaskFunction_t fn, const char *const name, const uint32_t stack,
                                          void *const arg, UBaseType_t prio, TaskHandle_t *const out,
                                          const BaseType_t core)
{
    if (name) {
        for (size_t i = 0; i < sizeof(k_idf_tasks) / sizeof(k_idf_tasks[0]); i++) {
            if (!strcmp(name, k_idf_tasks[i])) {
                if (create_ext(fn, name, stack, arg, prio, out, core)) return pdPASS;
                break;
            }
        }
    }
    return __real_xTaskCreatePinnedToCore(fn, name, stack, arg, prio, out, core);
}

void __wrap_vTaskDelete(TaskHandle_t t)
{
    TaskHandle_t h = t ? t : xTaskGetCurrentTaskHandle();
    // untrack first: vTaskDeleteWithCaps itself ends in vTaskDelete(h), which must go straight through.
    if (untrack(h)) vTaskDeleteWithCaps(h);
    else __real_vTaskDelete(t);
}

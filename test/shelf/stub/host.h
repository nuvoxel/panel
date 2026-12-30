// Just enough of ESP-IDF for shelf_core.c on a computer. Time is made up: it moves when
// something waits.
#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
extern int64_t g_us;
static inline int64_t esp_timer_get_time(void) { return g_us; }
#define ESP_OK 0
typedef int esp_err_t;
#define ESP_ERROR_CHECK(x) (void)(x)
#define ESP_LOGI(t, f, ...) do { if (getenv("V")) printf("%6lld " f "\n", (long long)g_us / 1000, ##__VA_ARGS__); } while (0)
#define ESP_LOGW ESP_LOGI
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_calloc(n, s, c) calloc(n, s)
#define heap_caps_malloc(n, c) malloc(n)
#define pdTRUE 1
#define pdMS_TO_TICKS(x) (x)
#define portMAX_DELAY 0
typedef void *SemaphoreHandle_t;
#define xSemaphoreCreateMutex() ((void *)1)
#define xSemaphoreTake(m, t) (void)(m)
#define xSemaphoreGive(m) (void)(m)
#define vTaskDelay(t) (g_us += (t) * 1000)
#define xTaskCreatePinnedToCore(...) (void)task
typedef struct { size_t sz; int n; char d[16][64]; } q_t, *QueueHandle_t;
static inline QueueHandle_t xQueueCreate(int n, size_t s) { (void)n; q_t *q = calloc(1, sizeof(*q)); assert(s <= 64); q->sz = s; return q; }
static inline int xQueueSend(QueueHandle_t q, const void *p, int t) { (void)t; if (q->n == 16) return 0; memcpy(q->d[q->n++], p, q->sz); return 1; }
static inline int xQueueReceive(QueueHandle_t q, void *p, int t) { (void)t; if (!q->n) return 0; memcpy(p, q->d[0], q->sz); memmove(q->d, q->d + 1, sizeof(q->d) - 64); q->n--; return 1; }
typedef int nvs_handle_t;
#define NVS_READWRITE 0
#define nvs_open(a, b, c) (*(c) = 1, ESP_OK)
#define nvs_commit(h) ESP_OK
int nvs_get_blob(nvs_handle_t h, const char *k, void *d, size_t *n);
int nvs_set_blob(nvs_handle_t h, const char *k, const void *d, size_t n);
static inline int nvs_set_u8(nvs_handle_t h, const char *k, uint8_t v) { return nvs_set_blob(h, k, &v, 1); }
static inline int nvs_get_u8(nvs_handle_t h, const char *k, uint8_t *v) { size_t n = 1; return nvs_get_blob(h, k, v, &n); }
enum { PM_LINK_DOWN, PM_LINK_UP, PM_IDLE };
typedef struct { int link, state; } panel_model_t;
static inline panel_model_t *panel_model_lock(void) { static panel_model_t m; return &m; }
static inline void panel_model_unlock(void) {}
static inline void panel_model_mark_status(panel_model_t *m) { (void)m; }

// NuVoxel Panel — the Spoolman relay. See spoolman.h.
#include "spoolman.h"
#include "spoolman_rules.h"
#include "fiq_report.h"
#include "psram_task.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static const char *TAG = "spoolman";

// The broker takes 64 KB; a device without PSRAM has no room for that.
#define ANSWER_PSRAM (48 * 1024)
#define ANSWER_SMALL (20 * 1024)
#define HEAD         160            // room before the body for {"id","status","total","body":
#define TIMEOUT_MS   8000

typedef struct {
    char id[41], method[8], path[208];
    sm_addr_t at;
    char *body;                     // ours to free
} sm_job_t;

static QueueHandle_t s_q;

static void fail(const char *id, const char *error)
{
    char b[96];
    snprintf(b, sizeof(b), "{\"id\":\"%s\",\"error\":\"%s\"}", id, error);
    fiq_report_publish("spoolman/response", b, 1, false);
}

void spoolman_request(const cJSON *o)
{
    const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(o, "id"));
    const char *url = cJSON_GetStringValue(cJSON_GetObjectItem(o, "url"));
    const char *method = cJSON_GetStringValue(cJSON_GetObjectItem(o, "method"));
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItem(o, "path"));
    const cJSON *body = cJSON_GetObjectItem(o, "body");
    if (!s_q || !sm_id_ok(id)) return;
    sm_job_t *j = calloc(1, sizeof(*j));
    if (!j) { fail(id, "no_memory"); return; }
    strlcpy(j->id, id, sizeof(j->id));
    if (!sm_allowed(method, path) || !sm_parse_addr(url, &j->at) || (body && !cJSON_IsObject(body))) {
        ESP_LOGW(TAG, "refused a request that is not part of a sync");
        fail(id, "bad_request");
        free(j);
        return;
    }
    strlcpy(j->method, method, sizeof(j->method));
    strlcpy(j->path, path, sizeof(j->path));
    if (body) j->body = cJSON_PrintUnformatted(body);
    if (xQueueSend(s_q, &j, 0) != pdTRUE) {
        fail(id, "busy");
        cJSON_free(j->body);
        free(j);
    }
}

// The address to connect to, checked after the name is looked up, so a name cannot
// point the relay anywhere but this network.
static const char *lookup(const char *host, char ip[16])
{
    struct addrinfo hint = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *r = NULL;
    if (getaddrinfo(host, NULL, &hint, &r) != 0 || !r) return "not_found";
    struct in_addr a = ((struct sockaddr_in *)r->ai_addr)->sin_addr;
    freeaddrinfo(r);
    if (!sm_private_ip(ntohl(a.s_addr))) return "not_local";
    inet_ntoa_r(a, ip, 16);
    return NULL;
}

static esp_err_t on_header(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER && !strcasecmp(e->header_key, "x-total-count"))
        *(int *)e->user_data = atoi(e->header_value);
    return ESP_OK;
}

static const char *run(const sm_job_t *j, char *buf, size_t cap)
{
    char ip[16], url[64 + 64 + 208 + 40], host[72];
    const char *err = lookup(j->at.host, ip);
    if (err) return err;
    snprintf(url, sizeof(url), "http://%s:%d%s/api/v1%s", ip, j->at.port, j->at.base, j->path);
    snprintf(host, sizeof(host), "%s:%d", j->at.host, j->at.port);
    int total = -1;
    esp_http_client_config_t cfg = {
        .url = url, .timeout_ms = TIMEOUT_MS, .disable_auto_redirect = true,
        .event_handler = on_header, .user_data = &total, .buffer_size = 2048, .buffer_size_tx = 1024,
        .method = !strcmp(j->method, "GET") ? HTTP_METHOD_GET : !strcmp(j->method, "POST") ? HTTP_METHOD_POST : HTTP_METHOD_PATCH,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return "no_memory";
    esp_http_client_set_header(c, "Host", host);
    esp_http_client_set_header(c, "Accept", "application/json");
    if (j->body) esp_http_client_set_header(c, "Content-Type", "application/json");
    int len = j->body ? (int)strlen(j->body) : 0;
    size_t got = 0;
    int status = 0;
    err = "no_answer";
    if (esp_http_client_open(c, len) == ESP_OK && (!len || esp_http_client_write(c, j->body, len) == len) &&
        esp_http_client_fetch_headers(c) >= 0) {
        status = esp_http_client_get_status_code(c);
        char *body = buf + HEAD;
        size_t max = cap - HEAD - 2;                 // the closing } and a 0
        int r = 0;
        while (got < max && (r = esp_http_client_read(c, body + got, max - got)) > 0) got += (size_t)r;
        if (got >= max) err = "too_large";
        else if (r < 0 || !esp_http_client_is_complete_data_received(c)) err = "no_answer";
        else if (!got || (body[0] != '{' && body[0] != '[') || memchr(body, 0, got)) err = "not_spoolman";
        else err = NULL;
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    if (err) return err;

    char head[HEAD], tot[24] = "";
    if (total >= 0) snprintf(tot, sizeof(tot), "\"total\":%d,", total);
    int h = snprintf(head, sizeof(head), "{\"id\":\"%s\",\"status\":%d,%s\"body\":", j->id, status, tot);
    memcpy(buf + HEAD - h, head, h);
    memcpy(buf + HEAD + got, "}", 2);
    // QoS 0: sent as it is, not copied whole into the outbox. nuvoxel.com asks again if it is lost.
    fiq_report_publish("spoolman/response", buf + HEAD - h, 0, false);
    return NULL;
}

static volatile uint32_t s_last_s;        // when, in seconds since the start (0 = never)
static volatile bool s_last_ok;

int spoolman_last(bool *ok)
{
    *ok = s_last_ok;
    return s_last_s ? (int)((uint32_t)(esp_timer_get_time() / 1000000) - s_last_s) : -1;
}

static void task(void *arg)
{
    (void)arg;
    for (;;) {
        sm_job_t *j;
        if (xQueueReceive(s_q, &j, portMAX_DELAY) != pdTRUE) continue;
        size_t cap = ANSWER_PSRAM;
        char *buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
        if (!buf) buf = malloc(cap = ANSWER_SMALL);
        const char *err = buf ? run(j, buf, cap) : "no_memory";
        s_last_ok = !err;
        s_last_s = (uint32_t)(esp_timer_get_time() / 1000000);
        if (err) { ESP_LOGW(TAG, "%s %s: %s", j->method, j->path, err); fail(j->id, err); }
        free(buf);
        cJSON_free(j->body);
        free(j);
    }
}

void spoolman_start(void)
{
    s_q = xQueueCreate(2, sizeof(sm_job_t *));
    if (s_q) psram_task(task, "spoolman", 6144, NULL, 2, NULL);
}

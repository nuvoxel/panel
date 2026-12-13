// NuVoxel Panel — a Bambu Lab printer on the network (see gw_bambu.h).
#include "gw_bambu.h"
#include "memstat.h"
#include "bambu_status.h"
#include "fiq_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "mqtt_client.h"

static const char *TAG = "gw_bambu";

extern const char bambu_ca_pem_start[] asm("_binary_bambu_ca_pem_start");

#define REPORT_MIN_US   2000000LL     // at most every 2 s while it changes
#define REPORT_MAX_US   30000000LL    // and every 30 s when it does not
#define PUSHALL_US      300000000LL   // a full status every 5 min
#define MSG_MAX         (64 * 1024)

struct gw_bambu {
    char id[40], serial[32], uri[48], client_id[40], access[24];
    esp_mqtt_client_handle_t c;
    SemaphoreHandle_t mx;
    bambu_status_t st;
    volatile bool connected, dirty, was_connected;
    int64_t sent_us, pushall_us;
    char *msg; size_t msg_len, msg_cap;   // a report arriving in pieces
};

static void pushall(gw_bambu_t *b)
{
    char t[64];
    snprintf(t, sizeof(t), "device/%s/request", b->serial);
    esp_mqtt_client_publish(b->c, t, "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}", 0, 0, 0);
    b->pushall_us = esp_timer_get_time();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)base;
    gw_bambu_t *b = arg;
    esp_mqtt_event_handle_t e = data;
    if (id == MQTT_EVENT_CONNECTED) {
        char t[64];
        snprintf(t, sizeof(t), "device/%s/report", b->serial);
        esp_mqtt_client_subscribe(b->c, t, 0);
        pushall(b);
        b->connected = true;
        ESP_LOGI(TAG, "%s: connected to the printer", b->serial);
        memstat_mark("Bambu TLS up");
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        if (b->connected) ESP_LOGW(TAG, "%s: disconnected", b->serial);
        b->connected = false;
        b->dirty = true;
    } else if (id == MQTT_EVENT_ERROR && e->error_handle) {
        if (e->error_handle->connect_return_code)
            ESP_LOGW(TAG, "%s: refused (code %d): check the access code, and that LAN access is on",
                     b->serial, e->error_handle->connect_return_code);
    } else if (id == MQTT_EVENT_DATA) {
        // Reports can exceed the MQTT buffer and arrive in pieces.
        if (e->current_data_offset == 0) {
            b->msg_len = 0;
            size_t need = (size_t)e->total_data_len + 1;
            if (need > MSG_MAX) { b->msg_len = (size_t)-1; return; }
            if (need > b->msg_cap) {
                free(b->msg);
                b->msg = heap_caps_malloc(need, MALLOC_CAP_SPIRAM);
                b->msg_cap = b->msg ? need : 0;
            }
        }
        if (!b->msg || b->msg_len == (size_t)-1 || b->msg_len + e->data_len > b->msg_cap) return;
        memcpy(b->msg + b->msg_len, e->data, e->data_len);
        b->msg_len += e->data_len;
        if (b->msg_len < (size_t)e->total_data_len) return;
        xSemaphoreTake(b->mx, portMAX_DELAY);
        if (bambu_status_merge(&b->st, b->msg, b->msg_len)) b->dirty = true;
        xSemaphoreGive(b->mx);
    }
}

gw_bambu_t *gw_bambu_start(const char *machine_id, const char *ip, const char *serial, const char *access_code)
{
    gw_bambu_t *b = heap_caps_calloc(1, sizeof(*b), MALLOC_CAP_SPIRAM);
    if (!b) return NULL;
    snprintf(b->id, sizeof(b->id), "%s", machine_id);
    snprintf(b->serial, sizeof(b->serial), "%s", serial);
    snprintf(b->access, sizeof(b->access), "%s", access_code);
    snprintf(b->uri, sizeof(b->uri), "mqtts://%s:8883", ip);
    snprintf(b->client_id, sizeof(b->client_id), "nuvoxel-panel-%.8s", machine_id);
    b->mx = xSemaphoreCreateMutex();
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = b->uri,
        .broker.verification.certificate = bambu_ca_pem_start,
        .broker.verification.common_name = b->serial,   // the printer's certificate is issued to its serial
        .credentials.username = "bblp",
        .credentials.client_id = b->client_id,
        .credentials.authentication.password = b->access,
        .session.keepalive = 30,
        .network.reconnect_timeout_ms = 15000,
        .network.timeout_ms = 10000,
        .buffer.size = 8192,
        .task.stack_size = 6144,
    };
    b->c = esp_mqtt_client_init(&cfg);
    if (!b->c) { vSemaphoreDelete(b->mx); free(b); return NULL; }
    esp_mqtt_client_register_event(b->c, MQTT_EVENT_ANY, on_event, b);
    esp_mqtt_client_start(b->c);
    ESP_LOGI(TAG, "%s: connecting to %s for machine %s", b->serial, b->uri, b->id);
    return b;
}

void gw_bambu_stop(gw_bambu_t *b)
{
    if (!b) return;
    esp_mqtt_client_stop(b->c);
    esp_mqtt_client_destroy(b->c);
    vSemaphoreDelete(b->mx);
    free(b->msg);
    free(b);
}

void gw_bambu_tick(gw_bambu_t *b)
{
    if (!b) return;
    int64_t now = esp_timer_get_time();
    if (b->connected && now - b->pushall_us > PUSHALL_US) pushall(b);
    bool due = (b->dirty && now - b->sent_us >= REPORT_MIN_US) || now - b->sent_us >= REPORT_MAX_US;
    if (!due) return;
    char ch[64];
    snprintf(ch, sizeof(ch), "machine/%s", b->id);
    char *js = NULL;
    if (!b->connected || !b->st.valid) {
        // No gcodeState: the plugin shows the printer offline.
        js = strdup(b->connected ? "{\"message\":\"Waiting for the printer's first report\"}"
                                 : "{\"message\":\"The panel cannot reach the printer\"}");
    } else {
        xSemaphoreTake(b->mx, portMAX_DELAY);
        js = bambu_status_json(&b->st);
        xSemaphoreGive(b->mx);
    }
    if (js && fiq_report_publish(ch, js, 0, false)) { b->dirty = false; b->sent_us = now; }
    free(js);
}

// NuVoxel Panel — a Bambu Lab printer on the network (see gw_bambu.h).
#include "gw_bambu.h"
#include "memstat.h"
#include "bambu_status.h"
#include "bambu_slot.h"
#include "fiq_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "mqtt_client.h"

static const char *TAG = "gw_bambu";

extern const char bambu_ca_pem_start[] asm("_binary_bambu_ca_pem_start");

#define REPORT_MIN_US   2000000LL     // at most every 2 s while it changes
#define REPORT_MAX_US   30000000LL    // and every 30 s when it does not
#define PUSHALL_US      300000000LL   // a full status every 5 min
#define MSG_MAX         (64 * 1024)
// PSRAM when the board has it, else internal RAM: a Relay usually has none.
#define PREFER_PSRAM    2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT
#define SLOT_WAIT_US    10000000LL    // the printer answers a slot setting within this

struct gw_bambu {
    char id[40], serial[32], uri[48], client_id[40], access[24];
    esp_mqtt_client_handle_t c;
    SemaphoreHandle_t mx;
    bambu_status_t st;
    volatile bool connected, dirty, was_connected;
    bool psram;                           // the board has PSRAM: buffers are kept there
    bool tls_marked, report_marked;       // memstat marks, once each
    volatile bool no_memory;              // a report was dropped for want of a buffer
    int64_t sent_us, pushall_us;
    bambu_rx_t rx;                        // a report arriving in pieces
    // A slot setting nuvoxel.com sent (bambu_slot.h): the one waiting for the
    // printer's answer, and the answer waiting to go back up.
    char slot_req[40], slot_seq[12];
    int64_t slot_deadline_us;
    unsigned slot_count;
    char slot_result[256];
    bool slot_result_ready;
};

// Under b->mx: the answer to send to nuvoxel.com from the next tick.
static void slot_answer(gw_bambu_t *b, const char *req, const char *status, const char *reason, long code)
{
    char *js = bambu_slot_result(req, status, reason, code);
    if (js && strlen(js) < sizeof(b->slot_result)) {
        strcpy(b->slot_result, js);
        b->slot_result_ready = true;
    }
    free(js);
    ESP_LOGI(TAG, "%s: slot command %s: %s%s%s", b->serial, req, status, reason && reason[0] ? ", " : "", reason ? reason : "");
}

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
        if (!b->tls_marked) { b->tls_marked = true; memstat_mark("Bambu TLS up"); }
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        if (b->connected) ESP_LOGW(TAG, "%s: disconnected", b->serial);
        xSemaphoreTake(b->mx, portMAX_DELAY);
        bambu_status_gap(&b->st);
        xSemaphoreGive(b->mx);
        b->connected = false;
        b->dirty = true;
    } else if (id == MQTT_EVENT_ERROR && e->error_handle) {
        if (e->error_handle->connect_return_code)
            ESP_LOGW(TAG, "%s: refused (code %d): check the access code, and that LAN access is on",
                     b->serial, e->error_handle->connect_return_code);
    } else if (id == MQTT_EVENT_DATA) {
        // Reports can exceed the MQTT buffer and arrive in pieces. One that fits in a
        // piece is read in place; a longer one is put together in b->rx.
        const char *msg;
        size_t len;
        bambu_rx_result_t r = bambu_rx_feed(&b->rx, e->data, (size_t)e->data_len, (size_t)e->current_data_offset,
                                            (size_t)e->total_data_len, MSG_MAX, &msg, &len);
        if (r == BRX_NO_MEMORY || r == BRX_TOO_BIG) {
            if (r == BRX_NO_MEMORY) b->no_memory = true;
            ESP_LOGW(TAG, "%s: a %d-byte report dropped: %s (internal RAM %u free, %u largest)", b->serial,
                     e->total_data_len, r == BRX_TOO_BIG ? "too long" : "no room for it",
                     (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
            xSemaphoreTake(b->mx, portMAX_DELAY);
            bambu_status_gap(&b->st);
            xSemaphoreGive(b->mx);
        }
        if (r != BRX_DONE) return;
        xSemaphoreTake(b->mx, portMAX_DELAY);
        bool was_valid = b->st.valid;
        if (bambu_status_merge(&b->st, msg, len)) b->dirty = true;
        if (b->st.valid) b->no_memory = false;
        if (b->slot_req[0]) {
            char why[96] = "";
            long code = 0;
            int sr = bambu_slot_reply(msg, len, b->slot_seq, why, sizeof(why), &code);
            if (sr) {
                slot_answer(b, b->slot_req, sr > 0 ? "accepted" : code == BAMBU_SLOT_VERIFY_FAILED ? "refused" : "failed", why, code);
                b->slot_req[0] = 0;
            }
        }
        bool first = !was_valid && b->st.valid && !b->report_marked;
        if (first) b->report_marked = true;
        xSemaphoreGive(b->mx);
        // Without PSRAM the buffer goes back at once: the next full report is 5 min away.
        if (b->rx.buf && !esp_ptr_external_ram(b->rx.buf)) bambu_rx_release(&b->rx);
        if (first) {
            ESP_LOGI(TAG, "%s: first report, %u bytes", b->serial, (unsigned)len);
            memstat_mark("Bambu first report");
        }
    }
}

gw_bambu_t *gw_bambu_start(const char *machine_id, const char *ip, const char *serial, const char *access_code)
{
    gw_bambu_t *b = heap_caps_calloc_prefer(1, sizeof(*b), PREFER_PSRAM);
    if (!b) return NULL;
    b->psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0;
    snprintf(b->id, sizeof(b->id), "%s", machine_id);
    snprintf(b->serial, sizeof(b->serial), "%s", serial);
    snprintf(b->access, sizeof(b->access), "%s", access_code);
    snprintf(b->uri, sizeof(b->uri), "mqtts://%s:8883", ip);
    snprintf(b->client_id, sizeof(b->client_id), "nuvoxel-panel-%.8s", machine_id);
    b->mx = xSemaphoreCreateMutex();
    if (!b->mx) { free(b); return NULL; }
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
        // Without PSRAM these come out of internal RAM, next to two TLS sessions:
        // a smaller input buffer (a longer report is put together in b->rx, and
        // most are changes of a few hundred bytes) and a small output one (the
        // client sends a longer message in pieces; ours are under 1 KB).
        .buffer.size = b->psram ? 8192 : 4096,
        .buffer.out_size = b->psram ? 0 : 1024,
        .task.stack_size = 6144,
    };
    b->c = esp_mqtt_client_init(&cfg);
    if (!b->c) { vSemaphoreDelete(b->mx); free(b); return NULL; }
    esp_mqtt_client_register_event(b->c, MQTT_EVENT_ANY, on_event, b);
    static bool start_marked;          // once: a Panel keeps 24 marks in all
    if (!start_marked) { start_marked = true; memstat_mark("Bambu start"); }
    if (esp_mqtt_client_start(b->c) != ESP_OK) {
        esp_mqtt_client_destroy(b->c);
        vSemaphoreDelete(b->mx);
        free(b);
        return NULL;
    }
    ESP_LOGI(TAG, "%s: connecting to %s for machine %s", b->serial, b->uri, b->id);
    return b;
}

void gw_bambu_stop(gw_bambu_t *b)
{
    if (!b) return;
    esp_mqtt_client_stop(b->c);
    esp_mqtt_client_destroy(b->c);
    vSemaphoreDelete(b->mx);
    bambu_rx_release(&b->rx);
    free(b);
}

// From the gateway task. Never publishes while holding b->mx: the MQTT client holds
// its own lock while on_event waits for b->mx, and publishing needs that lock.
static void slot_publish(gw_bambu_t *b, const char *req, const char *status, const char *reason)
{
    char ch[64];
    snprintf(ch, sizeof(ch), "machine/%s/slot/result", b->id);
    char *js = bambu_slot_result(req, status, reason, 0);
    if (js) fiq_report_publish(ch, js, 1, false);
    free(js);
    ESP_LOGI(TAG, "%s: slot command %s: %s, %s", b->serial, req, status, reason);
}

void gw_bambu_slot(gw_bambu_t *b, const cJSON *cmd)
{
    if (!b) return;
    const cJSON *rid = cJSON_GetObjectItem(cmd, "requestId");
    if (!cJSON_IsString(rid) || !rid->valuestring[0] || strlen(rid->valuestring) >= sizeof(b->slot_req)) return;
    const char *req = rid->valuestring;
    if (!b->connected) { slot_publish(b, req, "printer_offline", "The panel cannot reach the printer"); return; }
    char seq[12], err[64] = "";
    snprintf(seq, sizeof(seq), "%u", 20000u + (b->slot_count++ % 10000u));
    char *js = bambu_slot_request(cmd, seq, err, sizeof(err));
    if (!js) { slot_publish(b, req, "failed", err); return; }
    int unit, tray;
    if (bambu_slot_is_reread(cmd, &unit, &tray)) {
        // Checked here too: nuvoxel.com's picture of the printer is seconds old.
        xSemaphoreTake(b->mx, portMAX_DELAY);
        const char *why = bambu_reread_block(&b->st, unit, tray);
        xSemaphoreGive(b->mx);
        if (why) { free(js); slot_publish(b, req, "failed", why); return; }
    }

    // Waiting for the answer before sending, so an answer cannot come too early.
    xSemaphoreTake(b->mx, portMAX_DELAY);
    bool busy = b->slot_req[0] || b->slot_result_ready;
    if (!busy) {
        strlcpy(b->slot_req, req, sizeof(b->slot_req));
        strlcpy(b->slot_seq, seq, sizeof(b->slot_seq));
        b->slot_deadline_us = esp_timer_get_time() + SLOT_WAIT_US;
    }
    xSemaphoreGive(b->mx);
    if (busy) {
        slot_publish(b, req, "failed", "Another command is waiting for the printer");
    } else {
        char t[64];
        snprintf(t, sizeof(t), "device/%s/request", b->serial);
        ESP_LOGI(TAG, "%s: sending slot command %s (sequence %s)", b->serial, req, seq);
        if (esp_mqtt_client_publish(b->c, t, js, 0, 0, 0) < 0) {
            xSemaphoreTake(b->mx, portMAX_DELAY);
            b->slot_req[0] = 0;
            xSemaphoreGive(b->mx);
            slot_publish(b, req, "printer_offline", "Sending to the printer failed");
        }
    }
    free(js);
}

void gw_bambu_tick(gw_bambu_t *b)
{
    if (!b) return;
    int64_t now = esp_timer_get_time();
    // A slot setting's answer, or none in time. Copied out, then published unlocked.
    char res[sizeof(b->slot_result)] = "";
    xSemaphoreTake(b->mx, portMAX_DELAY);
    if (b->slot_req[0] && now > b->slot_deadline_us) {
        slot_answer(b, b->slot_req, "no_reply", "The printer did not answer", 0);
        b->slot_req[0] = 0;
    }
    if (b->slot_result_ready) strlcpy(res, b->slot_result, sizeof(res));
    xSemaphoreGive(b->mx);
    if (res[0]) {
        char rch[64];
        snprintf(rch, sizeof(rch), "machine/%s/slot/result", b->id);
        if (fiq_report_publish(rch, res, 1, false)) {
            xSemaphoreTake(b->mx, portMAX_DELAY);
            b->slot_result_ready = false;
            xSemaphoreGive(b->mx);
        }
    }
    if (b->connected && now - b->pushall_us > PUSHALL_US) pushall(b);
    bool due = (b->dirty && now - b->sent_us >= REPORT_MIN_US) || now - b->sent_us >= REPORT_MAX_US;
    if (!due) return;
    char ch[64];
    snprintf(ch, sizeof(ch), "machine/%s", b->id);
    char *js = NULL;
    if (!b->connected || !b->st.valid) {
        // No gcodeState: the plugin shows the printer offline.
        js = strdup(!b->connected ? "{\"message\":\"The panel cannot reach the printer\"}"
                    : b->no_memory ? "{\"message\":\"Not enough memory for the printer's full report\"}"
                                   : "{\"message\":\"Waiting for the printer's first report\"}");
    } else {
        xSemaphoreTake(b->mx, portMAX_DELAY);
        js = bambu_status_json(&b->st);
        xSemaphoreGive(b->mx);
    }
    if (js && fiq_report_publish(ch, js, 0, false)) { b->dirty = false; b->sent_us = now; }
    free(js);
}

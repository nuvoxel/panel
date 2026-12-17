// NuVoxel Relay — its Wi-Fi, and its own network for setting it up. See relay.h.
#include "relay.h"
#include "panel_wifi.h"
#include "netcfg.h"
#include "panel_model.h"
#include "fiq_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lwip/sockets.h"
#include "ota.h"
#include "sdkconfig.h"

static const char *TAG = "wifi";

#define SETUP_AFTER_US  (120LL * 1000000)     // no connection for this long: open setup again
#define CLOSE_AFTER_US  (15LL * 60 * 1000000) // joined but never added to an account: close anyway

static esp_netif_t *s_sta;
static volatile bool s_up, s_ap, s_retry;
static volatile int s_reason;
static int64_t s_down_since, s_up_since;
static wifi_config_t s_ap_cfg;

static void set_model(const char *ip)
{
    panel_model_t *m = panel_model_lock();
    m->wifi_up = ip != NULL;
    strlcpy(m->wifi_ip, ip ? ip : "", sizeof(m->wifi_ip));
    netcfg_wifi_ssid(m->wifi_ssid, sizeof(m->wifi_ssid));
    panel_model_unlock();
}

static bool configured(void)
{
    char ssid[33];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    return ssid[0] != 0;
}

esp_netif_t *panel_wifi_netif(void) { return s_up ? s_sta : NULL; }

bool panel_wifi_rssi(int *dbm)
{
    wifi_ap_record_t ap;
    if (!s_up || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    *dbm = ap.rssi;
    return true;
}
bool relay_wifi_setup_open(void) { return s_ap; }
const char *relay_wifi_setup_name(void) { return (const char *)s_ap_cfg.ap.ssid; }

const char *relay_wifi_state(void)
{
    if (s_up) return "joined";
    if (!configured()) return "setup";
    switch (s_reason) {
    case 0: return "joining";
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT: case WIFI_REASON_HANDSHAKE_TIMEOUT:
        return "wrong_password";
    case WIFI_REASON_NO_AP_FOUND: case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        return "not_found";
    default: return "failed";
    }
}

static void on_evt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        s_retry = true;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (d->reason != WIFI_REASON_ASSOC_LEAVE) {    // our own doing, when changing networks
            s_reason = d->reason;
            ESP_LOGW(TAG, "disconnected (reason %d)", d->reason);
        }
        if (s_up) s_down_since = esp_timer_get_time();
        s_up = false;
        set_model(NULL);
        s_retry = true;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        ESP_LOGI(TAG, "got ip %s", ip);
        s_reason = 0;
        s_up_since = esp_timer_get_time();
        s_up = true;
        set_model(ip);
    }
}

static void use_saved(void)
{
    wifi_config_t wc = {0};
    char ssid[33], pass[65];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    netcfg_wifi_password(pass, sizeof(pass));
    memcpy(wc.sta.ssid, ssid, strnlen(ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, pass, strnlen(pass, sizeof(wc.sta.password)));
    wc.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    wc.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    memset(pass, 0, sizeof(pass));
    memset(&wc, 0, sizeof(wc));
}

static void setup_network(bool open)
{
    if (open == s_ap) return;
    esp_wifi_set_mode(open ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    if (open) esp_wifi_set_config(WIFI_IF_AP, &s_ap_cfg);
    s_ap = open;
    if (open) ESP_LOGI(TAG, "setup open: join \"%s\", then http://192.168.4.1", (char *)s_ap_cfg.ap.ssid);
    else ESP_LOGI(TAG, "setup closed");
}

// Answers every name with our own address while setup is open, so a phone that joins
// shows the setup page by itself.
static void dns_task(void *arg)
{
    (void)arg;
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = inet_addr("192.168.4.1") };
    while (s >= 0) {
        if (!s_ap) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        if (bind(s, (struct sockaddr *)&a, sizeof(a)) == 0 || errno == EINVAL) break;
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    uint8_t b[300];
    for (;;) {
        struct sockaddr_in from; socklen_t fl = sizeof(from);
        int n = recvfrom(s, b, sizeof(b) - 16, 0, (struct sockaddr *)&from, &fl);
        if (n < 17 || !s_ap || (b[2] & 0x80)) { if (n < 0) vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        int o = 12;
        while (o < n && b[o]) o += b[o] + 1;
        o += 5;                                         // the final 0, type and class
        if (o > n) continue;
        bool v4 = b[o - 3] == 1;
        b[2] = 0x84; b[3] = 0;
        b[4] = 0; b[5] = 1; b[6] = 0; b[7] = v4; memset(b + 8, 0, 4);
        if (v4) {
            static const uint8_t ans[16] = { 0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 5, 0, 4, 192, 168, 4, 1 };
            memcpy(b + o, ans, 16);
            o += 16;
        }
        sendto(s, b, o, 0, (struct sockaddr *)&from, fl);
    }
}

static void wifi_task(void *arg)
{
    (void)arg;
    int64_t last_try = 0;
    for (;; vTaskDelay(pdMS_TO_TICKS(500))) {
        int64_t now = esp_timer_get_time();
        bool have = configured();
        if (!have) setup_network(true);
        else if (!s_up && now - s_down_since > SETUP_AFTER_US) setup_network(true);
        else if (s_up && s_ap && ((fiq_report_registered() && now - s_up_since > 30LL * 1000000) || now - s_up_since > CLOSE_AFTER_US))
            setup_network(false);
        // Looking for a network takes the radio off the setup channel: less often while a phone is on it.
        wifi_sta_list_t sta = {0};
        if (s_ap) esp_wifi_ap_get_sta_list(&sta);
        int64_t wait = !last_try ? 0 : sta.num ? 30LL * 1000000 : 5LL * 1000000;
        if (have && !s_up && s_retry && now - last_try >= wait) {
            s_retry = false;
            last_try = now;
            use_saved();
            esp_wifi_connect();
        }
        if (s_up) last_try = 0;
    }
}

void relay_wifi_start(const char *hostname, const char *ap_ssid)
{
    s_sta = esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, hostname);
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);     // our NVS (netcfg) is the only copy of the credentials
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_evt, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_evt, NULL, NULL);
    strlcpy((char *)s_ap_cfg.ap.ssid, ap_ssid, sizeof(s_ap_cfg.ap.ssid));
    s_ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    s_ap_cfg.ap.max_connection = 2;
    s_ap_cfg.ap.channel = 1;
    set_model(NULL);
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_start();
    xTaskCreate(wifi_task, "relay_wifi", 4096, NULL, 4, NULL);
    xTaskCreate(dns_task, "setup_dns", 3072, NULL, 3, NULL);
}

bool relay_wifi_join(const char *ssid, const char *pass)
{
    size_t n = strlen(ssid), p = strlen(pass);
    if (!n || n > 32 || (p && (p < 8 || p > 63))) return false;
    if (netcfg_wifi_save(ssid, pass) != ESP_OK) return false;
    s_reason = 0;
    s_down_since = esp_timer_get_time();
    use_saved();
    s_retry = false;
    if (s_up) esp_wifi_disconnect();            // its event starts the next try
    else if (esp_wifi_connect() != ESP_OK) s_retry = true;
    return true;
}

void relay_wifi_forget(void)
{
    ESP_LOGW(TAG, "forgetting the Wi-Fi and restarting");
    netcfg_wifi_save(NULL, NULL);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
}

void relay_wifi_scan_json(cJSON *list)
{
    if (esp_wifi_scan_start(NULL, true) != ESP_OK) return;
    uint16_t n = 20;
    wifi_ap_record_t *r = calloc(n, sizeof(*r));
    if (r && esp_wifi_scan_get_ap_records(&n, r) == ESP_OK) {
        for (int i = 0; i < n; i++) {
            bool seen = !r[i].ssid[0];
            for (int k = 0; k < i && !seen; k++) seen = !strcmp((char *)r[k].ssid, (char *)r[i].ssid);
            if (seen) continue;
            cJSON *o = cJSON_CreateObject();
            cJSON_AddStringToObject(o, "ssid", (char *)r[i].ssid);
            cJSON_AddBoolToObject(o, "open", r[i].authmode == WIFI_AUTH_OPEN);
            cJSON_AddNumberToObject(o, "rssi", r[i].rssi);
            cJSON_AddItemToArray(list, o);
        }
    } else esp_wifi_clear_ap_list();
    free(r);
}

#if CONFIG_FILLA_PANEL_WIFI_SETUP
// A Panel set up this way (cyd/): the rest of panel_wifi.h, for its Settings and HTTP API.
bool panel_wifi_available(void) { return true; }
void panel_wifi_set_hostname(const char *host) { if (s_sta) esp_netif_set_hostname(s_sta, host); }
void panel_c6_lock(void) {}
void panel_c6_unlock(void) {}

bool panel_wifi_change(const char *ssid, const char *pass, char code[32], char *msg, size_t n)
{
    char why[96], cur[33], kept[65] = "";
    const char *g = ota_gate(why, sizeof(why));
    if (g) { strlcpy(code, g, 32); snprintf(msg, n, "not changing the Wi-Fi now: %s", why); return false; }
    code[0] = msg[0] = 0;
    if (!ssid || !ssid[0]) {                              // forget it: setup opens again
        if (netcfg_wifi_save(NULL, NULL) != ESP_OK) { strlcpy(code, "save_failed", 32); snprintf(msg, n, "could not save that"); return false; }
        esp_wifi_disconnect();
        return true;
    }
    netcfg_wifi_ssid(cur, sizeof(cur));
    if (pass && !pass[0] && !strcmp(cur, ssid)) { netcfg_wifi_password(kept, sizeof(kept)); pass = kept; }
    bool ok = relay_wifi_join(ssid, pass ? pass : "");
    memset(kept, 0, sizeof(kept));
    if (!ok) { strlcpy(code, "bad_request", 32); snprintf(msg, n, "a network name has 1 to 32 characters and a password none or 8 to 63"); }
    return ok;
}
#endif

// FillaPanel — the panel's own Wi-Fi. See panel_wifi.h.
//
// The station logic follows the Media Keypad's wifi.c (nuvoxel/MMKeypad
// firmware-idf/main/wifi.c, Apache-2.0): same esp_wifi_remote calls, same
// keep-retrying reconnect. Its setup portal and BLE provisioning are not used:
// the panel is configured over Ethernet, from its touch screen or its console.
#include "panel_wifi.h"
#include "psram_task.h"
#include "panel_model.h"
#include "netcfg.h"
#include "ota.h"
#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t s_c6;
static portMUX_TYPE s_c6_init = portMUX_INITIALIZER_UNLOCKED;

void panel_c6_lock(void)
{
    taskENTER_CRITICAL(&s_c6_init);
    bool make = !s_c6;
    taskEXIT_CRITICAL(&s_c6_init);
    if (make) {
        SemaphoreHandle_t m = xSemaphoreCreateMutex();
        taskENTER_CRITICAL(&s_c6_init);
        if (!s_c6) { s_c6 = m; m = NULL; }
        taskEXIT_CRITICAL(&s_c6_init);
        if (m) vSemaphoreDelete(m);
    }
    xSemaphoreTake(s_c6, portMAX_DELAY);
}

void panel_c6_unlock(void) { xSemaphoreGive(s_c6); }
static volatile bool s_shared;            // Bluetooth uses the radio too

#if CONFIG_FILLA_PANEL_WIFI

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "wifi";

static TaskHandle_t  s_task;
static esp_netif_t  *s_netif;
static bool          s_inited, s_started;
static volatile bool s_up;
static volatile bool s_want;              // configured: keep (re)connecting
static char          s_host[40];
static esp_timer_handle_t s_retry;

bool panel_wifi_available(void) { return true; }
esp_netif_t *panel_wifi_netif(void) { return s_up ? s_netif : NULL; }

static void set_model(bool up, const char *ip)
{
    char ssid[33];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    panel_model_t *m = panel_model_lock();
    m->wifi_up = up;
    strlcpy(m->wifi_ip, up && ip ? ip : "", sizeof(m->wifi_ip));
    strlcpy(m->wifi_ssid, ssid, sizeof(m->wifi_ssid));
    panel_model_unlock();
}

static void retry_cb(void *arg) { (void)arg; if (s_want) esp_wifi_connect(); }

static void on_evt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_want) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (s_up || s_want) ESP_LOGW(TAG, "disconnected (reason %d)", d->reason);
        s_up = false;
        set_model(false, NULL);
        if (s_want) esp_timer_start_once(s_retry, 5 * 1000000);   // keep retrying, gently
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        char ip[16];
        snprintf(ip, sizeof(ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_up = true;
        ESP_LOGI(TAG, "got ip %s", ip);
        set_model(true, ip);
    }
}

// First use: create the STA netif and bring the C6 link up (esp_wifi_init does it).
static bool ensure_init(void)
{
    if (s_inited) return true;
    esp_netif_inherent_config_t inh = ESP_NETIF_INHERENT_DEFAULT_WIFI_STA();
    inh.route_prio = 10;                         // Ethernet (50) keeps the default route
    esp_netif_config_t nc = { .base = &inh, .stack = ESP_NETIF_NETSTACK_DEFAULT_WIFI_STA };
    s_netif = esp_netif_new(&nc);
    if (!s_netif) return false;
    esp_netif_attach_wifi_station(s_netif);
    esp_wifi_set_default_wifi_sta_handlers();
    if (s_host[0]) esp_netif_set_hostname(s_netif, s_host);

    ESP_LOGI(TAG, "bringing up the ESP32-C6 link (esp_hosted)");
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    panel_c6_lock();
    esp_err_t e = esp_wifi_init(&ic);
    panel_c6_unlock();
    if (e != ESP_OK) { ESP_LOGE(TAG, "esp_wifi_init: %s (C6 co-processor not answering?)", esp_err_to_name(e)); return false; }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);     // our NVS (netcfg) is the only copy of the credentials
    esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_evt, NULL, NULL);
    esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_evt, NULL, NULL);
    const esp_timer_create_args_t ta = { .callback = retry_cb, .name = "wifi_retry" };
    esp_timer_create(&ta, &s_retry);
    s_inited = true;
    return true;
}

static void apply(void)
{
    char ssid[33], pass[65];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    netcfg_wifi_password(pass, sizeof(pass));
    if (!ssid[0]) {
        s_want = false;
        if (s_started) {
            ESP_LOGI(TAG, "Wi-Fi cleared: leaving the network");
            esp_wifi_disconnect();
            esp_wifi_stop();
            s_started = false;
        }
        s_up = false;
        set_model(false, NULL);
        memset(pass, 0, sizeof(pass));
        return;
    }
    if (!ensure_init()) { memset(pass, 0, sizeof(pass)); set_model(false, NULL); return; }
    wifi_config_t wc = {0};
    memcpy(wc.sta.ssid, ssid, strnlen(ssid, sizeof(wc.sta.ssid)));
    memcpy(wc.sta.password, pass, strnlen(pass, sizeof(wc.sta.password)));
    memset(pass, 0, sizeof(pass));
    wc.sta.threshold.authmode = wc.sta.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    s_want = false;
    if (s_started) esp_wifi_disconnect();
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    memset(&wc, 0, sizeof(wc));
    s_want = true;
    set_model(false, NULL);
    ESP_LOGI(TAG, "joining \"%s\"", ssid);
    if (!s_started) {
        // Asleep between beacons, every answer over Wi-Fi waits for the next one. This has mains power.
        panel_c6_lock();
        esp_err_t e = esp_wifi_set_ps(s_shared ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
        panel_c6_unlock();
        if (e != ESP_OK) ESP_LOGW(TAG, "power saving: %s", esp_err_to_name(e));
        esp_wifi_start();
        s_started = true;
    }   // STA_START -> connect
    else esp_wifi_connect();
}

void panel_wifi_share_radio(void)
{
    s_shared = true;
    if (s_inited) esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
}

static void wifi_task(void *arg)
{
    (void)arg;
    for (;;) {
        apply();
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
}

void panel_wifi_start(void)
{
    set_model(false, NULL);
    char ssid[33];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    if (!ssid[0]) ESP_LOGI(TAG, "panel Wi-Fi not configured; the C6 link stays down");
    // The task applies the current settings now and again on every change.
    psram_task(wifi_task, "panel_wifi", 4096, NULL, 4, &s_task);
}

bool panel_wifi_change(const char *ssid, const char *pass, char code[32], char *msg, size_t n)
{
    char why[96];
    const char *g = ota_gate(why, sizeof(why));
    if (g) { strlcpy(code, g, 32); snprintf(msg, n, "not changing the panel's Wi-Fi now: %s", why); return false; }
    if (ssid && !ssid[0]) ssid = NULL;                    // "" forgets the network
    // An empty password for the SSID already stored keeps its password (so a
    // client can re-apply settings without knowing it); otherwise "" = open network.
    char kept[65] = "";
    if (ssid && pass && !pass[0]) {
        char cur[33];
        netcfg_wifi_ssid(cur, sizeof(cur));
        if (!strcmp(cur, ssid)) { netcfg_wifi_password(kept, sizeof(kept)); pass = kept; }
    }
    if (ssid && (strlen(ssid) > 32 || (pass && pass[0] && (strlen(pass) < 8 || strlen(pass) > 63)))) {
        strlcpy(code, "bad_request", 32);
        snprintf(msg, n, "SSID must be 1-32 bytes; password empty (open network) or 8-63 characters");
        return false;
    }
    esp_err_t se = netcfg_wifi_save(ssid, pass);
    memset(kept, 0, sizeof(kept));
    if (se != ESP_OK) { strlcpy(code, "save_failed", 32); snprintf(msg, n, "could not save to NVS"); return false; }
    if (s_task) xTaskNotifyGive(s_task);
    code[0] = 0; msg[0] = 0;
    return true;
}

bool panel_wifi_rssi(int *dbm)
{
    wifi_ap_record_t ap;
    if (!s_up || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return false;
    *dbm = ap.rssi;
    return true;
}

void panel_wifi_set_hostname(const char *host)
{
    strlcpy(s_host, host, sizeof(s_host));
    if (s_netif) esp_netif_set_hostname(s_netif, s_host);   // takes effect at the next DHCP
}

#else  // !CONFIG_FILLA_PANEL_WIFI

void panel_wifi_start(void) {}
void panel_wifi_share_radio(void) {}
bool panel_wifi_available(void) { return false; }
esp_netif_t *panel_wifi_netif(void) { return NULL; }
void panel_wifi_set_hostname(const char *host) { (void)host; }
bool panel_wifi_rssi(int *dbm) { (void)dbm; return false; }
bool panel_wifi_change(const char *ssid, const char *pass, char code[32], char *msg, size_t n)
{
    (void)ssid; (void)pass;
    strlcpy(code, "wifi_unavailable", 32);
    snprintf(msg, n, "this firmware was built without panel Wi-Fi (CONFIG_FILLA_PANEL_WIFI)");
    return false;
}

#endif

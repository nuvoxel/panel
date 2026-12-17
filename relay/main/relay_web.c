// NuVoxel Relay — its one page: choose the Wi-Fi, then the code to type on nuvoxel.com.
//
//   GET  /            the page (and every other address while setup is open)
//   GET  /api/state   what the page shows
//   GET  /api/scan    the networks around        }  only from the relay's own setup
//   POST /api/wifi    {"ssid","password"}        }  network, never from the LAN
//
// On the LAN the page shows the pairing code, like a Panel's screen does, and changes nothing.
#include "relay.h"
#include "fiq_report.h"
#include "ota.h"
#include "panel_model.h"
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "sdkconfig.h"
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
#include "screenshot.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lp.h"
#endif
#include "esp_http_server.h"
#include "esp_log.h"
#include "lwip/sockets.h"

extern const char page_start[] asm("_binary_setup_html_start");

// Whether the request came in on the relay's own network.
static bool from_setup(httpd_req_t *r)
{
    struct sockaddr_in6 a;
    socklen_t n = sizeof(a);
    if (getsockname(httpd_req_to_sockfd(r), (struct sockaddr *)&a, &n) != 0) return false;
    uint32_t ip = a.sin6_family == AF_INET ? ((struct sockaddr_in *)&a)->sin_addr.s_addr : a.sin6_addr.un.u32_addr[3];
    return ip == inet_addr("192.168.4.1") && relay_wifi_setup_open();
}

static esp_err_t send_json(httpd_req_t *r, cJSON *o)
{
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    esp_err_t e = s ? httpd_resp_sendstr(r, s) : httpd_resp_send_500(r);
    cJSON_free(s);
    return e;
}

static esp_err_t refuse(httpd_req_t *r)
{
    return httpd_resp_send_err(r, HTTPD_403_FORBIDDEN, "Only from this device's own Wi-Fi");
}

static esp_err_t h_page(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_sendstr(r, page_start);
}

// A phone checking for the internet on our network: send it to the page.
static esp_err_t h_missing(httpd_req_t *r, httpd_err_code_t code)
{
    (void)code;
    if (!from_setup(r)) return httpd_resp_send_err(r, HTTPD_404_NOT_FOUND, "Not found");
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
    return httpd_resp_send(r, NULL, 0);
}

static esp_err_t h_state(httpd_req_t *r)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "product", "NuVoxel " RELAY_PRODUCT);
    cJSON_AddBoolToObject(o, "setup", from_setup(r));
    cJSON_AddStringToObject(o, "wifi", relay_wifi_state());
    cJSON_AddStringToObject(o, "ssid", m.wifi_ssid);
    cJSON_AddStringToObject(o, "ip", m.wifi_ip);
    cJSON_AddStringToObject(o, "name", m.hostname);
    cJSON_AddBoolToObject(o, "paired", fiq_report_registered());
    cJSON_AddStringToObject(o, "code", m.fiq_code);
    cJSON_AddStringToObject(o, "version", esp_app_get_description()->version);
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    // Diagnostics, as on its screen.
    lp_info_t lp;
    lp_info(&lp);
    cJSON *d = cJSON_AddObjectToObject(o, "diagnostics");
    cJSON_AddNumberToObject(d, "uptimeS", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(d, "lastReset", esp_reset_reason());
    cJSON_AddBoolToObject(d, "connected", fiq_report_connected());
    cJSON_AddNumberToObject(d, "freeInternal", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(d, "lowestInternal", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(d, "freeDma", heap_caps_get_free_size(MALLOC_CAP_DMA));
    cJSON_AddBoolToObject(d, "bluetoothUp", lp.supported);
    cJSON_AddStringToObject(d, "labelPrinter", lp.paired ? lp.connected ? "connected" : "not connected" : "none");
#endif
    return send_json(r, o);
}

static esp_err_t h_scan(httpd_req_t *r)
{
    if (!from_setup(r)) return refuse(r);
    cJSON *l = cJSON_CreateArray();
    relay_wifi_scan_json(l);
    return send_json(r, l);
}

static esp_err_t h_wifi(httpd_req_t *r)
{
    if (!from_setup(r)) return refuse(r);
    char b[400];
    size_t got = 0;
    if (r->content_len >= sizeof(b)) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "Too long");
    while (got < r->content_len) {
        int n = httpd_req_recv(r, b + got, r->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    cJSON *o = cJSON_ParseWithLength(b, got);
    memset(b, 0, sizeof(b));
    const char *ssid = cJSON_GetStringValue(cJSON_GetObjectItem(o, "ssid"));
    const char *pass = cJSON_GetStringValue(cJSON_GetObjectItem(o, "password"));
    bool ok = ssid && pass && relay_wifi_join(ssid, pass);
    cJSON_Delete(o);
    if (!ok) return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "A Wi-Fi password has 8 to 63 characters");
    return httpd_resp_sendstr(r, "{}");
}

void relay_web_start(void)
{
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.server_port = 80;
    c.lru_purge_enable = true;
    c.max_open_sockets = 5;
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    c.stack_size = 12288;              // /api/screen draws the screen on this task
    c.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#endif
    httpd_handle_t h;
    if (httpd_start(&h, &c) != ESP_OK) { ESP_LOGE("web", "did not start"); return; }
    const httpd_uri_t u[] = {
        { .uri = "/", .method = HTTP_GET, .handler = h_page },
        { .uri = "/api/state", .method = HTTP_GET, .handler = h_state },
        { .uri = "/api/scan", .method = HTTP_GET, .handler = h_scan },
        { .uri = "/api/wifi", .method = HTTP_POST, .handler = h_wifi },
    };
    for (size_t i = 0; i < sizeof(u) / sizeof(*u); i++) httpd_register_uri_handler(h, &u[i]);
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    const httpd_uri_t shot = { .uri = "/api/screen", .method = HTTP_GET, .handler = screenshot_send };
    httpd_register_uri_handler(h, &shot);
#endif
    httpd_register_err_handler(h, HTTPD_404_NOT_FOUND, h_missing);
    ota_note_http_up();
}

// NuVoxel Panel — nuvoxel.com pairing and status reporting. See fiq_report.h.
// Firmware comes from GitHub (update.c). nuvoxel.com may ask for an install of an
// official release (update/install below), never send an image or a URL to use.
#include "fiq_report.h"
#include "update.h"
#include "memstat.h"
#include "psram_task.h"
#include "esp_attr.h"
#include "sdkconfig.h"
#if CONFIG_FILLA_PANEL_SHELF
#include "shelf.h"
#include "board.h"
#include "bsp.h"
#include "esp_flash.h"
#endif

#if CONFIG_FILLA_PANEL_FIQ_ENABLE

#include "panel_model.h"
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
#include "machine_choice.h"
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_app_desc.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_ota_ops.h"
#include "panel_wifi.h"
#include "c6_update.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "mqtt_client.h"
#include "machine_view.h"
#include "gateway.h"
#include "gw_proto.h"
#include "spoolman.h"
#include "lp.h"
#include "usb_port.h"
#include "usb_printer.h"
#include "gamepad.h"
#include "nvs.h"
#include "cJSON.h"
#if CONFIG_NUVOXEL_RELAY_EINK213
#include "shelf_label.h"
#endif

static const char *TAG = "fiq";
#define NS "fp_fiq"

static esp_mqtt_client_handle_t s_client;
static volatile bool s_connected;
static char s_hw[20];                 // "panel-" + the full MAC (the server's unique key)
static char s_secret[65];             // 32 random bytes as hex: the MQTT password
static const char *s_protocol;
static char s_token[72];
static volatile bool s_paired;
static volatile bool s_refused;           // the last registration was refused (403): identity mismatch
static char s_machine_id[48];
static volatile int64_t s_code_expires_us;   // when the shown pairing code runs out (0 = unknown)
static volatile bool s_token_changed;
static volatile bool s_slots_resend;      // the same, for what is on the shelf
static volatile bool s_caps_resend;       // a new MQTT connection: send capabilities again // a new registration issued a new token: reconnect MQTT


bool fiq_report_enabled(void) { return true; }
bool fiq_report_registered(void) { return s_paired; }
bool fiq_report_connected(void) { return s_connected; }
bool fiq_report_refused(void) { return s_refused; }
const char *fiq_report_hardware_id(void) { return s_hw; }

// ── NVS ──────────────────────────────────────────────────────────────────────
static void nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_token); nvs_get_str(h, "token", s_token, &n);
    n = sizeof(s_machine_id);   nvs_get_str(h, "machine", s_machine_id, &n);
    n = sizeof(s_secret);       nvs_get_str(h, "secret", s_secret, &n);
    uint8_t p = 0; nvs_get_u8(h, "paired", &p);
    s_paired = p;
    nvs_close(h);
}

static void nvs_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "token", s_token);
    nvs_set_str(h, "secret", s_secret);
    nvs_set_str(h, "machine", s_machine_id);
    nvs_set_u8(h, "paired", s_paired ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

static void set_code(const char *code)
{
    panel_model_t *m = panel_model_lock();
    strlcpy(m->fiq_code, code ? code : "", sizeof(m->fiq_code));
    panel_model_unlock();
}

// ── HTTPS JSON POST ──────────────────────────────────────────────────────────
// Returns the HTTP status (0 = no response) and the parsed body (or NULL).
int fiq_report_http_get(const char *path, uint8_t *out, size_t max, size_t *len)
{
    char url[256];
    snprintf(url, sizeof(url), "%s%s", CONFIG_FILLA_PANEL_FIQ_API_URL, path);
    esp_http_client_config_t cfg = {
        .url = url, .method = HTTP_METHOD_GET, .timeout_ms = 20000,
        .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096,
    };
    *len = 0;
    if (!s_token[0]) return 0;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return 0;
    esp_http_client_set_header(c, "X-Device-Token", s_token);
    esp_http_client_set_header(c, "X-Device-Secret", s_secret);
    int status = 0;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        int r;
        while (*len < max && (r = esp_http_client_read(c, (char *)out + *len, max - *len)) > 0) *len += (size_t)r;
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return status;
}

int fiq_report_http_post(const char *path, const char *json, uint8_t *out, size_t max, size_t *len)
{
    char url[256];
    snprintf(url, sizeof(url), "%s%s", CONFIG_FILLA_PANEL_FIQ_API_URL, path);
    esp_http_client_config_t cfg = {
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 20000,
        .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048, .buffer_size_tx = 1024,
    };
    *len = 0;
    if (!s_token[0]) return 0;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return 0;
    esp_http_client_set_header(c, "Content-Type", "application/json");
    esp_http_client_set_header(c, "X-Device-Token", s_token);
    esp_http_client_set_header(c, "X-Device-Secret", s_secret);
    int status = 0, n = (int)strlen(json);
    if (esp_http_client_open(c, n) == ESP_OK && esp_http_client_write(c, json, n) == n) {
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        int r;
        while (*len < max && (r = esp_http_client_read(c, (char *)out + *len, max - *len)) > 0) *len += (size_t)r;
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return status;
}

static esp_err_t stream_header(esp_http_client_event_t *e)
{
    fiq_http_head_t *h = e->user_data;
    if (e->event_id != HTTP_EVENT_ON_HEADER || !e->header_key || !e->header_value) return ESP_OK;
    if (!strcasecmp(e->header_key, "X-Label-Height")) h->label_height = atoi(e->header_value);
    else if (!strcasecmp(e->header_key, "X-Bytes-Per-Row")) h->bytes_per_row = atoi(e->header_value);
    return ESP_OK;
}

int fiq_report_http_stream(const char *path, fiq_http_data_fn on_data, void *ctx, bool *whole)
{
    char url[256];
    snprintf(url, sizeof(url), "%s%s", CONFIG_FILLA_PANEL_FIQ_API_URL, path);
    fiq_http_head_t head = { .length = -1 };
    esp_http_client_config_t cfg = {
        .url = url, .method = HTTP_METHOD_GET, .timeout_ms = 20000,
        .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 4096,
        .event_handler = stream_header, .user_data = &head,
    };
    *whole = false;
    if (!s_token[0]) return 0;
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return 0;
    esp_http_client_set_header(c, "X-Device-Token", s_token);
    esp_http_client_set_header(c, "X-Device-Secret", s_secret);
    if (esp_http_client_open(c, 0) == ESP_OK) {
        int64_t n = esp_http_client_fetch_headers(c);
        head.length = n > 0 && !esp_http_client_is_chunked_response(c) ? n : -1;
        head.status = esp_http_client_get_status_code(c);
        uint8_t buf[1024];
        bool stopped = false;
        int r;
        while ((r = esp_http_client_read(c, (char *)buf, sizeof(buf))) > 0)
            if (!on_data(ctx, &head, buf, (size_t)r)) { stopped = true; break; }
        *whole = !stopped && r == 0 && esp_http_client_is_complete_data_received(c);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return head.status;
}

static int post_json(const char *path, cJSON *body, bool auth, cJSON **out)
{
    char url[160];
    snprintf(url, sizeof(url), "%s%s", CONFIG_FILLA_PANEL_FIQ_API_URL, path);
    char *b = cJSON_PrintUnformatted(body);
    esp_http_client_config_t cfg = {
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach, .buffer_size = 2048, .buffer_size_tx = 1024,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    int status = 0;
    if (out) *out = NULL;
    if (!c || !b) { cJSON_free(b); if (c) esp_http_client_cleanup(c); return 0; }
    esp_http_client_set_header(c, "Content-Type", "application/json");
    if (auth) esp_http_client_set_header(c, "X-Device-Token", s_token);
    int len = strlen(b);
    if (esp_http_client_open(c, len) == ESP_OK && esp_http_client_write(c, b, len) == len) {
        esp_http_client_fetch_headers(c);
        status = esp_http_client_get_status_code(c);
        char *resp = calloc(1, 4096);
        int got = 0, r;
        while (resp && got < 4095 && (r = esp_http_client_read(c, resp + got, 4095 - got)) > 0) got += r;
        if (resp && out && got > 0) *out = cJSON_Parse(resp);
        free(resp);
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    cJSON_free(b);
    return status;
}

static volatile bool s_again;
void fiq_report_register_again(void) { s_again = true; }

static bool on_machine(const panel_model_t *m)
{
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    return mc_has_machine(m);
#else
    (void)m;
    return true;
#endif
}

static cJSON *capabilities(void)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    cJSON *caps = cJSON_CreateObject();
    cJSON *p = cJSON_AddObjectToObject(caps, "panel");
    cJSON_AddStringToObject(p, "adapter", on_machine(&m) ? m.adapter : "");
    cJSON_AddStringToObject(p, "hostname", m.hostname);
    cJSON_AddStringToObject(p, "ethernetIp", m.eth_up ? m.my_ip : "");
    cJSON_AddStringToObject(p, "wifiIp", m.wifi_up ? m.wifi_ip : "");
    // Commands from nuvoxel.com this firmware carries out, beyond labels.
    cJSON *cmds = cJSON_AddArrayToObject(p, "commands");
    cJSON_AddItemToArray(cmds, cJSON_CreateString("slot_setting"));
    cJSON_AddItemToArray(cmds, cJSON_CreateString("read_tag"));          // ams_get_rfid, on the same channel
    cJSON_AddItemToArray(cmds, cJSON_CreateString("firmware_update"));   // update/install
    cJSON_AddItemToArray(cmds, cJSON_CreateString("print_direct"));      // gateway_print_at
    // The machine protocols this firmware's gateway reads (gw_proto.h), so nuvoxel.com can
    // tell a device that needs an update first. Firmware without the list predates it.
    cJSON *reads = cJSON_AddArrayToObject(caps, "reads");
    for (int i = GW_PROTO_NONE + 1; i < GW_PROTO_COUNT; i++)
        cJSON_AddItemToArray(reads, cJSON_CreateString(gw_proto_name((gw_proto_t)i)));
#if CONFIG_FILLA_PANEL_SHELF
    // One firmware runs on all of these: what this one is made of.
    esp_chip_info_t chip;
    uint32_t flash = 0;
    esp_chip_info(&chip);
    esp_flash_get_size(NULL, &flash);
    cJSON *hw = cJSON_AddObjectToObject(caps, "hardware");
    cJSON_AddStringToObject(hw, "chip", CONFIG_IDF_TARGET);
    cJSON_AddNumberToObject(hw, "chipRevision", chip.revision);
    cJSON_AddNumberToObject(hw, "flashMB", flash >> 20);
    cJSON_AddNumberToObject(hw, "psramMB", (double)((heap_caps_get_total_size(MALLOC_CAP_SPIRAM) + (1 << 19)) >> 20));
    cJSON_AddBoolToObject(hw, "ethernet", m.eth_up);
    cJSON_AddBoolToObject(hw, "wifi", panel_wifi_available());
    if (c6_version()[0]) cJSON_AddStringToObject(hw, "wifiFirmware", c6_version());
    cJSON *scr = cJSON_AddObjectToObject(caps, "display"), *tch = cJSON_AddObjectToObject(caps, "touch");
    cJSON_AddBoolToObject(scr, "detected", bsp_has_display());
    if (bsp_has_display()) { cJSON_AddNumberToObject(scr, "width", LCD_HEIGHT); cJSON_AddNumberToObject(scr, "height", LCD_WIDTH); }
    cJSON_AddBoolToObject(tch, "detected", bsp_touch_chip()[0]);
    if (bsp_touch_chip()[0]) { char tc[12]; snprintf(tc, sizeof(tc), "GT%s", bsp_touch_chip()); cJSON_AddStringToObject(tch, "chip", tc); }
#endif
    // What it can reach on this network for nuvoxel.com (spoolman.h).
    cJSON_AddItemToArray(cJSON_AddArrayToObject(caps, "relay"), cJSON_CreateString("spoolman"));
    bool own = s_protocol[0];         // a relay has no machine of its own
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    own = own && mc_has_machine(&m);  // nor a Panel that only shows one, or was never on one
#endif
    if (own) {
    cJSON *mc = cJSON_AddObjectToObject(caps, "machine");
    cJSON_AddStringToObject(mc, "protocol", s_protocol);
    cJSON_AddStringToObject(mc, "name", m.machine_name);
    cJSON_AddStringToObject(mc, "model", m.mach_model);
    cJSON_AddStringToObject(mc, "firmware", m.firmware);
    cJSON_AddStringToObject(mc, "serial", m.mach_sn);   // the machine's own, not the USB placeholder
    cJSON_AddStringToObject(mc, "wifiIp", m.mach_wifi_ip);
    cJSON_AddBoolToObject(mc, "pairMismatch", m.pair == PM_PAIR_MISMATCH);
    }
    // The Bluetooth gamepad (gamepad.h). Battery in steps of 5 %, so a draining
    // pad does not resend the capabilities every minute.
    gamepad_info_t g;
    gamepad_info(&g);
    if (g.paired) {
        cJSON *gp = cJSON_AddObjectToObject(caps, "gamepad");
        cJSON_AddBoolToObject(gp, "detected", true);
        cJSON_AddStringToObject(gp, "name", g.name);
        cJSON_AddStringToObject(gp, "bleAddr", g.address);
        cJSON_AddBoolToObject(gp, "connected", g.connected);
        if (g.connected && g.battery >= 0) cJSON_AddNumberToObject(gp, "battery", (g.battery + 2) / 5 * 5);
        cJSON_AddBoolToObject(gp, "linkedToMachineApp", g.linked);   // NuVoxel Machines (Spinnvill)
        cJSON_AddBoolToObject(gp, "jogging", gamepad_local());       // the panel jogs the machine with it
    }
    // A paired Bluetooth label printer, in NuVoxel Scan's shape.
    lp_info_t lp;
    lp_info(&lp);
    cJSON *own_printers = cJSON_AddArrayToObject(caps, "printers");
    if (lp.paired) {
        cJSON *pr = cJSON_CreateObject();
        cJSON_AddItemToArray(own_printers, pr);
        cJSON_AddBoolToObject(pr, "detected", true);
        cJSON_AddStringToObject(pr, "model", lp.name);
        cJSON_AddStringToObject(pr, "connection", "ble");
        cJSON_AddStringToObject(pr, "transport", "BLE");
        cJSON_AddStringToObject(pr, "protocol", "phomemo");
        cJSON_AddStringToObject(pr, "bleAddr", lp.addr);
        cJSON_AddNumberToObject(pr, "dpi", 203);
        cJSON_AddNumberToObject(pr, "labelWidthMm", 48);
        cJSON_AddBoolToObject(pr, "connected", lp.connected);
        if (lp.battery >= 0) cJSON_AddNumberToObject(pr, "battery", lp.battery);
        cJSON_AddBoolToObject(pr, "paperLoaded", lp.paper);
        cJSON_AddBoolToObject(pr, "coverClosed", lp.cover);
    }
    usb_printer_info_t up;
    usb_printer_info(&up);
    if (up.connected) {
        cJSON *pr = cJSON_CreateObject();
        cJSON_AddItemToArray(own_printers, pr);
        cJSON_AddBoolToObject(pr, "detected", true);
        cJSON_AddStringToObject(pr, "model", up.name);
        cJSON_AddStringToObject(pr, "connection", "usb");
        cJSON_AddStringToObject(pr, "transport", "USB");
        cJSON_AddStringToObject(pr, "protocol", up.language);
        cJSON_AddStringToObject(pr, "usbId", up.id);
        cJSON_AddStringToObject(pr, "usbManufacturer", up.maker);
        cJSON_AddStringToObject(pr, "usbSerialNumber", up.serial);
        cJSON_AddNumberToObject(pr, "dpi", up.dpi);
        cJSON_AddNumberToObject(pr, "labelWidthMm", (up.width_dots * 254 / up.dpi + 5) / 10);
        cJSON_AddBoolToObject(pr, "connected", true);
    }
    // "printer": the first of them, where nuvoxel.com looked before there could be two.
    if (cJSON_GetArraySize(own_printers)) cJSON_AddItemToObject(caps, "printer", cJSON_Duplicate(cJSON_GetArrayItem(own_printers, 0), true));
    usb_port_caps(caps);
#if CONFIG_NUVOXEL_RELAY_EINK213
    shelf_label_caps(caps);
#endif
#if CONFIG_FILLA_PANEL_SHELF
    shelf_caps(caps);
#endif
    return caps;
}

char *fiq_report_caps_json(void)
{
    cJSON *c = capabilities();
    char *js = c ? cJSON_PrintUnformatted(c) : NULL;
    cJSON_Delete(c);
    return js;
}

// ── registration (NuVoxel Scan's /api/v1/devices/pair) ──────────────────────────
static bool do_register(void)
{
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "hardwareId", s_hw);
    cJSON_AddStringToObject(b, "sku", CONFIG_FILLA_PANEL_FIQ_SKU);
    cJSON_AddStringToObject(b, "firmwareVersion", esp_app_get_description()->version);
    cJSON_AddStringToObject(b, "firmwareChannel", "stable");
    cJSON_AddStringToObject(b, "deviceSecret", s_secret);
    cJSON_AddItemToObject(b, "capabilities", capabilities());
    cJSON *r = NULL;
    int st = post_json("/api/v1/devices/pair", b, false, &r);
    cJSON_Delete(b);
    bool ok = false;
    const cJSON *tok = r ? cJSON_GetObjectItem(r, "deviceToken") : NULL;
    if (st == 200 && cJSON_IsString(tok)) {
        s_refused = false;
        if (strcmp(s_token, tok->valuestring)) s_token_changed = true;   // every POST issues a new token
        strlcpy(s_token, tok->valuestring, sizeof(s_token));
        s_paired = cJSON_IsTrue(cJSON_GetObjectItem(r, "paired"));
        const cJSON *code = cJSON_GetObjectItem(r, "pairingCode");
        set_code(!s_paired && cJSON_IsString(code) ? code->valuestring : NULL);
        const cJSON *exp = cJSON_GetObjectItem(r, "expiresInSeconds");
        int secs = cJSON_IsNumber(exp) && exp->valueint > 0 ? exp->valueint : 15 * 60;
        s_code_expires_us = esp_timer_get_time() + (int64_t)secs * 1000000;
        nvs_save();
        ok = true;
        if (s_paired) ESP_LOGI(TAG, "registered (already paired)");
        else ESP_LOGW(TAG, "enter pairing code %s on nuvoxel.com to add this panel",
                      cJSON_IsString(code) ? code->valuestring : "?");
    } else if (st == 403) {
        s_refused = true;
        ESP_LOGE(TAG, "nuvoxel.com refused this panel's identity (HTTP 403): its device secret changed. "
                      "Remove the station on nuvoxel.com to pair it again.");
    } else {
        ESP_LOGW(TAG, "registration failed (HTTP %d)", st);
    }
    cJSON_Delete(r);
    return ok;
}

// ── MQTT ─────────────────────────────────────────────────────────────────────
static void pub(const char *channel, const char *json, int qos, bool retain)
{
    if (!s_client || !s_connected) return;
    char topic[128];
    snprintf(topic, sizeof(topic), "fiq/d/%s/%s", s_hw, channel);
    esp_mqtt_client_publish(s_client, topic, json, 0, qos, retain);
}

void fiq_report_caps_changed(void) { s_caps_resend = true; }

bool fiq_report_publish(const char *channel, const char *json, int qos, bool retain)
{
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    mv_report(channel, json);         // the screen shows it with nuvoxel.com away too
#endif
    if (!s_client || !s_connected) return false;
    pub(channel, json, qos, retain);
    return true;
}

// ── firmware updates asked for by nuvoxel.com ────────────────────────────────
static portMUX_TYPE s_upd_mux = portMUX_INITIALIZER_UNLOCKED;
static char s_upd_req[40], s_upd_ver[32];
static char s_upd_last_state[16];
static int  s_upd_last_bucket = -1;

void fiq_report_update_status(const char *state, int pct, const char *code, const char *msg)
{
    char req[40], ver[32];
    bool downloading = !strcmp(state, "downloading");
    taskENTER_CRITICAL(&s_upd_mux);
    // Progress every 5 %, so a 1.5 MB image is ~20 messages, not hundreds.
    bool skip = downloading && !strcmp(s_upd_last_state, state) && pct / 5 == s_upd_last_bucket;
    if (!skip) {
        strlcpy(s_upd_last_state, state, sizeof(s_upd_last_state));
        s_upd_last_bucket = downloading ? pct / 5 : -1;
    }
    strlcpy(req, s_upd_req, sizeof(req));
    strlcpy(ver, s_upd_ver, sizeof(ver));
    bool terminal = !strcmp(state, "failed");
    if (terminal) s_upd_req[0] = s_upd_ver[0] = 0;   // a later update on the device is its own
    taskEXIT_CRITICAL(&s_upd_mux);
    if (skip) return;

    cJSON *j = cJSON_CreateObject();
    if (!j) return;
    cJSON_AddStringToObject(j, "requestId", req);
    cJSON_AddStringToObject(j, "version", ver);
    cJSON_AddStringToObject(j, "state", state);
    cJSON_AddNumberToObject(j, "pct", pct);
    cJSON_AddStringToObject(j, "code", code ? code : "");
    cJSON_AddStringToObject(j, "message", msg ? msg : "");
    char *js = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    // Enqueued, not published: this runs on the update task in the middle of a
    // TLS download, and the MQTT task's own stack should do the second TLS write.
    if (js && s_client && s_connected) {
        char topic[64];
        snprintf(topic, sizeof(topic), "fiq/d/%s/update/status", s_hw);
        esp_mqtt_client_enqueue(s_client, topic, js, 0, downloading ? 0 : 1, 0, true);
    }
    cJSON_free(js);
}

static bool tag_ok(const char *t)
{
    size_t n = strlen(t);
    if (n == 0 || n >= 40) return false;
    for (size_t i = 0; i < n; i++)
        if (!((t[i] >= '0' && t[i] <= '9') || t[i] == '.' || (i == 0 && t[i] == 'v'))) return false;
    return true;
}

static bool sha_ok(const char *h)
{
    if (strlen(h) != 64) return false;
    for (int i = 0; i < 64; i++)
        if (!((h[i] >= '0' && h[i] <= '9') || (h[i] >= 'a' && h[i] <= 'f') || (h[i] >= 'A' && h[i] <= 'F'))) return false;
    return true;
}

// fiq/s/<hw>/update/install {requestId, tag, version, sha256, size, url}. Only tag
// and sha256 are used: the panel reads that release's manifest from GitHub itself,
// installs it only if it is signed with NuVoxel's key (release_key.h), and only if
// its sha256 is the one asked for. The url and size are informational.
static void on_update_install(const cJSON *o)
{
    const cJSON *req = cJSON_GetObjectItem(o, "requestId");
    const cJSON *tag = cJSON_GetObjectItem(o, "tag");
    const cJSON *ver = cJSON_GetObjectItem(o, "version");
    const cJSON *sha = cJSON_GetObjectItem(o, "sha256");
    taskENTER_CRITICAL(&s_upd_mux);
    strlcpy(s_upd_req, cJSON_IsString(req) ? req->valuestring : "", sizeof(s_upd_req));
    strlcpy(s_upd_ver, cJSON_IsString(ver) ? ver->valuestring : "", sizeof(s_upd_ver));
    s_upd_last_state[0] = 0;
    s_upd_last_bucket = -1;
    taskEXIT_CRITICAL(&s_upd_mux);

    if (!cJSON_IsString(tag) || !tag_ok(tag->valuestring)) {
        fiq_report_update_status("failed", -1, "bad_request", "No release tag in the request");
        return;
    }
    if (cJSON_IsString(sha) && !sha_ok(sha->valuestring)) {
        fiq_report_update_status("failed", -1, "bad_request", "The sha256 in the request is not valid");
        return;
    }
    nv_update_err_t err = {0};
    if (!update_install_remote(tag->valuestring, cJSON_IsString(sha) ? sha->valuestring : NULL, &err)) {
        ESP_LOGW(TAG, "update %s from nuvoxel.com refused: %s", tag->valuestring, err.msg);
        fiq_report_update_status("failed", -1, err.code ? err.code : "refused", err.msg);
        return;
    }
    ESP_LOGI(TAG, "update %s asked for by nuvoxel.com", tag->valuestring);
    fiq_report_update_status("accepted", -1, NULL, "");
}

static void on_message(const char *channel, const char *data, int len)
{
    cJSON *o = len > 0 ? cJSON_ParseWithLength(data, len) : NULL;
    if (!o && !strncmp(channel, "machine/", 8)) o = cJSON_CreateObject();   // a cleared retained config: unlinked
    if (!o) return;
    if (!strcmp(channel, "print/job")) {
        // A label for the panel's own printer, on Bluetooth or USB.
        cJSON *o = cJSON_ParseWithLength(data, len);
        const cJSON *job = cJSON_GetObjectItem(o, "jobId");
        const char *on = cJSON_GetStringValue(cJSON_GetObjectItem(o, "transport"));
        lp_info_t lp;
        usb_printer_info_t up;
        lp_info(&lp);
        usb_printer_info(&up);
        // It names the printer when this Panel has both.
        bool usb = on ? !strcmp(on, "usb") : !lp.paired && up.connected;
        if (cJSON_IsString(job)) { if (usb) usb_printer_job(job->valuestring); else lp_print_job(job->valuestring); }
        cJSON_Delete(o);
        return;
    }
    if (!strcmp(channel, "update/install")) {
        on_update_install(o);
        cJSON_Delete(o);
        return;
    }
#if CONFIG_FILLA_PANEL_SHELF
    if (!strncmp(channel, "shelf/", 6)) {           // the rack it is in, slots to light up, a spool to put away
        shelf_message(channel + 6, o);
        cJSON_Delete(o);
        return;
    }
#endif
    if (!strcmp(channel, "spoolman/request")) {
        spoolman_request(o);
        cJSON_Delete(o);
        return;
    }
#if CONFIG_NUVOXEL_RELAY_EINK213
    if (!strcmp(channel, "label/refresh")) {        // what is in its shelf, or how it is shown, changed
        shelf_label_refresh();
        cJSON_Delete(o);
        return;
    }
#endif
    if (!strcmp(channel, "pair/status")) {
        bool paired = cJSON_IsTrue(cJSON_GetObjectItem(o, "paired"));
        const cJSON *code = cJSON_GetObjectItem(o, "pairingCode");
        if (paired && !s_paired) { s_paired = true; nvs_save(); ESP_LOGI(TAG, "paired with nuvoxel.com"); }
        const cJSON *exp = cJSON_GetObjectItem(o, "expiresInSeconds");
        if (paired) set_code(NULL);
        else if (cJSON_IsString(code) && cJSON_IsNumber(exp) && exp->valueint > 0) {
            // A code with its time left; a retained message without one may be stale.
            set_code(code->valuestring);
            s_code_expires_us = esp_timer_get_time() + (int64_t)exp->valueint * 1000000;
        }
    } else if (!strncmp(channel, "machine/", 8)) {
        // fiq/s/<hw>/machine/<machineId>/config (retained): the owner picked this
        // panel under "Connected through" for that machine.
        const char *id = channel + 8, *end = strchr(id, '/');
        size_t n = end ? (size_t)(end - id) : 0;
        const cJSON *proto = cJSON_GetObjectItem(o, "protocol");
        bool unlinked = !proto || cJSON_IsNull(proto);           // the owner removed the link
        // Another machine on the network, or a label to print on one (gateway.c).
        char gid[40] = "";
        if (n > 0 && n < sizeof(gid)) { memcpy(gid, id, n); gid[n] = 0; }
        if (gid[0] && end && !strcmp(end, "/print")) {
            const cJSON *job = cJSON_GetObjectItem(o, "jobId");
            const cJSON *ip = cJSON_GetObjectItem(o, "ip"), *port = cJSON_GetObjectItem(o, "port");
            if (cJSON_IsString(job) && cJSON_IsString(ip)) gateway_print_at(gid, job->valuestring, ip->valuestring, cJSON_IsNumber(port) ? port->valueint : 0);
            else if (cJSON_IsString(job)) gateway_print(gid, job->valuestring);
            cJSON_Delete(o);
            return;
        }
        if (gid[0] && end && !strcmp(end, "/slot")) {
            gateway_slot(gid, o);   // a Bambu AMS slot's filament (bambu_slot.h)
            cJSON_Delete(o);
            return;
        }
        if (gid[0] && end && !strcmp(end, "/config") &&
            (unlinked || !cJSON_IsString(proto) || !s_protocol || strcmp(proto->valuestring, s_protocol)))
            gateway_config(gid, o);   // removes it when unlinked; ignores the panel's own machine
        if (!unlinked && cJSON_IsString(proto) && s_protocol && strcmp(proto->valuestring, s_protocol)) {
            cJSON_Delete(o);
            return;
        }
        if (end && !strcmp(end, "/config") && unlinked && n == strlen(s_machine_id) && !strncmp(s_machine_id, id, n)) {
            s_machine_id[0] = 0;
            nvs_save();
            ESP_LOGI(TAG, "no longer reporting for a machine");
        } else if (end && !strcmp(end, "/config") && !unlinked && n > 0 && n < sizeof(s_machine_id) &&
            (strlen(s_machine_id) != n || strncmp(s_machine_id, id, n))) {
            memcpy(s_machine_id, id, n);
            s_machine_id[n] = 0;
            nvs_save();
            ESP_LOGI(TAG, "reporting for machine %s", s_machine_id);
        }
    }
    cJSON_Delete(o);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base;
    esp_mqtt_event_handle_t ev = data;
    if (id == MQTT_EVENT_CONNECTED) {
        s_connected = true;
        s_caps_resend = s_slots_resend = true;
        pub("status", "{\"online\":true}", 1, true);
        char sub[48];
        snprintf(sub, sizeof(sub), "fiq/s/%s/#", s_hw);
        esp_mqtt_client_subscribe(s_client, sub, 1);
        ESP_LOGI(TAG, "connected as %s", s_hw);
        memstat_mark("nuvoxel.com MQTT up");
    } else if (id == MQTT_EVENT_DISCONNECTED) {
        s_connected = false;
    } else if (id == MQTT_EVENT_DATA && ev->topic && ev->data) {
        char topic[128];
        int tl = ev->topic_len < 127 ? ev->topic_len : 127;
        memcpy(topic, ev->topic, tl);
        topic[tl] = 0;
        char prefix[32];
        int pl = snprintf(prefix, sizeof(prefix), "fiq/s/%s/", s_hw);
        if (!strncmp(topic, prefix, pl)) on_message(topic + pl, ev->data, ev->data_len);
    }
}

// nuvoxel.com's machine states: idle, run, hold, home, jog, tool, alarm, door,
// sleep, offline (anything else shows as "Busy").
static const char *state_key(const panel_model_t *m)
{
    if (m->link != PM_LINK_UP || !m->have_status) return "offline";
    switch (m->state) {
    case PM_IDLE: return "idle";       case PM_RUNNING: return "run";
    case PM_HOLD: return "hold";       case PM_PAUSED:  return "hold";
    case PM_CHANGE: return "tool";     case PM_WAITING: return "hold";
    case PM_HOMING: return "home";     case PM_ALARM:   return "alarm";
    case PM_SLEEP: return "sleep";     default:         return "busy";
    }
}

static char *status_json(const panel_model_t *m)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "protocol", s_protocol);
    cJSON_AddStringToObject(o, "adapter", m->adapter);
    cJSON_AddStringToObject(o, "machineName", m->machine_name);
    cJSON_AddStringToObject(o, "firmware", m->firmware);
    cJSON_AddStringToObject(o, "model", m->mach_model);
    cJSON_AddStringToObject(o, "machineWifiIp", m->mach_wifi_ip);
    cJSON_AddStringToObject(o, "panelHostname", m->hostname);
    cJSON_AddBoolToObject(o, "pairMismatch", m->pair == PM_PAIR_MISMATCH);
    cJSON_AddBoolToObject(o, "linked", m->link == PM_LINK_UP);
    cJSON_AddBoolToObject(o, "fresh", m->have_status && m->status_age_ms < 5000);
    cJSON_AddStringToObject(o, "state", state_key(m));
    cJSON_AddStringToObject(o, "stateWord", m->state_word);
    if (m->state_word[0]) cJSON_AddStringToObject(o, "message", m->state_word);
    if (m->laser_pct >= 0) cJSON_AddNumberToObject(o, "laserPower", m->laser_pct);
    if (m->has_pos) {
        cJSON *p = cJSON_AddObjectToObject(o, "position");
        cJSON_AddNumberToObject(p, "x", m->pos[0]);
        cJSON_AddNumberToObject(p, "y", m->pos[1]);
        cJSON_AddNumberToObject(p, "z", m->pos[2]);
        cJSON_AddBoolToObject(p, "work", m->pos_is_work);
    }
    cJSON_AddNumberToObject(o, "feedRate", m->feed);
    cJSON_AddNumberToObject(o, "spindleRpm", m->spindle);
    cJSON_AddStringToObject(o, "consumable", m->kind == PM_CONSUMABLE_TOOL ? "tool" : "filament");
    cJSON_AddNumberToObject(o, "current", m->current);
    cJSON_AddNumberToObject(o, "toLoad", m->to_load);
    if (m->job_active || m->job_path[0]) {
        cJSON *j = cJSON_AddObjectToObject(o, "job");
        cJSON_AddBoolToObject(j, "active", m->job_active);
        cJSON_AddStringToObject(j, "file", m->job_path);
        char title[96];
        if (pm_job_title(m->job_path, title, sizeof(title))) cJSON_AddStringToObject(j, "name", title);
        cJSON_AddNumberToObject(j, "progress", m->percent);
        cJSON_AddNumberToObject(j, "line", m->line);
        cJSON_AddNumberToObject(j, "percent", m->percent);
        cJSON_AddNumberToObject(j, "elapsedS", m->elapsed_s);
        cJSON_AddNumberToObject(j, "next", m->next);
        cJSON_AddNumberToObject(j, "nextLine", m->next_line);
        cJSON_AddNumberToObject(j, "changesTotal", m->changes_total);
        cJSON_AddNumberToObject(j, "changesDone", m->changes_done);
    }
    if (m->alarm_code || m->state == PM_ALARM) {
        cJSON *a = cJSON_AddObjectToObject(o, "alarm");
        cJSON_AddNumberToObject(a, "code", m->alarm_code);
        cJSON_AddStringToObject(a, "message", m->alarm_text);
    }
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

// ── Telemetry ────────────────────────────────────────────────────────────────
static const char *reset_word(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:  return "Powered on";
    case ESP_RST_SW:       return "Restarted by the firmware";
    case ESP_RST_PANIC:    return "Crashed";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "Stopped responding (watchdog)";
    case ESP_RST_BROWNOUT: return "Power dipped (brownout)";
    case ESP_RST_DEEPSLEEP: return "Woke from sleep";
    case ESP_RST_EXT:      return "Reset button";
    case ESP_RST_USB:      return "Reset over USB";
    default:               return "Unknown";
    }
}

// Every 30 s: what changes (uptime, memory, signal) and, since it is small and the
// server keeps only the last one, what the device is (chip, flash, how it started).
static char *telemetry_json(const panel_model_t *m, int64_t now_us)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(o, "version", app->version);
    cJSON_AddStringToObject(o, "sku", CONFIG_FILLA_PANEL_FIQ_SKU);
    cJSON_AddNumberToObject(o, "uptime", (double)(now_us / 1000000));
    cJSON_AddNumberToObject(o, "freeHeap", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddNumberToObject(o, "minFreeHeap", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    cJSON_AddStringToObject(o, "resetReason", reset_word(esp_reset_reason()));

    bool wired = m->eth_up && m->my_ip[0];
    cJSON_AddStringToObject(o, "ipAddress", wired ? m->my_ip : m->wifi_ip);
    cJSON_AddStringToObject(o, "network", wired ? "ethernet" : "wifi");
    cJSON_AddStringToObject(o, "ethernetIp", wired ? m->my_ip : "");
    cJSON_AddStringToObject(o, "wifiIp", m->wifi_up ? m->wifi_ip : "");
    cJSON_AddStringToObject(o, "wifiSsid", m->wifi_up ? m->wifi_ssid : "");
    int rssi;
    if (m->wifi_up && panel_wifi_rssi(&rssi) && rssi >= -127 && rssi <= 0) cJSON_AddNumberToObject(o, "wifiRssi", rssi);
    cJSON_AddStringToObject(o, "hostname", m->hostname);
    uint8_t mac[6];
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        char ms[18];
        snprintf(ms, sizeof(ms), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        cJSON_AddStringToObject(o, "mac", ms);
    }

    esp_chip_info_t chip;
    esp_chip_info(&chip);
    cJSON_AddStringToObject(o, "chip", CONFIG_IDF_TARGET);
    cJSON_AddNumberToObject(o, "chipRevision", chip.revision);   // 301 = v3.1
    cJSON_AddNumberToObject(o, "chipCores", chip.cores);
    uint32_t flash = 0;
    if (esp_flash_get_size(NULL, &flash) == ESP_OK) cJSON_AddNumberToObject(o, "flashSize", flash);
    size_t psram = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    if (psram) cJSON_AddNumberToObject(o, "psramSize", psram);
    cJSON_AddStringToObject(o, "idfVersion", app->idf_ver);
    char built[40];
    snprintf(built, sizeof(built), "%s %s", app->date, app->time);
    cJSON_AddStringToObject(o, "buildDate", built);
    const esp_partition_t *part = esp_ota_get_running_partition();
    if (part) cJSON_AddStringToObject(o, "partition", part->label);

    cJSON_AddStringToObject(o, "adapter", on_machine(m) ? m->adapter : "");
    cJSON_AddStringToObject(o, "machineName", on_machine(m) ? m->machine_name : "");
    cJSON_AddStringToObject(o, "machineModel", m->mach_model);
    cJSON_AddStringToObject(o, "machineWifiIp", m->mach_wifi_ip);
    char *js = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return js;
}

static void start_mqtt(void)
{
    static char lwt_topic[48];
    snprintf(lwt_topic, sizeof(lwt_topic), "fiq/d/%s/status", s_hw);
    esp_mqtt_client_config_t cfg = {
        .broker.address.uri = CONFIG_FILLA_PANEL_FIQ_BROKER_URL,
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,
        .credentials.username = s_token,
        .credentials.authentication.password = s_secret,
        .session.keepalive = 60,
        .session.last_will = { .topic = lwt_topic, .msg = "{\"online\":false}", .qos = 1, .retain = 1 },
        .network.reconnect_timeout_ms = 5000,
        .buffer.size = 4096,
    };
    s_client = esp_mqtt_client_init(&cfg);
    if (!s_client) { ESP_LOGE(TAG, "mqtt init failed"); return; }
    esp_mqtt_client_register_event(s_client, MQTT_EVENT_ANY, on_event, NULL);
    esp_mqtt_client_start(s_client);
}

static void cloud_task(void *arg)
{
    (void)arg;
    uint32_t seen = UINT32_MAX;
    int64_t last_status = 0, last_tel = 0, last_reg = 0;
#if CONFIG_FILLA_PANEL_SHELF
    static EXT_RAM_BSS_ATTR char caps_sent[8192];
#else
    static EXT_RAM_BSS_ATTR char caps_sent[3072];
#endif
      // panel, hardware, shelf, machine, gamepad and printer
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        panel_model_t m;
        panel_model_snapshot(&m);
        if (!(m.eth_up && m.my_ip[0]) && !m.wifi_up) continue;
        if (m.sys == PM_SYS_RESTARTING) continue;
        int64_t now = esp_timer_get_time();

        if (s_again) { s_again = false; s_token[0] = 0; s_paired = false; s_token_changed = true; last_reg = 0; }
        if (!s_token[0]) {                               // not registered yet
            if (!last_reg || now - last_reg > 5LL * 60 * 1000000) { last_reg = now; do_register(); }
            if (!s_token[0]) continue;
        }
        if (s_client && s_token_changed) {               // MQTT logs in with the token: use the new one
            esp_mqtt_client_stop(s_client);
            esp_mqtt_client_destroy(s_client);
            s_client = NULL;
            s_connected = false;
        }
        s_token_changed = false;
        if (!s_client) start_mqtt();
        // Unclaimed: keep a valid code on screen. Ask for a new one a minute before
        // the shown one runs out (the server says when), or now if none is shown.
        if (!s_paired && (m.fiq_code[0] == 0 || (s_code_expires_us && now > s_code_expires_us - 60LL * 1000000)) &&
            (!last_reg || now - last_reg > 30LL * 1000000)) {
            last_reg = now; do_register();
        }

        if (s_caps_resend) { s_caps_resend = false; caps_sent[0] = 0; }
        if (!s_connected || !s_paired) { caps_sent[0] = 0; continue; }   // unpaired: only "status" and "pair"
        // Capabilities (what the panel and its machine are) on each connection and
        // whenever they change, e.g. the machine's serial learned after pairing.
        {
            cJSON *c = capabilities();
            char *js = c ? cJSON_PrintUnformatted(c) : NULL;
            cJSON_Delete(c);
            if (js && strlen(js) >= sizeof(caps_sent)) ESP_LOGE(TAG, "what this Panel is made of is too long to report: %u", (unsigned)strlen(js));
            else if (js && strcmp(js, caps_sent)) {
                pub("capabilities", js, 1, true);
                strlcpy(caps_sent, js, sizeof(caps_sent));
            }
            cJSON_free(js);
        }
#if CONFIG_FILLA_PANEL_SHELF
        {
            char *js = shelf_slots_json(s_slots_resend);
            s_slots_resend = false;
            if (js) { pub("shelf/slots", js, 1, false); cJSON_free(js); }
            js = shelf_put_json();                     // after where the tags are
            if (js) { pub("shelf/put-away", js, 1, false); cJSON_free(js); }
        }
#endif
        if (now - last_tel > 30LL * 1000000) {
            last_tel = now;
            char *t = telemetry_json(&m, now);
            if (t) { pub("telemetry", t, 0, false); cJSON_free(t); }
        }
        const char *mid = s_machine_id[0] ? s_machine_id : CONFIG_FILLA_PANEL_FIQ_MACHINE_ID;
        bool changed = m.version != seen;
        if (mid[0] && ((changed && now - last_status > CONFIG_FILLA_PANEL_FIQ_STATUS_MIN_MS * 1000LL) ||
                       now - last_status > 30LL * 1000000)) {
            char ch[80];
            snprintf(ch, sizeof(ch), "machine/%s", mid);
            char *js = status_json(&m);
            if (js) { pub(ch, js, 0, false); cJSON_free(js); }
            seen = m.version;
            last_status = now;
        }
    }
}

void fiq_report_start(const char *fiq_protocol)
{
    s_protocol = fiq_protocol;
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(s_hw, sizeof(s_hw), CONFIG_FILLA_PANEL_FIQ_HW_PREFIX "-%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    nvs_load();
    if (strlen(s_secret) != 64) {        // first boot: make the device secret (kept in NVS, never shown)
        uint8_t r[32];
        esp_fill_random(r, sizeof(r));
        for (int i = 0; i < 32; i++) snprintf(s_secret + i * 2, 3, "%02x", r[i]);
        s_token[0] = 0;                  // a token was issued for no secret: register again
        s_paired = false;
        nvs_save();
    }
    if (CONFIG_FILLA_PANEL_FIQ_DEVICE_TOKEN[0]) {
        strlcpy(s_token, CONFIG_FILLA_PANEL_FIQ_DEVICE_TOKEN, sizeof(s_token));
        s_paired = true;
    }
    ESP_LOGI(TAG, "nuvoxel.com: hardware id %s, %s", s_hw, s_paired ? "registered" : s_token[0] ? "waiting for pairing" : "not registered");
    psram_task(cloud_task, "fiq", 8192, NULL, 2, NULL);
}

void fiq_report_stop(void)
{
    if (!s_client) return;
    pub("status", "{\"online\":false}", 1, true);
    vTaskDelay(pdMS_TO_TICKS(500));   // and anything enqueued, such as update/status "restarting"
    esp_mqtt_client_stop(s_client);
}

#else
void fiq_report_start(const char *fiq_protocol) { (void)fiq_protocol; }
void fiq_report_stop(void) {}
bool fiq_report_enabled(void) { return false; }
bool fiq_report_registered(void) { return false; }
bool fiq_report_connected(void) { return false; }
bool fiq_report_refused(void) { return false; }
const char *fiq_report_hardware_id(void) { return ""; }
void fiq_report_register_again(void) {}
char *fiq_report_caps_json(void) { return NULL; }
void fiq_report_caps_changed(void) {}
void fiq_report_update_status(const char *state, int pct, const char *code, const char *msg)
{ (void)state; (void)pct; (void)code; (void)msg; }
bool fiq_report_publish(const char *channel, const char *json, int qos, bool retain)
{ (void)channel; (void)json; (void)qos; (void)retain; return false; }
int fiq_report_http_get(const char *path, uint8_t *out, size_t max, size_t *len)
{ (void)path; (void)out; (void)max; *len = 0; return 0; }
int fiq_report_http_stream(const char *path, fiq_http_data_fn on_data, void *ctx, bool *whole)
{ (void)path; (void)on_data; (void)ctx; *whole = false; return 0; }
int fiq_report_http_post(const char *path, const char *json, uint8_t *out, size_t max, size_t *len)
{ (void)path; (void)json; (void)out; (void)max; *len = 0; return 0; }
#endif

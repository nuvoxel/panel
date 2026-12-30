// FillaPanel — HTTP API. See webapi.h and docs/FILLA-PANEL.md "HTTP API".
#include "logbuf.h"
#include "memstat.h"
#include "screenshot.h"
#include "halo.h"
#include "board.h"
#include "esp_heap_caps.h"
#include <stdlib.h>
#include "webapi.h"
#include "panel_model.h"
#include "panel_id.h"
#include "machine_choice.h"
#include "netcfg.h"
#include "gamepad.h"
#include "lp.h"
#include "panel_wifi.h"
#include "ota.h"
#include "c6_update.h"
#include "update.h"
#include "crash.h"
#include "esp_flash.h"
#include "fiq_report.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_idf_version.h"
#include "cJSON.h"
#include "machine_adapter.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "http";
static const machine_adapter_t *s_adapter;

// ── helpers ──────────────────────────────────────────────────────────────────
static esp_err_t send_json(httpd_req_t *req, const char *status, cJSON *o)
{
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t e = httpd_resp_sendstr(req, s ? s : "{}");
    cJSON_free(s);
    return e;
}

// "the machine is running a job" -> "The machine is running a job."
static void sentence(char *out, size_t n, const char *phrase)
{
    snprintf(out, n, "%s", phrase && phrase[0] ? phrase : "Refused.");
    if (out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
    size_t l = strlen(out);
    if (l && l + 1 < n && !strchr(".!?", out[l - 1])) { out[l] = '.'; out[l + 1] = 0; }
}

// A refusal: {"error": <category>, "reason": <sentence to show>, "detail": <stable fine code>}.
// Categories (Spinnvill docs/fillapanel.md, API v1): unauthorized 401/403, busy 409,
// invalid 400, unsupported 404/405/501, failed 500.
static esp_err_t send_err(httpd_req_t *req, const char *status, const char *category,
                          const char *detail, const char *phrase)
{
    char reason[200];
    sentence(reason, sizeof(reason), phrase);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", category);
    cJSON_AddStringToObject(o, "reason", reason);
    if (detail && detail[0]) cJSON_AddStringToObject(o, "detail", detail);
    return send_json(req, status, o);
}

static esp_err_t send_invalid(httpd_req_t *req, const char *phrase)
{
    return send_err(req, "400 Bad Request", "invalid", "bad_request", phrase);
}

// Writer / gate errors from ota.c (and Wi-Fi changes, which share the gate).
static esp_err_t send_ota_err(httpd_req_t *req, const ota_err_t *err)
{
    const char *c = err->code;
    if (!strcmp(c, "bad_image") || !strcmp(c, "bad_size") || !strcmp(c, "incomplete") || !strcmp(c, "bad_request"))
        return send_err(req, "400 Bad Request", "invalid", c, err->msg);
    if (!strcmp(c, "write_failed") || !strcmp(c, "no_ota_slot") || !strcmp(c, "no_memory") ||
        !strcmp(c, "save_failed") || !strcmp(c, "no_session"))
        return send_err(req, "500 Internal Server Error", "failed", c, err->msg);
    if (!strcmp(c, "wifi_unavailable"))
        return send_err(req, "501 Not Implemented", "unsupported", c, err->msg);
    return send_err(req, "409 Conflict", "busy", c, err->msg);   // the idle gate, update in progress
}

// A success: 2xx with {"message": <sentence to show>, ...extra}.
static esp_err_t send_ok(httpd_req_t *req, const char *status, const char *message, cJSON *extra)
{
    cJSON *o = extra ? extra : cJSON_CreateObject();
    cJSON_AddStringToObject(o, "message", message);
    return send_json(req, status, o);
}

// The peer's IPv4 address (the server socket may be IPv6 with v4-mapped peers).
static void peer_ip(httpd_req_t *req, char *out, size_t n)
{
    struct sockaddr_storage a;
    socklen_t al = sizeof(a);
    snprintf(out, n, "?");
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &al) != 0) return;
    if (a.ss_family == AF_INET) {
        inet_ntoa_r(((struct sockaddr_in *)&a)->sin_addr, out, n);
    } else if (a.ss_family == AF_INET6) {
        const uint8_t *b = (const uint8_t *)&((struct sockaddr_in6 *)&a)->sin6_addr;
        snprintf(out, n, "%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
    }
}

static const char *method_name(int m)
{
    switch (m) {
    case HTTP_GET: return "GET";
    case HTTP_POST: return "POST";
    case HTTP_PUT: return "PUT";
    case HTTP_DELETE: return "DELETE";
    default: return "?";
    }
}

// Bearer token check. Never logs the token. A failure costs the caller 500 ms.
static bool authorized(httpd_req_t *req)
{
    // Like the Z1 itself, an open panel trusts its network: with no admin token
    // set, every endpoint is open. Setting a token (console "token set") locks the
    // changing endpoints.
    if (!netcfg_token_configured()) return true;
    char h[96];
    const char *tok = NULL;
    if (httpd_req_get_hdr_value_str(req, "Authorization", h, sizeof(h)) == ESP_OK && !strncmp(h, "Bearer ", 7))
        tok = h + 7;
    if (!tok || !netcfg_token_ok(tok, strlen(tok))) {
        memset(h, 0, sizeof(h));
        char ip[48];
        peer_ip(req, ip, sizeof(ip));
        ESP_LOGW(TAG, "%s %s: bad or missing token from %s", method_name(req->method), req->uri, ip);
        vTaskDelay(pdMS_TO_TICKS(500));
        httpd_resp_set_hdr(req, "WWW-Authenticate", "Bearer");
        send_err(req, "401 Unauthorized", "unauthorized", "unauthorized", "The admin token is missing or wrong.");
        return false;
    }
    memset(h, 0, sizeof(h));
    return true;
}

// The JSON body, or NULL (empty, over max bytes, unreadable or not JSON).
static cJSON *read_json_max(httpd_req_t *req, int max)
{
    if (req->content_len <= 0 || (int)req->content_len > max) return NULL;
    char *b = calloc(1, req->content_len + 1);
    if (!b) return NULL;
    int got = 0;
    while (got < (int)req->content_len) {
        int r = httpd_req_recv(req, b + got, req->content_len - got);
        if (r <= 0) { free(b); return NULL; }
        got += r;
    }
    cJSON *o = cJSON_Parse(b);
    memset(b, 0, req->content_len);            // may have held a password or key
    free(b);
    return o;
}

static cJSON *read_json(httpd_req_t *req) { return read_json_max(req, 1024); }

// Drain and drop a body nobody reads (POST /reboot may carry "{}").
static void discard_body(httpd_req_t *req)
{
    char b[64];
    size_t left = req->content_len;
    while (left) {
        int r = httpd_req_recv(req, b, left < sizeof(b) ? left : sizeof(b));
        if (r <= 0) break;
        left -= (size_t)r;
    }
}

// A private (10/8, 172.16/12, 192.168/16), link-local (169.254/16) or loopback IPv4.
static bool local_ipv4(const char *s)
{
    struct in_addr a;
    if (!s || !s[0] || !inet_aton(s, &a)) return false;
    uint32_t h = ntohl(a.s_addr);
    return (h >> 24) == 10 || (h >> 20) == ((172u << 4) | 1) || (h >> 16) == ((192u << 8) | 168) ||
           (h >> 16) == ((169u << 8) | 254) || (h >> 24) == 127;
}

static void add_ip(cJSON *o, const char *k, const char *v)
{
    if (local_ipv4(v)) cJSON_AddStringToObject(o, k, v);
    else cJSON_AddNullToObject(o, k);
}

static void add_str_or_null(cJSON *o, const char *k, const char *v)
{
    if (v && v[0]) cJSON_AddStringToObject(o, k, v);
    else cJSON_AddNullToObject(o, k);
}

static const char *pair_word(pm_pair_t p)
{
    switch (p) {
    case PM_PAIR_OK: return "ok";
    case PM_PAIR_NEW: return "new";
    case PM_PAIR_MISMATCH: return "mismatch";
    default: return "none";
    }
}

static const char *sys_word(pm_sys_t s)
{
    switch (s) {
    case PM_SYS_UPDATING: return "updating";
    case PM_SYS_UPDATE_PENDING: return "update-pending";
    case PM_SYS_RESTARTING: return "restarting";
    default: return "normal";
    }
}

static const char *link_word(pm_link_t l)
{
    return l == PM_LINK_UP ? "up" : l == PM_LINK_CONNECTING ? "connecting" : "down";
}

// The panel's idle gate as /info reports it: the machine gate (ota_gate) plus the
// panel's own update/restart state.
static const char *idle_gate(const panel_model_t *m, char *why, size_t n)
{
    if (ota_in_progress()) { snprintf(why, n, "a firmware update is in progress"); return "update_in_progress"; }
    if (m->sys == PM_SYS_RESTARTING) { snprintf(why, n, "the panel is restarting"); return "restart_pending"; }
    return ota_gate(why, n);
}

static cJSON *wifi_json(const panel_model_t *m)
{
    char ssid[33];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    cJSON *w = cJSON_CreateObject();
    cJSON_AddBoolToObject(w, "configured", ssid[0] != 0);
    cJSON_AddBoolToObject(w, "up", m->wifi_up);
    cJSON_AddStringToObject(w, "ssid", ssid);
    add_ip(w, "ip", m->wifi_up ? m->wifi_ip : NULL);
    int rssi;
    if (panel_wifi_rssi(&rssi) && rssi >= -127 && rssi <= 0) cJSON_AddNumberToObject(w, "rssi", rssi);
    else cJSON_AddNullToObject(w, "rssi");
    cJSON_AddBoolToObject(w, "passwordSet", netcfg_wifi_has_password());     // extension
    cJSON_AddBoolToObject(w, "available", panel_wifi_available());          // extension
    return w;
}

static cJSON *halo_json(void);

static cJSON *gamepad_json(void)
{
    gamepad_info_t g;
    gamepad_info(&g);
    cJSON *gp = cJSON_CreateObject();
    cJSON_AddBoolToObject(gp, "supported", g.supported);
    cJSON_AddBoolToObject(gp, "checked", g.checked);
    cJSON_AddBoolToObject(gp, "pairing", g.pairing);
    if (g.paired) {
        cJSON *p = cJSON_AddObjectToObject(gp, "paired");
        cJSON_AddStringToObject(p, "name", g.name);
        cJSON_AddStringToObject(p, "address", g.address);
    } else {
        cJSON_AddNullToObject(gp, "paired");
    }
    cJSON_AddBoolToObject(gp, "connected", g.connected);
    if (g.battery >= 0) cJSON_AddNumberToObject(gp, "battery", g.battery);
    else cJSON_AddNullToObject(gp, "battery");
    if (g.connected && g.rssi >= -127 && g.rssi <= 0) cJSON_AddNumberToObject(gp, "rssi", g.rssi);
    else cJSON_AddNullToObject(gp, "rssi");
    if (g.target && local_ipv4(g.host)) {
        cJSON *sp = cJSON_AddObjectToObject(gp, "spinnvill");
        cJSON_AddStringToObject(sp, "host", g.host);
        cJSON_AddNumberToObject(sp, "port", g.port);
        cJSON_AddBoolToObject(sp, "linked", g.linked);
        cJSON_AddBoolToObject(sp, "armed", g.armed);
    } else {
        cJSON_AddNullToObject(gp, "spinnvill");
    }
    // extensions
    cJSON_AddStringToObject(gp, "detail", g.detail);
    cJSON_AddNumberToObject(gp, "pairingLeftS", g.pairing_left_s);
    return gp;
}

char *webapi_info_json(void)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    const esp_app_desc_t *d = esp_app_get_description();
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    char hw[13];
    snprintf(hw, sizeof(hw), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    bool named = panel_id_name_known();

    // The fields Spinnvill reads (docs/fillapanel.md in Spinnvill, "Panel API, version 1").
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "product", "NuVoxel Panel");
    cJSON_AddNumberToObject(o, "api", 1);
    cJSON_AddStringToObject(o, "id", m.hostname);
    cJSON_AddStringToObject(o, "version", d->version);
    cJSON_AddNumberToObject(o, "uptimeS", (double)(esp_timer_get_time() / 1000000));
    // Internal RAM is the scarce kind: TLS, Wi-Fi and DMA all need it.
    cJSON *hp = cJSON_AddObjectToObject(o, "heap");
    if (hp) {
        cJSON_AddNumberToObject(hp, "internalFree", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        cJSON_AddNumberToObject(hp, "internalLargest", heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
        cJSON_AddNumberToObject(hp, "internalMinEver", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
        cJSON_AddNumberToObject(hp, "dmaFree", heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        cJSON_AddNumberToObject(hp, "psramFree", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    }

    cJSON *mc = cJSON_AddObjectToObject(o, "machine");
    cJSON_AddStringToObject(mc, "adapter", m.adapter);
    cJSON_AddBoolToObject(mc, "attached", m.link == PM_LINK_UP);
    cJSON_AddStringToObject(mc, "name", named ? m.machine_name : "");
    cJSON_AddStringToObject(mc, "model", m.mach_model);
    add_ip(mc, "wifiIp", m.mach_wifi_ip);
    cJSON_AddStringToObject(mc, "link", mc_is(MC_NET) ? "tcp" : mc_is(MC_USB) ? "usb" : "none");
    cJSON_AddStringToObject(mc, "pair", pair_word(m.pair));
    cJSON_AddStringToObject(mc, "pairedName", m.paired_name);
    // extensions
    add_str_or_null(mc, "firmware", m.firmware);
    add_str_or_null(mc, "serial", m.mach_sn);
    add_str_or_null(mc, "usbSerial", m.mach_serial);
    cJSON_AddStringToObject(mc, "linkState", link_word(m.link));
    cJSON_AddStringToObject(mc, "linkDetail", m.link_desc);
    bool fresh = m.have_status && m.status_age_ms <= 5000;
    cJSON_AddBoolToObject(mc, "fresh", fresh);
    add_str_or_null(mc, "state", fresh ? pm_state_name(m.state) : NULL);
    add_str_or_null(mc, "stateWord", fresh ? m.state_word : NULL);
    cJSON_AddBoolToObject(mc, "jobActive", m.job_active);

    cJSON *n = cJSON_AddObjectToObject(o, "network");
    cJSON *eth = cJSON_AddObjectToObject(n, "ethernet");
    cJSON_AddBoolToObject(eth, "up", m.eth_up && m.my_ip[0]);
    add_ip(eth, "ip", m.eth_up ? m.my_ip : NULL);
    cJSON_AddItemToObject(n, "wifi", wifi_json(&m));
    cJSON_AddNumberToObject(n, "httpPort", CONFIG_FILLA_PANEL_HTTP_PORT);   // extension

    cJSON *sy = cJSON_AddObjectToObject(o, "system");
    cJSON_AddStringToObject(sy, "state", sys_word(m.sys));
    cJSON_AddNumberToObject(sy, "progress", m.sys == PM_SYS_UPDATING && m.sys_pct >= 0 ? m.sys_pct : -1);
    cJSON_AddStringToObject(sy, "message", m.sys_msg);
    cJSON_AddItemToObject(sy, "lastRestart", crash_json());

    char why[96], reason[100];
    const char *g = idle_gate(&m, why, sizeof(why));
    cJSON *idle = cJSON_AddObjectToObject(o, "idle");
    cJSON_AddBoolToObject(idle, "ok", g == NULL);
    if (g) { sentence(reason, sizeof(reason), why); cJSON_AddStringToObject(idle, "reason", reason); }
    else cJSON_AddNullToObject(idle, "reason");
    add_str_or_null(idle, "detail", g);                                       // extension

    cJSON_AddBoolToObject(o, "adminConfigured", netcfg_token_configured());
    cJSON_AddItemToObject(o, "gamepad", gamepad_json());
    cJSON_AddItemToObject(o, "halo", halo_json());

    // Extensions: more about the panel, its bridge and Filla IQ.
    cJSON *p = cJSON_AddObjectToObject(o, "panel");
    char name[48];
    snprintf(name, sizeof(name), "%s%s", named ? m.machine_name : m.hostname, CONFIG_FILLA_PANEL_Z1_NAME_SUFFIX);
    cJSON_AddStringToObject(p, "announcedAs", name);
    cJSON_AddStringToObject(p, "hostname", m.hostname);
    cJSON_AddStringToObject(p, "sku", CONFIG_FILLA_PANEL_FIQ_SKU);
    cJSON_AddStringToObject(p, "image", CONFIG_FILLA_PANEL_IMAGE_ID);
    cJSON_AddStringToObject(p, "version", d->version);
    cJSON_AddStringToObject(p, "hardwareId", hw);
    cJSON_AddStringToObject(p, "project", d->project_name);
    char built[40];
    snprintf(built, sizeof(built), "%s %s", d->date, d->time);
    cJSON_AddStringToObject(p, "built", built);
    cJSON_AddStringToObject(p, "idf", esp_get_idf_version());
    cJSON_AddStringToObject(p, "partition", ota_running_partition());
    cJSON_AddStringToObject(p, "imageState", ota_image_state());

    cJSON *b = cJSON_AddObjectToObject(o, "bridge");
    cJSON_AddNumberToObject(b, "port", CONFIG_FILLA_PANEL_Z1_LISTEN_PORT);
    cJSON_AddBoolToObject(b, "appConnected", m.client);
    add_ip(b, "appIp", m.client ? m.client_ip : NULL);
    cJSON_AddBoolToObject(b, "transferActive", s_adapter && s_adapter->transfer_active && s_adapter->transfer_active());

    cJSON *f = cJSON_AddObjectToObject(o, "fillaiq");
    cJSON_AddBoolToObject(f, "enabled", fiq_report_enabled());
    cJSON_AddBoolToObject(f, "registered", fiq_report_registered());
    add_str_or_null(f, "pairingCode", m.fiq_code);

    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

// ── handlers ─────────────────────────────────────────────────────────────────
static esp_err_t h_info(httpd_req_t *req)
{
    char *s = webapi_info_json();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t e = httpd_resp_sendstr(req, s ? s : "{}");
    cJSON_free(s);
    return e;
}

static esp_err_t h_auth(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    return send_ok(req, "200 OK", "The panel accepts this admin token.", NULL);
}

// The C6's firmware (c6_update.h). GET: what it runs, and how an update is going. POST: the image.
#define C6_IMAGE_MAX (1536 * 1024)
static esp_err_t h_c6_get(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    c6_info_t i;
    c6_info(&i);
    cJSON *o = cJSON_CreateObject();
    add_str_or_null(o, "version", i.version[0] ? i.version : NULL);
    cJSON_AddBoolToObject(o, "updating", i.busy);
    cJSON_AddNumberToObject(o, "percent", i.percent);
    return send_ok(req, "200 OK", i.message, o);
}
static esp_err_t h_c6_post(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    char why[96], ver[32];
    if (ota_gate(why, sizeof(why))) return send_err(req, "409 Conflict", "conflict", "busy", why);
    if (req->content_len == 0 || req->content_len > C6_IMAGE_MAX) return send_err(req, "400 Bad Request", "invalid", "bad_size", "Send network_adapter.bin, up to 1.5 MB.");
    // All of it first: what goes to the C6 does not depend on the network it may itself be.
    size_t n = req->content_len, at = 0;
    uint8_t *img = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!img) return send_err(req, "500 Internal Server Error", "failed", "no_memory", "The panel is out of memory.");
    for (int waits = 0; at < n; ) {
        int k = httpd_req_recv(req, (char *)img + at, n - at < 8192 ? n - at : 8192);
        if (k == HTTPD_SOCK_ERR_TIMEOUT && ++waits < 5) continue;
        if (k <= 0) { free(img); return ESP_FAIL; }
        waits = 0;
        at += (size_t)k;
    }
    const char *bad = c6_image_check(img, n, ver);
    if (bad) { free(img); return send_err(req, "400 Bad Request", "invalid", "bad_image", bad); }
    if (!c6_update_start(img, n)) return send_err(req, "409 Conflict", "conflict", "busy", "An update is already going.");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", ver);
    return send_ok(req, "202 Accepted", "Updating the C6. The panel restarts when it is done.", o);
}

static esp_err_t h_ota(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    if (req->content_len <= 0)
        return send_err(req, "411 Length Required", "invalid", "bad_size", "Send the image with a Content-Length.");
    char src[48];
    peer_ip(req, src, sizeof(src));
    ota_err_t err = {0};
    if (!ota_begin(req->content_len, src, &err)) return send_ota_err(req, &err);
    char *buf = malloc(8192);
    if (!buf) { ota_abort("no memory"); return send_err(req, "500 Internal Server Error", "failed", "no_memory", "The panel is out of memory."); }
    size_t left = req->content_len;
    int timeouts = 0;
    while (left) {
        int r = httpd_req_recv(req, buf, left < 8192 ? left : 8192);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) continue;
        if (r <= 0) { free(buf); ota_abort("upload interrupted"); return ESP_FAIL; }
        timeouts = 0;
        if (!ota_write(buf, (size_t)r, &err)) { free(buf); return send_ota_err(req, &err); }
        left -= (size_t)r;
    }
    free(buf);
    if (!ota_finish(&err)) return send_ota_err(req, &err);
    char why[96], msg[200];
    const char *g = ota_gate(why, sizeof(why));
    if (g) snprintf(msg, sizeof(msg), "The update is stored; the panel restarts into it once idle (%s).", why);
    else snprintf(msg, sizeof(msg), "The update is stored; the panel is restarting into it.");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "restart", g ? "deferred" : "now");
    add_str_or_null(o, "waitingFor", g);
    return send_ok(req, "200 OK", msg, o);
}

// ── updates from GitHub (update.c) ───────────────────────────────────────────
// GET /update: the last check. POST /update/check: check now (async).
// POST /update/install {"allowUnofficial": bool}: install the last checked release.
static cJSON *update_json(void)
{
    update_info_t u;
    update_info(&u);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "running", nv_update_running_version());
    cJSON_AddStringToObject(o, "image", CONFIG_FILLA_PANEL_IMAGE_ID);
    cJSON_AddStringToObject(o, "source", CONFIG_FILLA_PANEL_RELEASE_BASE);
    cJSON_AddBoolToObject(o, "checked", u.checked);
    if (u.age_s >= 0) cJSON_AddNumberToObject(o, "checkedSecondsAgo", (double)u.age_s);
    else cJSON_AddNullToObject(o, "checkedSecondsAgo");
    if (u.ok) {
        cJSON *r = cJSON_AddObjectToObject(o, "latest");
        cJSON_AddStringToObject(r, "version", u.rel.version);
        cJSON_AddStringToObject(r, "tag", u.rel.tag);
        cJSON_AddBoolToObject(r, "official", u.rel.signed_official);   // kept: signer == "nuvoxel"
        static const char *const signer[] = {"none", "maker", "nuvoxel"};
        cJSON_AddStringToObject(r, "signer", signer[u.rel.signer <= NV_SIGNER_NUVOXEL ? u.rel.signer : 0]);
        cJSON_AddStringToObject(r, "label", u.rel.label);
        cJSON_AddBoolToObject(r, "newer", u.rel.newer);
        cJSON_AddNumberToObject(r, "size", u.rel.size);
        cJSON_AddNumberToObject(r, "minDriverProto", u.rel.min_driver_proto);
    } else {
        cJSON_AddNullToObject(o, "latest");
    }
    add_str_or_null(o, "error", u.error[0] ? u.error : NULL);
    add_str_or_null(o, "errorCode", u.error_code[0] ? u.error_code : NULL);
    cJSON_AddBoolToObject(o, "installing", ota_in_progress());
    cJSON_AddBoolToObject(o, "restartPending", nv_update_restart_pending());
    return o;
}

static esp_err_t h_update_get(httpd_req_t *req)
{
    return send_json(req, "200 OK", update_json());
}

static esp_err_t h_update_check(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    update_check_now();
    return send_ok(req, "202 Accepted", "The panel is checking for a new release; read GET /api/v1/update in a few seconds.", NULL);
}

static esp_err_t h_update_install(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    bool allow = in && cJSON_IsTrue(cJSON_GetObjectItem(in, "allowUnofficial"));
    cJSON_Delete(in);
    ota_err_t err = {0};
    if (!update_install(allow, &err)) {
        if (!strcmp(err.code, "unofficial")) return send_err(req, "409 Conflict", "confirm", err.code, err.msg);
        return send_ota_err(req, &err);
    }
    return send_ok(req, "202 Accepted", "The panel is downloading the release; it restarts into it once the machine is idle.", NULL);
}

// GET /crash: the stored core dump (ELF), for `idf.py coredump-info -c <file>`.
// It holds RAM contents, so it needs the admin token. DELETE /crash clears it.
static esp_err_t h_crash_get(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    size_t addr = 0, size = 0;
    if (!crash_dump_location(&addr, &size))
        return send_err(req, "404 Not Found", "not_found", "no_crash", "No crash is stored on the panel.");
    char *buf = malloc(4096);
    if (!buf) return send_err(req, "500 Internal Server Error", "failed", "no_memory", "The panel is out of memory.");
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"panel-coredump.elf\"");
    esp_err_t e = ESP_OK;
    for (size_t off = 0; off < size && e == ESP_OK; ) {
        size_t n = size - off < 4096 ? size - off : 4096;
        e = esp_flash_read(NULL, buf, addr + off, n);
        if (e == ESP_OK) e = httpd_resp_send_chunk(req, buf, n);
        off += n;
    }
    free(buf);
    httpd_resp_send_chunk(req, NULL, 0);
    return e;
}

static esp_err_t h_crash_delete(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    if (!crash_clear()) return send_err(req, "501 Not Implemented", "unsupported", "no_coredump_partition",
                                        "This panel has no crash dump partition; flash it over USB once to add one.");
    return send_ok(req, "200 OK", "The stored crash is cleared.", NULL);
}

static esp_err_t h_reboot(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    ota_err_t err = {0};
    if (!ota_restart("Restarting (requested over the network)", true, &err)) return send_ota_err(req, &err);
    return send_ok(req, "202 Accepted", "The panel is restarting. The machine is not touched.", NULL);
}

static esp_err_t h_wifi_get(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    panel_model_t m;
    panel_model_snapshot(&m);
    return send_json(req, "200 OK", wifi_json(&m));
}

// {"ssid": "Shop", "password": "..."}; ssid "" forgets; password "" = open network,
// or keep the stored password when the SSID is the stored one. {"clear": true} also forgets.
static esp_err_t h_wifi_post(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    if (!in) return send_invalid(req, "Send JSON: {\"ssid\": ..., \"password\": ...}.");
    const cJSON *ssid = cJSON_GetObjectItem(in, "ssid");
    const cJSON *pass = cJSON_GetObjectItem(in, "password");
    bool clear = cJSON_IsTrue(cJSON_GetObjectItem(in, "clear")) || (cJSON_IsString(ssid) && !ssid->valuestring[0]);
    if (!clear && !cJSON_IsString(ssid)) { cJSON_Delete(in); return send_invalid(req, "ssid is 0-32 characters (\"\" forgets the network)."); }
    if (pass && !cJSON_IsString(pass) && !cJSON_IsNull(pass)) { cJSON_Delete(in); return send_invalid(req, "password is a string."); }
    ota_err_t err = {0};
    char code[32];
    bool ok = panel_wifi_change(clear ? NULL : ssid->valuestring, cJSON_IsString(pass) ? pass->valuestring : "",
                                code, err.msg, sizeof(err.msg));
    err.code = code;
    char net[33];
    snprintf(net, sizeof(net), "%s", clear ? "" : ssid->valuestring);
    if (cJSON_IsString(pass)) memset(pass->valuestring, 0, strlen(pass->valuestring));
    cJSON_Delete(in);
    if (!ok) return send_ota_err(req, &err);
    char msg[120];
    if (clear) snprintf(msg, sizeof(msg), "The panel's Wi-Fi is forgotten.");
    else snprintf(msg, sizeof(msg), "The panel joins \"%s\" now. Ethernet stays its main link.", net);
    return send_ok(req, "200 OK", msg, NULL);
}

// Extension: {"action":"accept"|"forget"} or {"name": ..., "wifiIp": ...} for the attached machine.
// GET /api/v1/machines: the machines this Panel can be for, and the chosen one.
// PUT {"kind": "usb"|"network"|"linked"|"none", "id": ...}: choose one of them.
static const char *const k_kind[] = { "none", "usb", "network", "linked" };
static esp_err_t h_machines_get(httpd_req_t *req)
{
    mc_machine_t cur, *l = calloc(MC_LIST_MAX, sizeof(*l));
    if (!l) return httpd_resp_send_500(req);
    mc_get(&cur);
    int n = mc_list(l, MC_LIST_MAX);
    cJSON *o = cJSON_CreateObject(), *c = cJSON_AddObjectToObject(o, "chosen"), *a = cJSON_AddArrayToObject(o, "machines");
    cJSON_AddStringToObject(c, "kind", k_kind[cur.kind]);
    cJSON_AddStringToObject(c, "id", cur.id);
    cJSON_AddStringToObject(c, "name", cur.name);
    for (int i = 0; i < n; i++) {
        cJSON *m = cJSON_CreateObject();
        cJSON_AddStringToObject(m, "kind", k_kind[l[i].kind]);
        cJSON_AddStringToObject(m, "id", l[i].id);
        cJSON_AddStringToObject(m, "name", l[i].name);
        if (l[i].ip[0]) cJSON_AddStringToObject(m, "ip", l[i].ip);
        cJSON_AddItemToArray(a, m);
    }
    free(l);
    return send_json(req, "200 OK", o);
}

static esp_err_t h_machines_put(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    const char *kind = cJSON_GetStringValue(cJSON_GetObjectItem(in, "kind")), *id = cJSON_GetStringValue(cJSON_GetObjectItem(in, "id"));
    mc_machine_t pick = {0}, *l = calloc(MC_LIST_MAX, sizeof(*l));
    bool found = kind && !strcmp(kind, "none");
    int n = l ? mc_list(l, MC_LIST_MAX) : 0;
    for (int i = 0; i < n && kind && !found; i++)
        if (!strcmp(k_kind[l[i].kind], kind) && (l[i].kind == MC_USB || (id && !strcmp(l[i].id, id)))) { pick = l[i]; found = true; }
    free(l);
    cJSON_Delete(in);
    if (!found) return send_invalid(req, "Send the kind and id of one of the machines in GET /api/v1/machines.");
    char msg[120];
    if (!mc_set(&pick, msg, sizeof(msg))) return send_err(req, "409 Conflict", "busy", "machine_busy", msg);
    return send_ok(req, "200 OK", msg, NULL);
}

static esp_err_t h_machine_pair(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    if (!in) return send_invalid(req, "Send JSON: {\"action\": \"accept\"|\"forget\"} or {\"name\": ..., \"wifiIp\": ...}.");
    const cJSON *action = cJSON_GetObjectItem(in, "action");
    const cJSON *name = cJSON_GetObjectItem(in, "name");
    const cJSON *ip = cJSON_GetObjectItem(in, "wifiIp");
    const char *msg = NULL;
    esp_err_t r = ESP_OK;
    if (cJSON_IsString(action) && !strcmp(action->valuestring, "accept")) {
        if (panel_id_accept()) msg = "The panel is paired with the attached machine.";
        else r = ESP_ERR_INVALID_STATE;
    } else if (cJSON_IsString(action) && !strcmp(action->valuestring, "forget")) {
        panel_id_forget();
        msg = "The panel's machine pairing is forgotten.";
    } else if ((cJSON_IsString(name) && strlen(name->valuestring) <= 31) || (cJSON_IsString(ip) && local_ipv4(ip->valuestring))) {
        panel_id_set_manual(cJSON_IsString(name) ? name->valuestring : NULL,
                            cJSON_IsString(ip) && local_ipv4(ip->valuestring) ? ip->valuestring : NULL);
        msg = "The machine's details are set.";
    } else {
        r = ESP_ERR_INVALID_ARG;
    }
    cJSON_Delete(in);
    if (r == ESP_ERR_INVALID_STATE)
        return send_err(req, "409 Conflict", "busy", "no_machine", "No identified machine is attached.");
    if (r != ESP_OK)
        return send_invalid(req, "Send {\"action\": \"accept\"|\"forget\"} or {\"name\": ..., \"wifiIp\": <private IPv4>}.");
    return send_ok(req, "200 OK", msg, NULL);
}

#if CONFIG_FILLA_PANEL_HTTP_MACHINE_CONTROL
// Bench testing only (Kconfig, off in releases): the screen's Machine controls over the
// network, through the same adapter calls and so the same rules.
static esp_err_t h_control_get(httpd_req_t *req)
{
    const machine_adapter_t *a = &g_machine_adapter;
    if (!a->manual_refusal) return send_err(req, "501 Not Implemented", "unsupported", "no_controls", "This adapter has no machine controls.");
    cJSON *o = cJSON_CreateObject();
    const char *j = a->manual_refusal(true), *m = a->manual_refusal(false);
    if (j) cJSON_AddStringToObject(o, "jogRefusal", j); else cJSON_AddNullToObject(o, "jogRefusal");
    if (m) cJSON_AddStringToObject(o, "manualRefusal", m); else cJSON_AddNullToObject(o, "manualRefusal");
    return send_json(req, "200 OK", o);
}

static esp_err_t h_control_post(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    const machine_adapter_t *a = &g_machine_adapter;
    if (!a->stop) return send_err(req, "501 Not Implemented", "unsupported", "no_controls", "This adapter has no machine controls.");
    cJSON *in = read_json(req);
    const cJSON *op = in ? cJSON_GetObjectItem(in, "op") : NULL;
    const char *why = "unknown op";
    bool known = true;
    if (!cJSON_IsString(op)) known = false;
    else if (!strcmp(op->valuestring, "stop")) why = a->stop();
    else if (!strcmp(op->valuestring, "unlock")) why = a->unlock();
    else if (!strcmp(op->valuestring, "reset")) why = a->reset();
    else if (!strcmp(op->valuestring, "jog")) {
        const cJSON *ax = cJSON_GetObjectItem(in, "axis"), *mm = cJSON_GetObjectItem(in, "mm"), *sp = cJSON_GetObjectItem(in, "speed");
        if (cJSON_IsString(ax) && strlen(ax->valuestring) == 1 && cJSON_IsNumber(mm) && cJSON_IsNumber(sp))
            why = a->jog(ax->valuestring[0], (float)mm->valuedouble, (float)sp->valuedouble);
        else known = false;
    } else known = false;
    cJSON_Delete(in);
    if (!known) return send_invalid(req, "Send {\"op\": \"stop\"|\"unlock\"|\"reset\"} or {\"op\": \"jog\", \"axis\": \"X\", \"mm\": 0.1, \"speed\": 0.02}.");
    if (why) return send_err(req, "409 Conflict", "busy", "refused", why);
    return send_ok(req, "200 OK", "Sent.", NULL);
}
#endif

// Extension: {"hostname": "<a-z0-9->" | null}.
static esp_err_t h_hostname(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    const cJSON *h = in ? cJSON_GetObjectItem(in, "hostname") : NULL;
    esp_err_t e = ESP_ERR_INVALID_ARG;
    if (cJSON_IsString(h)) e = netcfg_set_hostname(h->valuestring);
    else if (cJSON_IsNull(h)) e = netcfg_set_hostname("");
    cJSON_Delete(in);
    if (e != ESP_OK) return send_invalid(req, "hostname is 1-32 of a-z, 0-9 and '-', or null to derive it from the machine.");
    panel_id_refresh();
    char host[40], msg[96];
    panel_id_hostname(host, sizeof(host));
    snprintf(msg, sizeof(msg), "The panel is %s from its next DHCP lease.", host);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "hostname", host);
    return send_ok(req, "200 OK", msg, o);
}

// POST /gamepad/pair: a pairing window of GAMEPAD_PAIR_WINDOW_S; DELETE /gamepad:
// forget the paired pad. 501 while the panel has no working Bluetooth.
static esp_err_t h_gp_pair(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    char msg[200];
    if (!gamepad_pair(msg, sizeof(msg)))
        return send_err(req, "501 Not Implemented", "unsupported", "gamepad_unsupported", msg);
    return send_ok(req, "200 OK", msg, NULL);
}

// The Bluetooth label printer (lp.h): GET its state; POST /printer/pair searches
// 10 s for one; POST /printer/test prints a test label; DELETE forgets it.
static esp_err_t h_lp_get(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    lp_info_t p;
    lp_info(&p);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "bluetooth", p.supported);
    cJSON_AddBoolToObject(o, "paired", p.paired);
    cJSON_AddBoolToObject(o, "searching", p.searching);
    cJSON_AddBoolToObject(o, "connected", p.connected);
    cJSON_AddBoolToObject(o, "printing", p.printing);
    cJSON_AddStringToObject(o, "name", p.name);
    cJSON_AddStringToObject(o, "address", p.addr);
    if (p.battery >= 0) cJSON_AddNumberToObject(o, "battery", p.battery);
    cJSON_AddBoolToObject(o, "paperLoaded", p.paper);
    cJSON_AddBoolToObject(o, "coverClosed", p.cover);
    return send_ok(req, "200 OK", p.detail, o);
}

static esp_err_t lp_reply(httpd_req_t *req, bool (*fn)(char *, size_t))
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    char msg[160];
    if (!fn(msg, sizeof(msg))) return send_err(req, "409 Conflict", "conflict", "printer_refused", msg);
    return send_ok(req, "200 OK", msg, NULL);
}
static esp_err_t h_lp_pair(httpd_req_t *req)   { return lp_reply(req, lp_pair); }
static esp_err_t h_lp_test(httpd_req_t *req)   { return lp_reply(req, lp_test); }
static esp_err_t h_lp_forget(httpd_req_t *req) { return lp_reply(req, lp_forget); }

static esp_err_t h_gp_forget(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    char msg[200];
    if (!gamepad_forget(msg, sizeof(msg)))
        return send_err(req, "501 Not Implemented", "unsupported", "gamepad_unsupported", msg);
    return send_ok(req, "200 OK", msg, NULL);
}

// PUT {"host": <private IPv4>, "port": 1-65535, "key": <32 hex>}: where the remote
// gamepad goes. The panel starts a session at once (gamepad.c).
static esp_err_t h_gp_target_put(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json(req);
    const cJSON *host = in ? cJSON_GetObjectItem(in, "host") : NULL;
    const cJSON *port = in ? cJSON_GetObjectItem(in, "port") : NULL;
    const cJSON *key = in ? cJSON_GetObjectItem(in, "key") : NULL;
    esp_err_t e = ESP_ERR_INVALID_ARG;
    if (cJSON_IsString(host) && local_ipv4(host->valuestring) && cJSON_IsNumber(port) &&
        port->valuedouble == (double)port->valueint && cJSON_IsString(key))
        e = netcfg_set_gamepad_target(host->valuestring, port->valueint, key->valuestring);
    if (cJSON_IsString(key)) memset(key->valuestring, 0, strlen(key->valuestring));
    cJSON_Delete(in);
    if (e == ESP_ERR_INVALID_ARG)
        return send_invalid(req, "Send {\"host\": <private IPv4>, \"port\": 1-65535, \"key\": <32 hex characters>}.");
    if (e != ESP_OK) return send_err(req, "500 Internal Server Error", "failed", "save_failed", "The panel could not store it.");
    gamepad_target_changed();
    return send_ok(req, "200 OK", "The panel sends its gamepad to this Spinnvill.", NULL);
}

static esp_err_t h_gp_target_delete(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    if (netcfg_set_gamepad_target(NULL, 0, NULL) != ESP_OK)
        return send_err(req, "500 Internal Server Error", "failed", "save_failed", "The panel could not forget it.");
    gamepad_target_changed();
    return send_ok(req, "200 OK", "The panel no longer sends its gamepad anywhere.", NULL);
}

// ── PUT /api/v1/job: what the app that sent the job calls it and its tools ──────
// {"title": "monitor-v1-board · Holes (PTH)", "file": "spinnvill-….nc",
//  "tools": [{"number": 4, "name": "Corn bit Ø0.6 × 3 mm", "kind": "flat end mill",
//             "diameter": 0.6, "fluteLength": 3, "shankDiameter": 3.175,
//             "tipAngle": 30, "tipDiameter": 0.1}]}
// Replaces what the panel knew: tools left out are forgotten. Only "tools" is needed.
#define JOB_BODY_MAX 8192

static pm_shape_t shape_of(const char *kind)
{
    if (!kind) return PM_SHAPE_NONE;
    if (strstr(kind, "laser") || strstr(kind, "probe")) return PM_SHAPE_NONE;
    if (strstr(kind, "ball")) return PM_SHAPE_BALL;
    if (strstr(kind, "drill")) return PM_SHAPE_DRILL;
    if (strstr(kind, "engrav") || strstr(kind, "chamfer") || strstr(kind, "v-bit") ||
        strstr(kind, "dovetail") || strstr(kind, "tapered"))
        return PM_SHAPE_VBIT;
    return PM_SHAPE_FLAT;
}

// The coating's color family, from the library's coating, else the tool's name.
static uint8_t coating_of(const char *coat, const char *name)
{
    const char *src[2] = { coat, name };
    for (int i = 0; i < 2; i++) {
        const char *c = src[i];
        if (!c || !c[0]) continue;
        if (strcasestr(c, "altin") || strcasestr(c, "tialn")) return PM_COAT_ALTIN;
        if (strcasestr(c, "dlc") || strcasestr(c, "diamond")) return PM_COAT_DLC;
        if (strcasestr(c, "blue")) return PM_COAT_BLUE;
        if (i == 0 ? strcasestr(c, "tin") != NULL : strstr(c, "TiN") != NULL) return PM_COAT_TIN;
    }
    return PM_COAT_NONE;
}

static float num_or(const cJSON *o, const char *key, float fallback, float max)
{
    const cJSON *v = cJSON_GetObjectItem(o, key);
    if (!cJSON_IsNumber(v) || !(v->valuedouble >= 0) || v->valuedouble > max) return fallback;
    return (float)v->valuedouble;
}

static esp_err_t h_job_put(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    cJSON *in = read_json_max(req, JOB_BODY_MAX);
    const cJSON *tools = in ? cJSON_GetObjectItem(in, "tools") : NULL;
    if (!cJSON_IsArray(tools)) {
        cJSON_Delete(in);
        return send_invalid(req, "Send {\"tools\": [{\"number\": 1, \"name\": \"…\", \"kind\": \"flat end mill\", \"diameter\": 3.175}], \"title\": \"…\", \"file\": \"…\"}, at most 8 KB.");
    }
    panel_model_clear_consumable_info();
    int known = 0;
    const cJSON *t;
    cJSON_ArrayForEach(t, tools) {
        const cJSON *num = cJSON_GetObjectItem(t, "number");
        const cJSON *name = cJSON_GetObjectItem(t, "name");
        const cJSON *kind = cJSON_GetObjectItem(t, "kind");
        // The probe goes by the machine's own number (T9999 on the Z1): keep which one it is.
        if (cJSON_IsString(kind) && strcasestr(kind->valuestring, "probe")) {
            const char *nm = cJSON_IsString(name) ? name->valuestring : "";
            pm_probe_t ps = strcasestr(nm, "rod") ? PM_PROBE_ROD
                          : strcasestr(nm, "wired probe") && !strcasestr(nm, "3d") ? PM_PROBE_WIRED
                          : PM_PROBE_3D;
            if (strncasecmp(nm, "Makera ", 7) == 0) nm += 7;   // "3D Probe Rod" is name enough
            panel_model_set_probe(ps, nm);
            known++;
            continue;
        }
        if (!cJSON_IsNumber(num) || num->valuedouble != (double)num->valueint ||
            num->valueint < 0 || num->valueint >= PM_CATALOG_MAX)
            continue;
        int id = num->valueint;
        panel_model_set_consumable_info(id, cJSON_IsString(name) ? name->valuestring : "", false, 0, 0, 0);
        pm_bit_geom_t g = {
            .shape = shape_of(cJSON_IsString(kind) ? kind->valuestring : NULL),
            .diameter_mm = num_or(t, "diameter", 0, 100),
            .flute_mm = num_or(t, "fluteLength", 0, 200),
            .shank_mm = num_or(t, "shankDiameter", 0, 100),
            .tip_deg = num_or(t, "tipAngle", 0, 180),
            .tip_mm = num_or(t, "tipDiameter", 0, 100),
        };
        const char *nm = cJSON_IsString(name) ? name->valuestring : "";
        const cJSON *coat = cJSON_GetObjectItem(t, "coating");
        g.coating = coating_of(cJSON_IsString(coat) ? coat->valuestring : "", nm);
        g.flutes = (uint8_t)num_or(t, "flutes", 0, 12);
        g.corn = strcasestr(nm, "corn") != NULL;
        if (g.diameter_mm <= 0) g.shape = PM_SHAPE_NONE;
        panel_model_set_bit_geom(id, g.shape == PM_SHAPE_NONE ? NULL : &g);
        known++;
    }
    const cJSON *title = cJSON_GetObjectItem(in, "title");
    const cJSON *file = cJSON_GetObjectItem(in, "file");
    panel_model_set_job_title(cJSON_IsString(title) && title->valuestring[0] ? title->valuestring : NULL,
                              cJSON_IsString(file) ? file->valuestring : NULL);
    cJSON_Delete(in);
    ESP_LOGI(TAG, "job described: %d tools", known);
    char msg[80];
    snprintf(msg, sizeof(msg), "The panel shows %d tool%s for this job.", known, known == 1 ? "" : "s");
    return send_ok(req, "200 OK", msg, NULL);
}

static esp_err_t h_job_delete(httpd_req_t *req)
{
    if (!authorized(req)) return ESP_OK;
    discard_body(req);
    panel_model_clear_consumable_info();
    panel_model_set_job_title(NULL, NULL);
    return send_ok(req, "200 OK", "The panel forgot the job's tools and title.", NULL);
}

static esp_err_t h_options(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Authorization, Content-Type");
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t h_not_found(httpd_req_t *req, httpd_err_code_t code)
{
    (void)code;
    return send_err(req, "404 Not Found", "unsupported", "not_found", "This panel has no such API.");
}

static esp_err_t h_bad_method(httpd_req_t *req, httpd_err_code_t code)
{
    (void)code;
    return send_err(req, "405 Method Not Allowed", "unsupported", "method_not_allowed", "This API does not take that method.");
}

// GET /api/v1/log[?since=N] — the panel's recent log as plain text. Open like /info.
// X-Log-Next is the offset to pass as `since` next time; X-Log-First is the oldest
// offset still held (a gap means older text was overwritten).
static esp_err_t h_log(httpd_req_t *req)
{
    uint64_t since = 0;
    char q[64], v[24];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "since", v, sizeof(v)) == ESP_OK)
        since = strtoull(v, NULL, 10);
    size_t cap = CONFIG_FILLA_PANEL_LOGBUF_KB * 1024;
    char *out = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out) return send_err(req, "500 Internal Server Error", "failed", "no_memory", "Out of memory.");
    uint64_t first = 0, next = 0;
    size_t n = logbuf_read(since, out, cap, &first, &next);
    char hv[24];
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Expose-Headers", "X-Log-First, X-Log-Next");
    snprintf(hv, sizeof(hv), "%llu", (unsigned long long)first);
    httpd_resp_set_hdr(req, "X-Log-First", hv);
    char hn[24];
    snprintf(hn, sizeof(hn), "%llu", (unsigned long long)next);
    httpd_resp_set_hdr(req, "X-Log-Next", hn);
    esp_err_t e = httpd_resp_send(req, out, n);
    free(out);
    return e;
}

// GET /api/v1/mem — where the RAM goes: tasks and their stacks, heaps, boot marks. Open like /info.
static esp_err_t h_mem(httpd_req_t *req) { return send_json(req, "200 OK", memstat_json()); }

// GET /api/v1/mem/trace — live allocations with callers (bench builds with CONFIG_FILLA_PANEL_MEM_TRACE).
static esp_err_t h_mem_trace(httpd_req_t *req) { return memstat_trace_send(req); }

// GET /api/v1/screen — what the display shows now, as a 24-bit BMP. Open like /info.
static esp_err_t h_screen(httpd_req_t *req) { return screenshot_send(req); }

// The ring as it is now, with what a client needs to animate it the same way
// (timings in docs/FILLA-PANEL.md "Halo over the API"; they match halo.c's render()).
static cJSON *halo_json(void)
{
    halo_pattern_t p;
    halo_rgb_t a, b;
    uint8_t br;
    halo_get(&p, &a, &b, &br);
    char ca[8], cb[8];
    snprintf(ca, sizeof(ca), "#%02x%02x%02x", a.r, a.g, a.b);
    snprintf(cb, sizeof(cb), "#%02x%02x%02x", b.r, b.g, b.b);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "pattern", halo_pattern_name(p));
    cJSON_AddStringToObject(o, "color", ca);
    cJSON_AddStringToObject(o, "color2", cb);
    cJSON_AddNumberToObject(o, "brightness", br);
#if CONFIG_FILLA_PANEL_SCREEN_320
    cJSON_AddNumberToObject(o, "leds", 0);
#else
    cJSON_AddNumberToObject(o, "leds", HALO_COUNT);
#endif
    return o;
}

#if CONFIG_FILLA_PANEL_SHELF
#include "shelf.h"
#endif
#if CONFIG_FILLA_PANEL_WIFI_SETUP
void webapi_more(httpd_handle_t h);
#endif
void webapi_start(const machine_adapter_t *adapter)
{
    s_adapter = adapter;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = CONFIG_FILLA_PANEL_HTTP_PORT;
    cfg.ctrl_port = 32769;
    cfg.max_uri_handlers = 40;
#if CONFIG_FILLA_PANEL_SCREEN_320
    cfg.max_uri_handlers = 48;
    cfg.stack_size = 12288;              // /api/v1/screen draws the screen on this task
    cfg.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
    cfg.stack_size = 8192;
#endif
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 4;
    cfg.recv_wait_timeout = 10;
    cfg.send_wait_timeout = 10;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    httpd_handle_t h = NULL;
    if (httpd_start(&h, &cfg) != ESP_OK) { ESP_LOGE(TAG, "HTTP API failed to start on :%d", cfg.server_port); return; }
    const httpd_uri_t uris[] = {
        { .uri = "/api/v1/info",              .method = HTTP_GET,     .handler = h_info },
        { .uri = "/api/v1/log",               .method = HTTP_GET,     .handler = h_log },
        { .uri = "/api/v1/screen",            .method = HTTP_GET,     .handler = h_screen },
        { .uri = "/api/v1/mem",               .method = HTTP_GET,     .handler = h_mem },
        { .uri = "/api/v1/mem/trace",         .method = HTTP_GET,     .handler = h_mem_trace },
        { .uri = "/api/v1/auth",              .method = HTTP_GET,     .handler = h_auth },
        { .uri = "/api/v1/ota",               .method = HTTP_POST,    .handler = h_ota },
        { .uri = "/api/v1/c6",                .method = HTTP_GET,     .handler = h_c6_get },
        { .uri = "/api/v1/c6",                .method = HTTP_POST,    .handler = h_c6_post },
        { .uri = "/api/v1/reboot",            .method = HTTP_POST,    .handler = h_reboot },
        { .uri = "/api/v1/update",            .method = HTTP_GET,     .handler = h_update_get },
        { .uri = "/api/v1/crash",             .method = HTTP_GET,     .handler = h_crash_get },
        { .uri = "/api/v1/crash",             .method = HTTP_DELETE,  .handler = h_crash_delete },
        { .uri = "/api/v1/update/check",      .method = HTTP_POST,    .handler = h_update_check },
        { .uri = "/api/v1/update/install",    .method = HTTP_POST,    .handler = h_update_install },
        { .uri = "/api/v1/wifi",              .method = HTTP_GET,     .handler = h_wifi_get },
        { .uri = "/api/v1/wifi",              .method = HTTP_POST,    .handler = h_wifi_post },
        { .uri = "/api/v1/gamepad/pair",      .method = HTTP_POST,    .handler = h_gp_pair },
        { .uri = "/api/v1/printer",           .method = HTTP_GET,     .handler = h_lp_get },
        { .uri = "/api/v1/printer",           .method = HTTP_DELETE,  .handler = h_lp_forget },
        { .uri = "/api/v1/printer/pair",      .method = HTTP_POST,    .handler = h_lp_pair },
        { .uri = "/api/v1/printer/test",      .method = HTTP_POST,    .handler = h_lp_test },
        { .uri = "/api/v1/gamepad",           .method = HTTP_DELETE,  .handler = h_gp_forget },
        { .uri = "/api/v1/gamepad/spinnvill", .method = HTTP_PUT,     .handler = h_gp_target_put },
        { .uri = "/api/v1/gamepad/spinnvill", .method = HTTP_DELETE,  .handler = h_gp_target_delete },
        { .uri = "/api/v1/machines",          .method = HTTP_GET,     .handler = h_machines_get },
        { .uri = "/api/v1/machines",          .method = HTTP_PUT,     .handler = h_machines_put },
        { .uri = "/api/v1/machine/pair",      .method = HTTP_POST,    .handler = h_machine_pair },
        { .uri = "/api/v1/hostname",          .method = HTTP_POST,    .handler = h_hostname },
        { .uri = "/api/v1/job",               .method = HTTP_PUT,     .handler = h_job_put },
        { .uri = "/api/v1/job",               .method = HTTP_DELETE,  .handler = h_job_delete },
#if CONFIG_FILLA_PANEL_HTTP_MACHINE_CONTROL
        { .uri = "/api/v1/machine/control",   .method = HTTP_GET,     .handler = h_control_get },
        { .uri = "/api/v1/machine/control",   .method = HTTP_POST,    .handler = h_control_post },
#endif
        { .uri = "/api/v1/*",                 .method = HTTP_OPTIONS, .handler = h_options },
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) httpd_register_uri_handler(h, &uris[i]);
    httpd_register_err_handler(h, HTTPD_404_NOT_FOUND, h_not_found);
    httpd_register_err_handler(h, HTTPD_405_METHOD_NOT_ALLOWED, h_bad_method);
#if CONFIG_FILLA_PANEL_WIFI_SETUP
    webapi_more(h);                      // the setup page (relay_web.c)
#endif
#if CONFIG_FILLA_PANEL_SHELF
    shelf_api_register(h);
#endif
    ESP_LOGI(TAG, "HTTP API on :%d (admin token %s)", cfg.server_port,
             netcfg_token_configured() ? "set: changes need it" : "not set: open, like the Z1");
    ota_note_http_up();
}

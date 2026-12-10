// FillaPanel — panel settings in NVS. See netcfg.h.
#include "netcfg.h"
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "esp_log.h"
#include "mbedtls/sha256.h"
#include "sdkconfig.h"

static const char *TAG = "netcfg";
#define NS "fp_net"

static SemaphoreHandle_t s_mx;
static char s_ssid[33];
static char s_pass[65];
static char s_host[33];
static char s_token[65];
static char s_gp_host[16];
static char s_gp_port[6];
static char s_gp_key[33];

static void load_str(nvs_handle_t h, const char *key, char *out, size_t n)
{
    size_t len = n;
    if (nvs_get_str(h, key, out, &len) != ESP_OK) out[0] = 0;
}

void netcfg_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        load_str(h, "ssid", s_ssid, sizeof(s_ssid));
        load_str(h, "pass", s_pass, sizeof(s_pass));
        load_str(h, "host", s_host, sizeof(s_host));
        load_str(h, "token", s_token, sizeof(s_token));
        load_str(h, "gp_host", s_gp_host, sizeof(s_gp_host));
        load_str(h, "gp_port", s_gp_port, sizeof(s_gp_port));
        load_str(h, "gp_key", s_gp_key, sizeof(s_gp_key));
        nvs_close(h);
    }
    ESP_LOGI(TAG, "Wi-Fi %s%s%s; admin token %s", s_ssid[0] ? "\"" : "not configured",
             s_ssid, s_ssid[0] ? "\"" : "",
             s_token[0] ? "set (NVS)" : CONFIG_FILLA_PANEL_ADMIN_TOKEN[0] ? "set (menuconfig)" : "not set: API open, like the Z1");
}

static esp_err_t save(const char *key, const char *val)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(NS, NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    e = (val && val[0]) ? nvs_set_str(h, key, val) : nvs_erase_key(h, key);
    if (e == ESP_ERR_NVS_NOT_FOUND) e = ESP_OK;
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e;
}

static void copy_locked(char *dst, size_t n, const char *src)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(dst, src, n);
    xSemaphoreGive(s_mx);
}

void netcfg_wifi_ssid(char *ssid, size_t n) { copy_locked(ssid, n, s_ssid); }
bool netcfg_wifi_has_password(void) { return s_pass[0] != 0; }
void netcfg_wifi_password(char *pass, size_t n) { copy_locked(pass, n, s_pass); }

esp_err_t netcfg_wifi_save(const char *ssid, const char *pass)
{
    if (ssid && strlen(ssid) > 32) return ESP_ERR_INVALID_ARG;
    if (pass && pass[0] && (strlen(pass) < 8 || strlen(pass) > 63)) return ESP_ERR_INVALID_ARG;
    esp_err_t e = save("ssid", ssid);
    if (e == ESP_OK) e = save("pass", (ssid && ssid[0]) ? pass : NULL);
    if (e != ESP_OK) return e;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_ssid, ssid ? ssid : "", sizeof(s_ssid));
    strlcpy(s_pass, (ssid && ssid[0] && pass) ? pass : "", sizeof(s_pass));
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, "Wi-Fi %s%s", s_ssid[0] ? "set to " : "cleared", s_ssid);
    return ESP_OK;
}

void netcfg_hostname_override(char *buf, size_t n) { copy_locked(buf, n, s_host); }

esp_err_t netcfg_set_hostname(const char *h)
{
    size_t len = h ? strlen(h) : 0;
    if (len > 32) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < len; i++)
        if (!(islower((unsigned char)h[i]) || isdigit((unsigned char)h[i]) || (h[i] == '-' && i && i + 1 < len)))
            return ESP_ERR_INVALID_ARG;
    esp_err_t e = save("host", h);
    if (e == ESP_OK) copy_locked(s_host, sizeof(s_host), h ? h : "");
    return e;
}

static const char *token(void) { return s_token[0] ? s_token : CONFIG_FILLA_PANEL_ADMIN_TOKEN; }

bool netcfg_token_configured(void) { return token()[0] != 0; }

bool netcfg_token_ok(const char *presented, size_t len)
{
    uint8_t want[32], got[32];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    const char *t = token();
    bool configured = t[0] != 0;
    mbedtls_sha256((const unsigned char *)t, strlen(t), want, 0);
    xSemaphoreGive(s_mx);
    mbedtls_sha256((const unsigned char *)presented, len, got, 0);
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) diff |= want[i] ^ got[i];
    memset(want, 0, sizeof(want));
    return configured && len > 0 && diff == 0;
}

esp_err_t netcfg_set_token(const char *t)
{
    if (t && t[0]) {
        if (strlen(t) < 16 || strlen(t) > 64) return ESP_ERR_INVALID_ARG;
        for (const char *c = t; *c; c++) if (*c < 0x21 || *c > 0x7e) return ESP_ERR_INVALID_ARG;
    }
    esp_err_t e = save("token", t);
    if (e == ESP_OK) copy_locked(s_token, sizeof(s_token), t ? t : "");
    ESP_LOGI(TAG, "admin token %s", (t && t[0]) ? "changed" : "cleared from NVS");
    return e;
}

bool netcfg_gamepad_target(char *host, size_t n, int *port)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool set = s_gp_host[0] && s_gp_key[0];
    strlcpy(host, set ? s_gp_host : "", n);
    if (port) *port = set ? atoi(s_gp_port) : 0;
    xSemaphoreGive(s_mx);
    return set;
}

void netcfg_gamepad_key(char *key, size_t n) { copy_locked(key, n, s_gp_key); }

esp_err_t netcfg_set_gamepad_target(const char *host, int port, const char *key)
{
    char p[6] = "";
    if (host && host[0]) {
        if (strlen(host) > 15 || port < 1 || port > 65535 || !key || strlen(key) != 32) return ESP_ERR_INVALID_ARG;
        for (const char *c = key; *c; c++) if (!isxdigit((unsigned char)*c)) return ESP_ERR_INVALID_ARG;
        snprintf(p, sizeof(p), "%d", port);
    } else {
        host = NULL; key = NULL;
    }
    char k[33] = "";
    if (key) for (int i = 0; i < 32; i++) k[i] = (char)tolower((unsigned char)key[i]);
    esp_err_t e = save("gp_host", host);
    if (e == ESP_OK) e = save("gp_port", p);
    if (e == ESP_OK) e = save("gp_key", k);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_gp_host, e == ESP_OK && host ? host : "", sizeof(s_gp_host));
    strlcpy(s_gp_port, e == ESP_OK ? p : "", sizeof(s_gp_port));
    strlcpy(s_gp_key, e == ESP_OK ? k : "", sizeof(s_gp_key));
    xSemaphoreGive(s_mx);
    memset(k, 0, sizeof(k));
    if (host) ESP_LOGI(TAG, "remote gamepad target %s:%d (key stored)", host, port);
    else ESP_LOGI(TAG, "remote gamepad target cleared");
    return e;
}

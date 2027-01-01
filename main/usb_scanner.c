#include "usb_scanner.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "fiq_report.h"
#include "psram_task.h"
#include "usb_port.h"

static const char *TAG = "scanner";

// ── the code: looked up on a task of its own ─────────────────────────────────
static QueueHandle_t s_q;
static SemaphoreHandle_t s_mx;
static EXT_RAM_BSS_ATTR code_t s_last;
static volatile uint32_t s_ver;

static void set(const code_t *c) { xSemaphoreTake(s_mx, portMAX_DELAY); s_last = *c; s_ver++; xSemaphoreGive(s_mx); }
uint32_t usb_scanner_version(void) { return s_ver; }
void usb_scanner_last(code_t *o)
{
    memset(o, 0, sizeof(*o));
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *o = s_last;
    xSemaphoreGive(s_mx);
}
static void field(const cJSON *o, const char *k, char *out, size_t n) { const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(o, k)); strlcpy(out, s ? s : "", n); }

static void look_up(void *arg)
{
    (void)arg;
    static EXT_RAM_BSS_ATTR uint8_t buf[4096];
    for (char code[SCAN_MAX + 1];;) {
        if (xQueueReceive(s_q, code, portMAX_DELAY) != pdTRUE) continue;
        code_t c = {.state = CODE_LOOKING};
        strlcpy(c.code, code, sizeof(c.code));
        set(&c);
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "code", code);
        char *body = cJSON_PrintUnformatted(b), hex[10];
        cJSON_Delete(b);
        size_t n = 0;
        int st = body ? fiq_report_http_post("/api/v1/scan/barcode", body, buf, sizeof(buf), &n) : 0;
        cJSON_free(body);
        cJSON *o = st == 200 && n < sizeof(buf) ? cJSON_ParseWithLength((char *)buf, n) : NULL;
        const cJSON *p = cJSON_GetObjectItem(o, "product");
        c.state = !o ? CODE_NO_ANSWER : cJSON_IsObject(p) ? CODE_FOUND : CODE_UNKNOWN;
        field(p, "name", c.name, sizeof(c.name));
        field(p, "brand", c.brand, sizeof(c.brand));
        field(p, "material", c.material, sizeof(c.material));
        field(p, "colorName", c.color, sizeof(c.color));
        field(p, "colorHex", hex, sizeof(hex));
        unsigned r, g, bl;
        if (sscanf(hex, "#%2x%2x%2x", &r, &g, &bl) == 3) { c.has_color = true; c.r = (uint8_t)r; c.g = (uint8_t)g; c.b = (uint8_t)bl; }
        const cJSON *h = cJSON_GetObjectItem(o, "have");
        c.have = cJSON_IsNumber(h) ? h->valueint : 0;
        field(o, "where", c.where, sizeof(c.where));
        field(o, "putAway", c.item, sizeof(c.item));
        cJSON_Delete(o);
        if (st == 404 || st == 405) strlcpy(c.where, "nuvoxel.com cannot look up codes yet.", sizeof(c.where));
        ESP_LOGI(TAG, "%s: %s", code, c.state == CODE_FOUND ? c.name : c.state == CODE_UNKNOWN ? "not in the catalog" : "no answer");
        set(&c);
    }
}
void usb_scanner_code(const char *code)
{
    if (!s_q) {
        s_mx = xSemaphoreCreateMutex();
        s_q = xQueueCreate(4, SCAN_MAX + 1);
        psram_task(look_up, "barcode", 10240, NULL, 3, NULL);   // never writes flash
    }
    char c[SCAN_MAX + 1];
    strlcpy(c, code, sizeof(c));
    xQueueSend(s_q, c, 0);
}

#if USB_PORT
// ── the scanner ──────────────────────────────────────────────────────────────
static usb_transfer_t *s_in;
static volatile bool s_run, s_back;               // s_back: the transfer is ours again
static scan_t s_scan;
static char s_code[SCAN_MAX + 1];

static void on_keys(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED && scan_report(&s_scan, t->data_buffer, (size_t)t->actual_num_bytes, esp_timer_get_time() / 1000, s_code))
        usb_scanner_code(s_code);
    if (s_run && t->status == USB_TRANSFER_STATUS_COMPLETED && usb_host_transfer_submit(t) == ESP_OK) return;
    s_back = true;
}
static void detach(usb_dev_t *d)
{
    if (!s_in) return;
    s_run = false;
    if (!s_back) { usb_port_stop(d, d->pick.ep_in, false); usb_port_pump(d, 500, &s_back); }
    usb_host_interface_release(d->client, d->dev, d->pick.intf);
    if (s_back) usb_host_transfer_free(s_in);
    s_in = NULL;
}
static bool attach(usb_dev_t *d)
{
    if (usb_host_interface_claim(d->client, d->dev, d->pick.intf, d->pick.alt) != ESP_OK) { usb_port_note(d, false, "It could not be opened"); return false; }
    usb_port_control(d, 0x21, 0x0B, 0, d->pick.intf, NULL, 0);      // the plain keyboard reports
    usb_port_control(d, 0x21, 0x0A, 0, d->pick.intf, NULL, 0);      // only when a key changes
    memset(&s_scan, 0, sizeof(s_scan));
    int len = (8 + d->pick.mps_in - 1) / d->pick.mps_in * d->pick.mps_in;
    s_back = true;
    if (usb_host_transfer_alloc((size_t)len, 0, &s_in) != ESP_OK) { s_in = NULL; usb_host_interface_release(d->client, d->dev, d->pick.intf); return false; }
    s_in->device_handle = d->dev; s_in->bEndpointAddress = d->pick.ep_in; s_in->callback = on_keys; s_in->num_bytes = len;
    s_run = true; s_back = false;
    if (usb_host_transfer_submit(s_in) != ESP_OK) { s_back = true; detach(d); usb_port_note(d, false, "It could not be read"); return false; }
    usb_port_note(d, true, "");
    return true;
}
static void tick(usb_dev_t *d)
{
    if (!d || !s_in) return;
    if (scan_idle(&s_scan, esp_timer_get_time() / 1000, s_code)) usb_scanner_code(s_code);
    if (s_back && s_run) {                                          // a read failed, and it is still there
        usb_port_stop(d, d->pick.ep_in, true);
        s_back = false;
        if (usb_host_transfer_submit(s_in) != ESP_OK) s_back = true;
    }
}
const usb_driver_t usb_drv_scanner = {USB_SCANNER, attach, detach, tick};
#endif

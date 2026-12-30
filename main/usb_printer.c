#include "usb_printer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdkconfig.h"

#if CONFIG_FILLA_PANEL_Z1_LINK_USB
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fiq_report.h"
#include "psram_task.h"
#include "usb_port.h"

static const char *TAG = "usb_print";
#define CHUNK 4096
#define MAX_BITMAP (1024 * 1024)
typedef struct { char job[40]; } job_t;              // "": the test label

static usb_transfer_t *s_out, *s_in;
static SemaphoreHandle_t s_out_done, s_in_done, s_use;   // s_use: held while a label is on its way
static usb_dev_t *volatile s_d;                      // NULL: none, or it is going
static volatile bool s_out_busy, s_in_busy, s_asked;
static up_lang_t s_lang;
static volatile int s_width, s_dpi = 203, s_pick_width = 384;
static volatile bool s_printing;
static char s_note[96], s_model[40];
static QueueHandle_t s_q;

static void out_done(usb_transfer_t *t) { (void)t; s_out_busy = false; xSemaphoreGive(s_out_done); }
static void in_done(usb_transfer_t *t)  { (void)t; s_in_busy = false; xSemaphoreGive(s_in_done); }

// From the printing task; the port's task runs the callbacks.
static bool move(usb_transfer_t *t, volatile bool *busy, SemaphoreHandle_t done, uint8_t ep, int ms)
{
    usb_dev_t *d = s_d;
    if (!d || !t || *busy) return false;
    xSemaphoreTake(done, 0);
    *busy = true;
    if (usb_host_transfer_submit(t) != ESP_OK) { *busy = false; return false; }
    if (xSemaphoreTake(done, pdMS_TO_TICKS(ms)) != pdTRUE) {
        if ((d = s_d)) usb_port_stop(d, ep, true);
        xSemaphoreTake(done, pdMS_TO_TICKS(1000));
        return false;
    }
    return t->status == USB_TRANSFER_STATUS_COMPLETED;
}
// A printer out of labels stops taking data: 20 s for somebody to see to it.
static bool put(const void *p, size_t n)
{
    for (const uint8_t *b = p; n; ) {
        size_t k = n < CHUNK ? n : CHUNK;
        if (!s_out || !s_d) return false;
        memcpy(s_out->data_buffer, b, k);
        s_out->num_bytes = (int)k;
        if (!move(s_out, &s_out_busy, s_out_done, s_out->bEndpointAddress, 20000)) return false;
        b += k; n -= k;
    }
    return true;
}
static int getvar(const char *name)
{
    char q[64], r[65] = "";
    snprintf(q, sizeof(q), "! U1 getvar \"%s\"\r\n", name);
    if (!s_in || !put(q, strlen(q))) return 0;
    size_t got = 0;
    for (int i = 0; i < 4 && got < sizeof(r) - 1; i++) {
        s_in->num_bytes = s_in->data_buffer_size;
        if (!move(s_in, &s_in_busy, s_in_done, s_in->bEndpointAddress, 1000)) break;
        size_t k = (size_t)s_in->actual_num_bytes;
        if (k > sizeof(r) - 1 - got) k = sizeof(r) - 1 - got;
        memcpy(r + got, s_in->data_buffer, k);
        got += k; r[got] = 0;
        char *a = strchr(r, '"');
        if (a && strchr(a + 1, '"')) return atoi(a + 1);
    }
    return 0;
}

static void say(const char *t) { strlcpy(s_note, t, sizeof(s_note)); }
static void status(const char *job, const char *st, const char *why)
{
    char b[256];
    if (!job[0]) return;
    if (why) snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"%s\",\"errorMessage\":\"%s\"}", job, st, why);
    else snprintf(b, sizeof(b), "{\"jobId\":\"%s\",\"status\":\"%s\"}", job, st);
    fiq_report_publish("print/status", b, 1, false);
}

static const char *send_bitmap(uint8_t *bmp, int row, int rows)
{
    char h[96];
    if (s_lang == UP_ZPL) {
        int k = snprintf(h, sizeof(h), "^XA^PW%d^LL%d^LH0,0^FO0,0^GFA,%d,%d,%d,", row * 8, rows, row * rows, row * rows, row);
        if (!put(h, (size_t)k)) return "The label printer stopped answering";
        static const char hex[] = "0123456789ABCDEF";
        char line[512];
        for (int i = 0; i < row * rows; ) {
            int m = 0;
            for (; m < (int)sizeof(line) && i < row * rows; i++) { line[m++] = hex[bmp[i] >> 4]; line[m++] = hex[bmp[i] & 15]; }
            if (!put(line, (size_t)m)) return "The label printer stopped answering";
        }
        return put("^FS^XZ\r\n", 8) ? NULL : "The label printer stopped answering";
    }
    if (s_lang == UP_TSPL) for (int i = 0; i < row * rows; i++) bmp[i] = (uint8_t)~bmp[i];     // there 0 prints
    if (!put(h, up_head(s_lang, row, rows, s_dpi, h, sizeof(h))) || !put(bmp, (size_t)row * (size_t)rows) ||
        !put(h, up_tail(s_lang, h, sizeof(h)))) return "The label printer stopped answering";
    return NULL;
}

static const char *print(const job_t *j)
{
    if (!s_d) return "The USB label printer is not plugged in";
    if (s_lang == UP_NONE) return "Panel does not know this printer's language";
    if (s_lang == UP_ZPL && !s_asked) {                       // it can say; others cannot
        s_asked = true;
        int w = getvar("ezpl.print_width"), dpi = getvar("head.resolution.in_dpi");
        if (w > 0 && w <= 2048) s_width = w;
        if (dpi >= 100 && dpi <= 600) s_dpi = dpi;
        fiq_report_caps_changed();
    }
    int width = s_width ? s_width : s_lang == UP_ZPL ? 832 : s_pick_width, row = (width + 7) / 8;
    if (!j->job[0]) {
        int rows = s_dpi;                                     // an inch: a frame with a checkerboard in it
        uint8_t *b = heap_caps_calloc((size_t)rows, (size_t)row, MALLOC_CAP_SPIRAM);
        if (!b) return "The panel is out of memory";
        for (int y = 0; y < rows; y++) for (int x = 0; x < width; x++)
            if (x < 6 || y < 6 || x >= width - 6 || y >= rows - 6 || (x > 48 && x < width - 48 && y > 48 && y < rows - 48 && (x / 24 + y / 24) % 2 == 0))
                b[y * row + x / 8] |= (uint8_t)(0x80 >> (x % 8));
        const char *why = send_bitmap(b, row, rows);
        free(b);
        return why;
    }
    char path[160];
    size_t len = 0;
    uint8_t *b = heap_caps_malloc(MAX_BITMAP, MALLOC_CAP_SPIRAM);
    if (!b) return "The panel is out of memory";
    const char *why = NULL;
    // ZPL as nuvoxel.com writes it, in the printer's own font; else, or for the others, a bitmap.
    if (s_lang == UP_ZPL) {
        snprintf(path, sizeof(path), "/api/v1/label/render?jobId=%s&width=%d&dpi=%d&format=zpl", j->job, width, s_dpi);
        int st = fiq_report_http_get(path, b, MAX_BITMAP, &len);
        size_t a = 0, e = len;
        while (a < e && b[a] <= ' ') a++;
        while (e > a && b[e - 1] <= ' ') e--;
        if (st == 200 && len < MAX_BITMAP && e - a > 6 && !memcmp(b + a, "^XA", 3) && !memcmp(b + e - 3, "^XZ", 3)) {
            if (!put(b + a, e - a) || !put("\r\n", 2)) why = "The label printer stopped answering";
            free(b);
            return why;
        }
    }
    snprintf(path, sizeof(path), "/api/v1/label/render?jobId=%s&width=%d&dpi=%d&format=raw", j->job, width, s_dpi);
    int st = fiq_report_http_get(path, b, MAX_BITMAP, &len);
    if (st != 200) why = st ? "The label could not be rendered" : "nuvoxel.com did not answer";
    else if (len >= MAX_BITMAP) why = "The label is too long for the panel";
    else if (len < (size_t)row) why = "The label rendered empty";
    else why = send_bitmap(b, row, (int)(len / (size_t)row));
    free(b);
    return why;
}

static void print_task(void *arg)
{
    (void)arg;
    for (job_t j;;) {
        if (xQueueReceive(s_q, &j, portMAX_DELAY) != pdTRUE) continue;
        xSemaphoreTake(s_use, portMAX_DELAY);
        s_printing = true;
        status(j.job, "printing", NULL);
        const char *why = print(&j);
        s_printing = false;
        xSemaphoreGive(s_use);
        ESP_LOGI(TAG, "%s: %s", j.job[0] ? j.job : "test label", why ? why : "sent");
        say(why ? why : "Label printed");
        status(j.job, why ? "failed" : "done", why);
    }
}

// ── on the port's task ───────────────────────────────────────────────────────
static void detach(usb_dev_t *d)
{
    if (!s_out) return;
    s_d = NULL;                                               // nothing more is sent
    for (int i = 0; i < 40; i++) {                            // the printing task lets go of its transfer
        if (s_out_busy) usb_port_stop(d, d->pick.ep_out, false);
        if (s_in_busy) usb_port_stop(d, d->pick.ep_in, false);
        usb_port_pump(d, 50, NULL);
        if (xSemaphoreTake(s_use, 0) == pdTRUE) {
            if (!s_out_busy) usb_host_transfer_free(s_out);
            if (s_in && !s_in_busy) usb_host_transfer_free(s_in);
            s_out = s_in = NULL;
            s_out_busy = s_in_busy = false;
            xSemaphoreGive(s_use);
            break;
        }
    }
    usb_host_interface_release(d->client, d->dev, d->pick.intf);
}
static bool attach(usb_dev_t *d)
{
    if (!s_q) {
        s_out_done = xSemaphoreCreateBinary();
        s_in_done = xSemaphoreCreateBinary();
        s_use = xSemaphoreCreateMutex();
        s_q = xQueueCreate(6, sizeof(job_t));
        psram_task(print_task, "usb_print", 12288, NULL, 4, NULL);   // never writes flash
    }
    if (s_out) {                                              // the last one went while a label was on its way
        if (xSemaphoreTake(s_use, 0) != pdTRUE) { usb_port_note(d, false, "Unplug it and plug it in again"); return false; }
        if (!s_out_busy) usb_host_transfer_free(s_out);
        if (s_in && !s_in_busy) usb_host_transfer_free(s_in);
        s_out = s_in = NULL; s_out_busy = s_in_busy = false;
        xSemaphoreGive(s_use);
    }
    if (usb_host_interface_claim(d->client, d->dev, d->pick.intf, d->pick.alt) != ESP_OK) { usb_port_note(d, false, "It could not be opened"); return false; }
    // Its IEEE 1284 id: two bytes of length, then the text.
    uint8_t raw[512] = {0};
    char id[512] = "";
    int n = usb_port_control(d, 0xA1, 0, 0, (uint16_t)(d->pick.intf << 8 | d->pick.alt), raw, sizeof(raw) - 1);
    if (n > 2) memcpy(id, raw + 2, (size_t)n - 2);
    s_lang = up_language(id, d->info.vid);
    if (!up_id_field(id, "MDL", "MODEL", s_model, sizeof(s_model))) strlcpy(s_model, d->info.name, sizeof(s_model));
    ESP_LOGI(TAG, "\"%s\" speaks %s", s_model, s_lang ? up_lang_name(s_lang) : "nothing Panel knows");
    s_width = 0; s_dpi = 203; s_asked = false; s_note[0] = 0;
    if (usb_host_transfer_alloc(CHUNK, 0, &s_out) != ESP_OK) { s_out = NULL; usb_host_interface_release(d->client, d->dev, d->pick.intf); return false; }
    s_out->device_handle = d->dev; s_out->bEndpointAddress = d->pick.ep_out; s_out->callback = out_done;
    if (d->pick.ep_in && usb_host_transfer_alloc(d->pick.mps_in, 0, &s_in) == ESP_OK) {
        s_in->device_handle = d->dev; s_in->bEndpointAddress = d->pick.ep_in; s_in->callback = in_done;
    }
    s_d = d;
    usb_port_note(d, s_lang != UP_NONE, s_lang ? "" : "Panel does not know its language");
    return true;
}
const usb_driver_t usb_drv_printer = {USB_PRINTER, attach, detach, NULL};

void usb_printer_info(usb_printer_info_t *o)
{
    memset(o, 0, sizeof(*o));
    usb_info_t u[USB_DEVS];
    int n = usb_port_list(u);
    for (int i = 0; i < n && !o->connected; i++) if (u[i].kind == USB_PRINTER && u[i].working) {
        o->connected = true;
        o->printing = s_printing;
        strlcpy(o->name, s_model, sizeof(o->name));
        strlcpy(o->maker, u[i].maker, sizeof(o->maker));
        strlcpy(o->serial, u[i].serial, sizeof(o->serial));
        snprintf(o->id, sizeof(o->id), "%04X:%04X", u[i].vid, u[i].pid);
        strlcpy(o->language, up_lang_name(s_lang), sizeof(o->language));
        o->dpi = s_dpi;
        o->width_dots = s_width ? s_width : s_lang == UP_ZPL ? 832 : s_pick_width;
        strlcpy(o->note, s_note, sizeof(o->note));
    }
}
void usb_printer_job(const char *id)
{
    job_t j = {0};
    if (!id || !id[0] || strlen(id) >= sizeof(j.job)) return;
    strlcpy(j.job, id, sizeof(j.job));
    if (!s_q || !s_d) status(id, "failed", "The USB label printer is not plugged in");
    else if (xQueueSend(s_q, &j, 0) != pdTRUE) status(id, "failed", "The panel's print queue is full");
}
bool usb_printer_test(char *m, size_t n)
{
    job_t j = {0};
    if (!s_q || !s_d) { snprintf(m, n, "No USB label printer is plugged in."); return false; }
    if (xQueueSend(s_q, &j, 0) != pdTRUE) { snprintf(m, n, "The print queue is full."); return false; }
    snprintf(m, n, "Printing a test label.");
    return true;
}
void usb_printer_width(int dots) { s_pick_width = dots >= 96 && dots <= 2048 ? dots : s_pick_width < 576 ? 576 : s_pick_width < 832 ? 832 : 384; fiq_report_caps_changed(); }
#else
void usb_printer_info(usb_printer_info_t *o) { memset(o, 0, sizeof(*o)); }
void usb_printer_job(const char *id) { (void)id; }
bool usb_printer_test(char *m, size_t n) { snprintf(m, n, "This panel has no USB port for a printer."); return false; }
void usb_printer_width(int d) { (void)d; }
#endif

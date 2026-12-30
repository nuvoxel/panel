#include "usb_port.h"
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_log.h"

#if CONFIG_FILLA_PANEL_Z1_LINK_USB
#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fiq_report.h"
#include "psram_task.h"

static const char *TAG = "usb";
static const usb_driver_t *const k_drv[] = {&usb_drv_makera, &usb_drv_printer, &usb_drv_scanner};
#define DRIVERS ((int)(sizeof(k_drv) / sizeof(*k_drv)))

static usb_host_client_handle_t s_client;
static usb_dev_t s_dev[USB_DEVS];                 // dev NULL: free
static const usb_driver_t *s_drv[USB_DEVS];       // NULL: nobody has it
static uint8_t s_new[8];
static volatile int s_news;
static usb_device_handle_t s_gone[8];
static volatile int s_gones;
static SemaphoreHandle_t s_mx;                    // s_dev[].info, for the other tasks
static volatile uint32_t s_ver;

static void usb_str(const usb_str_desc_t *d, char *out, size_t n)
{
    size_t o = 0;
    if (d && d->bLength > 2)
        for (int i = 0; i < (d->bLength - 2) / 2 && o + 1 < n; i++) {
            uint16_t c = d->wData[i];
            out[o++] = c >= 0x20 && c < 0x7F ? (char)c : '?';
        }
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
}

// Only notes: the devices are handled from the loop, never inside a callback.
static void on_event(const usb_host_client_event_msg_t *m, void *arg)
{
    (void)arg;
    if (m->event == USB_HOST_CLIENT_EVENT_NEW_DEV) { if (s_news < 8) s_new[s_news++] = m->new_dev.address; }
    else if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) { if (s_gones < 8) s_gone[s_gones++] = m->dev_gone.dev_hdl; }
}

static void changed(void) { s_ver++; fiq_report_caps_changed(); }

void usb_port_note(usb_dev_t *d, bool working, const char *note)
{
    if (d->info.working == working && !strcmp(d->info.note, note)) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    d->info.working = working;
    strlcpy(d->info.note, note, sizeof(d->info.note));
    xSemaphoreGive(s_mx);
    changed();
}

void usb_port_pump(usb_dev_t *d, int ms, const volatile bool *flag)
{
    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    while (!(flag && *flag) && esp_timer_get_time() < end) usb_host_client_handle_events(d->client, pdMS_TO_TICKS(10));
}

void usb_port_stop(usb_dev_t *d, uint8_t ep, bool reuse)
{
    if (!ep) return;
    usb_host_endpoint_halt(d->dev, ep);
    usb_host_endpoint_flush(d->dev, ep);
    if (reuse) usb_host_endpoint_clear(d->dev, ep);
}

static void ctrl_done(usb_transfer_t *t) { *(volatile bool *)t->context = true; }
int usb_port_control(usb_dev_t *d, uint8_t type, uint8_t req, uint16_t value, uint16_t index, void *data, int len)
{
    // Not on the stack: one the device never answers outlives this call, and is kept for that.
    static EXT_RAM_BSS_ATTR volatile bool done;
    static usb_transfer_t *t;
    static bool stuck;
    if (stuck && !done) return -1;
    stuck = false;
    if (!t && usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + 512, 0, &t) != ESP_OK) return -1;
    if (len > 512) len = 512;
    usb_setup_packet_t *s = (usb_setup_packet_t *)t->data_buffer;
    *s = (usb_setup_packet_t){.bmRequestType = type, .bRequest = req, .wValue = value, .wIndex = index, .wLength = (uint16_t)len};
    if (!(type & 0x80) && len) memcpy(t->data_buffer + sizeof(*s), data, (size_t)len);
    // An answer's buffer is a whole number of packets.
    int mps = 64;
    t->num_bytes = (int)sizeof(*s) + (type & 0x80 ? (len + mps - 1) / mps * mps : len);
    t->device_handle = d->dev; t->bEndpointAddress = 0; t->callback = ctrl_done; t->context = (void *)&done; t->timeout_ms = 1000;
    done = false;
    if (usb_host_transfer_submit_control(d->client, t) != ESP_OK) { done = true; return -1; }
    usb_port_pump(d, 1000, &done);
    if (!done) { stuck = true; return -1; }
    if (t->status != USB_TRANSFER_STATUS_COMPLETED) return -1;
    int n = t->actual_num_bytes - (int)sizeof(*s);
    if (n < 0) n = 0;
    if (n > len) n = len;
    if (type & 0x80) memcpy(data, t->data_buffer + sizeof(*s), (size_t)n);
    return n;
}

static void add(uint8_t addr)
{
    int i = 0;
    while (i < USB_DEVS && s_dev[i].dev) i++;
    if (i == USB_DEVS) { ESP_LOGW(TAG, "more than %d devices: one is left out", USB_DEVS); return; }
    usb_device_handle_t h;
    if (usb_host_device_open(s_client, addr, &h) != ESP_OK) return;
    const usb_device_desc_t *dd;
    const usb_config_desc_t *cfg;
    usb_device_info_t di;
    usb_pick_t pick = {0};
    usb_info_t in = {0};
    usb_host_get_device_descriptor(h, &dd);
    in.vid = dd->idVendor; in.pid = dd->idProduct;
    if (usb_host_get_active_config_descriptor(h, &cfg) == ESP_OK)
        usb_kind_pick((const uint8_t *)cfg, cfg->wTotalLength, in.vid, in.pid, dd->bDeviceClass, &pick);
    if (pick.kind == USB_HUB) { usb_host_device_close(s_client, h); return; }
    if (usb_host_device_info(h, &di) == ESP_OK) {
        usb_str(di.str_desc_manufacturer, in.maker, sizeof(in.maker));
        usb_str(di.str_desc_product, in.name, sizeof(in.name));
        usb_str(di.str_desc_serial_num, in.serial, sizeof(in.serial));
    }
    in.kind = pick.kind; in.cls = pick.cls;
    if (!in.kind) snprintf(in.note, sizeof(in.note), "Panel has no use for it (%s)", usb_class_name(in.cls));
    ESP_LOGI(TAG, "%04X:%04X \"%s\" \"%s\" serial \"%s\": %s (%s)", in.vid, in.pid, in.maker, in.name, in.serial, usb_kind_key(in.kind), usb_class_name(in.cls));
    s_drv[i] = NULL;
    for (int k = 0; k < DRIVERS; k++) if (k_drv[k]->kind == in.kind) {
        bool taken = false;                              // each driver runs one device
        for (int j = 0; j < USB_DEVS; j++) taken |= s_dev[j].dev && s_drv[j] == k_drv[k];
        if (taken) snprintf(in.note, sizeof(in.note), "Panel uses one of these at a time");
        else s_drv[i] = k_drv[k];
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_dev[i] = (usb_dev_t){.client = s_client, .dev = h, .pick = pick, .info = in};
    xSemaphoreGive(s_mx);
    changed();
    if (s_drv[i] && !s_drv[i]->attach(&s_dev[i])) ESP_LOGI(TAG, "%s not in use", usb_kind_key(in.kind));
}

static void removed(usb_device_handle_t h)
{
    for (int i = 0; i < USB_DEVS; i++) if (s_dev[i].dev == h) {
        ESP_LOGI(TAG, "%04X:%04X unplugged", s_dev[i].info.vid, s_dev[i].info.pid);
        if (s_drv[i]) s_drv[i]->detach(&s_dev[i]);
        usb_host_device_close(s_client, h);
        xSemaphoreTake(s_mx, portMAX_DELAY);
        memset(&s_dev[i], 0, sizeof(s_dev[i]));
        xSemaphoreGive(s_mx);
        s_drv[i] = NULL;
        changed();
    }
}

static void lib_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint32_t flags;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) usb_host_device_free_all();
    }
}

static void port_task(void *arg)
{
    (void)arg;
    usb_host_client_config_t cc = {
        .is_synchronous = false, .max_num_event_msg = 8,
        .async = {.client_event_callback = on_event, .callback_arg = NULL},
    };
    ESP_ERROR_CHECK(usb_host_client_register(&cc, &s_client));
    for (;;) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(50));
        while (s_gones) removed(s_gone[--s_gones]);
        while (s_news) add(s_new[--s_news]);
        for (int k = 0; k < DRIVERS; k++) {
            usb_dev_t *d = NULL;
            for (int i = 0; i < USB_DEVS; i++) if (s_dev[i].dev && s_drv[i] == k_drv[k]) d = &s_dev[i];
            if (k_drv[k]->tick) k_drv[k]->tick(d);
        }
    }
}

void usb_port_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    usb_host_config_t hc = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
        .peripheral_map = BIT0,         // the P4's high-speed controller: the ws43's USB-C #1
    };
    ESP_ERROR_CHECK(usb_host_install(&hc));
    psram_task(lib_task, "usb_lib", 4096, NULL, 6, NULL);
    psram_task(port_task, "usb_port", 6144, NULL, 5, NULL);
}

uint32_t usb_port_version(void) { return s_ver; }
int usb_port_list(usb_info_t out[USB_DEVS])
{
    int n = 0;
    if (!s_mx) return 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < USB_DEVS; i++) if (s_dev[i].dev) out[n++] = s_dev[i].info;
    xSemaphoreGive(s_mx);
    return n;
}

void usb_port_caps(cJSON *caps)
{
    usb_info_t u[USB_DEVS];
    int n = usb_port_list(u);
    cJSON *a = cJSON_AddArrayToObject(caps, "usb");
    for (int i = 0; i < n; i++) {
        char id[12];
        cJSON *o = cJSON_CreateObject();
        snprintf(id, sizeof(id), "%04X:%04X", u[i].vid, u[i].pid);
        cJSON_AddStringToObject(o, "id", id);
        cJSON_AddStringToObject(o, "kind", u[i].kind == USB_MAKERA && !u[i].working ? "unknown" : usb_kind_key(u[i].kind));
        cJSON_AddStringToObject(o, "type", usb_class_name(u[i].cls));
        cJSON_AddStringToObject(o, "maker", u[i].maker);
        cJSON_AddStringToObject(o, "name", u[i].name);
        cJSON_AddBoolToObject(o, "working", u[i].working);
        if (u[i].note[0]) cJSON_AddStringToObject(o, "note", u[i].note);
        cJSON_AddItemToArray(a, o);
    }
}
#else   // no USB port for devices
void     usb_port_start(void) {}
int      usb_port_list(usb_info_t out[USB_DEVS]) { (void)out; return 0; }
uint32_t usb_port_version(void) { return 0; }
void     usb_port_caps(cJSON *caps) { (void)caps; }
#endif

// FillaPanel Makera Z1 adapter — USB host link to the Z1 (ws43 native USB-C #1 = P4 HS OTG).
//
// What the Z1 is on USB (evidence, see docs/FILLA-PANEL-MAKERA-Z1.md §1):
//   * Carvera Community Controller 2.3.0 talks to the Z1 over USB as a
//     VENDOR-CLASS device, VID 0x303A (Espressif) / PID 0x4002, one interface with
//     a bulk IN + bulk OUT pair, no line coding, no DTR (USBBulkStream.py). The
//     device is the Z1's internal ESP32 "ctrlboard", the same chip that serves
//     Wi-Fi TCP :2222 and stores the job files; the LPC motion MCU sits behind it
//     on a 230400-baud UART (MakeraZ1Firmware src/libs/Kernel.cpp).
//   * Older Makera machines (Carvera) and some docs say "FTDI serial @115200".
//     Spinnvill's USB transport only lists FTDI VID 0x0403 ports.
// So: accept 303A:4002 and, defensively, any device exposing a bulk IN/OUT pair on
// a vendor-specific (0xFF) or CDC-data (0x0A) interface — and log what was seen.
//
// Rules (docs/FILLA-PANEL-MAKERA-Z1.md "Safety"): no control requests beyond enumeration — no DTR/RTS,
// no baud setting, no "\n;\n" buffer flush on open (the community controller sends
// one; we must not inject anything). Bytes in, bytes out.
//
// TODO(hw): (1) confirm VID:PID/descriptors on the user's Z1 with a Mac first
//   (`system_profiler SPUSBDataType`); (2) confirm whether ws43 USB-C #1 sources
//   VBUS in host mode (board.h); (3) confirm opening the interface does not reset
//   the ctrlboard or a running job; (4) if the Z1 turns out to be FTDI/CDC with
//   line coding, add the minimal class requests (115200 8N1, DTR untouched).
#include "sdkconfig.h"
#include "psram_task.h"
#if CONFIG_FILLA_PANEL_Z1_LINK_USB

#include "link.h"
#include "machine_choice.h"
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "usb/usb_host.h"
#include "panel_model.h"
#include "z1_adapter.h"

static const char *TAG = "link_usb";

#define Z1_USB_VID  0x303A
#define Z1_USB_PID  0x4002
#define IN_XFER_LEN 512

static link_rx_cb_t      s_rx;
static link_state_cb_t   s_state;
static usb_host_client_handle_t s_client;
static usb_device_handle_t      s_dev;
static uint8_t           s_dev_addr;
static int               s_intf = -1;
static uint8_t           s_ep_in, s_ep_out;
static uint16_t          s_mps_out;
static usb_transfer_t   *s_in, *s_out;
static SemaphoreHandle_t s_out_done;
static volatile bool     s_up;
static volatile uint8_t  s_new_addr, s_gone;
static char              s_serial[40];

static const char *usb_serial(void) { return s_serial; }

// USB string descriptor (UTF-16LE) -> printable ASCII; non-ASCII becomes '?'.
static void usb_str(const usb_str_desc_t *d, char *out, size_t n)
{
    size_t o = 0;
    if (d && d->bLength > 2) {
        int chars = (d->bLength - 2) / 2;
        for (int i = 0; i < chars && o + 1 < n; i++) {
            uint16_t c = d->wData[i];
            out[o++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
        }
    }
    out[o] = 0;
}

static bool usb_is_up(void) { return s_up; }

static void in_cb(usb_transfer_t *t)
{
    if (t->status == USB_TRANSFER_STATUS_COMPLETED) {
        if (t->actual_num_bytes && s_rx) s_rx(t->data_buffer, t->actual_num_bytes);
        if (s_up) usb_host_transfer_submit(t);
    } else if (t->status != USB_TRANSFER_STATUS_CANCELED) {
        ESP_LOGW(TAG, "IN transfer status %d", t->status);
        if (s_up && t->status != USB_TRANSFER_STATUS_NO_DEVICE) usb_host_transfer_submit(t);
    }
}

static void out_cb(usb_transfer_t *t) { (void)t; xSemaphoreGive(s_out_done); }

static int usb_write(const uint8_t *data, size_t n, TickType_t timeout)
{
    size_t off = 0;
    while (off < n) {
        if (!s_up || !s_out) return -1;
        size_t chunk = n - off;
        if (chunk > s_out->data_buffer_size) chunk = s_out->data_buffer_size;
        memcpy(s_out->data_buffer, data + off, chunk);
        s_out->num_bytes = chunk;
        if (usb_host_transfer_submit(s_out) != ESP_OK) return -1;
        if (xSemaphoreTake(s_out_done, timeout) != pdTRUE) {
            // TODO(hw): a stuck OUT means the Z1 stopped reading; the bridge closes
            // the app's session rather than queueing (Spinnvill does the same).
            ESP_LOGW(TAG, "OUT timeout");
            return -1;
        }
        if (s_out->status != USB_TRANSFER_STATUS_COMPLETED) return -1;
        off += chunk;
    }
    return (int)n;
}

// Pick the first interface with a bulk IN + bulk OUT pair.
static bool find_bulk_pair(const usb_config_desc_t *cfg)
{
    int off = 0;
    const usb_standard_desc_t *d = (const usb_standard_desc_t *)cfg;
    int cur_intf = -1, cur_class = -1;
    uint8_t in = 0, out = 0; uint16_t mps_out = 0;
    while ((d = usb_parse_next_descriptor(d, cfg->wTotalLength, &off))) {
        if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            if (in && out) break;
            const usb_intf_desc_t *id = (const usb_intf_desc_t *)d;
            cur_intf = id->bInterfaceNumber; cur_class = id->bInterfaceClass;
            in = out = 0;
            ESP_LOGI(TAG, "  interface %d class 0x%02x/0x%02x/0x%02x, %d endpoints", cur_intf,
                     id->bInterfaceClass, id->bInterfaceSubClass, id->bInterfaceProtocol, id->bNumEndpoints);
        } else if (d->bDescriptorType == USB_B_DESCRIPTOR_TYPE_ENDPOINT && cur_intf >= 0) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)d;
            if ((ep->bmAttributes & 0x03) != USB_BM_ATTRIBUTES_XFER_BULK) continue;
            if (cur_class != 0xFF && cur_class != 0x0A) continue;   // vendor or CDC-data only
            if (ep->bEndpointAddress & 0x80) in = ep->bEndpointAddress;
            else { out = ep->bEndpointAddress; mps_out = USB_EP_DESC_GET_MPS(ep); }
        }
    }
    if (!(in && out)) return false;
    s_intf = cur_intf; s_ep_in = in; s_ep_out = out; s_mps_out = mps_out;
    return true;
}

static void open_device(uint8_t addr)
{
    if (s_dev) return;   // one Z1 only
    if (usb_host_device_open(s_client, addr, &s_dev) != ESP_OK) return;
    const usb_device_desc_t *dd;
    usb_host_get_device_descriptor(s_dev, &dd);
    ESP_LOGI(TAG, "device %04X:%04X at addr %d", dd->idVendor, dd->idProduct, addr);
    bool is_z1 = dd->idVendor == Z1_USB_VID && dd->idProduct == Z1_USB_PID;
    if (!is_z1) ESP_LOGW(TAG, "not the known Z1 VID:PID; trying it anyway if it has a bulk pair");

    const usb_config_desc_t *cfg;
    if (usb_host_get_active_config_descriptor(s_dev, &cfg) != ESP_OK || !find_bulk_pair(cfg)) {
        ESP_LOGW(TAG, "no vendor/CDC-data bulk IN+OUT pair; ignoring device");
        usb_host_device_close(s_client, s_dev); s_dev = NULL;
        return;
    }
    if (usb_host_interface_claim(s_client, s_dev, s_intf, 0) != ESP_OK) {
        ESP_LOGE(TAG, "claim interface %d failed", s_intf);
        usb_host_device_close(s_client, s_dev); s_dev = NULL;
        return;
    }
    s_dev_addr = addr;
    // Identity, read-only: the strings the device already sent during enumeration.
    usb_device_info_t info;
    char mfr[40] = "", prod[40] = "";
    s_serial[0] = 0;
    if (usb_host_device_info(s_dev, &info) == ESP_OK) {
        usb_str(info.str_desc_manufacturer, mfr, sizeof(mfr));
        usb_str(info.str_desc_product, prod, sizeof(prod));
        usb_str(info.str_desc_serial_num, s_serial, sizeof(s_serial));
        ESP_LOGI(TAG, "device strings: manufacturer \"%s\", product \"%s\", serial \"%s\" (%s speed)",
                 mfr, prod, s_serial, info.speed == USB_SPEED_HIGH ? "high" : info.speed == USB_SPEED_FULL ? "full" : "low");
    }
    usb_host_transfer_alloc(IN_XFER_LEN, 0, &s_in);
    usb_host_transfer_alloc(s_mps_out >= 512 ? 2048 : 1024, 0, &s_out);
    s_in->device_handle = s_out->device_handle = s_dev;
    s_in->bEndpointAddress = s_ep_in;   s_in->callback = in_cb;  s_in->num_bytes = IN_XFER_LEN;
    s_out->bEndpointAddress = s_ep_out; s_out->callback = out_cb;
    s_up = true;
    usb_host_transfer_submit(s_in);

    char desc[40];
    snprintf(desc, sizeof(desc), "USB %04X:%04X if%d", dd->idVendor, dd->idProduct, s_intf);
    panel_model_set_link(PM_LINK_UP, desc);
    ESP_LOGI(TAG, "link up: %s, IN 0x%02x OUT 0x%02x (mps %u)", desc, s_ep_in, s_ep_out, s_mps_out);
    if (s_state) s_state(true);
}

static void close_device(void)
{
    if (!s_dev) return;
    s_up = false;
    if (s_state) s_state(false);
    usb_host_endpoint_halt(s_dev, s_ep_in);
    usb_host_endpoint_flush(s_dev, s_ep_in);
    usb_host_interface_release(s_client, s_dev, s_intf);
    if (s_in)  { usb_host_transfer_free(s_in);  s_in = NULL; }
    if (s_out) { usb_host_transfer_free(s_out); s_out = NULL; }
    usb_host_device_close(s_client, s_dev);
    s_dev = NULL; s_intf = -1;
    s_serial[0] = 0;
    panel_model_set_link(PM_LINK_DOWN, "USB: no Z1");
    ESP_LOGW(TAG, "link down (Z1 unplugged or powered off)");
}

static volatile uint8_t s_reopen;
static bool s_try;             // a device is there that has not been opened yet

static void usb_reconnect(void) { s_reopen = 1; }

static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) s_new_addr = msg->new_dev.address;
    else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE && s_dev && msg->dev_gone.dev_hdl == s_dev) s_gone = 1;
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

static void client_task(void *arg)
{
    (void)arg;
    usb_host_client_config_t cc = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = { .client_event_callback = client_event_cb, .callback_arg = NULL },
    };
    ESP_ERROR_CHECK(usb_host_client_register(&cc, &s_client));
    for (;;) {
        usb_host_client_handle_events(s_client, pdMS_TO_TICKS(100));
        // Only the chosen machine is opened; a Z1 plugged in meanwhile is remembered.
        if (s_new_addr) { s_dev_addr = s_new_addr; s_new_addr = 0; if (!s_dev) s_try = true; }
        if (s_try && mc_is(MC_USB) && !link_is_up()) { s_try = false; open_device(s_dev_addr); }
        if (s_gone)     { s_gone = 0; s_dev_addr = 0; s_try = false; close_device(); }
        if (s_reopen) {
            s_reopen = 0;
            if (s_dev) {
                ESP_LOGW(TAG, "reconnect requested");
                close_device();
                vTaskDelay(pdMS_TO_TICKS(300));
            }
            s_try = s_dev_addr != 0;
            if (mc_is(MC_USB) && !s_try) panel_model_set_link(PM_LINK_CONNECTING, "USB: waiting for Z1");
        }
    }
}

static void usb_start(link_rx_cb_t rx, link_state_cb_t state)
{
    s_rx = rx; s_state = state;
    s_out_done = xSemaphoreCreateBinary();
    usb_host_config_t hc = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
        // P4: peripheral 0 is the HS OTG controller wired to ws43 USB-C #1.
        // TODO(hw): confirm on the board; BIT1 would be the FS OTG (GPIO24/25 = J3 console).
        .peripheral_map = BIT0,
    };
    ESP_ERROR_CHECK(usb_host_install(&hc));
    if (mc_is(MC_USB)) panel_model_set_link(PM_LINK_CONNECTING, "USB: waiting for Z1");
    psram_task(lib_task, "usb_lib", 4096, NULL, 6, NULL);
    psram_task(client_task, "usb_z1", 6144, NULL, 5, NULL);
    ESP_LOGI(TAG, "USB host up; plug the Z1 into the ws43's native USB-C (#1)");
}

const link_ops_t link_usb = { usb_start, usb_is_up, usb_reconnect, usb_write, usb_serial };

#endif // CONFIG_FILLA_PANEL_Z1_LINK_USB

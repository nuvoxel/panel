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
// So: only 303A:4002 is tried, and it counts as a machine once it answers as one.
// The port itself, and every other device on it, is usb_port.c.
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
#include "usb_port.h"
#include "panel_model.h"
#include "z1_adapter.h"

static const char *TAG = "link_usb";

#define IN_XFER_LEN 512

static link_rx_cb_t      s_rx;
static link_state_cb_t   s_state;
static usb_transfer_t   *s_in, *s_out;
static SemaphoreHandle_t s_out_done;
static volatile bool     s_up;
static char              s_serial[40];

static const char *usb_serial(void) { return s_serial; }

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

// ── on the port's task (usb_port.h) ──────────────────────────────────────────
static volatile bool s_reopen;
static usb_dev_t *s_d;                 // the claimed device

static void close_device(usb_dev_t *d)
{
    if (!s_d) return;
    s_up = false;
    if (s_state) s_state(false);
    usb_port_stop(d, d->pick.ep_in, false);
    usb_port_stop(d, d->pick.ep_out, false);
    usb_port_pump(d, 100, NULL);       // both come back cancelled before they are freed
    usb_host_interface_release(d->client, d->dev, d->pick.intf);
    if (s_in)  { usb_host_transfer_free(s_in);  s_in = NULL; }
    if (s_out) { usb_host_transfer_free(s_out); s_out = NULL; }
    s_d = NULL;
    s_serial[0] = 0;
    if (mc_is(MC_USB)) panel_model_set_link(PM_LINK_DOWN, "USB: no Z1");
    ESP_LOGW(TAG, "link down");
}

static bool usb_attach(usb_dev_t *d)
{
    if (!mc_is(MC_USB) || link_is_up()) { usb_port_note(d, false, "Another machine is chosen"); return false; }
    if (usb_host_interface_claim(d->client, d->dev, d->pick.intf, d->pick.alt) != ESP_OK) { usb_port_note(d, false, "It could not be opened"); return false; }
    if (usb_host_transfer_alloc(IN_XFER_LEN, 0, &s_in) != ESP_OK || usb_host_transfer_alloc(d->pick.mps_out >= 512 ? 2048 : 1024, 0, &s_out) != ESP_OK) {
        if (s_in) { usb_host_transfer_free(s_in); s_in = NULL; }
        s_out = NULL;
        usb_host_interface_release(d->client, d->dev, d->pick.intf);
        return false;
    }
    s_in->device_handle = s_out->device_handle = d->dev;
    s_in->bEndpointAddress = d->pick.ep_in;   s_in->callback = in_cb;  s_in->num_bytes = IN_XFER_LEN;
    s_out->bEndpointAddress = d->pick.ep_out; s_out->callback = out_cb;
    strlcpy(s_serial, d->info.serial, sizeof(s_serial));
    s_d = d;
    s_up = true;
    usb_host_transfer_submit(s_in);
    // Not a machine yet: its ids are Espressif's example ones. The status poll asks it, and the
    // first whole frame back proves it (link_usb_proven).
    panel_model_set_link(PM_LINK_CONNECTING, "USB: asking what it is");
    usb_port_note(d, false, "Has not answered as a machine");
    if (s_state) s_state(true);
    return true;
}

void link_usb_proven(void)
{
    if (!s_d || s_d->info.working) return;
    char desc[40];
    snprintf(desc, sizeof(desc), "USB %04X:%04X if%d", s_d->info.vid, s_d->info.pid, s_d->pick.intf);
    panel_model_set_link(PM_LINK_UP, desc);
    usb_port_note(s_d, true, "");
    ESP_LOGI(TAG, "link up: %s answers as a Makera", desc);
}
bool link_usb_open(void) { return s_up; }

static void usb_reconnect(void) { s_reopen = true; }

static void usb_tick(usb_dev_t *d)
{
    if (s_reopen) {
        s_reopen = false;
        if (d && s_d) { ESP_LOGW(TAG, "reconnect requested"); close_device(d); vTaskDelay(pdMS_TO_TICKS(300)); }
        if (mc_is(MC_USB) && !d) panel_model_set_link(PM_LINK_CONNECTING, "USB: waiting for Z1");
    }
    if (d && !s_d && mc_is(MC_USB) && !link_is_up()) usb_attach(d);     // chosen since, or being opened again
}
const usb_driver_t usb_drv_makera = {USB_MAKERA, usb_attach, close_device, usb_tick};

static void usb_start(link_rx_cb_t rx, link_state_cb_t state)
{
    s_rx = rx; s_state = state;
    s_out_done = xSemaphoreCreateBinary();
    if (mc_is(MC_USB)) panel_model_set_link(PM_LINK_CONNECTING, "USB: waiting for Z1");
}

const link_ops_t link_usb = { usb_start, usb_is_up, usb_reconnect, usb_write, usb_serial };

#endif // CONFIG_FILLA_PANEL_Z1_LINK_USB

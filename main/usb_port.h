// NuVoxel Panel — the USB port. One task owns it: opens what is plugged in, works out what it
// is (usb_kind.h) and gives it to the driver for that. A device no driver knows is listed and
// otherwise left alone: nothing is ever sent to it.
#pragma once
#include <stdbool.h>
#include "sdkconfig.h"
#include "usb_kind.h"

// The P4 Panel's. The Relay's USB is a link of its own (relay/main/relay_usb.c).
#define USB_PORT (CONFIG_FILLA_PANEL_Z1_LINK_USB && CONFIG_IDF_TARGET_ESP32P4)

#define USB_DEVS 4              // through a hub; the hub itself is not counted

typedef struct {
    usb_kind_t kind;
    uint16_t   vid, pid;
    char       maker[40], name[40], serial[40];   // as the device says; "" when it does not
    uint8_t    cls;
    bool       working;                           // its driver has it (a Makera: it answered as one)
    char       note[64];                          // what is wrong, "" nothing
} usb_info_t;

void     usb_port_start(void);
int      usb_port_list(usb_info_t out[USB_DEVS]);
uint32_t usb_port_version(void);                  // changes with the list
struct cJSON;
void     usb_port_caps(struct cJSON *caps);       // for nuvoxel.com

#if USB_PORT
#include "usb/usb_host.h"
// ── for drivers. attach, detach and tick run on the port's task ──
typedef struct {
    usb_host_client_handle_t client;
    usb_device_handle_t dev;
    usb_pick_t pick;
    usb_info_t info;
} usb_dev_t;
typedef struct {
    usb_kind_t kind;
    bool (*attach)(usb_dev_t *d);        // false: not taken (now); tried again while tick asks
    void (*detach)(usb_dev_t *d);        // it was unplugged, or is being let go
    void (*tick)(usb_dev_t *d);          // every 100 ms or sooner; d NULL while there is none
} usb_driver_t;
extern const usb_driver_t usb_drv_makera, usb_drv_printer, usb_drv_scanner;

void usb_port_note(usb_dev_t *d, bool working, const char *note);
// Let events through for up to ms, or until *flag: for a driver waiting on its own transfer.
void usb_port_pump(usb_dev_t *d, int ms, const volatile bool *flag);
// A class request to the driver's interface. Bytes moved, or -1.
int  usb_port_control(usb_dev_t *d, uint8_t type, uint8_t req, uint16_t value, uint16_t index, void *data, int len);
// Stop an endpoint; its transfer comes back cancelled. reuse: it will be used again.
void usb_port_stop(usb_dev_t *d, uint8_t ep, bool reuse);
#endif

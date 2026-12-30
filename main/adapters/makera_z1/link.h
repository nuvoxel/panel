// FillaPanel Makera Z1 adapter — the southbound byte stream to the Z1. USB (link_usb.c)
// and TCP (link_tcp.c) carry the identical Makera framed protocol; link.c uses the one the
// chosen machine is on (machine_choice.h), and the other stays closed.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"

// Bytes from the Z1. Called from the link's own task; must not block for long.
typedef void (*link_rx_cb_t)(const uint8_t *data, size_t n);
// Link came up / went down.
typedef void (*link_state_cb_t)(bool up);

typedef struct {
    void (*start)(link_rx_cb_t rx, link_state_cb_t state);
    bool (*is_up)(void);
    void (*reconnect)(void);
    int  (*write)(const uint8_t *data, size_t n, TickType_t timeout);
    const char *(*serial)(void);
} link_ops_t;
extern const link_ops_t link_usb, link_tcp;   // those compiled in (Kconfig FILLA_PANEL_Z1_LINK_*)

// USB: a device is open that may be a Makera, and it has answered as one.
bool link_usb_open(void);
void link_usb_proven(void);

void link_start(link_rx_cb_t rx, link_state_cb_t state);
bool link_is_up(void);
// Close the link and open it again (the USB device is re-claimed; the TCP
// connection is dropped and re-made). Sends nothing to the Z1 itself.
void link_reconnect(void);

// Write all `n` bytes to the Z1 or fail. Returns n, or -1 (link down / timeout).
// Callers serialize writes (the bridge holds its south-write mutex).
int  link_write(const uint8_t *data, size_t n, TickType_t timeout);

// The link's own serial number for the attached Z1 (USB iSerialNumber, ASCII),
// or "" when the link has none (TCP). Valid while link_is_up().
const char *link_serial(void);

// TCP link only: where the chosen Z1 is, from its UDP :3333 announcement. A connection to
// anywhere else is dropped.
void link_tcp_set_target(const char *ip, uint16_t port);

// Another machine was chosen: close whichever link is open; the right one opens.
void link_machine_changed(void);

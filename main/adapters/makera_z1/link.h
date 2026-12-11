// FillaPanel Makera Z1 adapter — the southbound byte stream to the Z1. Exactly one implementation is
// compiled in (Kconfig FILLA_PANEL_Z1_LINK_*): link_usb.c or link_tcp.c. The bridge never
// knows which; both carry the identical Makera framed protocol.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"

// Bytes from the Z1. Called from the link's own task; must not block for long.
typedef void (*link_rx_cb_t)(const uint8_t *data, size_t n);
// Link came up / went down.
typedef void (*link_state_cb_t)(bool up);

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

// TCP link only: the Z1's address learned from its UDP :3333 announcement.
void link_tcp_set_target(const char *ip, uint16_t port);

// FillaPanel — the panel's OWN Wi-Fi (station), through the ws43's ESP32-C6 over
// esp_hosted / esp_wifi_remote. Never the machine's Wi-Fi settings.
//
// Policy: Ethernet is the primary link. Wi-Fi joins whenever it is configured, at
// the same time as Ethernet, with a lower route priority, so the default route
// (Filla IQ, OTA downloads) uses Ethernet whenever it has an address and Wi-Fi
// otherwise. The bridge (:2222), the HTTP API, mDNS and the UDP :3333 announcement
// serve on both. Nothing is forwarded between the two networks.
//
// The C6 link (SDIO) is brought up only once Wi-Fi is configured: esp_wifi_init()
// is what connects to the co-processor, and it is not called on a wired-only panel.
//
// Configured from: POST /api/v1/wifi, the touch settings screen, or the serial
// console ("wifi set ..."). Changes apply live (no restart).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_netif.h"

void panel_wifi_start(void);              // at boot: joins if configured
bool panel_wifi_available(void);          // compiled in (CONFIG_FILLA_PANEL_WIFI)

// Save and apply. ssid NULL or "" clears. Refuses (false, code + msg) unless the
// machine is idle and no transfer is running (ota_gate), or on bad input.
// code: "bad_request", "wifi_unavailable", "save_failed", or a gate code.
bool panel_wifi_change(const char *ssid, const char *pass, char code[32], char *msg, size_t n);

esp_netif_t *panel_wifi_netif(void);      // NULL until Wi-Fi has an address
void panel_wifi_set_hostname(const char *host);

// Signal of the joined network, dBm; false when not connected.
bool panel_wifi_rssi(int *dbm);

// The C6 link (esp_hosted over SDIO) is shared by Wi-Fi and Bluetooth (gp_ble.c):
// whoever brings it up holds this, so two tasks never reset the co-processor at once.
void panel_c6_lock(void);
void panel_c6_unlock(void);
// Bluetooth is about to start (the C6 link is held): Wi-Fi goes back to sleeping between
// beacons, which the C6 needs to share its one radio. Until then it stays awake.
void panel_wifi_share_radio(void);

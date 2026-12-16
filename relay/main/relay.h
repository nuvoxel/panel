// NuVoxel Relay — shared by its few files.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

// relay_wifi.c. With no network saved, or one it has not reached for two minutes, the
// relay opens its own ("NuVoxel-Relay-ECDC", no password) for setup, and keeps trying.
void relay_wifi_start(const char *hostname, const char *ap_ssid);
bool relay_wifi_setup_open(void);
bool relay_wifi_join(const char *ssid, const char *pass);   // save and try it now
void relay_wifi_forget(void);                               // clear it and restart
void relay_wifi_scan_json(cJSON *list);                     // the networks around, strongest first
const char *relay_wifi_state(void);                         // "setup", "joining", "joined", "wrong_password", "not_found", "failed"

void relay_web_start(void);
void relay_usb_start(void);                                 // Wi-Fi from the browser installer, over USB

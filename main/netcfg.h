// FillaPanel — the panel's own settings in NVS (namespace "fp_net"): its Wi-Fi
// network, a hostname override, and the admin token that guards the HTTP API.
//
// Secrets (the Wi-Fi password, the admin token) are never logged and never
// returned by any reader here except netcfg_wifi_password(), which exists only for
// wifi.c to hand the password to the radio.
//
// These are the PANEL's settings. Nothing here ever touches the machine's own
// network configuration.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

void netcfg_init(void);

// Wi-Fi station settings. ssid "" = Wi-Fi not configured.
void netcfg_wifi_ssid(char *ssid, size_t n);
bool netcfg_wifi_has_password(void);
void netcfg_wifi_password(char *pass, size_t n);        // wifi.c only
esp_err_t netcfg_wifi_save(const char *ssid, const char *pass);   // ssid NULL or "" clears

// Hostname override ("" = derive from the paired machine, panel_id_hostname()).
void netcfg_hostname_override(char *buf, size_t n);
esp_err_t netcfg_set_hostname(const char *h);           // validated: [a-z0-9-], 1-32 chars

// Admin token: NVS if set, else CONFIG_FILLA_PANEL_ADMIN_TOKEN. Empty = the
// authenticated endpoints are disabled.
bool netcfg_token_configured(void);
// Constant-time check of a presented token (compares SHA-256 digests, so neither
// the contents nor the length leak through timing).
bool netcfg_token_ok(const char *presented, size_t len);
esp_err_t netcfg_set_token(const char *t);              // NULL or "" clears; else 16-64 of 0x21-0x7e

// Where the panel's remote gamepad is sent (Spinnvill, docs/remote-gamepad.md in
// Spinnvill): host (private IPv4), UDP port and the 16-byte pairing key as 32 hex
// characters. Stored for the Bluetooth gamepad work; the key is never logged or
// returned by any reader here except netcfg_gamepad_key(), which is for that work.
bool netcfg_gamepad_target(char *host, size_t n, int *port);        // false when not set
void netcfg_gamepad_key(char *key, size_t n);
esp_err_t netcfg_set_gamepad_target(const char *host, int port, const char *key);   // host NULL clears

// NuVoxel Panel — pairing with nuvoxel.com and status reporting over MQTT.
// On unless CONFIG_FILLA_PANEL_FIQ_ENABLE is off; the panel never needs it to work.
//
// Same contract as NuVoxel Scan (github.com/nuvoxel/scan: api_client.cpp,
// fiq_mqtt.cpp), with the SKU "nuvoxel-panel":
//
//   register     POST {api}/api/v1/devices/pair {hardwareId, sku, firmwareVersion,
//                firmwareChannel, deviceSecret, capabilities} -> {deviceToken, paired,
//                pairingCode?}. Every POST issues a new token. Token and secret are
//                kept in NVS ("fp_fiq"); the pairing code is shown on the screen and
//                in /api/v1/info until fiq/s/<hw>/pair/status says paired.
//   MQTT         wss, username = device token, password = device secret. Publishes
//                fiq/d/<hw>/{status, telemetry, machine/<machineId>} (only status
//                until paired); subscribes fiq/s/<hw>/#: pair/status, and the
//                retained machine/<machineId>/config that names the machine this
//                panel reports for (the owner picks it under "Connected through").
//
// hardwareId = "panel-" + the eFuse MAC (12 lowercase hex digits).
// deviceSecret = 32 random bytes made on first boot and kept in NVS. Scan derives
// its secret from an eFuse HMAC key it burns; burning a key cannot be undone, so
// the panel does not. The server binds the secret on first contact: if NVS is
// erased and a new secret made, pairing is refused (403) until the station is
// removed on nuvoxel.com. Firmware updates come from GitHub (update.c), not from here.
#pragma once
#include <stdbool.h>

void fiq_report_start(const char *fiq_protocol);
void fiq_report_stop(void);          // publish offline, close MQTT (before a restart)
bool fiq_report_enabled(void);
bool fiq_report_registered(void);
bool fiq_report_connected(void);     // talking to nuvoxel.com now
bool fiq_report_refused(void);       // registration refused (403): its secret no longer matches
const char *fiq_report_hardware_id(void);
#include <stddef.h>
#include <stdint.h>
// For the gateway (gateway.c): publish on fiq/d/<hw>/<channel> (false when not
// connected), and GET a nuvoxel.com path as this device into out (HTTP status, 0 if
// no answer; *len the bytes read, max when there were more).
// Something in the capabilities changed (the label printer): send them again.
void fiq_report_caps_changed(void);
bool fiq_report_publish(const char *channel, const char *json, int qos, bool retain);
int  fiq_report_http_get(const char *path, uint8_t *out, size_t max, size_t *len);
// POST a JSON body as this device; the answer as for the GET.
int  fiq_report_http_post(const char *path, const char *json, uint8_t *out, size_t max, size_t *len);
// The same GET, with the body handed to on_data a piece at a time as it arrives (up
// to 1 KB, read into the caller's stack), so no buffer the size of the body is
// needed: a Relay has no PSRAM. head holds the answer's status and what its headers
// say of a label. on_data returns false to stop reading. Returns the HTTP status (0
// if no answer); *whole says the body arrived complete and on_data never stopped it.
typedef struct {
    int       status;
    long long length;           // Content-Length, -1 when the server did not say
    int       label_height;     // X-Label-Height, 0 when absent
    int       bytes_per_row;    // X-Bytes-Per-Row, 0 when absent
} fiq_http_head_t;
typedef bool (*fiq_http_data_fn)(void *ctx, const fiq_http_head_t *head, const uint8_t *p, size_t n);
int  fiq_report_http_stream(const char *path, fiq_http_data_fn on_data, void *ctx, bool *whole);

// NuVoxel Panel — pairing with nuvoxel.com and status reporting over MQTT.
// On unless CONFIG_FILLA_PANEL_FIQ_ENABLE is off; the panel never needs it to work.
//
// Same contract as NuVoxel Scan (github.com/nuvoxel/scan: api_client.cpp,
// fiq_mqtt.cpp), with the SKU "nuvoxel-panel":
//
//   register     POST {api}/api/v1/devices/pair {hardwareId, sku, firmwareVersion,
//                firmwareChannel, deviceSecret, capabilities} -> {deviceToken, paired,
//                pairingCode?}. Token and secret are kept in NVS ("fp_fiq"); the
//                pairing code is shown on the screen and in /api/v1/info until
//                fiq/s/<hw>/pair/status says paired.
//   MQTT         wss, username = device token, password = device secret. Publishes
//                fiq/d/<hw>/{status, telemetry, machine/<machineId>}; subscribes
//                fiq/s/<hw>/# (pair/status, config {machineId}).
//
// hardwareId = "panel-" + the last three bytes of the eFuse MAC (lowercase hex).
// deviceSecret = 32 random bytes made on first boot and kept in NVS. Scan derives
// its secret from an eFuse HMAC key it burns; burning a key cannot be undone, so
// the panel does not. Firmware updates come from GitHub (update.c), not from here.
#pragma once
#include <stdbool.h>

void fiq_report_start(const char *fiq_protocol);
void fiq_report_stop(void);          // publish offline, close MQTT (before a restart)
bool fiq_report_enabled(void);
bool fiq_report_registered(void);

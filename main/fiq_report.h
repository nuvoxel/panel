// FillaPanel — Filla IQ: registration, status reporting over MQTT, and firmware
// updates pulled from Filla IQ. Off unless CONFIG_FILLA_PANEL_FIQ_ENABLE; the panel
// never needs it to work.
//
// Same contract as FillaScan (firmware/scan-station: api_client.cpp, fiq_mqtt.cpp,
// ota_update.cpp), with the panel's SKU "filla-panel":
//
//   register     POST {api}/api/v1/devices/pair {hardwareId, sku, firmwareVersion,
//                firmwareChannel, capabilities} -> {deviceToken, paired, pairingCode?}.
//                The token is kept in NVS ("fp_fiq"); the pairing code is shown on the
//                screen and in /api/v1/info until fiq/s/<hw>/pair/status says paired.
//   MQTT         mqtts, username = device token. Publishes fiq/d/<hw>/{status,
//                telemetry, machine/<machineId>}; subscribes fiq/s/<hw>/# (pair/status,
//                config, ota).
//   updates      Only once REGISTERED (paired): POST {api}/api/v1/firmware/check with
//                X-Device-Token every CONFIG_FILLA_PANEL_FIQ_CHECK_MIN, plus the retained
//                fiq/s/<hw>/ota notice. An offer {updateAvailable, version, url, md5?,
//                sha256?, size?} is downloaded over HTTPS into ota.c's writer (same
//                checks and the same idle gate as a pushed update), its digest
//                verified, and installed; the restart waits for the machine to be idle.
//
// hardwareId = the eFuse MAC in lowercase hex. No eFuse HMAC device secret: burning
// a key is irreversible and is not done by this firmware (FillaScan does; see docs).
#pragma once
#include <stdbool.h>

void fiq_report_start(const char *fiq_protocol);
void fiq_report_stop(void);          // publish offline, close MQTT (before a restart)
bool fiq_report_enabled(void);
bool fiq_report_registered(void);

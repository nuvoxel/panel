// FillaPanel — the panel's HTTP API (esp_http_server), version 1: Spinnvill's
// "Panel API, version 1" (spinnvill docs/fillapanel.md) plus extensions.
//
//   GET    /api/v1/info               public, read-only: identity, links, idle gate, gamepad
//   GET    /api/v1/auth               token: 200 if the token is the panel's
//   POST   /api/v1/ota                token: firmware image (push update)
//   POST   /api/v1/reboot             token, idle gate: restart the panel (202)
//   POST   /api/v1/wifi               token, idle gate: set or forget the panel's Wi-Fi
//   POST   /api/v1/gamepad/pair       token: 501 until the Bluetooth gamepad work lands
//   DELETE /api/v1/gamepad            token: 501 likewise
//   PUT    /api/v1/gamepad/spinnvill  token: where the remote gamepad goes (stored)
//   DELETE /api/v1/gamepad/spinnvill  token: forget it
//   extensions: GET /api/v1/wifi, POST /api/v1/machine/pair, POST /api/v1/hostname
//
// Schemas and refusal codes: docs/FILLA-PANEL.md "HTTP API". Token:
// "Authorization: Bearer <token>" (netcfg.h). Served on every interface.
#pragma once
#include "machine_adapter.h"

void webapi_start(const machine_adapter_t *adapter);

// The /info document (also used by the serial console's "info"). Caller frees
// with cJSON_free().
char *webapi_info_json(void);

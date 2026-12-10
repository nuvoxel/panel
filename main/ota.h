// NuVoxel Panel — firmware updates and restarts, whichever way they arrive.
//
// The writer, gated restart and rollback live in the shared nv_update component
// (github.com/nuvoxel/nv-update); this file is the Panel's glue: what "idle"
// means for a machine panel, and how progress reaches the screen.
//
// Two sources share one writer:
//   * push: POST /api/v1/ota on the panel's HTTP API (webapi.c), from a computer;
//   * pull: the NuVoxel release on GitHub (update.c), checked daily and on request.
//
// Safety (docs/FILLA-PANEL.md "Firmware updates"):
//   * ota_gate() refuses unless the machine is idle (or not attached at all) and no
//     app is moving a file or job through the panel. It is checked before an update
//     starts, again every 64 KiB while writing, and again before the restart.
//   * The image is checked before anything is erased: ESP image magic, chip id, app
//     descriptor magic, the SAME project name as the running firmware, and its size
//     against the spare slot. esp_ota_end() then verifies the image hash.
//   * After a successful write the restart is DEFERRED until the gate passes; the
//     screen says so.
//   * A pulled release must match the sha256 in its manifest, and is "official" only
//     when the manifest is signed with NuVoxel's release key (release_key.h).
//   * Before restarting, the adapter closes the app's socket cleanly and sends nothing
//     to the machine (machine_adapter_t.prepare_restart).
//   * Rollback: with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE the new image boots as
//     "pending verify" and is marked valid only once the screen is up and the panel
//     has a network address; otherwise it rolls back (ota_health_start()).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "machine_adapter.h"

#include "nv_update.h"

// A refusal / failure: a stable code (documented in FILLA-PANEL.md) and a sentence.
typedef nv_update_err_t ota_err_t;

void ota_init(const machine_adapter_t *adapter);

// NULL when an update or restart may proceed now; else the reason.
const char *ota_gate(char *msg, size_t n);

// The writer. One session at a time. `total` is the image size in bytes.
// `source` is for the screen and log ("push from 10.0.0.5", "release 2026.12.10.001").
bool ota_begin(size_t total, const char *source, ota_err_t *err);
bool ota_write(const void *data, size_t n, ota_err_t *err);
// Verify, set the boot partition, and schedule the (gated) restart.
bool ota_finish(ota_err_t *err);
void ota_abort(const char *why);
bool ota_in_progress(void);

// Restart the panel. gated: refuse (return false + reason) unless ota_gate() passes.
// The restart happens on another task ~1 s later so an HTTP reply can go out first.
bool ota_restart(const char *why, bool gated, ota_err_t *err);

// Rollback guard. ota_init() starts it on the first boot of a new image; the UI
// calls ota_note_ui_up() once its first frame is drawn and webapi calls
// ota_note_http_up() once it is listening. ota_health_start() is kept for main.c
// and does nothing more.
void ota_health_start(void);
void ota_note_ui_up(void);
void ota_note_http_up(void);

// Running image info for /info and the screen.
const char *ota_running_partition(void);
const char *ota_image_state(void);     // "valid", "pending-verify", "undefined", ...

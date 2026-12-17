// FillaPanel Makera Z1 adapter — the northbound side: look like a Z1 on TCP :2222 and pass bytes
// through unchanged in both directions, tapping a copy of each into the parsers.
#pragma once
#include <stdbool.h>

void z1_bridge_start(void);

// Feed hold from the touch screen (CONFIG_FILLA_PANEL_Z1_FEED_HOLD_BUTTON). Writes ONE
// realtime '!' frame at a frame boundary, only while the Z1 reports Run.
// Returns false (and sends nothing) if any precondition fails.
bool z1_bridge_feed_hold(void);

// For firmware updates / restarts (machine_adapter_t): true while an app is moving
// a file through the bridge; and close the app's socket cleanly before a restart
// (nothing is sent to the Z1).
bool z1_bridge_busy(void);

// The screen's machine controls, through z1_policy (NULL = sent, else why not).
const char *z1_bridge_manual_refusal(bool jog);
const char *z1_bridge_stop(void);
const char *z1_bridge_jog(char axis, float mm, float speed_scale);
const char *z1_bridge_unlock(void);
const char *z1_bridge_reset(void);
void z1_bridge_prepare_restart(void);
// Another machine was chosen: close the link, and forget the old machine's status and job.
void z1_bridge_machine_changed(void);

// Machine diagnostics: poll "diagnose" while open; send one of its commands
// (z1_policy.h; NULL = sent, else why not); why an output cannot go on now.
void z1_bridge_diag_open(bool open);
const char *z1_bridge_diag_send(const char *command);
const char *z1_bridge_diag_refusal(int kind);   // z1p_out_kind_t

// The adapter saw the reply to the bridge's one-time read-only "version" query.
void z1_bridge_identity_reply(void);

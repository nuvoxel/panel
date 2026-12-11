// NuVoxel Panel, Makera Z1 adapter: when the panel's own screen may move the machine.
//
// Ported from Chris (didlawowo)'s Pi panel relay for OpenSpindle
// (github.com/didlawowo/openspindle, tools/pi-panel/policy.py, MIT; see NOTICE).
// Pure: no sockets, no clocks, no USB, so test/host checks it on the desktop.
//
// An app on the Mac (the pilot) drives the machine through the panel. The panel's
// screen may always STOP it. It may jog, unlock and reset only while nobody is
// sending or playing a program:
//   - no file transfer from the app for Z1P_TRANSFER_QUIET_MS,
//   - no other command from the app for Z1P_PILOT_QUIET_MS,
//   - no program progress (P:) in the last status report, and
//   - a status report younger than Z1P_STATUS_FRESH_MS showing the machine at rest
//     (Idle or Alarm).
// A jog also needs Idle and millimetres: the screen's distances are millimetres, and
// the controller reads them in its own unit mode.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "z1_status.h"

#define Z1P_TRANSFER_QUIET_MS 5000
#define Z1P_PILOT_QUIET_MS    2000
#define Z1P_STATUS_FRESH_MS   2000
#define Z1P_COMMAND_GAP_MS     400   // between two screen presses that move or reset
#define Z1P_CONFIRM_ARM_MS     600   // a confirm button ignores taps this long after it appears

// The Makera adapter's jog limits (OpenSpindle src/machine/firmware/makera/adapter.ts):
// 0.01 to 10 mm, speed scale 0.01 to 0.25, one axis per jog.
#define Z1P_JOG_MIN_MM     0.01f
#define Z1P_JOG_MAX_MM    10.0f
#define Z1P_JOG_MIN_SCALE  0.01f
#define Z1P_JOG_MAX_SCALE  0.25f

typedef struct {
    bool       machine_linked;
    bool       pilot_connected;          // an app is connected through the panel
    int32_t    last_transfer_age_ms;     // since the app's last file frame, -1 never
    int32_t    last_pilot_command_age_ms;// since the app's last command (not a status poll), -1 never
    bool       program_running;          // the last status report carried P:
    z1_state_t machine_state;            // of the last status report, Z1_ST_UNKNOWN if none
    int32_t    status_age_ms;            // of that report, -1 if none yet
    int        inch;                     // its unit mode: 1 inch, 0 mm, -1 unknown
    int        tool;                     // the active tool (Z1_TOOL_*), -1 none or unknown
    bool       laser_mode;               // the status report's L field says laser mode (M321)
} z1p_state_t;

bool z1p_program_busy(const z1p_state_t *s);
bool z1p_pilot_active(const z1p_state_t *s);
bool z1p_at_rest(const z1p_state_t *s);
bool z1p_manual_allowed(const z1p_state_t *s);

// Why the screen's jog, unlock and reset are refused now (operator words), or NULL.
const char *z1p_manual_refusal(const z1p_state_t *s);
// Why a jog in particular is refused now, or NULL: the above, plus Idle and millimetres.
const char *z1p_jog_refusal(const z1p_state_t *s);

// The app's read-only polls: the status query ('?') and "diagnose".
bool z1p_is_pilot_query(uint8_t type, const uint8_t *p, size_t n);

// Machine diagnostics (Panel settings > Diagnostics > Machine diagnostics): what
// Makera's app does on its Diagnose page, and nothing else.
//   "diagnose"                       read-only, whenever the machine is linked
//   M5 M802 M812 M822 M832 M852 M332.4   switch an output off: unless a program runs
//   M801/M811/M851 S1..100, M821, M831, M331.4 (anti-static)   on: only when z1p_manual_allowed
//   M3 S1..Z1P_SPINDLE_MAX_RPM       the spindle: also Idle, and never with the
//                                    wired probe (T0), 3D probe (T9999) or laser module in the spindle
//   M323 / M324                      laser test mode on / off: the module fires at its
//                                    configured test power (1% duty on a Z1), only in
//                                    laser mode with the module in, at Idle. Off as above.
#define Z1P_SPINDLE_MAX_RPM 14000
typedef enum { Z1P_OUT_PLAIN, Z1P_OUT_SPINDLE, Z1P_OUT_LASER_TEST } z1p_out_kind_t;
// Why the screen may not switch an output of this kind on now, or NULL.
const char *z1p_diag_refusal(const z1p_state_t *s, z1p_out_kind_t kind);

// "$J X1.5 F0.1": one axis, distance and speed scale inside the limits above.
bool z1p_valid_jog(const char *text);
// Build one. Returns false if it would not pass z1p_valid_jog.
bool z1p_jog_command(char axis, float mm, float scale, char *out, size_t len);

// NULL to send a frame the screen made, else why it is dropped. Stop (0x18 on the
// realtime channel) and '?' go whenever the machine is linked; anything else must be
// a valid jog, "$X" or "reset", and only when z1p_manual_allowed (and for a jog,
// Idle and millimetres), or one of the diagnostics commands above under its rule.
const char *z1p_screen_frame_verdict(uint8_t type, const uint8_t *p, size_t n, const z1p_state_t *s);

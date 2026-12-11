// FillaPanel Makera Z1 adapter — parse the Z1's status report (frame type 0x81).
//
// Format (MakeraZ1Firmware src/libs/Kernel.cpp, Kernel::get_query_string):
//   <Run|MPos:x,y,z,a,b|WPos:x,y,z,a,b|F:feed,..|S:spindle,..|T:tool,tlo,target|
//    W:..|L:..|P:line,percent,seconds|H:halt|C:model,..|E:..>
// T: active tool, tool length offset, and on a manual-change machine like the Z1
//    the tool it is WAITING for (state "Tool"). P: only while a file plays.
// L: laser: mode, on, testing, power %, scale % ("L:0, 0, 0, 0.0,100.0" on an idle
//    Z1 Pro; the field order is the Carvera Community Controller's reading of it).
// H: halt/alarm reason code. Field meanings cross-checked against the Carvera
// Community Controller and JourneyOnLabs/bitcue (status.py), both of which read
// the same report. TODO(hw): capture real reports from the user's Z1 firmware and
// add them to the bench log; field order and extras (E:, OTA:) vary by version.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Tool numbers with a meaning of their own (Makera firmware convention):
#define Z1_TOOL_NONE   (-1)     // spindle empty
#define Z1_TOOL_PROBE    0      // the wired probe (Makera's standard probe)
#define Z1_TOOL_3D_PROBE 9999   // the 3D probe (NuVoxel Machines, the CCC: T9999)
#define Z1_TOOL_LASER 8888      // the laser module (M6 T8888; M321 changes to it)

typedef enum {
    Z1_ST_UNKNOWN = 0, Z1_ST_IDLE, Z1_ST_RUN, Z1_ST_HOLD, Z1_ST_PAUSE, Z1_ST_TOOL,
    Z1_ST_WAIT, Z1_ST_HOME, Z1_ST_ALARM, Z1_ST_SLEEP,
} z1_state_t;

typedef struct {
    z1_state_t state;
    char       state_word[12];   // raw first field, e.g. "Run"
    bool       has_mpos, has_wpos;
    float      mpos[5], wpos[5];
    float      feed, spindle;
    bool       has_tool;
    int        tool;             // active tool (-1 none)
    float      tlo;
    int        target_tool;      // tool being waited for, -1 if none
    bool       playing;          // P: present
    uint32_t   line;             // 1-based line being cut
    int        percent;          // % of the file's bytes played
    uint32_t   elapsed_s;        // playing seconds (stop at tool waits / pause)
    bool       has_laser;        // L: present
    bool       laser_mode;       // L[0]: the machine is in laser mode
    bool       laser_on;         // L[1]: the beam is on now
    float      laser_power;      // L[3]: power, % of the module's maximum
    float      laser_scale;      // L[4]: power scale (override), %
    int        halt;             // H: code, 0 = none
    int        model;            // C: first value, -1 unknown
    int        inch;             // C: third value of a whole (4-value) field: 1 inch (G20), 0 mm, -1 unknown
} z1_status_t;

bool z1_status_parse(const char *text, size_t len, z1_status_t *out);
const char *z1_state_name(z1_state_t s);       // operator words: "Running", "Paused", ...
const char *z1_halt_text(int code);            // "Cover opened while running", ... or NULL

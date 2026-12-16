// FillaPanel — the machine-independent picture of "what the machine is doing".
//
// A machine adapter (adapters/<machine>/) fills this in from whatever it can
// observe; the screen, the halo and the Filla IQ reporter read it and never
// know which machine is behind it. Write under panel_model_lock(), read with
// panel_model_snapshot().
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "gcode_scan.h"

typedef enum { PM_LINK_DOWN = 0, PM_LINK_CONNECTING, PM_LINK_UP } pm_link_t;

typedef enum {
    PM_UNKNOWN = 0,
    PM_IDLE,
    PM_RUNNING,
    PM_HOLD,        // motion held (feed hold)
    PM_PAUSED,      // job paused/suspended
    PM_CHANGE,      // waiting for a person to load the next tool / filament
    PM_WAITING,     // waiting for something else (dwell, user prompt)
    PM_HOMING,
    PM_ALARM,
    PM_SLEEP,
} pm_state_t;

// What gets swapped at a change. CNC: a bit (tool number). FDM: a filament
// (slot / extruder number). Lasers: nothing (no changes).
typedef enum { PM_CONSUMABLE_TOOL = 0, PM_CONSUMABLE_FILAMENT } pm_consumable_t;

// What a tool number IS on this machine, so the screens can say so: a cutting bit,
// a probe, a laser module, or nothing loaded. Which numbers mean what is the
// adapter's knowledge (machine_adapter_t.tool_kind; the Makera Z1's T0 / T8888 / -1),
// never the screen's. Filaments are always PM_TOOL_BIT (an item) or PM_TOOL_NONE.
// The status bar's pad: nothing shown, pairing, paired but away, connected.
typedef enum { PM_GP_NONE = 0, PM_GP_PAIRING, PM_GP_AWAY, PM_GP_CONNECTED } pm_gamepad_t;

// Which probe the machine's probe number is, from the job's description (its name).
typedef enum {
    PM_PROBE_UNKNOWN = 0,
    PM_PROBE_3D,           // touch probe: silver body, LED ring, ruby ball stylus
    PM_PROBE_WIRED,        // wired Z probe: black body, brass contact pin, cable
    PM_PROBE_ROD,          // conductive rod on its own cable
} pm_probe_t;

typedef enum { PM_TOOL_NONE = 0, PM_TOOL_BIT, PM_TOOL_PROBE, PM_TOOL_LASER } pm_tool_kind_t;

// Pairing between this panel and the machine attached to it (panel_id.c).
typedef enum {
    PM_PAIR_NONE = 0,   // nothing attached, or not yet identified
    PM_PAIR_OK,         // the attached machine is the one this panel is paired with
    PM_PAIR_NEW,        // first machine ever seen: paired just now
    PM_PAIR_MISMATCH,   // a DIFFERENT machine is attached than the one paired
} pm_pair_t;

// What the panel itself is doing (ota.c).
typedef enum {
    PM_SYS_NORMAL = 0,
    PM_SYS_UPDATING,        // receiving / downloading a firmware image
    PM_SYS_UPDATE_PENDING,  // image installed; restarts once the machine is idle
    PM_SYS_RESTARTING,
} pm_sys_t;

typedef struct {
    // ── adapter + transport ─────────────────────────────────────────────
    char        adapter[16];        // adapter id, e.g. "makera-z1"
    pm_link_t   link;
    char        link_desc[40];      // "USB 303A:4002 if0", "TCP 10.0.0.5:2222"
    bool        eth_up;
    char        my_ip[16];
    bool        client;             // a host app is connected through the panel
    char        client_ip[16];
    char        machine_name[32];
    char        firmware[24];

    // ── machine ─────────────────────────────────────────────────────────
    bool        have_status;
    uint32_t    status_age_ms;      // computed by snapshot
    pm_state_t  state;
    char        state_word[16];     // the machine's own word ("Run", "Tool", ...)
    bool        has_pos;
    bool        pos_is_work;        // work coordinates (else machine coordinates)
    float       pos[3];
    float       feed, spindle;
    float       laser_pct;          // laser power 0-100 while a laser is fitted, -1 unknown
    pm_consumable_t kind;
    int         current;            // tool / filament in use, -1 unknown
    int         to_load;            // tool / filament being asked for at a change, -1 none

    // ── job ─────────────────────────────────────────────────────────────
    bool        job_active;
    char        job_path[GSCAN_PATH_MAX];
    uint32_t    line;               // 1-based line being executed
    int         percent;
    uint32_t    elapsed_s;
    bool        job_known;          // change sequence learned (gcode_scan)
    int         next;               // next tool / filament, -1 unknown or none
    uint32_t    next_line;
    int         changes_total, changes_done;

    // ── alarm ───────────────────────────────────────────────────────────
    int         alarm_code;         // adapter-specific, 0 = none
    char        alarm_text[96];
    uint32_t    alarm_age_ms;       // computed by snapshot

    bool        transfer_active;    // a file transfer is crossing the panel

    // ── identity: which machine this panel belongs to (panel_id.c) ──────────
    // machine_name above is the name to show; these are the rest of the picture.
    char        mach_model[24];     // "Z1 Pro"
    char        mach_serial[40];    // USB serial-number string, if the link has one (a Z1's is a placeholder)
    char        mach_sn[32];        // the machine's own serial number, "" until it says
    char        mach_wifi_ip[16];   // the machine's own Wi-Fi address, if known
    pm_pair_t   pair;
    char        paired_name[32];    // the machine this panel was paired with (NVS)
    char        hostname[40];       // this panel's DHCP / mDNS hostname

    // ── this panel's own network ─────────────────────────────────────────────
    bool        wifi_up;
    char        wifi_ip[16];
    char        wifi_ssid[33];      // configured SSID (never the password)

    // ── the Bluetooth gamepad (gamepad.c) ───────────────────────────────────
    pm_gamepad_t gp;
    int         gp_battery;         // 0-100, -1 unknown
    int         gp_pair_left_s;     // pairing window, seconds left
    bool        gp_linked;          // a Spinnvill session is open
    bool        gp_armed;           // ... and its last ack said armed

    // ── firmware update / restart (ota.c) ───────────────────────────────────
    pm_sys_t    sys;
    int         sys_pct;            // 0-100 while updating, -1 unknown
    char        sys_msg[72];

    // ── Filla IQ registration (fiq_report.c) ────────────────────────────────
    char        fiq_code[12];       // pairing code to enter in Filla IQ, "" when none

    uint32_t    version;            // bumps on every committed change

    // internal timestamps (esp_timer µs); use the *_age_ms fields instead
    int64_t     _status_us, _alarm_us;
} panel_model_t;

void panel_model_init(const char *adapter_id, pm_consumable_t kind);

// Exclusive write access. Unlock commits: bumps version, recomputes the job's
// next change, refreshes the halo. Keep the critical section short.
panel_model_t *panel_model_lock(void);
void panel_model_unlock(void);

// Helpers for adapters, called under the lock.
void panel_model_mark_status(panel_model_t *m);                    // a fresh status report arrived
void panel_model_set_alarm(panel_model_t *m, int code, const char *text);

// Convenience setters that take the lock themselves.
void panel_model_set_link(pm_link_t s, const char *desc);
void panel_model_set_client(bool on, const char *ip);
void panel_model_set_gamepad(pm_gamepad_t gp, int battery, int pair_left_s, bool linked, bool armed);
void panel_model_set_eth(bool up, const char *ip);
void panel_model_set_machine_name(const char *name);

void panel_model_snapshot(panel_model_t *out);
uint32_t panel_model_status_age_ms(void);

const char *pm_state_name(pm_state_t s);       // operator words: "Running", "Tool change", ...

// Color for a tool / filament number: the catalog entry below if one was set,
// else a placeholder palette; see docs/FILLA-PANEL.md "Colors" for where real
// colors come from (Filla IQ).
void pm_consumable_color(pm_consumable_t kind, int id, uint8_t *r, uint8_t *g, uint8_t *b);

// What tool number `id` is, as the compiled-in adapter defines it (default: negative
// = none, 0 = probe, anything else a bit).
pm_tool_kind_t pm_tool_kind(pm_consumable_t kind, int id);
// "Laser module", "Probe", "" for a bit, "No tool".
const char *pm_tool_kind_label(pm_tool_kind_t k);

// Short operator name for a tool / filament number. Tools: "T3", "Probe" for the
// probe, "No tool" when nothing is loaded, and the machine's own number for a laser
// ("T8888": the number the operator sees in the G-code and on the machine).
// Filaments: "F2", "None" when negative. Returns buf.
const char *pm_consumable_name(pm_consumable_t kind, int id, char *buf, int len);

// ── consumable catalog ────────────────────────────────────────────────────
// What the panel knows about each tool / filament number beyond the number:
// a description ("6 mm flat end mill", "PLA Galaxy Black") and a real color.
// Empty today on a real machine; Filla IQ is meant to push it for the running
// job (docs/FILLA-PANEL.md "Colors"), and the UI demo fills it with sample bits.
#define PM_CATALOG_MAX 16      // ids 0..PM_CATALOG_MAX-1
void panel_model_set_consumable_info(int id, const char *desc, bool has_color,
                                     uint8_t r, uint8_t g, uint8_t b);
// Copies the description (empty if none) into buf. Returns false if unknown.
bool pm_consumable_desc(int id, char *buf, int len);
// The job's probe (Spinnvill names it), forgotten with the rest of the job's tools.
void panel_model_set_probe(pm_probe_t style, const char *name);
pm_probe_t pm_probe(char *name, int len);

// A bit's shape, for the drawing of it beside its number (ui.c).
typedef enum {
    PM_SHAPE_NONE = 0,     // nothing to draw: unknown, or not a bit (laser, probe)
    PM_SHAPE_FLAT,         // flat end mill, O-flute, corn bit
    PM_SHAPE_BALL,         // ball end mill
    PM_SHAPE_VBIT,         // engraving / V-bit / chamfer mill: a cone to a tip
    PM_SHAPE_DRILL,        // twist drill: a point
    PM_SHAPE_LASER,        // a laser module (drawn whole, no sizes needed)
    PM_SHAPE_PROBE,        // a probe, drawn whole by its style (pm_probe_t)
} pm_shape_t;

// What a bit's cutting part is coated with, for its color.
typedef enum {
    PM_COAT_NONE = 0,      // bare carbide
    PM_COAT_TIN,           // titanium nitride: gold
    PM_COAT_BLUE,          // "nano blue" and other blue coatings
    PM_COAT_DLC,           // diamond-like carbon: near black
    PM_COAT_ALTIN,         // AlTiN / TiAlN: dark violet-gray
} pm_coat_t;

// What a bit looks like, in millimeters, as an app describes it (PUT /api/v1/job).
// tip_deg is the included angle of a V-bit or drill point, 0 when not given;
// tip_mm the flat at a V-bit's point.
typedef struct {
    pm_shape_t shape;
    float diameter_mm, flute_mm, shank_mm, tip_deg, tip_mm;
    uint8_t flutes;        // 0 = not given
    uint8_t coating;       // pm_coat_t
    bool corn;             // a corn bit: knurled, not fluted
    uint8_t probe;         // pm_probe_t, for PM_SHAPE_PROBE
} pm_bit_geom_t;

// Sets / reads a tool number's geometry. Reading returns false when none is known.
void panel_model_set_bit_geom(int id, const pm_bit_geom_t *g);
bool pm_bit_geom(int id, pm_bit_geom_t *out);
// Forgets every description, color and geometry (an app replacing the job's tools).
void panel_model_clear_consumable_info(void);

// The job's name as the app that sent it calls it, for the file it uploaded
// ("monitor-v1-board · Holes (PTH)" for "spinnvill-7a8be209-….nc"). file empty:
// any job. NULL title forgets it.
void panel_model_set_job_title(const char *title, const char *file);
// The title for this job path, if one was given for it; else false.
bool pm_job_title(const char *job_path, char *buf, int len);

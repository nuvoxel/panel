// NuVoxel Panel — a Bambu Lab printer's state, merged from its local MQTT reports
// (device/<serial>/report). Pure: test/host checks it.
//
// The printer sends a full report after a "pushall" and changes only otherwise, so
// each message is merged into what is known. The relay JSON has NuVoxel Scan's keys
// (gcodeState, nozzleTemp, ... trays), which the web app's bambu plugin reads.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

#define BS_UNITS 8    // AMS units the panel follows (an H2D takes 4 AMS + HTs)
#define BS_TRAYS (BS_UNITS * 4)   // slot = unit index * 4 + tray
#define BS_EXT    2   // external spools: vt_tray, or an H2D's vir_slot[] (left and right)
#define BS_NOZZLES 2     // one per extruder; an H2C's rack (ids 16 and up) is not mounted
#define BS_EXT_ID0 254   // the printer's id for the first; the second is 255

// One tray, with what the AMS read off a Bambu spool's RFID tag when it has one
// (uuid empty for third-party spools). The struct lives inside gw_bambu's PSRAM
// allocation, so its size costs no internal RAM.
typedef struct {
    bool  present;
    char  type[16];
    unsigned long color;     // RRGGBBAA
    int   remain, humidity;  // %, -1 unknown
    float temp_min, temp_max;
    char  uuid[33];          // tray_uuid: the spool's identity, "" when none
    char  tag_uid[17];       // tag_uid: the RFID chip
    char  filament_id[16];   // tray_info_idx: GFA00, GFSNL08, or a user preset's P8d19ba6
    char  variant_id[12];    // tray_id_name, e.g. A00-K0 (the tag's variant: material + color)
    char  sub_brand[32];     // tray_sub_brands, e.g. "PLA Basic"
    int   weight_g;          // tray_weight: the spool's net weight when full, 0 unknown
    float diameter_mm;       // tray_diameter
    int   bed_temp, dry_temp, dry_hours;  // 0 unknown
    int   ncols;             // cols: a multi-color spool's colors
    unsigned long cols[4];
} bs_tray_t;

typedef struct {
    bool  present;
    int   id;                // the printer's unit id; an AMS HT is 128 and up
    int   trays;             // how many trays it reported
    int   humidity_level;    // 1-5 (5 dry), -1 unknown
    int   humidity_pct;      // humidity_raw, -1 unknown
    float temp;              // -1000 unknown
    char  info[12];          // the unit's info word, as sent
    // Drying (dry_time, dry_setting). An AMS HT reports its tray empty meanwhile,
    // the spool still in it, so this is all that says which filament it holds.
    int   dry_left_min;      // 0 not drying
    int   dry_temp, dry_hours;   // what it was set to; 0 or less unknown
    char  dry_filament[24];  // "TPU-AMS", "PA6-CF"
} bs_unit_t;

// A mounted nozzle, from device.nozzle.info: the type is a code such as HS01
// (flow S or H, then 00 stainless, 01 hardened steel, 05 tungsten carbide).
typedef struct {
    bool  present;
    char  type[16];
    float diameter;
} bs_nozzle_t;

typedef struct {
    bool  valid;
    char  gcode_state[16];
    int   percent, remaining_min, layer, total_layers;
    char  subtask[64];
    float nozzle, nozzle_target, bed, bed_target, chamber;
    int   part_fan, aux_fan, chamber_fan;
    char  nozzle_type[24];
    float nozzle_diameter;
    int   extruders;                   // how many it has, 0 unknown
    bs_nozzle_t nozzles[BS_NOZZLES];   // by extruder: 0 is the right one, 1 the left
    int   wifi_dbm;
    long  print_error;
    int   ams_count, tray_count;
    bs_unit_t units[BS_UNITS];
    bs_tray_t trays[BS_TRAYS];
    bs_tray_t ext[BS_EXT];   // the external spools, slots 254 and 255 in the relay
} bambu_status_t;

// Merge one report (the whole message, {"print":{...}}). False when it has no "print".
// AMS units are matched by id and trays by tray id, so a report with only some
// units, trays or fields changes only those; a unit list as long as
// ams_exist_bits says is the whole list, and drops units no longer in it.
bool bambu_status_merge(bambu_status_t *s, const char *json, size_t len);
// The relay JSON (free() it), or NULL. Written into one PSRAM buffer, not a cJSON
// tree: a tree of a full AMS is hundreds of small internal-RAM allocations.
char *bambu_status_json(const bambu_status_t *s);

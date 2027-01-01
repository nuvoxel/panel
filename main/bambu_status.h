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
// (uuid empty for third-party spools). The struct lives inside gw_bambu's own
// allocation: in PSRAM on a board that has it, in internal RAM on one that does not.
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

    // What the AMS says about reading each slot's tag: print.ams's tray_*_bits, one bit
    // per slot, numbered by bambu_tray_bit. *_known: the printer has sent that one.
    // On every report seen so far "done" and "bbl" are set for each loaded slot, tag or
    // not, so neither says a tag was found: only a uuid or raw_uid does.
    unsigned long long tray_exist, tray_reading, tray_done, tray_bbl;
    bool exist_known, reading_known, done_known, bbl_known;
    // Slots whose read was seen to finish after they were last filled, and those where
    // that is known either way (not until the panel has seen a slot change).
    unsigned long long read_since, read_since_known;
    unsigned char on_insert, on_startup;   // insert_flag, power_on_flag: 0 unknown, 1 off, 2 on
    // tag_uid as the printer sent it, also when it knows no spool or type for the slot.
    char raw_uid[BS_TRAYS][24];
    // Filament in the toolhead, a bit per extruder, and the extruders that say.
    unsigned tool_filled, tool_known;
} bambu_status_t;

// A slot's bit in the tray_*_bits, by its unit's id, as Bambu Studio numbers them: an
// AMS (0-3) id * 4 + tray, an AMS HT (128 and up) 16 + id - 128, an A2L's built-in
// one (16-31) 24 + tray. -1 for a unit it does not number.
int bambu_tray_bit(int unit_id, int tray);

// Reports were missed (the link dropped): a spool may have been changed unseen, so no
// read counts as later than the last fill until one is seen again.
void bambu_status_gap(bambu_status_t *s);

// Why the printer should not be asked to read a slot's tag again now, or NULL when it
// may be. Reading turns the spool, so only an idle printer, with no filament from that
// unit in the toolhead (as Bambu Studio checks), not drying, and a slot that is loaded.
const char *bambu_reread_block(const bambu_status_t *s, int unit_id, int tray);

// Merge one report (the whole message, {"print":{...}}). False when it has no "print".
// AMS units are matched by id and trays by tray id, so a report with only some
// units, trays or fields changes only those; a unit list as long as
// ams_exist_bits says is the whole list, and drops units no longer in it.
// Only the members of "print" it reads are parsed, one at a time, so no cJSON tree
// of the whole report is held (a full H2D report is several times its text as a tree).
bool bambu_status_merge(bambu_status_t *s, const char *json, size_t len);

// A report arriving in pieces (MQTT_EVENT_DATA: offset and total of each piece).
// A message in one piece is read where it is; a longer one is copied into a buffer
// as big as that message (PSRAM if there is any, else internal RAM). release frees it.
typedef struct { char *buf; size_t len, cap; bool skip; } bambu_rx_t;
typedef enum {
    BRX_MORE,        // waiting for the rest
    BRX_DONE,        // *msg holds the whole message, *msg_len bytes
    BRX_TOO_BIG,     // longer than max: the rest of it is skipped
    BRX_NO_MEMORY,   // no buffer for it: the rest of it is skipped
    BRX_SKIPPED,     // a piece of a message being skipped, or out of order
} bambu_rx_result_t;
bambu_rx_result_t bambu_rx_feed(bambu_rx_t *rx, const char *data, size_t data_len, size_t offset, size_t total,
                                size_t max, const char **msg, size_t *msg_len);
void bambu_rx_release(bambu_rx_t *rx);
// The relay JSON (free() it), or NULL. Written into one buffer, not a cJSON
// tree: a tree of a full AMS is hundreds of small internal-RAM allocations.
char *bambu_status_json(const bambu_status_t *s);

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

#define BS_TRAYS 20   // 4 AMS units x 4, plus room for external spools

typedef struct {
    bool  present;
    char  type[16];
    unsigned long color;     // RRGGBBAA
    int   remain, humidity;  // %, -1 unknown
    float temp_min, temp_max;
} bs_tray_t;

typedef struct {
    bool  valid;
    char  gcode_state[16];
    int   percent, remaining_min, layer, total_layers;
    char  subtask[64];
    float nozzle, nozzle_target, bed, bed_target, chamber;
    int   part_fan, aux_fan, chamber_fan;
    char  nozzle_type[24];
    float nozzle_diameter;
    int   wifi_dbm;
    long  print_error;
    int   ams_count, tray_count;
    bs_tray_t trays[BS_TRAYS];
} bambu_status_t;

// Merge one report (the whole message, {"print":{...}}). False when it has no "print".
bool bambu_status_merge(bambu_status_t *s, const char *json, size_t len);
// The relay JSON (cJSON_free it), or NULL.
char *bambu_status_json(const bambu_status_t *s);

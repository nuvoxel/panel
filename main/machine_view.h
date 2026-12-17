// NuVoxel Panel — the machines this device reports for, as a small screen shows them.
//
// The gateway (gateway.c) relays each machine's status to nuvoxel.com as the machine gave
// it. A Panel with no machine of its own (cyd/) shows those same reports: this keeps the
// last one of each, reduced to a state, a job and a few temperatures. mv_parse is pure:
// test/host checks it. Built only with CONFIG_FILLA_PANEL_MACHINES_SCREEN.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MV_MAX 8          // as many as the gateway reports for

typedef enum {
    MV_WAITING = 0,       // linked, nothing heard yet
    MV_OFFLINE,
    MV_IDLE,
    MV_BUSY,              // preparing, checking itself
    MV_RUNNING,
    MV_PAUSED,
    MV_DONE,
    MV_ERROR,             // needs a person
} mv_state_t;

#define MV_NO_TEMP (-1000.0f)

typedef struct {
    mv_state_t state;
    char  message[80];    // the machine's own words, or why it is offline; "" when none
    char  job[64];
    int   percent;        // 0-100, -1 unknown
    int   left_min;       // -1 unknown
    int   layer, layers;  // 0 unknown
    float nozzle, nozzle_target, bed, bed_target;   // MV_NO_TEMP unknown
} mv_status_t;

typedef struct {
    char id[40];
    char proto[12];
    char name[40];        // the owner's name for it, else what kind it is
    mv_status_t st;
} mv_machine_t;

// A relayed status (the JSON of fiq/d/<hw>/machine/<id>) of a machine speaking `proto`.
// False when it is not JSON.
bool mv_parse(const char *proto, const char *json, mv_status_t *out);
// "Printing", "Cutting", "Idle": the state in words for that kind of machine.
const char *mv_state_text(const char *proto, mv_state_t s);

// From the gateway: a machine linked (or renamed), and unlinked.
void mv_set(const char *id, const char *proto, const char *name);
void mv_remove(const char *id);
// From fiq_report_publish, connected or not: channel "machine/<id>".
void mv_report(const char *channel, const char *json);

// For the screen: the machines in the order they were linked. Returns how many.
int mv_list(mv_machine_t *out, int max);
uint32_t mv_version(void);   // changes with every change

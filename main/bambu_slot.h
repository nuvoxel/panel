// NuVoxel Panel — a Bambu AMS slot, for nuvoxel.com (see gw_bambu.h): setting its
// filament, and reading its tag again.
//
// nuvoxel.com sends fiq/s/<hw>/machine/<id>/slot when the owner asks it to set a
// slot's filament on the printer:
//   {"requestId","command":"ams_filament_setting","amsId","slotId","trayInfoIdx",
//    "settingId","trayColor":"RRGGBBAA","trayType","nozzleTempMin","nozzleTempMax"}
// or to have the printer read a slot's tag again:
//   {"requestId","command":"ams_get_rfid","amsId","slotId"}
// The panel builds the printer's own command from those fields only
// (it never relays a message as it came), publishes it on device/<serial>/request,
// and reports the printer's answer on machine/<id>/slot/result:
//   {"requestId","status":"accepted"|"refused"|"failed"|"no_reply"|"printer_offline"|"unsupported",
//    "reason","errCode"}
// A printer that isn't in LAN Only mode with Developer Mode on answers
// result "failed", reason "mqtt message verify failed", err_code 84033543.
// Pure: no ESP-IDF, so test/host checks it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

#define BAMBU_SLOT_VERIFY_FAILED 84033543

// Whether nuvoxel.com's command is a re-read, and of which slot.
bool bambu_slot_is_reread(const cJSON *cmd, int *ams_id, int *slot_id);

// The printer's message for nuvoxel.com's command, with sequence_id seq; NULL (and
// why, in err) when a field is missing or out of range. The caller frees it.
char *bambu_slot_request(const cJSON *cmd, const char *seq, char *err, size_t err_len);

// Whether a report is the printer's answer to sequence_id seq: 0 not it, 1 accepted,
// -1 failed (reason and err_code filled in).
int bambu_slot_reply(const char *msg, size_t len, const char *seq, char *reason, size_t reason_len, long *err_code);

// The result message for nuvoxel.com. The caller frees it.
char *bambu_slot_result(const char *request_id, const char *status, const char *reason, long err_code);

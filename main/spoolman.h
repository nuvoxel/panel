// NuVoxel Panel — the Spoolman relay: nuvoxel.com syncs a Spoolman on this network
// through this device. It only passes requests on; nuvoxel.com decides them.
//
//   fiq/s/<hw>/spoolman/request    {"id","url","method","path","body"?}
//       url: the Spoolman's address, "http://spoolman.local:7912"; path: below /api/v1
//   fiq/d/<hw>/spoolman/response   {"id","status","total"?,"body"} Spoolman's answer, or
//                                  {"id","error"}
//
// error: bad_request (not a request the relay makes, spoolman_rules.h), not_found (no
// such name), not_local (not a private address), no_answer, not_spoolman (the answer
// is not JSON), too_large (ask for fewer at a time), busy, no_memory.
//
// One request at a time; nuvoxel.com waits for each answer. A request must fit the MQTT
// buffer (4 KB); larger ones arrive in pieces and are dropped.
#pragma once
#include <stdbool.h>
#include "cJSON.h"

void spoolman_start(void);
void spoolman_request(const cJSON *req);
// For a screen: seconds since the last request passed on, -1 for none since the start;
// *ok whether Spoolman answered it.
int spoolman_last(bool *ok);

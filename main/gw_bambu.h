// NuVoxel Panel — a Bambu Lab printer on the network, for the gateway (gateway.c).
// Its local MQTT broker (TLS on 8883, user bblp, the printer's LAN access code),
// checked against Bambu's CA (certs/bambu_ca.pem) with the certificate's name
// matched to the printer's serial. The panel subscribes to device/<serial>/report
// and asks for a full status ("pushall"). The one command it sends is a slot's
// filament setting the owner asked for on nuvoxel.com (bambu_slot.h); a printer
// takes it only in LAN Only mode with Developer Mode on, and the panel reports
// whichever answer comes back. It never sends a print command.
#pragma once
#include <stdbool.h>
#include "cJSON.h"

typedef struct gw_bambu gw_bambu_t;

gw_bambu_t *gw_bambu_start(const char *machine_id, const char *ip, const char *serial, const char *access_code);
void gw_bambu_stop(gw_bambu_t *b);
// From the gateway task: publish machine/<id> when something changed (or every 30 s).
void gw_bambu_tick(gw_bambu_t *b);
// machine/<id>/slot from nuvoxel.com: set a slot's filament (bambu_slot.h). The answer
// goes up on machine/<id>/slot/result from the next tick.
void gw_bambu_slot(gw_bambu_t *b, const cJSON *cmd);

// NuVoxel Panel — a Bambu Lab printer on the network, for the gateway (gateway.c).
// Read-only: its local MQTT broker (TLS on 8883, user bblp, the printer's LAN access
// code), checked against Bambu's CA (certs/bambu_ca.pem) with the certificate's name
// matched to the printer's serial. The panel subscribes to device/<serial>/report
// and asks only for a full status ("pushall"); it never sends a print command.
#pragma once
#include <stdbool.h>

typedef struct gw_bambu gw_bambu_t;

gw_bambu_t *gw_bambu_start(const char *machine_id, const char *ip, const char *serial, const char *access_code);
void gw_bambu_stop(gw_bambu_t *b);
// From the gateway task: publish machine/<id> when something changed (or every 30 s).
void gw_bambu_tick(gw_bambu_t *b);

// NuVoxel Panel — an Elegoo printer that speaks SDCP on the network, for the gateway
// (gateway.c): Saturn 4 and Mars 5 resin printers, and the first Centauri Carbon.
// Status only. One WebSocket to ws://<printer>:3030/websocket, kept open; the
// printer pushes its status as it changes, and the panel asks for it once a minute
// in case it does not. The two requests it sends are for the status and for the
// attributes (sdcp_proto.h); it never starts, pauses or stops a print, and never
// sends a file.
//
// It has no task of its own: the gateway's task calls gw_sdcp_tick, which reads
// what has arrived without waiting. Only connecting waits (a few seconds at most),
// and a printer that does not answer is tried again every 30 s.
//
// Not for the Saturn 2 and 3 Ultra generation (the printer dials out to an MQTT
// broker instead) or the Centauri Carbon 2 (its own MQTT protocol).
#pragma once

typedef struct gw_sdcp gw_sdcp_t;

gw_sdcp_t *gw_sdcp_start(const char *machine_id, const char *ip, int port);
void gw_sdcp_stop(gw_sdcp_t *s);
// From the gateway task: read what the printer sent, keep the socket alive, and
// publish machine/<id> when something changed (or every 30 s).
void gw_sdcp_tick(gw_sdcp_t *s);

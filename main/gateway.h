// NuVoxel Panel — the gateway: other machines on the panel's network, reported to
// nuvoxel.com. Status only: the panel never controls them. The exceptions are
// printing a label the owner sent to a label printer (a Zebra over its raw port), and
// setting a Bambu AMS slot's filament when the owner asks and the printer allows it
// (gw_bambu.h, bambu_slot.h).
//
// The owner picks the panel under "Connected through" on a machine in the web app;
// nuvoxel.com then sends a retained fiq/s/<hw>/machine/<id>/config naming its
// protocol and address. The panel's own machine (its adapter's protocol) is handled
// by fiq_report.c as before; every other protocol comes here.
//
//   ruida   memory reads over TCP 50200, one short connection a poll (LightBurn uses UDP).
//   bambu   its local MQTT (TLS 8883), status only: see gw_bambu.h.
//   zebra   ~HS host status + getvar over TCP 9100 every 5 s; prints: the job's
//           label as ZPL (GET /api/v1/label/render), else its 1-bit render as one
//           ^GFA graphic, streamed to the printer as it arrives (no PSRAM needed).
//   prusalink  a Prusa's local HTTP API on port 80, read every 5 s: the status, the
//           job's name and the firmware (prusa_status.h). Signs in with the PrusaLink
//           password from the printer's screen. Private addresses only.
//   sdcp    an Elegoo Saturn 4 / Mars 5 resin printer or first Centauri Carbon: one
//           WebSocket on port 3030 the printer pushes its status down (gw_sdcp.h).
//           Private addresses only.
//   flashforge  an Adventurer 5M / 5M Pro, AD5X or Creator 5 / 5 Pro: POST /detail on
//           port 8898 every 5 s, every 30 s while it refuses or does not answer, with the
//           serial number and check code from its screen (flashforge_status.h). Private
//           addresses only. NOT tried on a real printer yet.
//
// Each machine's status goes up on fiq/d/<hw>/machine/<id>; print jobs report on
// print/status.
#pragma once
#include <stdbool.h>
#include "cJSON.h"

#define GW_MAX 8

void gateway_start(void);
// A machine/<id>/config for a protocol that is not the panel's own: add, change or
// (protocol null) remove it.
void gateway_config(const char *id, const cJSON *cfg);
// machine/<id>/print: print job jobId on that machine.
void gateway_print(const char *id, const char *job_id);
// The same for a Zebra this panel does not report for: nuvoxel.com says where it is, when
// the panel that does is offline. Private addresses only.
void gateway_print_at(const char *id, const char *job_id, const char *ip, int port);
// machine/<id>/slot: set a Bambu AMS slot's filament (bambu_slot.h); answered on
// machine/<id>/slot/result.
void gateway_slot(const char *id, const cJSON *cmd);
// For the panel's screens: how many machines it reports for.
int gateway_count(void);

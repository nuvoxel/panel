// NuVoxel Panel — which of the gateway's pollers a machine's protocol takes (gateway.c).
// The protocol alone decides: a Bambu printer whose connection could not start is
// still a Bambu printer, never polled as a Zebra. Pure: test/host checks it.
#pragma once
#include <string.h>

typedef enum {
    GW_PROTO_NONE = 0,   // not one the gateway speaks
    GW_PROTO_ZEBRA,
    GW_PROTO_BAMBU,
    GW_PROTO_RUIDA,
    GW_PROTO_PRUSALINK,
    GW_PROTO_SDCP,
    GW_PROTO_FLASHFORGE,
    GW_PROTO_COUNT
} gw_proto_t;

// Every protocol's name, once: gw_proto_of looks it up here, and the device lists these to
// nuvoxel.com as capabilities.reads (fiq_report.c), so the two cannot differ.
static inline const char *gw_proto_name(gw_proto_t p)
{
    static const char *const names[GW_PROTO_COUNT] = {
        [GW_PROTO_ZEBRA] = "zebra", [GW_PROTO_BAMBU] = "bambu", [GW_PROTO_RUIDA] = "ruida",
        [GW_PROTO_PRUSALINK] = "prusalink", [GW_PROTO_SDCP] = "sdcp", [GW_PROTO_FLASHFORGE] = "flashforge",
    };
    return (int)p > GW_PROTO_NONE && p < GW_PROTO_COUNT ? names[p] : NULL;
}

static inline gw_proto_t gw_proto_of(const char *name)
{
    for (int p = GW_PROTO_NONE + 1; name && p < GW_PROTO_COUNT; p++)
        if (!strcmp(name, gw_proto_name((gw_proto_t)p))) return (gw_proto_t)p;
    return GW_PROTO_NONE;
}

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
} gw_proto_t;

static inline gw_proto_t gw_proto_of(const char *name)
{
    if (!name) return GW_PROTO_NONE;
    if (!strcmp(name, "zebra")) return GW_PROTO_ZEBRA;
    if (!strcmp(name, "bambu")) return GW_PROTO_BAMBU;
    if (!strcmp(name, "ruida")) return GW_PROTO_RUIDA;
    if (!strcmp(name, "prusalink")) return GW_PROTO_PRUSALINK;
    if (!strcmp(name, "sdcp")) return GW_PROTO_SDCP;
    return GW_PROTO_NONE;
}

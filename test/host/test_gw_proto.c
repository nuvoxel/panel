// Host check of gw_proto.h: the protocol alone picks the gateway's poller. A Bambu
// printer is never a Zebra, whatever else is true of it.
#include <assert.h>
#include <stdio.h>
#include "gw_proto.h"

int main(void)
{
    assert(gw_proto_of("zebra") == GW_PROTO_ZEBRA);
    assert(gw_proto_of("bambu") == GW_PROTO_BAMBU);
    assert(gw_proto_of("ruida") == GW_PROTO_RUIDA);
    assert(gw_proto_of("prusalink") == GW_PROTO_PRUSALINK);
    assert(gw_proto_of("sdcp") == GW_PROTO_SDCP);
    assert(gw_proto_of("flashforge") == GW_PROTO_FLASHFORGE);
    // Every protocol has a name that leads back to it: capabilities.reads lists these.
    for (int p = GW_PROTO_NONE + 1; p < GW_PROTO_COUNT; p++)
        assert(gw_proto_name((gw_proto_t)p) && gw_proto_of(gw_proto_name((gw_proto_t)p)) == (gw_proto_t)p);
    assert(!gw_proto_name(GW_PROTO_NONE) && !gw_proto_name(GW_PROTO_COUNT));
    // Anything else is none of them: not polled, and certainly not as a Zebra.
    assert(gw_proto_of("Bambu") == GW_PROTO_NONE);
    assert(gw_proto_of("octoprint") == GW_PROTO_NONE);
    assert(gw_proto_of("") == GW_PROTO_NONE);
    assert(gw_proto_of(NULL) == GW_PROTO_NONE);
    assert(GW_PROTO_NONE == 0);   // a zeroed machine slot polls nothing
    puts("gateway protocol: ok");
    return 0;
}

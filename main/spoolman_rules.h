// NuVoxel Panel — what the Spoolman relay may do (see spoolman.h). Pure, tested on
// the host (test/host/test_spoolman.c): no sockets, no ESP-IDF.
//
// The relay must not become a way into somebody's network, so it reaches one kind of
// place and says one kind of thing: a Spoolman's own API, at a private address, with
// the few requests a sync needs. It never deletes.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char host[64];
    int  port;
    char base[64];     // the path Spoolman is served under, "" or "/spoolman"
} sm_addr_t;

// "http://host[:port][/path]" only. False when it is anything else.
bool sm_parse_addr(const char *url, sm_addr_t *out);
// One of the requests a sync makes; path is below /api/v1 and may carry a query.
bool sm_allowed(const char *method, const char *path);
// 10/8, 172.16/12 or 192.168/16, in host byte order.
bool sm_private_ip(uint32_t ip);
// "a-zA-Z0-9-", 1 to 40 characters: it goes into a JSON reply as it is.
bool sm_id_ok(const char *id);

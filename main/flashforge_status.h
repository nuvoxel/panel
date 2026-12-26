// NuVoxel Panel — a FlashForge printer's answer to POST /detail, turned into what the
// gateway relays (gateway.c). Pure: test/host checks it.
//
// The Adventurer 5M, 5M Pro, AD5X, Creator 5 and Creator 5 Pro answer HTTP on port 8898
// of the owner's network. The body names the printer's serial number and check code; the
// answer is always HTTP 200, a refusal included:
//   {"code":0,"message":"Success","detail":{"status":"printing",...}}
//   {"code":1,"message":"Access code is different"}
// This is the community's reading of the firmware (github.com/Parallel-7/flashforge-api-docs,
// github.com/okets/OrcaMCP docs/printers/flashforge-lan-api.md), not FlashForge's own, and
// it has NOT been run against a real printer.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    FF_UNREADABLE = 0,   // not an answer of the printer's; nothing was written
    FF_STATUS,
    FF_REFUSED,          // the printer said no, with a code
} ff_answer_t;

// The request's body. False when it does not fit.
bool ff_request(const char *serial, const char *check_code, char *out, size_t cap);

// The relay JSON from an answer's body: the fields nuvoxel.com reads and no others. The
// cloud registration codes, the addresses and the camera's URL never leave the device.
//   {"flashforge":{"code":0,"message":"Success","detail":{...}}}
// `check_code` is only so a message that repeats it is left out. `out` may be the buffer
// `body` is in: the body is done with before anything is written.
ff_answer_t ff_status_json(const char *body, size_t len, const char *check_code, char *out, size_t cap);

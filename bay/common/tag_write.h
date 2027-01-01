// Writing on a tag of somebody's own. Plain C: what to do in which order is decided here and tried out on
// simulated tags (test/shelf/test_write.c); tags.cpp does the talking, to the one tag whose ID was given.
//
// Nothing here ever locks a tag, sets a password, or writes a lock, one-time or configuration page. An NTAG's
// capability container can be written once only, so a tag without one is left alone, and one that has it keeps it.
//
// The order: first the tag is made to say "empty", then the rest is written, each unit read back, and the one
// unit that makes it count last. Stopped anywhere, by a spool lifted out or the power, the tag is empty to
// every reader, and counts as blank here the next time.
//
// The second half is a test tool: a pattern on all of a blank tag, and the whole tag back, to see what a
// printer does to a tag. MIFARE Classic only there.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "shelf_proto.h"
#ifdef __cplusplus
extern "C" {
#endif

// A unit is 4 bytes: a page of an NTAG, a block of an ISO 15693 tag. Each may try more than once.
typedef struct {
    bool (*read)(void *ctx, int unit, uint8_t b[4]);
    bool (*write)(void *ctx, int unit, const uint8_t b[4]);      // what it says is not relied on: it is read back
    void *ctx;
} tw_io_t;

typedef struct {
    uint8_t type;                // SP_TAG_NTAG or SP_TAG_ISO15693
    int     units;               // ISO 15693: how many blocks it says it has
    bool    replace;             // its owner was told that there is something on it
    uint8_t first, last;         // where data starts, and the unit to write last
    const uint8_t *data;
    int     n;                   // bytes, a multiple of 4
} tw_job_t;

// SP_W_OK, or why not. SP_W_PART: it was begun, and the tag is empty now or cannot be relied on.
int tw_write(const tw_io_t *io, const tw_job_t *j);

// The pattern: on units, first + up to end - 1, of an NTAG or ISO 15693 tag that is blank, or has part of it already.
int tw_pattern(const tw_io_t *io, uint8_t type, int units);

// A MIFARE Classic 1K, with the key it leaves the factory with and no other.
typedef struct {
    bool (*there)(void *ctx);                                    // it still answers to its ID
    bool (*open)(void *ctx, int sector);
    bool (*read)(void *ctx, int block, uint8_t b[16]);           // in the sector opened last
    bool (*write)(void *ctx, int block, const uint8_t b[16]);
    void *ctx;
} tw_classic_t;
// Only a tag all of whose sectors open with that key and hold nothing: one closed sector is a maker's, or somebody's.
// Blocks 1, 2, 4, 5, 6, 8 and so on: never block 0, never a sector's last block, with its keys.
int tw_classic_pattern(const tw_classic_t *io);
// All of it as SP_MSG_DUMP has it, into d (SP_DUMP_CLASSIC bytes), and which sectors opened and were read whole.
int tw_classic_dump(const tw_classic_t *io, uint8_t *d, uint16_t *whole);

#ifdef __cplusplus
}
#endif

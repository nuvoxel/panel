// A test tool, over HTTP only: what does a printer do to a tag? The board writes a pattern on all of a blank
// tag (SP_WRITE_PATTERN), and later sends the whole tag back (SP_WRITE_DUMP), which is compared here with the
// pattern itself, so nothing has to be kept in between. No ESP-IDF: test/shelf runs it on a computer.
#pragma once
#include "shelf_proto.h"
struct cJSON;

// What is said of it: {chip, blocks, same, cleared, changed, differs: [{block, expected, found}], and of a MIFARE
// Classic closedSectors, notRead}. "block" is a page of an NTAG, a block of the others, or "settings" of a page or
// sector. cleared: it is all zero now. data: all that was read, in hex.
void tag_test_compare(const sp_tag_t *t, const uint8_t *d, int n, struct cJSON *out);

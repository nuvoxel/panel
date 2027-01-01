// See tag_write.h.
#include "tag_write.h"
#include <string.h>

static const uint8_t EMPTY[4] = {0x03, 0x00, 0xFE, 0x00};     // an NDEF message of no length, and the end
static const uint8_t ZERO[4];

// Written, and read back as it should be.
static bool put(const tw_io_t *io, int unit, const uint8_t b[4])
{
    uint8_t is[4];
    for (int k = 0; k < 3; k++) {
        io->write(io->ctx, unit, b);
        if (io->read(io->ctx, unit, is) && !memcmp(is, b, 4)) return true;
    }
    return false;
}

// Is there nothing on it: 1, 0, or -1 when it could not be read. From unit "at" up to "end".
static int blank(const tw_io_t *io, int at, int end)
{
    uint8_t b[12];
    // Elegoo's record stands behind an NDEF message, which may be empty.
    if (at + 12 < end) {
        if (!io->read(io->ctx, at + 12, b)) return -1;
        if (b[0] == 0x36 && b[1] == 0xEE && b[2] == 0xEE && b[3] == 0xEE) return 0;
    }
    for (int i = 0; i < 3; i++) if (at + i >= end || !io->read(io->ctx, at + i, b + i * 4)) return -1;
    const uint8_t *d = b[0] == 0x01 && b[1] == 0x03 ? b + 5 : b;      // an NTAG213 comes with a lock control TLV first
    if (d[0] == 0x03 && d[1] == 0x00) return 1;
    if (d[0] == 0x03 && d[1] == 0x03 && d[2] == 0xD0 && !d[3] && !d[4]) return 1;      // one empty record: how phones format it
    for (int u = at; u < end; u++) {
        if (!io->read(io->ctx, u, b)) return -1;
        if (memcmp(b, ZERO, 4)) return 0;
    }
    return 1;
}

// Where data may go: from *at up to *end. cc: what an ISO 15693 tag has in block 0.
static int limits(const tw_io_t *io, uint8_t type, int units, int *at, int *end, uint8_t cc[4])
{
    uint8_t b[4];
    if (type == SP_TAG_ISO15693) {
        *at = 1;
        *end = units == 80 ? 79 : units;                    // the last block of an ICODE SLIX2 is its counter
        if (units < 4) return SP_W_SMALL;
        if (!io->read(io->ctx, 0, cc)) return SP_W_GONE;
        if (!memcmp(cc, ZERO, 4)) return SP_W_OK;
        if (cc[0] != 0xE1 || cc[1] >> 6 != 1 || !cc[2]) return SP_W_OTHER;
        if (cc[1] & 3) return SP_W_LOCKED;
        if (cc[2] * 2 < *end) *end = cc[2] * 2;
        return SP_W_OK;
    }
    if (type != SP_TAG_NTAG) return SP_W_OTHER;
    *at = 4;
    if (!io->read(io->ctx, 3, cc) || !io->read(io->ctx, 2, b)) return SP_W_GONE;
    if (cc[0] != 0xE1 || cc[1] >> 4 != 1) return SP_W_OTHER;
    // The three it can be: their lock bits and settings come right after the data.
    if (cc[2] != 0x12 && cc[2] != 0x3E && cc[2] != 0x6D) return SP_W_OTHER;
    if (b[2] || b[3] || cc[3] & 0x0F) return SP_W_LOCKED;
    *end = 4 + cc[2] * 2;
    // Dynamic lock bits: page 40, 130 or 226. An NTAG215 has two pages of data more than it says.
    if (!io->read(io->ctx, cc[2] == 0x12 ? 40 : cc[2] == 0x3E ? 130 : 226, b)) return SP_W_GONE;
    return b[0] || b[1] || b[2] ? SP_W_LOCKED : SP_W_OK;
}

int tw_write(const tw_io_t *io, const tw_job_t *j)
{
    uint8_t cc[4], b[4];
    const bool v = j->type == SP_TAG_ISO15693;
    const int n = j->n / 4, first = v ? 0 : 4, last = j->last;
    #define DATA(unit) (j->data + ((unit) - first) * 4)
    if (j->type != SP_TAG_NTAG && !v) return SP_W_OTHER;
    if (n < 3 || j->n % 4 || j->n > SP_WRITE_MAX || j->first != first) return SP_W_ARG;
    int at, end, r = limits(io, j->type, j->units, &at, &end, cc);      // at: where the message starts
    if (r != SP_W_OK) return r;
    // The last one has to be what makes it count.
    if (last < at || last >= first + n || !memcmp(DATA(last), last == at ? EMPTY : ZERO, 4) || (last != at && memcmp(DATA(at), EMPTY, 4))) return SP_W_ARG;
    if (first + n > end) return SP_W_SMALL;
    const bool put_cc = v && !memcmp(cc, ZERO, 4);
    if (put_cc && (j->data[0] != 0xE1 || j->data[1] != 0x40 || !j->data[2] || j->data[2] * 2 > end)) return SP_W_ARG;
    if (!j->replace) {
        int is = blank(io, at, end);
        if (is < 0) return SP_W_GONE;
        if (!is) return SP_W_NOT_BLANK;
    }

    if (!io->read(io->ctx, at, b)) return SP_W_GONE;
    if (memcmp(b, EMPTY, 4) && !put(io, at, EMPTY)) {
        uint8_t is[4];
        return io->read(io->ctx, at, is) && !memcmp(is, b, 4) ? SP_W_REFUSED : SP_W_PART;       // not a bit of it changed
    }
    if (last != at && !(io->read(io->ctx, last, b) && !memcmp(b, ZERO, 4)) && !put(io, last, ZERO)) return SP_W_PART;
    if (put_cc && !put(io, 0, j->data)) return SP_W_PART;
    for (int u = at + 1; u < first + n; u++) {
        if (u == last || (io->read(io->ctx, u, b) && !memcmp(b, DATA(u), 4))) continue;
        if (!put(io, u, DATA(u))) return SP_W_PART;
    }
    if (put(io, last, DATA(last))) return SP_W_OK;
    put(io, last, last == at ? EMPTY : ZERO);               // torn: better nothing than something wrong
    return SP_W_PART;
    #undef DATA
}

// ── trying out what a printer does to a tag ──────────────────────────────────
int tw_pattern(const tw_io_t *io, uint8_t type, int units)
{
    uint8_t cc[4], b[4], p[4];
    int at, end, r = limits(io, type, units, &at, &end, cc);
    if (r != SP_W_OK) return r;
    int is = blank(io, at, end);
    if (is < 0) return SP_W_GONE;
    for (int u = at; !is && u < end; u++) {                 // or stopped half way
        if (!io->read(io->ctx, u, b)) return SP_W_GONE;
        sp_pattern(u, p);
        if (memcmp(b, ZERO, 4) && memcmp(b, p, 4) && !(u == at && !memcmp(b, EMPTY, 4))) return SP_W_NOT_BLANK;
    }
    for (int u = at; u < end; u++) {
        sp_pattern(u, p);
        if (io->read(io->ctx, u, b) && !memcmp(b, p, 4)) continue;
        if (!put(io, u, p)) return u == at ? SP_W_REFUSED : SP_W_PART;
    }
    return SP_W_OK;
}

static void pattern16(int block, uint8_t p[16]) { for (int i = 0; i < 4; i++) sp_pattern(block * 4 + i, p + i * 4); }
static bool plain(const uint8_t b[16], int block)
{
    uint8_t p[16];
    bool zero = true;
    pattern16(block, p);
    for (int i = 0; i < 16; i++) zero &= !b[i];
    return zero || !memcmp(b, p, 16);
}

int tw_classic_pattern(const tw_classic_t *io)
{
    static const uint8_t ACCESS[3] = {0xFF, 0x07, 0x80};    // as it leaves the factory
    uint8_t b[16], p[16];
    for (int s = 0; s < 16; s++) {
        if (!io->open(io->ctx, s)) return io->there(io->ctx) ? SP_W_LOCKED : SP_W_GONE;
        if (!io->read(io->ctx, s * 4 + 3, b)) return SP_W_GONE;
        if (memcmp(b + 6, ACCESS, 3)) return SP_W_LOCKED;
        for (int k = s ? 0 : 1; k < 3; k++) {
            if (!io->read(io->ctx, s * 4 + k, b)) return SP_W_GONE;
            if (!plain(b, s * 4 + k)) return SP_W_NOT_BLANK;
        }
    }
    for (int s = 0; s < 16; s++)
        for (int k = s ? 0 : 1; k < 3; k++) {
            bool ok = false;
            pattern16(s * 4 + k, p);
            for (int i = 0; i < 4 && !ok; i++) {            // the first look: is it there already?
                if (!io->open(io->ctx, s)) continue;
                if (i && (!io->write(io->ctx, s * 4 + k, p) || !io->open(io->ctx, s))) continue;
                ok = io->read(io->ctx, s * 4 + k, b) && !memcmp(b, p, 16);
            }
            if (!ok) return !s && k == 1 ? SP_W_REFUSED : SP_W_PART;
        }
    return SP_W_OK;
}

int tw_classic_dump(const tw_classic_t *io, uint8_t *d, uint16_t *whole)
{
    uint16_t opened = 0;
    uint8_t b[16];
    *whole = 0;
    memset(d, 0, SP_DUMP_CLASSIC);
    for (int s = 0; s < 16; s++) {
        if (!io->open(io->ctx, s)) {                        // closed, or gone?
            if (!io->there(io->ctx)) return SP_W_GONE;
            continue;
        }
        opened |= (uint16_t)(1u << s);
        bool ok = true;
        for (int k = 0; k < 4 && ok; k++) {
            ok = io->read(io->ctx, s * 4 + k, b);
            if (ok) memcpy(k < 3 ? d + (s * 3 + k) * 16 : d + 768 + s * 4, k < 3 ? b : b + 6, k < 3 ? 16 : 4);
        }
        if (ok) *whole |= (uint16_t)(1u << s);
    }
    d[832] = (uint8_t)opened;
    d[833] = (uint8_t)(opened >> 8);
    return SP_W_OK;
}

// See shelf_proto.h.
#include "shelf_proto.h"
#include <string.h>

static void put16(uint8_t *d, uint16_t v) { d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); }
static uint16_t get16(const uint8_t *d) { return (uint16_t)(d[0] | (d[1] << 8)); }

void sp_hello_pack(const sp_hello_t *h, uint8_t d[8])
{
    put16(d, (uint16_t)h->uid); put16(d + 2, (uint16_t)(h->uid >> 16));
    d[4] = h->proto; d[5] = h->fw; d[6] = h->flags; d[7] = h->reset;
}
void sp_hello_unpack(const uint8_t d[8], sp_hello_t *h)
{
    h->uid = get16(d) | ((uint32_t)get16(d + 2) << 16);
    h->proto = d[4]; h->fw = d[5]; h->flags = d[6]; h->reset = d[7];
}

void sp_state_pack(const sp_state_t *s, uint8_t d[8])
{
    d[0] = s->flags; d[1] = s->sensors;
    put16(d + 2, s->mm[0]); put16(d + 4, s->mm[1]);
    d[6] = s->tags; d[7] = s->fw;
}
void sp_state_unpack(const uint8_t d[8], sp_state_t *s)
{
    s->flags = d[0]; s->sensors = d[1];
    s->mm[0] = get16(d + 2); s->mm[1] = get16(d + 4);
    s->tags = d[6]; s->fw = d[7];
}

void sp_tag_pack(const sp_tag_t *t, uint8_t d[SP_TAG_HDR])
{
    d[0] = t->type; d[1] = t->uid_len;
    memcpy(d + 2, t->uid, 8);
    d[10] = t->sak; d[11] = t->units;
    put16(d + 12, t->ok);
}
bool sp_tag_unpack(const uint8_t *d, size_t n, sp_tag_t *t)
{
    if (n < SP_TAG_HDR || d[1] == 0 || d[1] > 8) return false;
    t->type = d[0]; t->uid_len = d[1];
    memcpy(t->uid, d + 2, 8);
    t->sak = d[10]; t->units = d[11];
    t->ok = get16(d + 12);
    return true;
}

void sp_write_pack(const sp_write_t *w, uint8_t d[SP_WRITE_HDR])
{
    d[0] = w->uid_len;
    memcpy(d + 1, w->uid, 8);
    d[9] = w->flags; d[10] = w->first; d[11] = w->last;
}
bool sp_write_unpack(const uint8_t *d, size_t n, sp_write_t *w)
{
    if (n < SP_WRITE_HDR || n > SP_DOWN_MAX || d[0] < 4 || d[0] > 8) return false;
    w->uid_len = d[0];
    memcpy(w->uid, d + 1, 8);
    w->flags = d[9]; w->first = d[10]; w->last = d[11];
    return true;
}
void sp_pattern(int unit, uint8_t b[4]) { b[0] = 'N'; b[1] = 'V'; b[2] = (uint8_t)unit; b[3] = (uint8_t)~unit; }

uint16_t sp_crc16(const uint8_t *p, size_t n)       // CCITT, from 0xFFFF
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++) c = (uint16_t)((c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

void sp_tx_begin(sp_tx_t *t, uint8_t type, const uint8_t *p, uint16_t len)
{
    t->type = type; t->p = p; t->len = len; t->off = 0; t->seq = 1; t->first = true;
}

int sp_tx_next(sp_tx_t *t, uint8_t d[8])
{
    int head, room;
    if (t->first) {
        d[0] = 0x80 | t->type;
        put16(d + 1, t->len);
        put16(d + 3, sp_crc16(t->p, t->len));
        head = 5; room = 3;
        t->first = false;
    } else {
        if (t->off >= t->len) return 0;
        d[0] = t->seq;
        t->seq = (t->seq + 1) & 0x7F;
        head = 1; room = 7;
    }
    int n = t->len - t->off;
    if (n > room) n = room;
    memcpy(d + head, t->p + t->off, (size_t)n);
    t->off = (uint16_t)(t->off + n);
    return head + n;
}

static bool finish(sp_rx_t *r)
{
    if (r->got < r->len) return false;
    r->open = false;
    return sp_crc16(r->buf, r->len) == r->crc;
}

bool sp_rx_frame(sp_rx_t *r, const uint8_t *d, int n)
{
    if (n < 1) return false;
    if (d[0] & 0x80) {
        r->open = false;
        if (n < 5) return false;
        r->type = d[0] & 0x7F;
        r->len = get16(d + 1);
        r->crc = get16(d + 3);
        r->got = 0;
        r->seq = 1;
        if (r->len > r->cap || n - 5 > r->len) return false;
        memcpy(r->buf, d + 5, (size_t)(n - 5));
        r->got = (uint16_t)(n - 5);
        r->open = true;
        return finish(r);
    }
    if (!r->open) return false;
    if (d[0] != r->seq || r->got + n - 1 > r->len) { r->open = false; return false; }
    r->seq = (r->seq + 1) & 0x7F;
    memcpy(r->buf + r->got, d + 1, (size_t)(n - 1));
    r->got = (uint16_t)(r->got + n - 1);
    return finish(r);
}

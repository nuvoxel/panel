// FillaPanel Makera Z1 adapter — Makera framed protocol codec. See z1_frame.h.
#include "z1_frame.h"
#include <string.h>
#include <stdlib.h>
#include "esp_heap_caps.h"

uint16_t z1f_crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0;
    while (n--) {
        crc ^= (uint16_t)(*p++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
    }
    return crc;
}

size_t z1f_build(uint8_t type, const uint8_t *payload, size_t payload_len,
                 uint8_t *out, size_t out_cap)
{
    size_t len = 1 + payload_len + 2;
    size_t total = 4 + len + 2;
    if (total > out_cap || len > 0xFFFF) return 0;
    out[0] = Z1F_HEADER >> 8;  out[1] = Z1F_HEADER & 0xFF;
    out[2] = (uint8_t)(len >> 8); out[3] = (uint8_t)len;
    out[4] = type;
    if (payload_len) memcpy(out + 5, payload, payload_len);
    uint16_t crc = z1f_crc16(out + 2, 3 + payload_len);
    out[5 + payload_len] = crc >> 8;
    out[6 + payload_len] = crc & 0xFF;
    out[7 + payload_len] = Z1F_FOOTER >> 8;
    out[8 + payload_len] = Z1F_FOOTER & 0xFF;
    return total;
}

bool z1f_parser_init(z1f_parser_t *p, bool check_crc, z1f_frame_cb cb, void *ctx)
{
    memset(p, 0, sizeof(*p));
    p->buf = heap_caps_malloc(Z1F_MAX_PAYLOAD + Z1F_OVERHEAD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p->buf) p->buf = malloc(Z1F_MAX_PAYLOAD + Z1F_OVERHEAD);
    p->check_crc = check_crc;
    p->cb = cb;
    p->ctx = ctx;
    return p->buf != NULL;
}

void z1f_parser_reset(z1f_parser_t *p) { p->have = 0; p->need = 0; }

// Drop the first byte of the partial frame and rescan what remains for a header.
static void resync(z1f_parser_t *p)
{
    p->stray++;
    size_t i = 1;
    while (i < p->have && p->buf[i] != (Z1F_HEADER >> 8)) i++;
    p->stray += i - 1;
    memmove(p->buf, p->buf + i, p->have - i);
    p->have -= i;
    p->need = 0;
}

static void step(z1f_parser_t *p)
{
    for (;;) {
        if (p->have >= 1 && p->buf[0] != (Z1F_HEADER >> 8)) { resync(p); continue; }
        if (p->have >= 2 && p->buf[1] != (Z1F_HEADER & 0xFF)) { resync(p); continue; }
        if (p->have < 4) return;
        if (!p->need) {
            size_t len = ((size_t)p->buf[2] << 8) | p->buf[3];
            if (len < 3 || len - 3 > Z1F_MAX_PAYLOAD) { resync(p); continue; }
            p->need = 4 + len + 2;
        }
        if (p->have < p->need) return;
        size_t n = p->need;
        bool ok = p->buf[n - 2] == (Z1F_FOOTER >> 8) && p->buf[n - 1] == (Z1F_FOOTER & 0xFF);
        if (ok && p->check_crc) {
            uint16_t crc = ((uint16_t)p->buf[n - 4] << 8) | p->buf[n - 3];
            ok = z1f_crc16(p->buf + 2, n - 6) == crc;
        }
        if (!ok) { p->bad++; resync(p); continue; }
        p->frames++;
        if (p->cb) p->cb(p->ctx, p->buf[4], p->buf + 5, n - 9);
        memmove(p->buf, p->buf + n, p->have - n);
        p->have -= n;
        p->need = 0;
        if (!p->have) return;
    }
}

void z1f_parser_feed(z1f_parser_t *p, const uint8_t *data, size_t n)
{
    const size_t cap = Z1F_MAX_PAYLOAD + Z1F_OVERHEAD;
    while (n) {
        // Fast path: no partial frame and no header byte in sight -> it's all stray.
        if (!p->have && *data != (Z1F_HEADER >> 8)) { p->stray++; data++; n--; continue; }
        size_t take = cap - p->have;
        if (p->need && take > p->need - p->have) take = p->need - p->have;
        if (take > n) take = n;
        if (take == 0) { resync(p); continue; }
        memcpy(p->buf + p->have, data, take);
        p->have += take; data += take; n -= take;
        step(p);
    }
}

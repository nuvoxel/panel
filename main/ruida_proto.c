// NuVoxel Panel — Ruida memory reads and job names (see ruida_proto.h).
#include "ruida_proto.h"
#include <string.h>

uint8_t ruida_swizzle(uint8_t b)
{
    b ^= (b >> 7) & 0xFF; b ^= (uint8_t)(b << 7); b ^= (b >> 7) & 0xFF;
    b ^= RUIDA_MAGIC;
    return (uint8_t)(b + 1);
}

uint8_t ruida_unswizzle(uint8_t b)
{
    b = (uint8_t)(b - 1);
    b ^= RUIDA_MAGIC;
    b ^= (b >> 7) & 0xFF; b ^= (uint8_t)(b << 7); b ^= (b >> 7) & 0xFF;
    return b;
}

void ruida_read_req(uint16_t addr, uint8_t out[4])
{
    const uint8_t cmd[4] = {0xDA, 0x00, (uint8_t)(addr >> 8), (uint8_t)addr};
    for (int i = 0; i < 4; i++) out[i] = ruida_swizzle(cmd[i]);
}

bool ruida_name_req(int n, uint8_t out[4])
{
    if (n < 1 || n > 0x3FFF) return false;
    const uint8_t cmd[4] = {0xE8, 0x01, (uint8_t)(n >> 7), (uint8_t)(n & 0x7F)};
    for (int i = 0; i < 4; i++) out[i] = ruida_swizzle(cmd[i]);
    return true;
}

static long find4(const uint8_t *buf, size_t n, uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    for (size_t i = 0; i + 4 <= n; i++)
        if (buf[i] == a && buf[i + 1] == b && buf[i + 2] == c && buf[i + 3] == d) return (long)i;
    return -1;
}

static long find_hdr(const uint8_t *buf, size_t n, uint16_t addr)
{
    return find4(buf, n, 0xDA, 0x01, (uint8_t)(addr >> 8), (uint8_t)addr);
}

bool ruida_find_value(const uint8_t *buf, size_t n, uint16_t addr, uint64_t *out)
{
    long i = find_hdr(buf, n, addr);
    if (i < 0 || (size_t)i + 9 > n) return false;
    uint64_t v = 0;
    for (int k = 0; k < 5; k++) v = (v << 7) | (buf[i + 4 + k] & 0x7F);
    *out = v;
    return true;
}

static bool take_str(const uint8_t *buf, size_t n, long i, char *out, size_t cap)
{
    if (i < 0 || !cap) return false;
    size_t o = 0;
    for (size_t k = (size_t)i + 4; k < n && buf[k] && o + 1 < cap; k++) {
        if (buf[k] < 32 || buf[k] > 126) break;
        out[o++] = (char)buf[k];
    }
    out[o] = 0;
    return o > 0 && (size_t)i + 4 + o < n;   // ended by its NUL, not cut short
}

bool ruida_find_str(const uint8_t *buf, size_t n, uint16_t addr, char *out, size_t cap)
{
    return take_str(buf, n, find_hdr(buf, n, addr), out, cap);
}

bool ruida_find_name(const uint8_t *buf, size_t len, int n, char *out, size_t cap)
{
    if (n < 1 || n > 0x3FFF) return false;
    if (!take_str(buf, len, find4(buf, len, 0xE8, 0x01, (uint8_t)(n >> 7), (uint8_t)(n & 0x7F)), out, cap)) return false;
    for (char *p = out; *p; p++) if (*p == '"' || *p == '\\') *p = '_';
    return true;
}

int64_t ruida_signed(uint64_t v)
{
    return (v & (1ull << 34)) ? (int64_t)v - (1ll << 35) : (int64_t)v;
}

// NuVoxel Panel — a Zebra printer's ~HS host status reply, and ZPL or not (see zebra_hs.h).
#include "zebra_hs.h"
#include <stdlib.h>
#include <string.h>

static int fields(const char *s, const char *end, int *v, int n)
{
    int c = 0;
    while (s < end && c < n) {
        v[c++] = atoi(s);
        const char *k = memchr(s, ',', (size_t)(end - s));
        if (!k) break;
        s = k + 1;
    }
    return c;
}

bool zebra_hs_parse(const char *r, zebra_hs_t *o)
{
    const char *str[3], *end[3], *p = r;
    for (int i = 0; i < 3; i++) {
        const char *a = strchr(p, 0x02);
        const char *b = a ? strchr(a, 0x03) : NULL;
        if (!a || !b) return false;
        str[i] = a + 1; end[i] = b; p = b + 1;
    }
    // String 1: interface, paper out, pause, label length, formats in buffer, buffer
    // full, diagnostics, partial format, unused, under temperature, over temperature.
    // String 2: function settings, unused, head up, ribbon out, thermal transfer,
    // print mode, width mode, label waiting, labels remaining, format while printing,
    // graphics stored.
    int f[12] = {0}, g[11] = {0};
    if (fields(str[0], end[0], f, 12) < 11 || fields(str[1], end[1], g, 11) < 9) return false;
    memset(o, 0, sizeof(*o));
    o->paper_out = f[1]; o->paused = f[2]; o->label_length = f[3]; o->formats = f[4];
    o->buffer_full = f[5]; o->temp_under = f[9]; o->temp_over = f[10];
    o->head_open = g[2]; o->ribbon_out = g[3]; o->print_mode = g[5]; o->labels_remaining = g[8];
    return true;
}

static bool ws(unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

bool zebra_is_zpl(const void *buf, size_t len)
{
    const unsigned char *b = buf;
    size_t i = 0, n = len;
    while (i < n && ws(b[i])) i++;
    while (n > i && ws(b[n - 1])) n--;
    return n - i >= 6 && !memcmp(b + i, "^XA", 3) && !memcmp(b + n - 3, "^XZ", 3);
}

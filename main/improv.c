#include "improv.h"
#include <string.h>

static const uint8_t HEAD[7] = { 'I', 'M', 'P', 'R', 'O', 'V', 1 };

bool improv_feed(improv_rx_t *rx, uint8_t byte, improv_cmd_t *c)
{
    if (rx->n >= sizeof(rx->b)) rx->n = 0;
    rx->b[rx->n++] = byte;
    if (rx->n <= sizeof(HEAD)) {
        if (byte != HEAD[rx->n - 1]) {
            rx->n = byte == HEAD[0];
            rx->b[0] = HEAD[0];
        }
        return false;
    }
    if (rx->n < 9 || rx->n < 9u + rx->b[8] + 1u) return false;
    size_t len = rx->b[8];
    uint8_t sum = 0;
    for (size_t i = 0; i < rx->n - 1; i++) sum += rx->b[i];
    rx->n = 0;
    if (sum != byte || rx->b[7] != IMPROV_RPC || len < 2 || rx->b[10] != len - 2) return false;
    *c = (improv_cmd_t){ .cmd = rx->b[9], .data = rx->b + 11, .len = len - 2 };
    return true;
}

bool improv_wifi(const improv_cmd_t *c, char ssid[33], char pass[65])
{
    if (c->cmd != IMPROV_WIFI || c->len < 2) return false;
    size_t s = c->data[0];
    if (!s || s > 32 || s + 2 > c->len) return false;
    size_t p = c->data[1 + s];
    if (p > 64 || s + p + 2 != c->len) return false;
    memcpy(ssid, c->data + 1, s);
    ssid[s] = 0;
    memcpy(pass, c->data + 2 + s, p);
    pass[p] = 0;
    return strlen(ssid) == s && strlen(pass) == p;
}

static size_t finish(uint8_t *out, uint8_t type, size_t len)
{
    out[0] = '\n';
    memcpy(out + 1, HEAD, sizeof(HEAD));
    out[8] = type;
    out[9] = (uint8_t)len;
    uint8_t sum = 0;
    for (size_t i = 1; i < 10 + len; i++) sum += out[i];
    out[10 + len] = sum;
    out[11 + len] = '\n';
    return 12 + len;
}

size_t improv_byte(uint8_t out[IMPROV_MAX], uint8_t type, uint8_t value)
{
    out[10] = value;
    return finish(out, type, 1);
}

size_t improv_result(uint8_t out[IMPROV_MAX], uint8_t cmd, const char *const *strs, int n)
{
    size_t at = 0;
    for (int i = 0; i < n; i++) {
        size_t l = strlen(strs[i]);
        if (at + l + 1 > 253) return 0;
        out[12 + at] = (uint8_t)l;
        memcpy(out + 13 + at, strs[i], l);
        at += l + 1;
    }
    out[10] = cmd;
    out[11] = (uint8_t)at;
    return finish(out, IMPROV_RESULT, at + 2);
}

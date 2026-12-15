#include "improv.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static size_t command(uint8_t *o, uint8_t cmd, const uint8_t *d, size_t n)
{
    size_t k = 0;
    memcpy(o, "IMPROV\x01\x03", 8); k = 8;
    o[k++] = (uint8_t)(n + 2); o[k++] = cmd; o[k++] = (uint8_t)n;
    memcpy(o + k, d, n); k += n;
    uint8_t sum = 0;
    for (size_t i = 0; i < k; i++) sum += o[i];
    o[k++] = sum; o[k++] = '\n';
    return k;
}

static int feed(improv_rx_t *rx, const uint8_t *b, size_t n, improv_cmd_t *c, uint8_t *copy)
{
    int got = 0;
    for (size_t i = 0; i < n; i++) if (improv_feed(rx, b[i], c)) { got++; memcpy(copy, c->data, c->len); c->data = copy; }
    return got;
}

int main(void)
{
    improv_rx_t rx = {0}; improv_cmd_t c; uint8_t b[600], copy[256]; char s[33], p[65];
    const uint8_t wifi[] = "\x04home\x08password";
    size_t n = command(b, IMPROV_WIFI, wifi, sizeof(wifi) - 1);
    assert(feed(&rx, b, n, &c, copy) == 1 && improv_wifi(&c, s, p) && !strcmp(s, "home") && !strcmp(p, "password"));
    // After noise, after a header cut short, and twice in a row.
    assert(feed(&rx, (const uint8_t *)"log IMP IMPIMPR", 15, &c, copy) == 0);
    n = command(b, IMPROV_GET_STATE, NULL, 0);
    memcpy(b + n, b, n);
    assert(feed(&rx, b, 2 * n, &c, copy) == 2 && c.cmd == IMPROV_GET_STATE && c.len == 0);
    // A wrong checksum, and lengths that disagree.
    n = command(b, IMPROV_WIFI, wifi, sizeof(wifi) - 1); b[n - 2]++;
    assert(feed(&rx, b, n, &c, copy) == 0);
    const uint8_t bad[][6] = { { 0, 0 }, { 33, 'a' }, { 1, 'a', 9, 'b' }, { 1, 'a', 1, 'b', 'c' } };
    const size_t len[] = { 2, 2, 4, 5 };
    for (int i = 0; i < 4; i++) { c = (improv_cmd_t){ IMPROV_WIFI, bad[i], len[i] }; assert(!improv_wifi(&c, s, p)); }
    c = (improv_cmd_t){ IMPROV_WIFI, (const uint8_t *)"\x01" "a" "\x00", 3 };
    assert(improv_wifi(&c, s, p) && !p[0]);                    // an open network
    // The longest command there can be.
    uint8_t big[253]; memset(big, 'x', sizeof(big));
    n = command(b, 99, big, sizeof(big));
    assert(feed(&rx, b, n, &c, copy) == 1 && c.len == 253);
    // What goes out, byte for byte.
    uint8_t o[IMPROV_MAX];
    assert(improv_byte(o, IMPROV_STATE, IMPROV_JOINED) == 13 && !memcmp(o, "\nIMPROV\x01\x01\x01\x04\xE4\n", 13));
    const char *two[] = { "ab", "" };
    assert(improv_result(o, IMPROV_INFO, two, 2) == 18 && !memcmp(o + 8, "\x04\x06\x03\x04\x02" "ab\x00", 8));
    assert(improv_result(o, IMPROV_SCAN, NULL, 0) == 14);
    char lots[260]; memset(lots, 'y', 259); lots[259] = 0;
    const char *l[] = { lots };
    assert(improv_result(o, IMPROV_INFO, l, 1) == 0);
    lots[252] = 0;
    assert(improv_result(o, IMPROV_INFO, l, 1) == IMPROV_MAX - 1);
    puts("improv: ok");
}

// See anticoll.h. Depth first; only the not-taken branch of each split is kept, so the
// stack is never deeper than the id has bits. Static: called from one task.
#include "anticoll.h"
#include <string.h>

typedef struct { uint8_t p[8]; uint8_t bits; } node_t;

static void keep_bits(uint8_t *p, int bits)
{
    for (int i = 0; i < 8; i++) {
        int left = bits - i * 8;
        if (left <= 0) p[i] = 0;
        else if (left < 8) p[i] &= (uint8_t)((1u << left) - 1);
    }
}

int ac_find(ac_ask_t ask, void *ctx, int total, uint8_t (*out)[8], int max, int budget)
{
    static node_t st[65];
    int sp = 0, found = 0;
    memset(&st[0], 0, sizeof(st[0]));
    sp = 1;
    while (sp > 0 && found < max && budget-- > 0) {
        node_t n = st[--sp];
        uint8_t id[8];
        memcpy(id, n.p, 8);
        int known = n.bits;
        ac_answer_t a = n.bits >= total ? AC_ONE : ask(ctx, n.p, n.bits, id, &known);
        if (a == AC_NONE) continue;
        if (a == AC_ONE) {
            if (total < 64) keep_bits(id, total);
            int dup = 0;
            for (int i = 0; i < found; i++) if (!memcmp(out[i], id, 8)) dup = 1;
            if (!dup) memcpy(out[found++], id, 8);
            continue;
        }
        // A position the reader gives must be past what was asked, and agree with it.
        if (known > n.bits && known < total) {
            uint8_t chk[8];
            memcpy(chk, id, 8);
            keep_bits(chk, n.bits);
            if (memcmp(chk, n.p, 8)) known = n.bits;
        } else known = n.bits;
        if (known == n.bits) memcpy(id, n.p, 8);
        keep_bits(id, known);
        node_t c;
        memcpy(c.p, id, 8);
        c.bits = (uint8_t)(known + 1);
        c.p[known / 8] |= (uint8_t)(1u << (known % 8));
        if (sp < 64) st[sp++] = c;
        c.p[known / 8] &= (uint8_t)~(1u << (known % 8));
        st[sp++] = c;
    }
    return found;
}

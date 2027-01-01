// Writing on tags (bay/common/tag_write.h), on tags that are only simulated: stopped at every step, taken
// out, locked, full, and never a byte outside the data.
#include "check.h"
#include "../../bay/common/tag_write.h"
#include <stdlib.h>
#include <string.h>
int g_fail, g_run;

typedef struct {
    uint8_t m[240][4], was[240][4];
    int units, type, writes, stop, flaky, bad;       // stop: after this many writes it is gone. bad: writes where none may be
    bool ro, tear;                                   // tear: the last write before it went left rubbish
    bool gone;
} sim_t;
static bool keep_off(const sim_t *s, int u)          // what nothing may ever write
{
    if (s->type == SP_TAG_ISO15693) return u >= s->units || (s->units == 80 && u == 79);
    int end = 4 + s->was[3][2] * 2;
    return u < 4 || u >= end;
}
static bool rd(void *c, int u, uint8_t b[4])
{
    sim_t *s = c;
    if (s->gone || u >= s->units || (s->flaky && rand() % 100 < s->flaky)) return false;
    memcpy(b, s->m[u], 4);
    return true;
}
static bool wr(void *c, int u, const uint8_t b[4])
{
    sim_t *s = c;
    if (s->gone) return false;
    if (keep_off(s, u)) { s->bad++; return false; }
    if (s->ro || (s->flaky && rand() % 100 < s->flaky)) return false;
    if (s->stop >= 0 && s->writes >= s->stop) { s->gone = true; if (s->tear) memset(s->m[u], 0, 4); return false; }
    s->writes++;
    memcpy(s->m[u], b, 4);
    return s->flaky ? rand() % 2 : true;             // what it answers is not to be relied on
}
static const uint8_t CC[][4] = {{0xE1, 0x10, 0x12, 0}, {0xE1, 0x10, 0x3E, 0}, {0xE1, 0x10, 0x6D, 0}};
static sim_t ntag(int kind)
{
    sim_t s = {.units = (int[]){45, 135, 231}[kind], .type = SP_TAG_NTAG, .stop = -1};
    memcpy(s.m[3], CC[kind], 4);
    if (kind == 0) { memcpy(s.m[4], (uint8_t[]){1, 3, 0xA0, 0x0C}, 4); memcpy(s.m[5], (uint8_t[]){0x34, 3, 0, 0xFE}, 4); }
    else memcpy(s.m[4], (uint8_t[]){3, 0, 0xFE, 0}, 4);
    memcpy(s.m[s.units - 5], (uint8_t[]){0, 0, 0, 0xBD}, 4);
    memcpy(s.m[s.units - 4], (uint8_t[]){4, 0, 0, 0xFF}, 4);
    memcpy(s.was, s.m, sizeof(s.m));
    return s;
}
static sim_t slix(int units) { sim_t s = {.units = units, .type = SP_TAG_ISO15693, .stop = -1}; return s; }
static void fill(sim_t *s, int from, int to) { for (int u = from; u < to; u++) for (int i = 0; i < 4; i++) s->m[u][i] = (uint8_t)(0x41 + rand() % 20); memcpy(s->was, s->m, sizeof(s->m)); }
static tw_io_t io_of(sim_t *s) { return (tw_io_t){rd, wr, s}; }

static uint8_t D[3][SP_WRITE_MAX];
// 0: an OpenPrintTag; 1: a message or a map from page 4; 2: Elegoo's, that counts from page 16.
static tw_job_t job(int what, int bytes)
{
    uint8_t *d = D[what];
    for (int i = 0; i < bytes; i++) d[i] = (uint8_t)(1 + rand() % 250);
    if (what == 0) { memcpy(d, (uint8_t[]){0xE1, 0x40, (uint8_t)(bytes / 8), 1, 3, 0xFF}, 6); }
    if (what == 1) memcpy(d, (uint8_t[]){3, 200, 0xD2, 16}, 4);
    if (what == 2) { memset(d, 0, 48); memcpy(d, (uint8_t[]){3, 0, 0xFE, 0}, 4); memcpy(d + 48, (uint8_t[]){0x36, 0xEE, 0xEE, 0xEE, 0xEE}, 5); }
    return (tw_job_t){.type = what ? SP_TAG_NTAG : SP_TAG_ISO15693, .first = what ? 4 : 0, .last = (uint8_t[]){1, 4, 16}[what], .data = d, .n = bytes};
}
static int go(sim_t *s, tw_job_t j) { tw_io_t io = io_of(s); j.units = s->type == SP_TAG_ISO15693 ? s->units : 0; return tw_write(&io, &j); }
static bool is_on(const sim_t *s, const tw_job_t *j) { return !memcmp(s->m[j->first], j->data, (size_t)j->n); }
// To any reader there is nothing on it, and we would write it again.
static bool reads_empty(const sim_t *s, const tw_job_t *j)
{
    const uint8_t *at = s->m[j->type == SP_TAG_ISO15693 ? 1 : 4];
    return (at[0] == 0 || (at[0] == 3 && at[1] == 0) || (at[0] == 1 && at[5] == 3 && at[6] == 0)) && s->m[16][0] != 0x36;
}
static bool outside_kept(const sim_t *s, const tw_job_t *j)
{
    for (int u = 0; u < s->units; u++) if ((u < j->first || u >= j->first + j->n / 4) && memcmp(s->m[u], s->was[u], 4)) return false;
    return !s->bad;
}

static void t_good(void)
{
    struct { sim_t s; int what, n; } c[] = {{slix(80), 0, 312}, {slix(28), 0, 112}, {ntag(0), 1, 112}, {ntag(0), 2, 84}, {ntag(1), 1, 196}, {ntag(1), 2, 84}, {ntag(2), 1, 320}, {ntag(0), 1, 144}};
    for (unsigned i = 0; i < sizeof(c) / sizeof(*c); i++) {
        tw_job_t j = job(c[i].what, c[i].n);
        sim_t s = c[i].s;
        CHECK(go(&s, j) == SP_W_OK && is_on(&s, &j) && outside_kept(&s, &j));
        // Twice: it is not blank any more, and with leave it is written again.
        CHECK(go(&s, j) == SP_W_NOT_BLANK && is_on(&s, &j));
        j.replace = true;
        CHECK(go(&s, j) == SP_W_OK && is_on(&s, &j) && outside_kept(&s, &j));
        // Answers that get lost.
        for (int k = 0; k < 60; k++) { s = c[i].s; s.flaky = 12; j.replace = false; int r = go(&s, j); CHECK(r == SP_W_OK ? is_on(&s, &j) : r == SP_W_GONE || r == SP_W_PART || r == SP_W_REFUSED); CHECK(outside_kept(&s, &j)); }
    }
}
static void t_stopped(void)
{
    for (int k = 0; k < 3; k++) for (int full = 0; full < 2; full++) for (int tear = 0; tear < 2; tear++) {
        tw_job_t j = job(k, k == 0 ? 312 : k == 1 ? 196 : 84);
        sim_t start = k == 0 ? slix(80) : ntag(1);
        if (full) { fill(&start, k ? 4 : 1, k ? 128 : 79); if (!k) memcpy(start.m[0], j.data, 4); memcpy(start.was, start.m, sizeof(start.m)); j.replace = true; }
        int steps = 0;
        for (int stop = 0; ; stop++) {
            sim_t s = start;
            s.stop = stop; s.tear = tear;
            int r = go(&s, j);
            if (r == SP_W_OK) { CHECK(is_on(&s, &j)); break; }
            steps++;
            CHECK(!is_on(&s, &j) && outside_kept(&s, &j));
            CHECK(r == SP_W_PART || r == SP_W_GONE || r == SP_W_REFUSED);
            if (stop > 0) CHECK(reads_empty(&s, &j));                    // never a wrong or a half message
            // Put back in, it is done as if nothing had been. A unit torn by it may hold anything, so then its owner is asked.
            s.gone = false; s.stop = -1;
            if (stop > 0) { j.replace = tear; CHECK(go(&s, j) == SP_W_OK && is_on(&s, &j)); j.replace = full; }
        }
        CHECK(steps > (k == 2 ? 8 : j.n / 4 - 2));
    }
}
static void t_refused(void)
{
    tw_job_t p = job(0, 312), o = job(1, 196), e = job(2, 84);
    #define SAME(s, j, want) do { sim_t t_ = (s); memcpy(t_.was, t_.m, sizeof(t_.m)); CHECK(go(&t_, j) == (want)); CHECK(!memcmp(t_.m, t_.was, sizeof(t_.m)) && !t_.bad && !t_.writes); } while (0)
    for (int replace = 0; replace < 2; replace++) {
        p.replace = o.replace = e.replace = replace;
        sim_t s = ntag(1); s.m[2][2] = 1; SAME(s, o, SP_W_LOCKED);
        s = ntag(1); s.m[2][3] = 0x80; SAME(s, o, SP_W_LOCKED);
        s = ntag(1); s.m[3][3] = 0x0F; SAME(s, o, SP_W_LOCKED);
        for (int k = 0; k < 3; k++) { s = ntag(k); s.m[s.units - 5][1] = 1; SAME(s, e, SP_W_LOCKED); }
        s = ntag(1); memset(s.m[3], 0, 4); SAME(s, o, SP_W_OTHER);             // no container: written once only, so never by us
        s = ntag(1); s.m[3][2] = 0x40; SAME(s, o, SP_W_OTHER);
        SAME(ntag(0), o, SP_W_SMALL);
        SAME(slix(28), p, SP_W_SMALL);
        s = slix(80); memcpy(s.m[0], (uint8_t[]){0xE1, 0x43, 0x27, 1}, 4); SAME(s, p, SP_W_LOCKED);
        s = slix(80); memcpy(s.m[0], (uint8_t[]){1, 2, 3, 4}, 4); SAME(s, p, SP_W_OTHER);
        s = slix(80); memcpy(s.m[0], (uint8_t[]){0xE1, 0x40, 0x10, 1}, 4); SAME(s, p, SP_W_SMALL);
        s = ntag(1); s.gone = true; SAME(s, o, SP_W_GONE);
        // One chip's layout on the other, and a MIFARE Classic.
        tw_job_t x = o; x.type = SP_TAG_ISO15693; SAME(slix(80), x, SP_W_ARG);
        x = p; x.type = SP_TAG_NTAG; SAME(ntag(1), x, SP_W_ARG);
        x = o; x.type = SP_TAG_MIFARE_CLASSIC; SAME(ntag(1), x, SP_W_OTHER);
        x = o; x.last = 60; SAME(ntag(1), x, SP_W_ARG);
        x = o; x.last = 3; SAME(ntag(1), x, SP_W_ARG);
        x = e; x.last = 10; SAME(ntag(1), x, SP_W_ARG);                         // zero there: it would count before it was whole
        x = p; x.last = 0; SAME(slix(80), x, SP_W_ARG);
        x = o; x.n = 7; SAME(ntag(1), x, SP_W_ARG);
    }
    p.replace = o.replace = e.replace = false;
    for (int u = 4; u < 130; u += 9) { sim_t s = ntag(1); memset(s.m[4], 0, 4); s.m[u][1] = 7; SAME(s, o, SP_W_NOT_BLANK); }
    for (int u = 1; u < 79; u += 9) { sim_t s = slix(80); s.m[u][3] = 7; SAME(s, p, SP_W_NOT_BLANK); }
    sim_t s = ntag(1); memcpy(s.m[16], (uint8_t[]){0x36, 0xEE, 0xEE, 0xEE}, 4); SAME(s, o, SP_W_NOT_BLANK);      // Elegoo's, its message empty
    s = ntag(1); memcpy(s.m[4], (uint8_t[]){0x7B, 0, 0x65, 0}, 4); SAME(s, o, SP_W_NOT_BLANK);
    s = ntag(1); memset(s.m[4], 0, 4); memcpy(s.was, s.m, sizeof(s.m)); s.ro = true; CHECK(go(&s, e) == SP_W_REFUSED && !memcmp(s.m, s.was, sizeof(s.m)));
    // Its own container stays.
    s = slix(80); memcpy(s.m[0], (uint8_t[]){0xE1, 0x40, 0x28, 0}, 4); memcpy(s.was, s.m, sizeof(s.m));
    CHECK(go(&s, p) == SP_W_OK && s.m[0][2] == 0x28 && !memcmp(s.m[1], p.data + 4, 308));
}
static void t_pattern(void)
{
    sim_t all[] = {ntag(0), ntag(1), ntag(2), slix(80), slix(28)};
    for (unsigned i = 0; i < 5; i++) {
        bool v = all[i].type == SP_TAG_ISO15693;
        int from = v ? 1 : 4, end = v ? (all[i].units == 80 ? 79 : 28) : 4 + all[i].m[3][2] * 2;
        for (int stop = -1; stop < end - from; stop += 7) {
            sim_t s = all[i];
            tw_io_t io = io_of(&s);
            s.stop = stop;
            int r = tw_pattern(&io, (uint8_t)s.type, s.units);
            CHECK(stop < 0 ? r == SP_W_OK : r == SP_W_PART || r == SP_W_REFUSED);
            s.gone = false; s.stop = -1;
            CHECK(tw_pattern(&io, (uint8_t)s.type, s.units) == SP_W_OK && !s.bad);      // goes on from where it was
            for (int u = 0; u < s.units; u++) { uint8_t p[4]; sp_pattern(u, p); CHECK(!memcmp(s.m[u], u >= from && u < end ? p : s.was[u], 4)); }
        }
        sim_t s = all[i];
        tw_io_t io = io_of(&s);
        memset(s.m[from], 0, 4); s.m[end - 1][0] = 1;
        CHECK(tw_pattern(&io, (uint8_t)s.type, s.units) == SP_W_NOT_BLANK && !s.writes);
    }
    sim_t s = ntag(1);
    tw_io_t io = io_of(&s);
    s.m[2][2] = 1;
    CHECK(tw_pattern(&io, SP_TAG_NTAG, 0) == SP_W_LOCKED && !s.writes);
    CHECK(tw_pattern(&io, SP_TAG_MIFARE_CLASSIC, 0) == SP_W_OTHER && !s.writes);
}

typedef struct { uint8_t m[64][16]; bool closed[16], gone; int at, writes, stop, bad, flaky; } mc_t;
static bool c_there(void *c) { return !((mc_t *)c)->gone; }
static bool c_open(void *c, int s) { mc_t *t = c; t->at = -1; if (t->gone || t->closed[s] || (t->flaky && rand() % 100 < t->flaky)) return false; t->at = s; return true; }
static bool c_read(void *c, int b, uint8_t d[16]) { mc_t *t = c; if (t->gone || t->at != b / 4) return false; memcpy(d, t->m[b], 16); return true; }
static bool c_write(void *c, int b, const uint8_t d[16])
{
    mc_t *t = c;
    if (!b || b % 4 == 3 || t->at != b / 4) { t->bad++; return false; }
    if (t->stop >= 0 && t->writes >= t->stop) t->gone = true;
    if (t->gone) return false;
    t->writes++;
    memcpy(t->m[b], d, 16);
    return true;
}
static mc_t classic(void)
{
    mc_t t = {.at = -1, .stop = -1};
    memset(t.m[0], 0x5A, 16);
    for (int s = 0; s < 16; s++) memcpy(t.m[s * 4 + 3], (uint8_t[]){0, 0, 0, 0, 0, 0, 0xFF, 7, 0x80, 0x69, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, 16);
    return t;
}
static void t_classic(void)
{
    uint8_t d[SP_DUMP_CLASSIC];
    uint16_t whole;
    for (int stop = -1; stop < 47; stop++) {
        mc_t t = classic(), was = t;
        const tw_classic_t io = {c_there, c_open, c_read, c_write, &t};
        t.stop = stop;
        int r = tw_classic_pattern(&io);
        CHECK(stop < 0 ? r == SP_W_OK : r == SP_W_PART || r == SP_W_REFUSED);
        t.gone = false; t.stop = -1;
        CHECK(tw_classic_pattern(&io) == SP_W_OK && !t.bad && t.writes == 47);
        for (int b = 0; b < 64; b++) { uint8_t p[16]; for (int i = 0; i < 4; i++) sp_pattern(b * 4 + i, p + i * 4); CHECK(!memcmp(t.m[b], !b || b % 4 == 3 ? was.m[b] : p, 16)); }
    }
    #define NOT(change, want) do { mc_t t = classic(); change; mc_t was = t; const tw_classic_t io = {c_there, c_open, c_read, c_write, &t}; CHECK(tw_classic_pattern(&io) == (want)); CHECK(!t.writes && !t.bad && !memcmp(t.m, was.m, sizeof(t.m))); } while (0)
    for (int s = 0; s < 16; s++) NOT(t.closed[s] = true, SP_W_LOCKED);        // Creality's only has one
    for (int b = 1; b < 64; b++) if (b % 4 != 3) NOT(t.m[b][9] = 1, SP_W_NOT_BLANK);
    NOT(t.m[11][7] = 0x0F, SP_W_LOCKED);
    NOT(t.gone = true, SP_W_GONE);
    mc_t t = classic();
    const tw_classic_t io = {c_there, c_open, c_read, c_write, &t};
    CHECK(tw_classic_pattern(&io) == SP_W_OK);
    t.closed[3] = t.closed[15] = true;
    CHECK(tw_classic_dump(&io, d, &whole) == SP_W_OK && whole == 0x7FF7 && d[832] == 0xF7 && d[833] == 0x7F);
    CHECK(!memcmp(d, t.m[0], 16) && !memcmp(d + 16 * 3, t.m[4], 48) && !memcmp(d + 768 + 4, t.m[7] + 6, 4) && !d[3 * 48]);
    t.gone = true;
    CHECK(tw_classic_dump(&io, d, &whole) == SP_W_GONE);
}
static void t_message(void)
{
    uint8_t d[SP_DOWN_MAX];
    sp_write_t a = {.uid_len = 7, .uid = {4, 1, 2, 3, 4, 5, 6}, .flags = SP_WRITE_REPLACE, .first = 4, .last = 16}, b;
    sp_write_pack(&a, d);
    CHECK(sp_write_unpack(d, sizeof(d), &b) && b.uid_len == 7 && !memcmp(a.uid, b.uid, 8) && b.flags == 1 && b.first == 4 && b.last == 16);
    CHECK(!sp_write_unpack(d, SP_WRITE_HDR - 1, &b) && !sp_write_unpack(d, SP_DOWN_MAX + 1, &b));
    d[0] = 9;
    CHECK(!sp_write_unpack(d, sizeof(d), &b));
}
int main(void)
{
    t_good(); t_stopped(); t_refused(); t_pattern(); t_classic(); t_message();
    printf("write: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

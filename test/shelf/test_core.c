// The controller's own shelf_core.c against bay boards simulated here: numbering, blank
// and out-of-date boards, restarts, lost frames, tags and slots.
#include "check.h"
#include "../../main/shelf/shelf_core.c"
#include "tag_test.h"
#include "cJSON.h"
int g_fail, g_run;
int64_t g_us;
const uint8_t BAY_IMAGE[4] = {1, 2, 3, 4}, BAY_IMAGE_END[1];

// ── flash that remembers ─────────────────────────────────────────────────────
static struct { char k[16]; size_t n; uint8_t d[1024]; } kv[64];
static int writes, link_writes;
int nvs_get_blob(nvs_handle_t h, const char *k, void *d, size_t *n)
{
    (void)h;
    for (int i = 0; i < 64; i++) if (!strcmp(kv[i].k, k)) { if (*n < kv[i].n) return 1; memcpy(d, kv[i].d, kv[i].n); *n = kv[i].n; return 0; }
    return 1;
}
int nvs_set_blob(nvs_handle_t h, const char *k, const void *d, size_t n)
{
    (void)h; writes++; link_writes += k[0] == 'l' && k[1] != 'e';
    assert(n <= sizeof(kv[0].d));
    for (int i = 0; i < 64; i++) if (!kv[i].k[0] || !strcmp(kv[i].k, k)) { strcpy(kv[i].k, k); memcpy(kv[i].d, d, n); kv[i].n = n; return 0; }
    return 1;
}

// ── the boards ───────────────────────────────────────────────────────────────
typedef struct { uint8_t uid[8], len; bool in, sent, waiting, seen; int slot; uint32_t asked; } ftag_t;
static uint32_t paint[2][SP_CHAIN_MAX][2][4]; static bool no_color; static int flashes, jitter; static uint16_t dist[2][SP_CHAIN_MAX][2];   // dist 0: 50
typedef struct {
    bool blank, other, passing, unseen; uint8_t fw, node, type; uint32_t id, boot, sec; ftag_t t[4]; bool occ[2]; uint16_t cal[4], learned[2]; uint8_t blink[2]; int keysets; struct { uint8_t d[8]; bool low, mine; uint32_t at; } todo[32]; int ti, to; sp_rx_t rx; uint8_t buf[SP_DOWN_MAX];
} board_t;
static board_t ch[2][SP_CHAIN_MAX];
static int len_[2], drop, frames, programmed, cloned;
static bool sel[2], can, power = true, never_read, deaf;
static int busy_ms;                                         // boards look at what came up to this much later
static int poor_reads;                                      // this many come without the first two sectors
static bus_frame_t fq[4096]; static int fi, fo;

// One in so many, at random: every so-many-th exactly would hit a long message each time it is sent.
static bool lost(void) { static uint32_t x = 1; x = x * 1664525u + 1013904223u; frames++; return (x >> 16) % (uint32_t)drop == 0; }
static void up(uint32_t id, bool ext, const uint8_t *d, int n)
{
    if (drop && lost()) return;
    bus_frame_t f = {.id = id, .ext = ext, .len = (uint8_t)n};
    memcpy(f.d, d, (size_t)n);
    fq[fi++ % 4096] = f;
}
static void up_msg(board_t *b, uint8_t type, const uint8_t *p, int n)
{
    sp_tx_t t; uint8_t d[8]; int k;
    sp_tx_begin(&t, type, p, (uint16_t)n);
    while ((k = sp_tx_next(&t, d)) > 0) up(SP_ID(SP_K_MSG_UP, b->node), false, d, k);
}
// Writing on a tag: what came, and what the board says of it. wsilent: it says nothing, wslow: only that it has it.
static struct { int n, len; sp_write_t h; uint8_t d[SP_WRITE_MAX]; } wr; static uint8_t wresult; static bool wsilent, wslow; static uint8_t dump[SP_TAG_HDR + SP_TAG_DATA_MAX]; static int dump_n;
static void write_msg(board_t *b, int n)
{
    sp_write_t h;
    if (wsilent || b->fw < SP_BAY_FW_WRITE) { wr.n++; return; }
    CHECK(sp_write_unpack(b->buf, (size_t)n, &h));
    wr.n++; wr.h = h; wr.len = n - SP_WRITE_HDR; memcpy(wr.d, b->buf + SP_WRITE_HDR, (size_t)wr.len);
    uint8_t m[SP_WROTE_LEN] = {h.uid_len};
    memcpy(m + 1, h.uid, 8);
    m[9] = SP_W_TAKEN; up_msg(b, SP_MSG_WROTE, m, sizeof(m));
    if (wslow) return;
    bool here = false;
    for (int k = 0; k < 4; k++) here |= b->t[k].in && b->t[k].len == h.uid_len && !memcmp(b->t[k].uid, h.uid, h.uid_len);
    if (here && h.flags & SP_WRITE_DUMP) up_msg(b, SP_MSG_DUMP, dump, dump_n);
    m[9] = here ? wresult : SP_W_GONE; up_msg(b, SP_MSG_WROTE, m, sizeof(m));
}
static bool dio_low(int c, int i) { return i == 0 ? sel[c] : ch[c][i - 1].passing && !ch[c][i - 1].blank; }
static bool alive(const board_t *b) { return power && !b->blank && !b->other && now_ms() > b->boot; }
static void b_ack(board_t *b, uint8_t c, uint8_t r, uint8_t a)
{ uint8_t d[8] = {c, r, a, b->fw, (uint8_t)b->id, (uint8_t)(b->id >> 8), (uint8_t)(b->id >> 16), (uint8_t)(b->id >> 24)}; up(SP_ID(SP_K_ACK, b->node), false, d, 8); }
static void tag_msg(board_t *b, ftag_t *t, int units)
{
    static uint8_t m[SP_MSG_MAX];
    sp_tag_t h = {.type = t->len == 4 ? SP_TAG_MIFARE_CLASSIC : SP_TAG_NTAG, .uid_len = t->len, .units = (uint8_t)units, .ok = 0xFFFF};
    if (t->len == 4 && units == 16 && poor_reads) { poor_reads--; h.ok = 0xFFFC; }
    int n = t->len == 4 ? 768 : 540;
    if (t->len == 8) { h.type = SP_TAG_ISO15693; n = 320; h.units = 80; static const uint8_t cc[8] = {0xE1, 0x40, 0x28, 1, 3}; memcpy(m + SP_TAG_HDR, cc, 8); }
    if (t->len == 7) {
        m[SP_TAG_HDR + 12] = 0xE1; m[SP_TAG_HDR + 14] = 0x3E;                // an NTAG215
        if (poor_reads) { poor_reads--; h.units = 1; n = 4; }
    }
    memcpy(h.uid, t->uid, 8);
    sp_tag_pack(&h, m);
    up_msg(b, SP_MSG_TAG, m, SP_TAG_HDR + n);
    t->sent = true;
}
static void obey(int c, int i, const uint8_t *d, bool low);
static void run_boards(void)
{
    uint32_t now = now_ms();
    for (int c = 0; c < 2; c++) for (int i = 0; i < len_[c]; i++)
        for (board_t *b = &ch[c][i]; b->to != b->ti && (int32_t)(now - b->todo[b->to % 32].at) >= 0;) {
            int k = b->to++ % 32;
            // An older one looks at its wire only now; a new one looked when the frame came.
            if (alive(b)) obey(c, i, b->todo[k].d, b->fw < SP_BAY_FW_LATCH ? dio_low(c, i) : b->todo[k].low);
        }
    for (int c = 0; c < 2; c++) for (int i = 0; i < len_[c]; i++) {
        board_t *b = &ch[c][i];
        if (!alive(b) || now - b->sec < 1000) continue;
        b->sec = now;
        bool next = i + 1 < len_[c];
        uint8_t d[8];
        if (!b->node) {
            sp_hello_t h = {b->id, SP_VERSION, b->fw, next, 0};
            sp_hello_pack(&h, d); up(SP_HELLO_ID(b->id), true, d, 8);
            continue;
        }
        int n = 0;
        for (int k = 0; k < 4; k++) {
            ftag_t *t = &b->t[k];
            if (!t->len) continue;
            if (!t->in) { if (t->sent) { uint8_t m[9] = {t->len}; memcpy(m + 1, t->uid, 8); up_msg(b, SP_MSG_TAG_GONE, m, 9); } memset(t, 0, sizeof(*t)); continue; }
            n++;
            if (!t->seen) {
                uint8_t m[SP_TAG_HDR];
                sp_tag_t h = {.type = t->len == 4 ? SP_TAG_MIFARE_CLASSIC : t->len == 8 ? SP_TAG_ISO15693 : SP_TAG_NTAG, .uid_len = t->len};
                memcpy(h.uid, t->uid, 8);
                sp_tag_pack(&h, m); up_msg(b, SP_MSG_TAG_SEEN, m, sizeof(m)); t->seen = true;
            }
            if (t->sent || never_read) continue;
            if (t->len == 4 && !t->waiting) { uint8_t m[5]; memcpy(m, t->uid, 4); m[4] = 0; t->waiting = true; t->asked = now; up_msg(b, SP_MSG_NEED_KEYS, m, 5); }
            else if (t->len != 4 || now - t->asked > 6000) tag_msg(b, t, t->len == 4 ? 1 : 135);
        }
        sp_state_t s = {.flags = (uint8_t)(b->occ[0] | b->occ[1] << 1 | 0x0C | (next ? 0 : SP_S_LAST)), .sensors = (uint8_t)(deaf ? 0x0C : 0x0F), .mm = {b->unseen ? SP_MM_NONE : dist[c][i][0] ? dist[c][i][0] : 50, b->unseen ? SP_MM_NONE : dist[c][i][1] ? dist[c][i][1] : 50}, .tags = (uint8_t)n, .fw = b->fw};
        sp_state_pack(&s, d); up(SP_ID(SP_K_STATE, b->node), false, d, 8);
    }
}
static void restart(board_t *b) { b->node = 0; b->to = b->ti; b->passing = false; b->boot = now_ms() + 1500; for (int k = 0; k < 4; k++) b->t[k].sent = b->t[k].waiting = b->t[k].seen = false; }
static void flash_it(board_t *b) { b->blank = b->other = false; b->fw = SP_BAY_FW; restart(b); g_us += 8000000; }

void bus_init(void) {}
void bus_start(void) {}
void leds_start(void) {}
bool bus_power(void) { return power; }
void bus_enable(bool on) { can = on; }
void bus_select(int c, bool on) { sel[c] = on; }
bool bus_present(int c) { return power && len_[c] > 0; }
static void obey(int c, int i, const uint8_t *d, bool low)
{
    board_t *b = &ch[c][i];
    switch (d[0]) {
    case SP_CMD_ENUM_BEGIN: b->node = 0; b->passing = false; break;
    case SP_CMD_ASSIGN:
        if ((b->node && b->node != d[1]) || !low) break;
        b->node = d[1]; b_ack(b, SP_CMD_ASSIGN, 0, SP_ASSIGN_ARG(b->type, i + 1 < len_[c]));
        break;
    case SP_CMD_PASS: b->passing = d[1]; b_ack(b, SP_CMD_PASS, 0, 0); break;
    case SP_CMD_ENUM_END: b->passing = false; break;
    case SP_CMD_BLINK: b->blink[0] = d[1]; b->blink[1] = d[2]; b_ack(b, SP_CMD_BLINK, SP_OK, 0); break;
    case SP_CMD_DEFAULTS: memcpy(b->learned, d + 1, 4); break;
    case SP_CMD_RESCAN: case SP_CMD_RESEND: if (d[0] == SP_CMD_RESEND) up_msg(b, SP_MSG_CAL, (const uint8_t *)b->cal, 8); for (int k = 0; k < 4; k++) b->t[k].sent = b->t[k].waiting = b->t[k].seen = false; break;
    case SP_CMD_READ: for (int k = 0; k < 4; k++) if (!memcmp(b->t[k].uid, d + 1, 7)) b->t[k].sent = b->t[k].waiting = b->t[k].seen = false; break;
    case SP_CMD_NO_KEYS: if (never_read) break; for (int k = 0; k < 4; k++) if (b->t[k].waiting && !b->t[k].sent && !memcmp(b->t[k].uid, d + 1, 4)) tag_msg(b, &b->t[k], 1); break;
    case SP_CMD_COLOR: {
        uint8_t m[SP_COLOR_LEN] = {d[1]};
        uint32_t v[4];
        memcpy(v, paint[c][i][d[1]], 16);
        flashes++;
        for (int k = 0; jitter && k < 4; k++) v[k] += (uint32_t)((flashes * 7 + k * 5) % 3 * jitter);
        memcpy(m + 2, v, 16);
        if (!no_color) up_msg(b, SP_MSG_COLOR, m, sizeof(m));
        break;
    }
    case SP_CMD_CLONE:
        if (i + 1 >= len_[c]) { b_ack(b, SP_CMD_CLONE, SP_E_NO_NEXT, 0); break; }
        if (!ch[c][i + 1].blank && !d[1]) { b_ack(b, SP_CMD_CLONE, SP_E_NOT_BLANK, 0); break; }
        CHECK(b->fw == SP_BAY_FW);                 // never spreads an old one
        cloned++; flash_it(&ch[c][i + 1]); b_ack(b, SP_CMD_CLONE, SP_OK, 0);
        break;
    }
}
bool bus_send(uint32_t id, const uint8_t *d, int n)
{
    if (!can) return false;
    if (drop && lost()) return true;
    for (int c = 0; c < 2; c++) for (int i = 0; i < len_[c]; i++) {
        board_t *b = &ch[c][i];
        bool mine = b->node && SP_NODE(id) == b->node;
        if (!alive(b) || (!mine && SP_NODE(id))) continue;
        if (SP_KIND(id) == SP_K_MSG_DOWN) {
            b->rx.buf = b->buf; b->rx.cap = sizeof(b->buf);
            if (!mine || !sp_rx_frame(&b->rx, d, n)) continue;
            if (b->rx.type == SP_MSG_WRITE) write_msg(b, b->rx.len);
            if (b->rx.type == SP_MSG_KEYS)
                for (int k = 0; k < 4; k++) if (b->t[k].waiting && !b->t[k].sent && !memcmp(b->t[k].uid, b->buf, 4)) { CHECK(b->buf[5] == 0xAB); b->keysets++; tag_msg(b, &b->t[k], 16); }
            continue;
        }
        if (busy_ms && !(d[0] == SP_CMD_CLONE)) {
            static uint32_t x = 7; x = x * 1664525u + 1013904223u;
            uint32_t at = now_ms() + (x >> 16) % (uint32_t)busy_ms;
            if (b->ti != b->to && (int32_t)(b->todo[(b->ti - 1) % 32].at - at) > 0) at = b->todo[(b->ti - 1) % 32].at;    // in order
            int k = b->ti++ % 32;
            memcpy(b->todo[k].d, d, (size_t)n); b->todo[k].low = dio_low(c, i); b->todo[k].at = at;
        } else obey(c, i, d, dio_low(c, i));
    }
    return true;
}
bool bus_recv(bus_frame_t *f, int ms)
{
    run_boards();
    if (fo == fi) { g_us += ms * 1000; return false; }
    g_us += 500;
    *f = fq[fo++ % 4096];
    return true;
}
const char *bus_program(int c, const uint8_t *im, uint32_t n, bool force, bool *nb)
{
    (void)im; (void)n;
    board_t *b = &ch[c][0];
    *nb = !b->blank;
    if (!b->blank && !force) { restart(b); return "it has firmware but does not answer. Check its plugs"; }
    programmed++; flash_it(b);
    return NULL;
}

// ── nuvoxel.com ──────────────────────────────────────────────────────────────
static bool online = true; static int posts, fail_posts; static cloud_result_t cq[64]; static int ci, co;
void cloud_start(void) {}
bool cloud_ready(void) { return online; }
bool cloud_ask_keys(uint8_t node, const uint8_t uid[4], uint8_t set) { (void)set; cloud_result_t r = {.kind = CR_KEYS, .ok = true, .node = node, .len = 4}; memcpy(r.uid, uid, 4); memset(r.keys, 0xAB, 96); cq[ci++ % 64] = r; return true; }
static void site_says(cloud_result_t *r);
static cloud_color_t last_color; static int plain_posts, by_id;
bool cloud_ask_scan(const sp_tag_t *t, const uint8_t *d, int n, const cloud_color_t *col, uint32_t card, uint8_t slot)
{
    (void)d; posts++; last_color = *col;
    if (!t) {
        CHECK(col->have && col->white[0]); plain_posts++;
        cloud_result_t r = {.kind = CR_SCAN, .ok = !fail_posts || !fail_posts--, .card = card, .slot = slot, .has_color = true, .r = (uint8_t)(col->light[0] * 200 / col->white[0])};
        cq[ci++ % 64] = r;
        return true;
    }
    // On the bad cable the keys themselves can be lost, and the board then reads without them.
    if (t->type == SP_TAG_MIFARE_CLASSIC && !drop && n) CHECK(t->units == 16 && n == 768);
    by_id += !n;
    cloud_result_t r = {.kind = CR_SCAN, .ok = !fail_posts || !fail_posts--, .len = t->uid_len, .has_color = true, .r = t->uid[0]};
    memcpy(r.uid, t->uid, 8); snprintf(r.name, sizeof(r.name), "Spool %02X", t->uid[0]); strcpy(r.material, "PLA"); r.info.nozzle_min = 190; r.info.bed = 35; strcpy(r.info.code, "A00-R0"); strcpy(r.info.brand, "Bambu Lab");
    site_says(&r);
    cq[ci++ % 64] = r;
    return true;
}
// Its tags' links to spools: what the site is to be, by the tag's first byte. No answer yet while hold is set.
static bool links, hold; static struct { uint8_t first; char item[8]; } on[16];
static uint8_t changing, nameless; static int choices, linked, gave = 3; static lk_act_t last; static lk_answer_t *held;
static const char *on_item(uint8_t f) { for (int i = 0; i < 16; i++) if (on[i].item[0] && on[i].first == f) return on[i].item; return ""; }
static void set_on(uint8_t f, const char *item)
{
    for (int i = 0; i < 16; i++) if (on[i].item[0] && on[i].first == f) on[i].item[0] = 0;
    for (int i = 0; i < 16 && item[0]; i++) if (!on[i].item[0]) { on[i].first = f; strcpy(on[i].item, item); return; }
}
static int item_percent = 50, item_core, item_full; static bool item_presumed, item_measured;
static spool_item_t item_of(const char *id) { spool_item_t i = {.has_color = true, .g = (uint8_t)id[0], .percent = (int8_t)item_percent, .core = (uint16_t)item_core, .full = (uint16_t)item_full, .presumed = item_presumed, .measured = item_measured}; strcpy(i.id, id); snprintf(i.name, sizeof(i.name), "Own %s", id); strcpy(i.brand, "Polymaker"); strcpy(i.material, "PETG"); return i; }
static void site_says(cloud_result_t *r)
{
    uint8_t f = r->uid[0];
    if (f >= nameless && nameless) { memset(r->name, 0, sizeof(r->name)); memset(r->material, 0, sizeof(r->material)); memset(&r->info, 0, sizeof(r->info)); r->has_color = false; }
    if (!links || !r->ok) return;
    r->use = f == changing ? TU_CHANGING : on_item(f)[0] ? TU_LINKED : TU_FREE;
    if (r->use != TU_LINKED) return;
    spool_item_t i = item_of(on_item(f));
    r->has_left = i.percent >= 0; r->left = r->has_left ? (uint8_t)i.percent : 0; r->core = i.core; r->net = i.net; r->full = i.full; r->presumed = i.presumed; r->measured = i.measured;
    strcpy(r->item, i.id); strcpy(r->name, i.name); strcpy(r->material, i.material); strcpy(r->info.brand, i.brand); r->has_color = true; r->g = i.g;
}
static int contents; static enum { SITE_OLD, SITE_ONE, SITE_MANY } writes_for;      // old: HTTP 404
static void site_contents(const lk_act_t *a, lk_answer_t *o)
{
    contents++;
    const char *j = writes_for == SITE_ONE ? a->use[0] ? "{\"do\":\"write\",\"chip\":\"iso15693\",\"write\":{\"first\":0,\"last\":1,\"hex\":\"E140280103000000\"},\"say\":\"Written.\"}" : "{\"do\":\"choose\",\"chip\":\"iso15693\",\"choices\":[{\"for\":\"prusa\",\"name\":\"Prusa printers\"}]}"
                  : a->use[0] ? "{\"do\":\"write\",\"chip\":\"ntag\",\"write\":{\"first\":4,\"last\":4,\"hex\":\"7B00650000000000\"},\"say\":\"Written.\"}" : "{\"do\":\"choose\",\"chip\":\"ntag\",\"choices\":[{\"for\":\"openspool\",\"name\":\"Snapmaker U1\"},{\"for\":\"anycubic\",\"name\":\"Anycubic ACE\"}]}";
    if (writes_for == SITE_OLD) { o->said = LA_NOT_YET; return; }
    cJSON *k = cJSON_Parse(j);
    CHECK(contents_read(k, &o->contents));
    cJSON_Delete(k);
}
bool tags_ask(const lk_act_t *a)
{
    CHECK(!held);
    lk_answer_t *o = held = calloc(1, sizeof(*o));
    unsigned f = 0; sscanf(a->uid, "%2x", &f);
    o->to = *a; if (a->what != LKA_CONTENTS) last = *a;
    if (a->what == LKA_CHOICES) { choices++; item_page_t *p = &o->page; p->paged = true; p->total = 60; p->from = a->from; for (p->n = 0; p->n < gave; p->n++) p->item[p->n] = item_of((const char *[]){"a1", "b2", "c3"}[p->n]); return true; }
    if (a->what == LKA_CONTENTS) { site_contents(a, o); return true; }
    linked++;
    const char *was = on_item((uint8_t)f);
    if (a->item[0] && was[0] && strcmp(was, a->item) && !a->move) { o->said = LA_ON_OTHER; o->has_item = true; o->item = item_of(was); return true; }
    set_on((uint8_t)f, a->item);
    if (a->item[0]) { o->has_item = true; o->item = item_of(a->item); }
    return true;
}
lk_answer_t *tags_answer(void) { lk_answer_t *a = hold ? NULL : held; if (a) held = NULL; return a; }

bool cloud_result(cloud_result_t *o) { if (co == ci) return false; *o = cq[co++ % 64]; return true; }

// ── running it ───────────────────────────────────────────────────────────────
static void run(int s)                                  // the body of task(), for s seconds
{
    static uint32_t second;
    for (uint32_t t = now_ms(); now_ms() - t < (uint32_t)s * 1000;) {
        pump(50);
        cloud_result_t r; ask_t a;
        while (cloud_result(&r)) on_cloud(&r);
        while (xQueueReceive(s_cmds, &a, 0)) do_ask(&a);
        if (s_want_enum) enumerate();
        take_changed();
        if (now_ms() - second > 1000) { second = now_ms(); every_second(); }
        link_run();
        publish();
    }
}
static void boot(void)
{
    s_n = 0; s_tried_n = 0; s_enum_at = 0; memset(s_card, 0, sizeof(s_card)); memset(s_on_chain, 0, sizeof(s_on_chain));
    s_links = false;
    if (s_tags) memset(s_tags, 0, TAGS * sizeof(tag_t));
    shelf_start(); can = s_power = true;
    pump(1500); enumerate();
}
static void shelf(int a, int b) { memset(ch, 0, sizeof(ch)); len_[0] = a; len_[1] = b; for (int c = 0; c < 2; c++) for (int i = 0; i < 12; i++) ch[c][i] = (board_t){.id = 0x1000u * (c + 1) + i, .fw = SP_BAY_FW}; programmed = cloned = posts = 0; memset(kv, 0, sizeof(kv)); }
static bool in_order(void)
{
    if (s_n != len_[0] + len_[1]) return false;
    for (int i = 0; i < s_n; i++) { int c = i >= len_[0]; board_t *b = &ch[c][c ? i - len_[0] : i]; if (s_card[i].id != b->id || s_card[i].node != b->node) return false; }
    return true;
}
static void put_in(int c, int i, int slot, uint8_t first, int len)
{ board_t *b = &ch[c][i]; b->occ[slot] = true; for (int k = 0; k < 4; k++) if (!b->t[k].len) { b->t[k] = (ftag_t){.uid = {first, 2, 3, 4}, .len = (uint8_t)len, .in = true, .slot = slot}; return; } }
static void take(int c, int i, int slot)
{ board_t *b = &ch[c][i]; b->occ[slot] = false; for (int k = 0; k < 4; k++) if (b->t[k].len && b->t[k].slot == slot) b->t[k].in = false; }
static const shelf_slot_t *slot(int n) { static shelf_view_t v; shelf_view(&v); return &v.slot[n - 1]; }

static const lk_view_t *lk(void) { static lk_view_t v; shelf_link_view(&v); return &v; }
static void changed(const char *json)                   // as the message from nuvoxel.com is taken in
{
    tag_uid_t u[TAG_UIDS_MAX];
    cJSON *o = cJSON_Parse(json);
    shelf_tags_changed(u, uids_read(o, u, TAG_UIDS_MAX));
    cJSON_Delete(o);
}

// What a tag is written for: only what its chip takes, by the board that has it, and the link stands whatever comes of it.
static void link_to(int s, const char *item) { shelf_do(SHELF_OFFER, s, 0); run(1); shelf_link_pick(item); run(1); }
static void writing_tags(void)
{
    shelf(2, 0); links = true; nameless = 0x90; memset(on, 0, sizeof(on)); writes_for = SITE_ONE; boot(); run(5); int c0 = contents;
    // ISO 15693, one thing it can be for. The bytes arrive whole, for that tag only.
    put_in(0, 0, 0, 0xA1, 8); run(20); link_to(1, "a1"); CHECK(lk()->state == LK_WRITE && lk()->what.n == 1 && !wr.n);
    int p = posts; shelf_do(SHELF_YES, 0, 0); run(2); CHECK(lk()->state == LK_DONE && !strcmp(lk()->why, "Written.") && wr.n == 1 && wr.len == 8 && wr.d[1] == 0x40 && !wr.h.flags && !wr.h.first && wr.h.last == 1 && wr.h.uid_len == 8 && wr.h.uid[0] == 0xA1);
    run(25); CHECK(posts == p + 1 && !strcmp(slot(1)->name, "Own a1") && lk()->state == LK_IDLE);      // nuvoxel.com is told what it says now, and it is still found by its ID
    // NTAG: what this site has to say is for the other chip, so nothing is offered. Then a site that knows.
    take(0, 0, 0); run(5); put_in(0, 0, 0, 0xA2, 7); run(20); wr.n = 0; link_to(1, "a1"); CHECK(lk()->state == LK_DONE && !wr.n); shelf_do(SHELF_NO, 0, 0); run(1);
    writes_for = SITE_MANY; shelf_link(1, "b2", true); run(1); CHECK(lk()->state == LK_WRITE && lk()->what.n == 2); shelf_link_for("prusa"); run(1); CHECK(lk()->state == LK_WRITE && !wr.n); shelf_link_for("anycubic"); run(2); CHECK(lk()->state == LK_DONE && wr.n == 1 && wr.h.first == 4 && wr.d[0] == 0x7B);
    // MIFARE Classic: not even asked.
    shelf_do(SHELF_NO, 0, 0); take(0, 0, 0); run(5); c0 = contents; wr.n = 0; put_in(0, 0, 0, 0xA4, 4); run(20); link_to(1, "c3"); CHECK(lk()->state == LK_DONE && contents == c0 && !wr.n && !strcmp(on_item(0xA4), "c3"));
    // A board too old for it: neither. A site too old: asked once, nothing said.
    shelf_do(SHELF_NO, 0, 0); ch[0][1].fw = SP_BAY_FW_WRITE - 1; s_card[1].fw = SP_BAY_FW_WRITE - 1; put_in(0, 1, 0, 0xA5, 7); run(20); link_to(3, "c3"); CHECK(lk()->state == LK_DONE && !lk()->why[0] && contents == c0 && !wr.n); ch[0][1].fw = SP_BAY_FW; s_card[1].fw = SP_BAY_FW;
    shelf_do(SHELF_NO, 0, 0); writes_for = SITE_OLD; run(1); shelf_link(3, "b2", true); run(1); CHECK(lk()->state == LK_DONE && !lk()->why[0] && contents == c0 + 1);
    // Something on it, as the board finds: left, and said. The link stands.
    shelf_do(SHELF_NO, 0, 0); writes_for = SITE_MANY; wresult = SP_W_NOT_BLANK; run(1); shelf_link(3, "a1", true); run(1); shelf_link_for("openspool"); run(2); CHECK(lk()->state == LK_DONE && strstr(lk()->why, "left as it is") && !lk()->retry && !strcmp(on_item(0xA5), "a1") && slot(3)->use == TU_LINKED);
    // Lifted out meanwhile: gone. Again, with it back.
    shelf_do(SHELF_NO, 0, 0); wresult = SP_W_OK; run(1); shelf_link(3, "b2", true); run(1); wr.n = 0; ch[0][1].t[0].in = false; ch[0][1].occ[0] = false; shelf_link_for("openspool"); run(2); CHECK(lk()->state == LK_DONE && lk()->retry && !strcmp(on_item(0xA5), "b2"));
    put_in(0, 1, 0, 0xA5, 7); run(3); shelf_do(SHELF_YES, 0, 0); run(2); CHECK(lk()->state == LK_DONE && !lk()->retry && !strcmp(lk()->why, "Written."));
    // The board says nothing: sent again a few times, then said so. It has it but never ends: that too ends.
    shelf_do(SHELF_NO, 0, 0); run(1); wsilent = true; wr.n = 0; shelf_link(3, "a1", true); run(1); shelf_link_for("openspool"); run(3); CHECK(lk()->state == LK_WRITING && wr.n == 2); run(6); CHECK(lk()->state == LK_DONE && lk()->retry && wr.n == WRITE_TRIES); wsilent = false;
    wslow = true; wr.n = 0; shelf_do(SHELF_YES, 0, 0); run(20); CHECK(lk()->state == LK_WRITING && wr.n == 1); run(28); CHECK(lk()->state == LK_DONE && lk()->retry && !s_wr.on); wslow = false; shelf_do(SHELF_NO, 0, 0); run(1);

    // A second tag that came with the spool is offered without turning it: only if it can be nobody else's.
    shelf(2, 0); memset(on, 0, sizeof(on)); writes_for = SITE_OLD; boot(); run(40);
    put_in(0, 0, 0, 0xB1, 7); ch[0][0].t[1] = (ftag_t){.uid = {0xB2, 2, 3, 4}, .len = 7, .in = true, .slot = 0}; run(20); linked = 0; char first[17]; strcpy(first, slot(1)->uid); link_to(1, "a1"); run(1);
    CHECK(lk()->state == LK_DONE && lk()->more[0] && strcmp(lk()->more, first) && linked == 1); shelf_do(SHELF_YES, 0, 0); run(2); CHECK(!strcmp(on_item(0xB1), "a1") && !strcmp(on_item(0xB2), "a1")); shelf_do(SHELF_NO, 0, 0);
    for (int why = 0; why < 3; why++) {                     // another board hears it; a neighbor went in just then; the slot beside is full
        shelf(2, 0); memset(on, 0, sizeof(on)); boot(); run(40);
        put_in(0, 0, 0, 0xB1, 7); ch[0][0].t[1] = (ftag_t){.uid = {0xB2, 2, 3, 4}, .len = 7, .in = true, .slot = 0};
        if (!why) ch[0][1].t[0] = ch[0][0].t[1]; else ch[0][why == 1].occ[1] = true;
        run(20); linked = 0; link_to(1, "a1"); run(10); CHECK(lk()->state == LK_DONE && !lk()->more[0] && linked <= 1); shelf_do(SHELF_NO, 0, 0); run(1);
    }
}

// The test tool: a pattern on a blank tag, and what became of it.
static tag_test_t TT;
static cJSON *check_tag(int s, const char *uid) { shelf_tag_test(s, uid, false); run(2); shelf_tag_tested(&TT); CHECK(TT.step == TT_DONE && !TT.write); cJSON *o = cJSON_CreateObject(); tag_test_compare(&TT.t, TT.data, TT.n, o); return o; }
static int num(const cJSON *o, const char *k) { const cJSON *n = cJSON_GetObjectItem(o, k); return cJSON_IsNumber(n) ? n->valueint : cJSON_IsArray(n) ? cJSON_GetArraySize(n) : -1; }
static uint8_t *dumped_tag(uint8_t type, const uint8_t *uid, int len, int units, int bytes, uint16_t ok)
{
    sp_tag_t h = {.type = type, .uid_len = (uint8_t)len, .units = (uint8_t)units, .ok = ok};
    memcpy(h.uid, uid, (size_t)len); memset(dump, 0, sizeof(dump)); sp_tag_pack(&h, dump); dump_n = SP_TAG_HDR + bytes;
    return dump + SP_TAG_HDR;
}
static void testing_tags(void)
{
    shelf(2, 0); memset(on, 0, sizeof(on)); boot(); run(5); put_in(0, 0, 0, 0xC1, 7); run(20); wr.n = 0;
    // Only that tag, in that slot.
    shelf_tag_test(1, "C1020304000001", true); run(1); shelf_tag_tested(&TT); CHECK(TT.step == TT_FAILED && !wr.n); shelf_tag_test(3, "C1020304000000", true); run(1); shelf_tag_tested(&TT); CHECK(TT.step == TT_FAILED && !wr.n);
    shelf_tag_test(1, "C1020304000000", true); run(2); shelf_tag_tested(&TT); CHECK(TT.step == TT_DONE && TT.write && wr.n == 1 && wr.h.flags == SP_WRITE_PATTERN && !wr.len && lk()->state == LK_IDLE);      // never with leave to replace
    wresult = SP_W_NOT_BLANK; shelf_tag_test(1, "C1020304000000", true); run(2); shelf_tag_tested(&TT); CHECK(TT.step == TT_FAILED && strstr(TT.why, "blank")); wresult = SP_W_OK;
    s_card[0].fw = SP_BAY_FW_WRITE - 1; ch[0][0].fw = SP_BAY_FW_WRITE - 1; wr.n = 0; shelf_tag_test(1, "C1020304000000", true); run(1); shelf_tag_tested(&TT); CHECK(TT.step == TT_FAILED && !wr.n); s_card[0].fw = ch[0][0].fw = SP_BAY_FW;
    // NTAG215, as written; then a page cleared, one changed, and a lock bit set.
    static const uint8_t u7[7] = {0xC1, 2, 3, 4}; uint8_t *d = dumped_tag(SP_TAG_NTAG, u7, 7, 135, 540, 0);
    d[12] = 0xE1; d[14] = 0x3E; d[131 * 4 + 3] = 0xFF; for (int u = 4; u < 130; u++) sp_pattern((uint8_t)u, d + u * 4);
    cJSON *o = check_tag(1, "C1020304000000"); CHECK(num(o, "blocks") == 124 + 0 || num(o, "blocks") == 126); CHECK(num(o, "same") == num(o, "blocks") && !num(o, "differs") && cJSON_IsTrue(cJSON_GetObjectItem(o, "readWhole")) && !strcmp(cJSON_GetStringValue(cJSON_GetObjectItem(o, "chip")), "NTAG215")); cJSON_Delete(o);
    memset(d + 16, 0, 4); d[21] ^= 1; d[10] = 1;
    boot(); run(30);                                        // nothing was kept for it
    o = check_tag(1, "C1020304000000"); CHECK(num(o, "cleared") == 1 && num(o, "changed") == 1 && num(o, "differs") == 3); CHECK(num(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "differs"), 0), "block") == 4 && num(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "differs"), 2), "settings") == 2); cJSON_Delete(o);
    // ISO 15693.
    take(0, 0, 0); run(5); put_in(0, 0, 0, 0xC2, 8); run(20); static const uint8_t u8_[8] = {0xC2, 2, 3, 4};
    d = dumped_tag(SP_TAG_ISO15693, u8_, 8, 80, 320, 0); d[0] = 0xE1; d[1] = 0x40; d[2] = 0x28; for (int u = 1; u < 79; u++) sp_pattern((uint8_t)u, d + u * 4);
    o = check_tag(1, "C202030400000000"); CHECK(num(o, "blocks") == 78 && num(o, "same") == 78 && !num(o, "differs")); cJSON_Delete(o);
    // MIFARE Classic: a block cleared, a sector that no longer opens, and one whose settings changed.
    take(0, 0, 0); run(5); put_in(0, 0, 0, 0xC3, 4); run(20); static const uint8_t u4[4] = {0xC3, 2, 3, 4};
    d = dumped_tag(SP_TAG_MIFARE_CLASSIC, u4, 4, 16, SP_DUMP_CLASSIC, 0xFFFF);
    for (int s = 0; s < 16; s++) { for (int k = s ? 0 : 1; k < 3; k++) for (int i = 0; i < 4; i++) sp_pattern((uint8_t)((s * 4 + k) * 4 + i), d + (s * 3 + k) * 16 + i * 4); static const uint8_t a[4] = {0xFF, 7, 0x80, 0x69}; memcpy(d + 768 + s * 4, a, 4); }
    d[832] = d[833] = 0xFF;
    o = check_tag(1, "C3020304"); CHECK(num(o, "blocks") == 47 && num(o, "same") == 47 && !num(o, "differs") && !num(o, "closedSectors")); cJSON_Delete(o);
    memset(d + 16, 0, 16); d[833] = 0x7F; dump[SP_TAG_HDR + 768 + 4] = 0x0F;
    o = check_tag(1, "C3020304"); CHECK(num(o, "blocks") == 44 && num(o, "cleared") == 1 && num(o, "differs") == 2 && num(o, "closedSectors") == 1 && cJSON_GetArrayItem(cJSON_GetObjectItem(o, "closedSectors"), 0)->valueint == 15); cJSON_Delete(o);
    links = false; nameless = 0;
}

static void own_tags(void)
{
    // nuvoxel.com does not say yet what tags are on: nothing is offered, nothing asked, nothing kept.
    shelf(2, 0); nameless = 0x90; links = false; boot(); run(5); put_in(0, 0, 0, 0x91, 7); run(20);
    CHECK(slot(1)->looked_up && slot(1)->use == TU_NONE && !slot(1)->name[0]); CHECK(!link_writes);
    shelf_do(SHELF_OFFER, 1, 0); run(2); CHECK(lk()->state == LK_FAILED && !choices); shelf_do(SHELF_NO, 0, 0); run(1); CHECK(lk()->state == LK_IDLE);
    // It does now: known from the next tag it answers for, also for the ones asked about before.
    links = true; put_in(0, 1, 1, 0x31, 4); run(40); CHECK(slot(4)->use == TU_FREE && !strcmp(slot(4)->name, "Spool 31")); CHECK(slot(1)->use == TU_FREE && !slot(1)->name[0]);

    // Which spool is it? The one picked, at once.
    shelf_do(SHELF_OFFER, 1, 0); run(1); CHECK(choices == 1 && last.board == ch[0][0].id && last.side == 0 && !strcmp(last.uid, "91020304000000")); CHECK(lk()->state == LK_CHOICES && lk()->page.n == 3 && lk()->slot == 1);
    // Another brand, color and page: asked for the same tag and slot.
    shelf_link_brand("b-1"); run(1); shelf_link_color("brown"); run(1); shelf_do(SHELF_PAGE, 0, 24); run(1);
    CHECK(choices == 4 && !strcmp(last.brand, "b-1") && !strcmp(last.color, "brown") && last.from == 24 && last.board == ch[0][0].id && !strcmp(last.uid, "91020304000000")); CHECK(lk()->state == LK_CHOICES && lk()->page.from == 24 && !lk()->busy);
    int p = posts; shelf_link_pick("zz"); run(1); CHECK(lk()->state == LK_CHOICES); shelf_link_pick("b2"); run(1);
    CHECK(slot(1)->use == TU_LINKED && !strcmp(slot(1)->name, "Own b2") && !strcmp(slot(1)->material, "PETG") && !strcmp(slot(1)->info.brand, "Polymaker") && slot(1)->has_color && slot(1)->g == 'b');
    CHECK(lk()->state == LK_DONE && !lk()->why[0] && !lk()->more[0] && posts == p); shelf_do(SHELF_YES, 0, 0); run(1); CHECK(lk()->state == LK_SIDE);      // one is enough; another when asked for
    // Turned around: the slot is empty for a while, then another new tag is on the same spool.
    take(0, 0, 0); run(12); CHECK(slot(1)->state == SL_EMPTY && lk()->state == LK_SIDE); put_in(0, 0, 0, 0x92, 7); run(14); CHECK(!strcmp(on_item(0x92), "b2") && linked == 2); run(20);
    CHECK(lk()->state == LK_IDLE && !strcmp(slot(1)->name, "Own b2") && !strcmp(slot(1)->uid, "92020304000000")); CHECK(!slot(1)->clash);
    // Kept over a restart, without asking again.
    p = posts; boot(); run(30); CHECK(posts == p && !strcmp(slot(1)->name, "Own b2") && slot(1)->use == TU_LINKED && !strcmp(slot(1)->item, "b2") && slot(1)->g == 'b' && !strcmp(slot(1)->info.brand, "Polymaker"));

    // Both its tags answer at once: one spool, not a second whose slot is not known. The other slot is still its own.
    ch[0][0].t[1] = (ftag_t){.uid = {0x91, 2, 3, 4}, .len = 7, .in = true, .slot = 0}; run(30);
    CHECK(!s_view->bay[0].unplaced && !slot(1)->clash && s_card[0].sides == 1); put_in(0, 0, 1, 0x93, 7); run(40);
    CHECK(!strcmp(slot(2)->uid, "93020304000000") && !strcmp(slot(1)->name, "Own b2") && slot(2)->use == TU_FREE);
    take(0, 0, 0); run(10); CHECK(slot(1)->state == SL_EMPTY && !s_card[0].sides && !strcmp(slot(2)->uid, "93020304000000"));

    // The spool goes into the slot beside it to be turned. One put there while it stays is not its.
    take(0, 0, 1); run(5); put_in(0, 0, 0, 0x92, 7); run(20); linked = 0; shelf_do(SHELF_SIDE, 1, 0); run(2); CHECK(lk()->state == LK_SIDE);
    put_in(0, 0, 1, 0x94, 7); run(20); CHECK(!linked && !on_item(0x94)[0] && lk()->state == LK_SIDE); run(130); CHECK(lk()->state == LK_IDLE && !linked);
    take(0, 0, 1); run(5); shelf_do(SHELF_SIDE, 1, 0); run(2); take(0, 0, 0); run(4); put_in(0, 0, 1, 0x95, 7); run(12); CHECK(!strcmp(on_item(0x95), "b2") && !strcmp(slot(2)->name, "Own b2"));
    run(20); CHECK(lk()->state == LK_IDLE);

    // Two tags on one spool that is not turned: the second answers too, and is its.
    take(0, 0, 1); run(5); put_in(0, 0, 0, 0x96, 7); run(20); shelf_do(SHELF_OFFER, 1, 0); run(1); shelf_link_pick("a1"); run(1); CHECK(lk()->state == LK_DONE); shelf_do(SHELF_YES, 0, 0); run(1); CHECK(lk()->state == LK_SIDE);
    ch[0][0].t[1] = (ftag_t){.uid = {0x97, 2, 3, 4}, .len = 7, .in = true, .slot = 0}; run(25); CHECK(!strcmp(on_item(0x97), "a1") && !strcmp(on_item(0x96), "a1")); run(5); CHECK(!s_view->bay[0].unplaced);

    // The other side is on another spool: asked, and no is no.
    take(0, 0, 0); run(5); put_in(0, 0, 0, 0x96, 7); run(10); shelf_do(SHELF_SIDE, 1, 0); run(1); take(0, 0, 0); run(3); put_in(0, 0, 0, 0x91, 7); run(12);
    CHECK(lk()->state == LK_ON_OTHER && !strcmp(lk()->other.name, "Own b2") && !strcmp(lk()->item.name, "Own a1") && !strcmp(on_item(0x91), "b2"));
    shelf_do(SHELF_NO, 0, 0); run(5); CHECK(lk()->state == LK_SIDE && !strcmp(on_item(0x91), "b2")); shelf_do(SHELF_NO, 0, 0); run(1); CHECK(lk()->state == LK_IDLE);
    // Yes is yes.
    take(0, 0, 0); run(5); put_in(0, 0, 0, 0x96, 7); run(10); shelf_do(SHELF_SIDE, 1, 0); run(1); take(0, 0, 0); run(3); put_in(0, 0, 0, 0x91, 7); run(12);
    CHECK(lk()->state == LK_ON_OTHER); shelf_do(SHELF_YES, 0, 0); run(2); CHECK(!strcmp(on_item(0x91), "a1") && last.move && !strcmp(slot(1)->name, "Own a1"));
    // One that another shelf linked since: the answer says so, and then it is asked.
    run(10); take(0, 0, 0); run(5); put_in(0, 0, 0, 0x98, 7); run(20); set_on(0x98, "c3"); shelf_link(1, "a1", false); run(1); CHECK(lk()->state == LK_ON_OTHER && !strcmp(slot(1)->name, "Own c3"));
    shelf_do(SHELF_NO, 0, 0); run(1); CHECK(lk()->state == LK_IDLE && !strcmp(on_item(0x98), "c3"));

    // Taken off: it is a new tag again.
    shelf_do(SHELF_UNLINK, 1, 0); run(20); CHECK(!on_item(0x98)[0] && slot(1)->use == TU_FREE && !slot(1)->name[0] && !slot(1)->item[0] && lk()->state == LK_IDLE);
    // An ID that changes: refused, with the reason. As the other side too.
    take(0, 0, 0); run(5); changing = 0x08; nameless = 1; put_in(0, 0, 0, 0x08, 4); run(20); CHECK(slot(1)->use == TU_CHANGING); shelf_do(SHELF_OFFER, 1, 0); run(1); CHECK(lk()->state == LK_FAILED && !strcmp(lk()->why, LK_CHANGING_ID));
    run(30); CHECK(lk()->state == LK_IDLE); nameless = 0x90; take(0, 0, 0); run(5); put_in(0, 0, 0, 0x91, 7); run(10); shelf_do(SHELF_SIDE, 1, 0); run(1); take(0, 0, 0); run(3); linked = 0; nameless = 1; put_in(0, 0, 0, 0x08, 4); run(14);
    CHECK(lk()->state == LK_SIDE && !strcmp(lk()->why, LK_CHANGING_ID) && !linked);
    // Gone for long: it closes.
    take(0, 0, 0); run(40); CHECK(lk()->state == LK_IDLE); nameless = 0x90;

    // Tags of two spools on one slot, and one tag in two slots: said, and nothing offered.
    set_on(0x99, "c3"); put_in(0, 0, 0, 0x91, 7); run(10); ch[0][0].t[1] = (ftag_t){.uid = {0x99, 2, 3, 4}, .len = 7, .in = true, .slot = 0}; run(20); CHECK(slot(1)->clash == CLASH_TWO_SPOOLS);
    int asked = choices; shelf_do(SHELF_OFFER, 1, 0); run(1); CHECK(lk()->state == LK_FAILED && choices == asked); shelf_do(SHELF_NO, 0, 0);
    take(0, 0, 0); run(5); put_in(0, 0, 0, 0x9A, 7); run(20); put_in(0, 1, 0, 0x9A, 7); run(20); CHECK(slot(1)->clash == CLASH_TWO_SLOTS && slot(3)->clash == CLASH_TWO_SLOTS); linked = 0; shelf_link(1, "a1", false); run(1); CHECK(!linked && lk()->state == LK_FAILED);
    take(0, 1, 0); run(10); CHECK(!slot(1)->clash); shelf_do(SHELF_NO, 0, 0);

    // The spool is swapped while the list is open: what is picked is never put on the tag that left.
    run(1); shelf_do(SHELF_OFFER, 1, 0); run(1); asked = choices; take(0, 0, 0); run(3); put_in(0, 0, 0, 0x9B, 7); run(12); CHECK(choices == asked + 1 && lk()->state == LK_CHOICES && !strcmp(lk()->uid, "9B020304000000"));
    // Nobody answers for a while, then it closes; a late answer changes only the tag.
    hold = true; shelf_link_pick("c3"); run(1); CHECK(lk()->state == LK_LINKING && slot(1)->use == TU_FREE); shelf_do(SHELF_NO, 0, 0); run(1); CHECK(lk()->state == LK_IDLE); hold = false; run(1); CHECK(lk()->state == LK_IDLE && !strcmp(slot(1)->name, "Own c3"));

    // Its link was changed elsewhere: looked up again, and not known in between, nor after a restart then.
    set_on(0x9B, "a1"); run(31); p = posts; online = false; changed("{\"v\":1,\"uids\":[\"9B020304000000\"]}"); run(5); CHECK(!slot(1)->name[0] && !slot(1)->looked_up);
    boot(); run(10); CHECK(slot(1)->tagged && !slot(1)->name[0]); online = true; run(40); CHECK(!strcmp(slot(1)->name, "Own a1") && posts == p + 1);
    // Just linked here: that is only our own link coming back. The name stays while it is looked up.
    shelf_link(1, "b2", true); run(2); p = posts; changed("{\"v\":1,\"uids\":[\"9b020304000000\"]}"); run(1); CHECK(!strcmp(slot(1)->name, "Own b2")); run(20); CHECK(posts == p + 1 && !strcmp(slot(1)->name, "Own b2")); shelf_do(SHELF_NO, 0, 0);
    // While an answer from before is on its way: that one does not count.
    run(31); tag_t *t = tag_find((uint8_t[7]){0x9B, 2, 3, 4}, 7); t->asked = true; set_on(0x9B, "c3"); changed("{\"v\":1,\"uids\":[\"9B020304000000\"]}"); run(1);
    cloud_result_t old = {.kind = CR_SCAN, .ok = true, .len = 7, .uid = {0x9B, 2, 3, 4}, .use = TU_LINKED, .item = "b2", .name = "Own b2"}; cq[ci++ % 64] = old; run(1); CHECK(strcmp(slot(1)->name, "Own b2") != 0); run(20); CHECK(!strcmp(slot(1)->name, "Own c3"));
    // Garbage, and more than there can be.
    changed("{\"v\":2,\"uids\":[\"9B020304000000\"]}"); changed("[]"); changed("{\"v\":1,\"uids\":7}"); changed("{\"v\":1,\"uids\":[null,3,\"\",\"zz\",\"9B0203040000001122334455\",\"9B0\"]}"); run(3); CHECK(!strcmp(slot(1)->name, "Own c3"));
    for (int k = 0; k < 10; k++) { tag_uid_t u[TAG_UIDS_MAX]; for (int i = 0; i < TAG_UIDS_MAX; i++) u[i] = (tag_uid_t){.len = 7, .b = {(uint8_t)k, (uint8_t)i}}; shelf_tags_changed(u, TAG_UIDS_MAX); }
    run(30); CHECK(!strcmp(slot(1)->name, "Own c3"));

    // What older firmware kept is read as before, and a record that is not this tag's is not taken for it.
    char key[12]; link_key(&s_card[0], key); for (int i = 0; i < 64; i++) if (!strcmp(kv[i].k, key)) kv[i].n = 1; links = false; boot(); run(10); CHECK(!strcmp(slot(1)->name, "Own c3") && slot(1)->use == TU_NONE);

    // All of a large shelf at once.
    links = true; shelf(12, 12); boot(); run(5); for (int c = 0; c < 2; c++) for (int i = 0; i < 12; i++) { ch[c][i].occ[0] = true; ch[c][i].t[0] = (ftag_t){.uid = {0x90, (uint8_t)(c * 12 + i)}, .len = 7, .in = true}; } run(40);
    int free_ = 0; for (int i = 0; i < 24; i++) free_ += slot(i * 2 + 1)->use == TU_FREE; CHECK(free_ == 24); shelf_link(47, "a1", false); run(2); CHECK(!strcmp(slot(47)->name, "Own a1") && slot(45)->use == TU_FREE); shelf_do(SHELF_NO, 0, 0); run(1);
    links = false; nameless = 0; free(held); held = NULL;
}

// A long-range tag, heard by the bays beside its own: it is in the slot that filled as it turned up, and after a restart where it was.
static void t_far_tag(void)
{
    shelf(3, 0); boot(); run(3);
    ch[0][0].occ[1] = ch[0][2].occ[0] = true; run(45); CHECK(slot(2)->state == SL_FULL && !slot(2)->tagged);      // no tags of their own
    ftag_t far = {.uid = {0x77, 2, 3, 4}, .len = 7, .in = true, .slot = -1};
    ch[0][0].t[1] = ch[0][2].t[1] = far; run(1);
    put_in(0, 1, 0, 0x77, 7); run(15);
    CHECK(slot(3)->tagged && !strncmp(slot(3)->uid, "77", 2)); CHECK(!slot(2)->tagged && !slot(5)->tagged); CHECK(!slot(3)->clash);
    boot(); run(15); CHECK(slot(3)->tagged && !slot(2)->tagged && !slot(5)->tagged);
    // Other spools come and go beside it, soon after the start and much later: it stays where it is.
    for (int k = 0; k < 2; k++) {
        ch[0][0].occ[1] = false; run(4); CHECK(slot(3)->tagged); ch[0][0].occ[1] = true; run(2); ch[0][0].t[1].in = false; run(6); ch[0][0].t[1] = far; run(15);
        CHECK(slot(3)->tagged && !slot(2)->tagged && !slot(5)->tagged); CHECK(!slot(3)->clash); run(60);
    }
    // It moves to one of those bays.
    ch[0][1].occ[0] = false; ch[0][0].occ[1] = false; run(3); CHECK(!slot(3)->tagged); ch[0][0].occ[1] = true; run(15);
    CHECK(slot(2)->tagged && !slot(3)->tagged && !slot(5)->tagged);
    // What replaces it has no tag: after a restart its name is not back.
    for (int b = 0; b < 3; b++) for (int k = 0; k < 2; k++) ch[0][b].t[k].in = false;
    ch[0][0].occ[1] = false; run(5); ch[0][0].occ[1] = true; run(5); CHECK(!slot(2)->tagged); boot(); run(5); CHECK(!slot(2)->tagged);
}

// Readings of one shelf in the dark: A1 to A8 empty, and with the spools in them.
static const uint32_t EMPTY8[8][4] = {{433, 1116, 932, 300}, {441, 1217, 1052, 300}, {789, 1958, 2063, 300}, {428, 1021, 805, 300}, {495, 1196, 1025, 300}, {424, 1068, 928, 300}, {454, 1152, 947, 300}, {399, 913, 749, 300}};
static const uint32_t SPOOL8[8][4] = {{1028, 2153, 1662, 900}, {586, 1450, 1245, 400}, {849, 1975, 2051, 400}, {455, 1083, 897, 400}, {507, 1215, 1040, 400}, {421, 1062, 929, 290}, {507, 1230, 1003, 400}, {437, 975, 773, 400}};
static const uint16_t MM8[8] = {16, 29, 67, 30, 80, 80, 25, 64};
static const uint8_t RGB8[8][3] = {{90, 90, 92}, {231, 206, 181}, {255, 106, 19}, {94, 67, 183}, {54, 33, 17}, {0, 0, 0}, {228, 189, 104}, {244, 238, 42}};
static void color_is(uint8_t first, const uint8_t c[3], uint16_t grams)       // what nuvoxel.com would have said of this tag
{
    tag_t *t = tag_find((uint8_t[7]){first, 2, 3, 4}, 7);
    CHECK(t != NULL);
    if (t) { t->has_color = true; t->r = c[0]; t->g = c[1]; t->b = c[2]; t->info.grams = grams; }
}
static void t_light(void)
{
    online = true; links = false;
    shelf(4, 0); memset(dist, 0, sizeof(dist)); for (int i = 0; i < 8; i++) memcpy(paint[0][i / 2][i % 2], EMPTY8[i], 16);
    // An empty slot is measured by itself after a while: three times, kept once, and not again that day.
    boot(); flashes = 0; jitter = 7; run(100); CHECK(!flashes && !slot(1)->empty_known); int w = writes; run(200); CHECK(flashes == 24 && writes == w + 8);
    for (int i = 0; i < 8; i++) { CHECK(slot(i + 1)->empty_known && !slot(i + 1)->measured); for (int k = 0; k < 3; k++) CHECK(abs((int)slot(i + 1)->empty[k] - (int)EMPTY8[i][k]) <= 14); }
    // Nothing flashes or is written after a restart; hours later it is measured again, and the same is not saved again.
    boot(); run(300); CHECK(flashes == 24 && writes == w + 8 && slot(1)->empty_known); CHECK(slot(8)->empty[1] >= 913);
    s_card[0].empty_next[0] = now_ms(); run(60); CHECK(flashes == 27 && writes == w + 8);
    // Another reading counts once it is steady, and only for its own slot.
    jitter = 0; paint[0][0][0][1] = 1300; s_card[0].empty_next[0] = now_ms(); run(60); CHECK(writes == w + 9 && slot(1)->empty[1] == 1300 && slot(2)->empty[1] >= 1217);
    jitter = 60; s_card[0].empty_next[0] = now_ms(); run(60); CHECK(writes == w + 9 && slot(1)->empty[1] == 1300); jitter = 0;       // somebody reaching in
    // Filled while it is being measured, or sought with the lights: nothing is taken from that.
    memcpy(paint[0][0][0], EMPTY8[0], 16); s_card[0].empty_next[0] = now_ms(); run(4); CHECK(s_card[0].takes[0] == 1); ch[0][0].occ[0] = true; run(3); CHECK(!s_card[0].takes[0] && slot(1)->empty[1] == 1300); ch[0][0].occ[0] = false; run(130); run(60); CHECK(slot(1)->empty[1] == 1116);
    int f = flashes; shelf_do(SHELF_LOCATE, 1, 200); run(1); s_card[0].empty_next[0] = now_ms(); run(60); CHECK(flashes == f); shelf_do(SHELF_LOCATE, 1, 0);
    // A slot that is not used, and one with a tag beside it that could be in either, are left alone.
    shelf_do(SHELF_USE, 1, 0); run(2); s_card[0].empty_next[0] = now_ms(); run(140); CHECK(flashes == f); shelf_do(SHELF_USE, 1, 1); run(3);
    ch[0][0].t[0] = (ftag_t){.uid = {0x42, 2, 3, 4}, .len = 7, .in = true, .slot = -1}; run(200); CHECK(flashes == f); ch[0][0].t[0].in = false; run(160); CHECK(flashes == f + 3);

    // The eight spools.
    for (int i = 0; i < 8; i++) { memcpy(paint[0][i / 2][i % 2], SPOOL8[i], 16); dist[0][i / 2][i % 2] = MM8[i]; put_in(0, i / 2, i % 2, (uint8_t)(0x11 * (i + 1)), 7); run(32); }
    for (int i = 0; i < 8; i++) { CHECK(slot(i + 1)->tagged); color_is((uint8_t)(0x11 * (i + 1)), RGB8[i], 0); } save_all(); run(20);
    static const uint8_t WANT[8] = {LEFT_FULL, LEFT_PLENTY, LEFT_LOW, LEFT_PLENTY, LEFT_NONE, LEFT_NONE, LEFT_FULL, LEFT_LOW};
    for (int i = 0; i < 8; i++) { CHECK(slot(i + 1)->left == WANT[i]); CHECK(slot(i + 1)->box == (i == 0)); CHECK(slot(i + 1)->has_percent == (WANT[i] != LEFT_NONE) && (!WANT[i] || (slot(i + 1)->about && slot(i + 1)->percent == left_rough(WANT[i])))); CHECK(slot(i + 1)->light[1] == SPOOL8[i][1]); }
    // After a restart the same, with one look at the one that stands near.
    f = flashes; w = writes; boot(); run(40); for (int i = 0; i < 8; i++) { CHECK(slot(i + 1)->left == WANT[i]); CHECK(slot(i + 1)->box == (i == 0)); } CHECK(writes == w);
    CHECK(flashes - f <= 2);
    // A tag that says it is no 1 kg spool: as one of 1 kg, and 100 for one surely in its box.
    color_is(0x11, RGB8[0], 250); color_is(0x22, RGB8[1], 250); color_is(0x77, RGB8[6], 250); run(1); CHECK(slot(1)->left == LEFT_FULL && slot(1)->box && slot(2)->percent == left_rough(WANT[1]) && slot(7)->has_percent == (WANT[6] != LEFT_NONE)); color_is(0x22, RGB8[1], 1000); run(1); CHECK(slot(2)->left == LEFT_PLENTY);
    // It leaves, and the slot says nothing; no light from the coarse range, or nothing seen.
    dist[0][1][1] = 140; run(10); CHECK(!slot(4)->left && slot(4)->state == SL_FULL); dist[0][1][1] = 30; run(10); CHECK(slot(4)->left == LEFT_PLENTY); take(0, 1, 1); run(5); CHECK(!slot(4)->left && slot(4)->state == SL_EMPTY);

    // What is sent goes without the slot's own, white too, taught before or after that was known. Too little: no color.
    take(0, 3, 1); run(5); memcpy(paint[0][3][1], SPOOL8[7], 16); put_in(0, 3, 1, 0x99, 7); run(20); CHECK(last_color.have && last_color.light[0] == 437 - slot(8)->empty[0] && last_color.light[1] == 975 - slot(8)->empty[1] && last_color.light[2] == 773 - slot(8)->empty[2] && last_color.light[1] >= 48 && !last_color.white[0]);
    take(0, 2, 1); run(5); put_in(0, 2, 1, 0x9A, 7); run(20); CHECK(!last_color.have && !slot(6)->has_percent);
    take(0, 0, 0); run(5); uint32_t white[4] = {500, 1279, 1109, 300}; memcpy(paint[0][0][0], white, 16); ch[0][0].occ[0] = true; run(3); shelf_do(SHELF_WHITE, 1, 0); run(3); CHECK(slot(1)->white_taught && s_card[0].white[0][0] == 500);
    ch[0][0].occ[0] = false; run(3); memcpy(paint[0][0][0], SPOOL8[0], 16); put_in(0, 0, 0, 0x9B, 7); run(20); CHECK(last_color.light[0] == 595 && last_color.white[0] == 67 && last_color.white[1] == 163 && last_color.white[2] == 177);
    // Paper that is hardly seen teaches nothing.
    take(0, 2, 0); run(5); ch[0][2].occ[0] = true; uint32_t far[4] = {510, 1230, 1050, 300}; memcpy(paint[0][2][0], far, 16); shelf_do(SHELF_WHITE, 5, 0); run(3); CHECK(!slot(5)->white_taught && strstr(s_view->note, "too dark"));
    // A dark spool with no tag, in a slot that knows white: a spool with no tag and no color, and nothing is sent.
    take(0, 0, 0); run(5); uint32_t black[4] = {430, 1120, 935, 300}; memcpy(paint[0][0][0], black, 16); ch[0][0].occ[0] = true; plain_posts = 0; run(60); CHECK(slot(1)->plain && !slot(1)->has_color && !plain_posts);
    // Forgotten, it is as before all this: the light as it was read.
    shelf_do(SHELF_FORGET, 0, 0); run(1);
    shelf_empty_light(3, EMPTY8[2]);
    run(1); CHECK(slot(3)->empty_known && !slot(4)->empty_known && !memcmp(slot(3)->empty, EMPTY8[2], 12)); boot(); run(3); CHECK(slot(3)->empty_known && slot(3)->empty[2] == EMPTY8[2][2] && !slot(4)->empty_known);
    shelf_do(SHELF_FORGET, 0, 0); run(1); CHECK(!slot(1)->empty_known); boot(); run(3); CHECK(!slot(1)->empty_known && !slot(3)->empty_known);
    take(0, 3, 1); run(5); put_in(0, 3, 1, 0x9C, 7); run(20); CHECK(last_color.have && last_color.light[0] == 437);

    // What nuvoxel.com has recorded comes first, also after the spool was out.
    links = true; set_on(0x9D, "a1"); take(0, 1, 0); run(5); dist[0][1][0] = 67; put_in(0, 1, 0, 0x9D, 7); run(20); CHECK(slot(3)->has_percent && slot(3)->percent == 50 && !slot(3)->left);
    int n = posts; take(0, 1, 0); run(5); CHECK(!slot(3)->has_percent); put_in(0, 1, 0, 0x9D, 7); run(20); CHECK(slot(3)->has_percent && slot(3)->percent == 50 && !slot(3)->about && posts == n);
    links = false; link_writes = 0; memset(on, 0, sizeof(on)); memset(dist, 0, sizeof(dist)); memset(paint, 0, sizeof(paint)); memset(kv, 0, sizeof(kv));
}

// How much is left: kept with the spool's tag through a move and a restart, and asked again when nuvoxel.com says so.
static void says_far(int i, int s, int v) { uint8_t m[SP_LEFT_LEN] = {(uint8_t)s, 0, (uint8_t)v, (uint8_t)((uint16_t)v >> 8)}; up_msg(&ch[0][i], SP_MSG_LEFT, m, sizeof(m)); run(1); }
static void t_amount(void)
{
    shelf(4, 0); boot(); links = true; memset(on, 0, sizeof(on)); set_on(0xD1, "a1"); item_percent = 40; item_core = 799;
    put_in(0, 0, 0, 0xD1, 7); run(20); CHECK(slot(1)->has_percent && slot(1)->percent == 40 && !slot(1)->about);
    int n = posts;
    take(0, 0, 0); run(5); put_in(0, 2, 1, 0xD1, 7); run(20); CHECK(slot(6)->percent == 40 && slot(6)->has_percent && posts == n);      // another slot
    boot(); run(20); CHECK(slot(6)->has_percent && slot(6)->percent == 40 && posts == n);
    // Kept by older firmware, which did not keep that: asked once, and not again.
    for (int i = 0; i < 64; i++) if (kv[i].k[0] == 'p') kv[i].n = 0;
    boot(); run(40); CHECK(slot(6)->has_percent && slot(6)->percent == 40 && posts == n + 1); boot(); run(20); CHECK(slot(6)->percent == 40 && posts == n + 1);
    // Another amount and another product, said while it stands there.
    item_percent = 30; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(6)->percent == 30 && posts == n + 2);
    // And while it is out: it is shown at once when it is back, and its amount when that is known.
    take(0, 2, 1); run(10); item_percent = 20; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(5); CHECK(posts == n + 2);
    online = false; put_in(0, 0, 0, 0xD1, 7); run(10); CHECK(slot(1)->tagged && !strcmp(slot(1)->name, "Own a1") && slot(1)->about == slot(1)->has_percent);
    online = true; run(20); CHECK(slot(1)->has_percent && slot(1)->percent == 20 && posts == n + 3);

    // None on record: worked out from the distance, and with typical values for a slot that was not measured.
    item_percent = -1; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(!slot(1)->finely && slot(1)->about == (slot(1)->left != LEFT_NONE));
    says_far(0, 0, 490); CHECK(slot(1)->finely && slot(1)->reading == 490 && !slot(1)->gauged && slot(1)->about && slot(1)->percent >= 30 && slot(1)->percent <= 50);
    shelf_gauge(1, -100, 900); run(1); CHECK(slot(1)->gauged && slot(1)->has_percent && slot(1)->about && slot(1)->percent == 40 && !slot(1)->left);
    // Worth telling nuvoxel.com only once it has been shown a while, and again from the start when it becomes another.
    CHECK(!slot(1)->tell && !slot(1)->record); run(LEFT_TELL_MS / 1000 - 5); CHECK(!slot(1)->tell); run(6); CHECK(slot(1)->tell == 40 && slot(1)->percent == 40);
    says_far(0, 0, 496); CHECK(slot(1)->reading == 491 && slot(1)->percent == 40); says_far(0, 0, 890); CHECK(slot(1)->reading == 890 && slot(1)->percent == 20 && !slot(1)->tell);
    boot(); run(20); CHECK(slot(1)->gauged && slot(1)->zero == -100 && slot(1)->low == 900 && !slot(1)->finely && slot(1)->about == (slot(1)->left != LEFT_NONE));
    run(LEFT_TELL_MS / 1000); CHECK(!slot(1)->finely && !slot(1)->tell);      // a rough step is not told, however long it is shown
    says_far(0, 0, 890); CHECK(slot(1)->about && slot(1)->percent == 20);
    shelf_gauge(1, 0, 0); run(1); CHECK(!slot(1)->gauged && slot(1)->about && slot(1)->percent == 20); shelf_gauge(1, -100, 900); run(1); CHECK(slot(1)->about);
    // What is on record wins, but for one that is only a guess.
    item_percent = 90; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 90 && !slot(1)->about);
    run(LEFT_TELL_MS / 1000); CHECK(!slot(1)->tell && slot(1)->record == 91);      // what is on record is never told back: a spool in a bag, say, however far under it the distance is
    // An AMS's reading or a scale's, and the distance clearly under it: the spool was used since, so the distance is shown and told.
    item_measured = true; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 20 && slot(1)->about && !slot(1)->tell && slot(1)->record == 91); run(LEFT_TELL_MS / 1000); CHECK(slot(1)->tell == 20 && slot(1)->record == 91);
    // About the same, or more on the shelf than on record: the record stays.
    item_percent = 30; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 30 && !slot(1)->about); run(LEFT_TELL_MS / 1000); CHECK(!slot(1)->tell && slot(1)->percent == 30);
    item_percent = 10; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 10 && !slot(1)->about); run(LEFT_TELL_MS / 1000); CHECK(!slot(1)->tell);
    // A slot that was not measured never says so, and does once it is. Kept over a restart.
    item_percent = 90; shelf_gauge(1, 0, 0); changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(!slot(1)->gauged && slot(1)->percent == 90 && !slot(1)->about); run(LEFT_TELL_MS / 1000); CHECK(!slot(1)->tell);
    shelf_gauge(1, -100, 900); run(1); CHECK(slot(1)->percent == 20 && slot(1)->about);
    item_measured = false; boot(); run(20); CHECK(slot(1)->percent == 90 && !slot(1)->about); says_far(0, 0, 890); CHECK(slot(1)->percent == 20 && slot(1)->about);
    item_percent = 100; item_presumed = true; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 20 && slot(1)->about && !slot(1)->tell && slot(1)->record == 101); run(LEFT_TELL_MS / 1000); CHECK(slot(1)->tell == 20 && slot(1)->percent == 20);      // a guess on record: the distance is told
    shelf_gauge(1, 0, 0); run(1); CHECK(slot(1)->percent == 20 && slot(1)->about);
    item_percent = 60; item_presumed = true; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 20 && slot(1)->about);
    item_percent = -1; item_presumed = false; item_core = 0; shelf_gauge(1, -100, 900); changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->finely && slot(1)->about && slot(1)->percent == 20);        // no core: the usual one
    // How far across a new one is: this is a new one, also after a restart.
    item_full = slot(1)->across; changed("{\"v\":1,\"uids\":[\"D1020304000000\"]}"); run(20); CHECK(slot(1)->percent == 100 && slot(1)->about); boot(); run(20); says_far(0, 0, 890); CHECK(slot(1)->percent == 100); item_full = 0;
    // It leaves, and nothing of it stays with the slot. One that says nonsense is not heard.
    item_core = 799; take(0, 0, 0); run(5); CHECK(!slot(1)->finely && !slot(1)->has_percent && !slot(1)->tell); says_far(0, 0, 490); CHECK(!slot(1)->finely); uint8_t bad[SP_LEFT_LEN] = {2}; up_msg(&ch[0][0], SP_MSG_LEFT, bad, 4); up_msg(&ch[0][0], SP_MSG_LEFT, bad, 2); run(1);

    // A blank sticker on a spool: nothing can be read on it, and it is looked up again all the same.
    item_percent = 60; set_on(0xD2, "b2"); poor_reads = 1000; put_in(0, 1, 0, 0xD2, 7); run(40); CHECK(slot(3)->percent == 60);
    set_on(0xD2, "c3"); changed("{\"v\":1,\"uids\":[\"D2020304000000\"]}"); run(40); CHECK(!strcmp(slot(3)->name, "Own c3"));
    take(0, 1, 0); run(5); item_percent = 55; changed("{\"v\":1,\"uids\":[\"D2020304000000\"]}"); run(3); put_in(0, 1, 0, 0xD2, 7); run(60); CHECK(slot(3)->has_percent && slot(3)->percent == 55);
    poor_reads = 0; links = false; item_percent = 50; item_core = 0; memset(on, 0, sizeof(on)); memset(kv, 0, sizeof(kv));
}

// A tag that only rolls past: its id is all there is, and enough.
static void t_rolled(void)
{
    shelf(2, 0); boot(); run(70); int p = posts, b = by_id;
    never_read = true;
    for (int len = 4; len <= 7; len += 3) {
        int s = len == 7;
        put_in(0, 1, s, 0x51 + s, len); ch[0][1].occ[s] = false; run(1);                     // heard, and not there yet
        for (int k = 0; k < 4; k++) if (ch[0][1].t[k].len) { ch[0][1].t[k].sent = true; ch[0][1].t[k].in = false; }
        run(1); ch[0][1].occ[s] = true; run(2); CHECK(slot(3 + s)->state == SL_FULL && slot(3 + s)->tagged);
        run(8); CHECK(posts == p + 1 + s && by_id == b + 1 + s); CHECK(!strcmp(slot(3 + s)->name, s ? "Spool 52" : "Spool 51"));
    }
    run(200); CHECK(posts == p + 2);
    // After a restart it is still that spool.
    boot(); run(20); CHECK(!strcmp(slot(3)->name, "Spool 51") && !strcmp(slot(4)->name, "Spool 52"));
    // Once it can be read, it says for itself.
    shelf(1, 0); boot(); run(70); p = posts; b = by_id;
    put_in(0, 0, 0, 0x53, 7); ch[0][0].occ[0] = false; run(1); ch[0][0].t[0].sent = true; ch[0][0].t[0].in = false; run(1); ch[0][0].occ[0] = true; run(10); CHECK(by_id == b + 1 && posts == p + 1);
    never_read = false; put_in(0, 0, 0, 0x53, 7); run(20); CHECK(posts == p + 2 && by_id == b + 1); CHECK(!strcmp(slot(1)->name, "Spool 53")); run(100); CHECK(posts == p + 2);
    // Known already: no question at all.
    take(0, 0, 0); run(10); CHECK(slot(1)->state == SL_EMPTY); never_read = true;
    put_in(0, 0, 0, 0x53, 7); ch[0][0].occ[0] = false; run(1); ch[0][0].t[0].sent = true; ch[0][0].t[0].in = false; run(1); ch[0][0].occ[0] = true; run(2); CHECK(!strcmp(slot(1)->name, "Spool 53") && posts == p + 2);
    never_read = false;
    // A linked one that is silent where it rests, kept by firmware that kept less of it: asked by its id, and it is that spool again.
    shelf(1, 0); boot(); links = true; memset(on, 0, sizeof(on)); set_on(0x61, "a1"); item_percent = 40; run(70);
    put_in(0, 0, 0, 0x61, 7); run(20); CHECK(slot(1)->has_percent && !strcmp(slot(1)->name, "Own a1"));
    ch[0][0].t[0].in = false; run(20); CHECK(slot(1)->tagged && !strcmp(slot(1)->name, "Own a1"));
    for (int i = 0; i < 64; i++) if (kv[i].k[0] == 'p') kv[i].n = 0;
    b = by_id; boot(); run(40); CHECK(slot(1)->state == SL_FULL && slot(1)->tagged && !strcmp(slot(1)->name, "Own a1") && slot(1)->percent == 40 && by_id == b + 1);
    links = false; item_percent = 50; memset(on, 0, sizeof(on)); memset(kv, 0, sizeof(kv));
}

// Lights along the front: looked for, several at once, and a spool put away.
static int lights(front_t f) { int n = 0; for (int i = 1; i <= s_n * 2; i++) n += slot(i)->front == f; return n; }
static void t_front(void)
{
    shelf(3, 0); boot(); run(3); put_in(0, 0, 0, 0x61, 7); put_in(0, 1, 1, 0x62, 7); run(20); CHECK(lights(FL_OFF) == 6);
    // One, as before; then two others in one message, which the first is not; then none.
    shelf_do(SHELF_LOCATE, 1, 30); run(1); CHECK(slot(1)->front == FL_FIND && lights(FL_FIND) == 1 && ch[0][0].blink[0] == 1 && ch[0][0].blink[1] == 30);
    shelf_light(1ull << 1 | 1ull << 3 | 1ull << 4, 60); run(1); CHECK(lights(FL_FIND) == 3 && slot(1)->front == FL_OFF && slot(2)->front == FL_FIND && slot(4)->located && slot(5)->located);
    CHECK(ch[0][0].blink[0] == 2 && ch[0][0].blink[1] == 60 && ch[0][1].blink[0] == 2 && ch[0][2].blink[0] == 1);
    shelf_light(1ull << 3, 60); run(1); CHECK(lights(FL_FIND) == 1 && ch[0][0].blink[0] == 2 && !ch[0][0].blink[1] && !ch[0][2].blink[1]);
    run(70); CHECK(lights(FL_OFF) == 6); shelf_light(63, 60); run(1); CHECK(lights(FL_FIND) == 6); shelf_light(0, 0); run(1); CHECK(lights(FL_OFF) == 6);

    // Into the slot of the board and side it is told, known by its tag's ID alone.
    static put_ask_t a; uint16_t was = s_view->put.count;
    strcpy(a.item, "spool-3"); strcpy(a.name, "PLA Basic"); uint8_t u[7] = {0x63, 2, 3, 4}; uid_text(u, 7, a.uid[0]); a.n = 1; a.board = ch[0][2].id; a.side = 1;
    shelf_put(&a); run(1); CHECK(slot(6)->front == FL_GO && lights(FL_OFF) == 5 && s_view->put.slot == 6 && !strcmp(s_view->put.name, "PLA Basic"));
    put_in(0, 2, 0, 0x63, 7); run(4); CHECK(slot(5)->front == FL_WRONG && slot(6)->front == FL_GO && s_view->put.wrong == 5);
    take(0, 2, 0); run(4); CHECK(slot(5)->front == FL_OFF && s_view->put.step == PUT_GO); put_in(0, 2, 1, 0x63, 7);
    bool green = false; for (int i = 0; i < 8; i++) { run(1); green |= slot(6)->front == FL_RIGHT; } CHECK(green); CHECK(lights(FL_OFF) == 6 && s_view->put.count == was + 1 && s_view->put.done_slot == 6 && !strcmp(s_view->put.done, "spool-3"));
    // Later it goes elsewhere, and nobody asked: no light.
    take(0, 2, 1); run(5); put_in(0, 1, 0, 0x63, 7); run(10); CHECK(lights(FL_OFF) == 6);
    // Its slot has another spool in it: the empty one beside. Stopped.
    a.board = ch[0][0].id; a.side = 0; shelf_put(&a); run(1); CHECK(slot(2)->front == FL_GO && lights(FL_OFF) == 5); shelf_put(NULL); run(1); CHECK(lights(FL_OFF) == 6 && !s_view->put.step);
    // No tag: filling the lit slot is enough. And the boards being numbered again does not lose it.
    memset(&a, 0, sizeof(a)); strcpy(a.item, "spool-9"); a.slot = 5; shelf_put(&a); run(1); shelf_do(SHELF_ENUMERATE, 0, 0); run(5); CHECK(slot(5)->front == FL_GO);
    was = s_view->put.count; ch[0][2].occ[0] = true; run(6); CHECK(s_view->put.count == was + 1 && s_view->put.done_slot == 5); run(4); CHECK(lights(FL_OFF) == 6);
}

int main(void)
{
    t_front();
    t_amount(); t_rolled();
    t_far_tag();
    t_light();
    // Every size of shelf, in order along each chain.
    int sizes[][2] = {{1, 0}, {0, 1}, {2, 0}, {3, 2}, {12, 12}};
    for (unsigned k = 0; k < 5; k++) { shelf(sizes[k][0], sizes[k][1]); boot(); run(3); CHECK(in_order()); CHECK(programmed + cloned == 0); }

    // Boards busy with a tag look at what came late: no two get the same number, old firmware or new.
    for (int old = 0; old < 2; old++) for (int k = 0; k < 40; k++) {
        shelf(1 + k % 4, 2 + k % 3); if (old) for (int c = 0; c < 2; c++) for (int i = 0; i < 12; i++) ch[c][i].fw = SP_BAY_FW_LATCH - 1;
        busy_ms = 350; boot(); run(5); CHECK(in_order()); CHECK(!s_view->note[0]); busy_ms = 0;
    }

    // All blank, straight from the factory: the first from here, the rest from each other.
    shelf(4, 2); for (int c = 0; c < 2; c++) for (int i = 0; i < 12; i++) ch[c][i].blank = true;
    boot(); run(5); CHECK(in_order()); CHECK(programmed == 2 && cloned == 4); CHECK(!s_view->note[0]);
    // All out of date.
    shelf(3, 0); for (int i = 0; i < 3; i++) ch[0][i].fw = 0;
    boot(); run(5); CHECK(in_order()); CHECK(programmed == 1 && cloned == 2);
    // Boards of a kind this Panel has no firmware for are counted, never written to, whatever
    // version they say; nor is a bay board behind one, which only it could program.
    shelf(3, 0); ch[0][1].type = 9; ch[0][1].fw = 1; ch[0][2].fw = 0;
    boot(); run(5); CHECK(in_order()); CHECK(programmed + cloned == 0); CHECK(ch[0][1].fw == 1 && ch[0][2].fw == 0); CHECK(strstr(s_view->note, "Bay board"));
    shelf_do(SHELF_FLASH, 2, 0); run(60); CHECK(programmed + cloned == 0);
    // Two slots were taught: the others go by them, on every board, and after a restart with none.
    shelf(2, 1); ch[0][0].cal[0] = 1610; ch[0][0].cal[1] = 140; ch[0][0].cal[2] = 1500; ch[0][0].cal[3] = 150;
    boot(); run(5); CHECK(ch[0][1].learned[1] == 140 && ch[1][0].learned[1] == 140 && ch[1][0].learned[0] == SP_MM_NONE); CHECK(slot(3)->learned);
    len_[0] = 1; memset(ch[0][0].cal, 0, sizeof(ch[0][0].cal)); memset(ch[0][0].learned, 0, 4); len_[1] = 0; boot(); run(5); CHECK(ch[0][0].learned[1] == 140);
    // Something that is not ours is left alone, and said so. Those before it work.
    shelf(3, 0); ch[0][1].other = true; boot(); run(40); CHECK(s_n == 1); CHECK(programmed + cloned == 0); CHECK(strstr(s_view->note, "board 2 on chain A"));
    shelf_do(SHELF_FLASH, 2, 0); run(60); CHECK(in_order()); CHECK(cloned == 1);
    // A blank one plugged in at the end of a running shelf; then a programmed one.
    shelf(2, 0); boot(); run(40); ch[0][2].blank = true; len_[0] = 3; run(40); CHECK(in_order()); CHECK(cloned == 1);
    len_[0] = 4; run(40); CHECK(in_order());
    // One swapped for a blank one while it runs, in the middle of a chain and as the first.
    shelf(3, 1); boot(); run(5); ch[0][1] = (board_t){.id = 0x7701, .blank = true}; run(60); CHECK(in_order()); CHECK(cloned == 1);
    ch[1][0] = (board_t){.id = 0x7702, .blank = true}; run(60); CHECK(in_order()); CHECK(programmed == 1);
    // The first ever, plugged in while it runs.
    shelf(0, 0); boot(); run(5); CHECK(s_n == 0); ch[1][0].blank = true; len_[1] = 1; run(60); CHECK(in_order()); CHECK(programmed == 1);

    // A spool: keys, its data, what it is.
    shelf(2, 1); boot(); run(5); put_in(0, 1, 1, 0xA1, 4); run(20);
    CHECK(slot(4)->state == SL_FULL && !strcmp(slot(4)->name, "Spool A1") && !strcmp(slot(4)->uid, "A1020304")); CHECK(ch[0][1].keysets == 1 && posts == 1);
    CHECK(slot(3)->state == SL_EMPTY && slot(6)->state == SL_EMPTY);
    // Its sensor sees nothing for a while, and its tag still answers: it is there. Far away, or its tag gone too: it is not.
    { card_t *k = &s_card[1]; uint32_t at = k->map.filled[1]; ch[0][1].occ[1] = false; ch[0][1].unseen = true; run(10); CHECK(slot(4)->state == SL_FULL && k->map.filled[1] == at);
      ch[0][1].unseen = false; run(3); CHECK(slot(4)->state == SL_EMPTY); ch[0][1].occ[1] = true; run(10); CHECK(slot(4)->state == SL_FULL && !strcmp(slot(4)->name, "Spool A1"));
      shelf_do(SHELF_TAPE, 0, 30); run(1); CHECK(s_view->tape == 30); }
    // A second beside it, then moved to another bay: not a new scan.
    put_in(0, 1, 0, 0xB2, 7); run(20); CHECK(!strcmp(slot(3)->name, "Spool B2") && !strcmp(slot(4)->name, "Spool A1")); CHECK(posts == 2);
    ch[0][1].unseen = true; take(0, 1, 0); run(5); CHECK(slot(3)->state == SL_EMPTY); ch[0][1].unseen = false; put_in(1, 0, 0, 0xB2, 7); run(20); CHECK(slot(3)->state == SL_EMPTY && !slot(3)->tagged); CHECK(!strcmp(slot(5)->name, "Spool B2")); CHECK(posts == 2);
    put_in(0, 1, 0, 0xC3, 7); run(20); CHECK(posts == 3);
    // The controller restarts: the same slots, nothing scanned again, nothing written.
    int w = writes; boot(); run(30); CHECK(!strcmp(slot(3)->name, "Spool C3") && !strcmp(slot(4)->name, "Spool A1") && !strcmp(slot(5)->name, "Spool B2")); CHECK(posts == 3); CHECK(writes == w);
    CHECK(slot(4)->info.nozzle_min == 190 && slot(4)->info.bed == 35 && !strcmp(slot(4)->info.code, "A00-R0") && !strcmp(slot(4)->info.brand, "Bambu Lab"));
    // A board restarts by itself.
    restart(&ch[0][1]); run(40); CHECK(in_order()); CHECK(!strcmp(slot(3)->name, "Spool C3") && !strcmp(slot(4)->name, "Spool A1")); CHECK(posts == 3);
    // Its distance sensors stop answering: not known, rather than what they said last.
    CHECK(slot(6)->state == SL_EMPTY); deaf = true; run(5); CHECK(slot(3)->state == SL_OFFLINE && slot(6)->state == SL_OFFLINE);
    deaf = false; run(5); CHECK(slot(3)->state == SL_FULL && !strcmp(slot(3)->name, "Spool C3") && slot(6)->state == SL_EMPTY); CHECK(posts == 3);
    // A board is unplugged: said to be offline.
    len_[1] = 0; run(15); CHECK(slot(5)->state == SL_OFFLINE);

    // Locked, no network, and the board never gets through reading it: its id shows at once, and stays.
    shelf(1, 0); online = false; never_read = true; boot(); run(5); put_in(0, 0, 1, 0xED, 4); run(3);
    CHECK(slot(2)->tagged && !strcmp(slot(2)->uid, "ED020304") && !slot(2)->looked_up && !slot(1)->tagged);
    for (int i = 0; i < 40; i++) { run(5); CHECK(slot(2)->tagged); }
    // Nothing is sent to nuvoxel.com until it was read.
    online = true; run(30); CHECK(posts == 0); never_read = false; run(90); CHECK(posts == 1 && !strcmp(slot(2)->name, "Spool ED"));

    // No network, two spools, and a restart: each is still in its slot.
    shelf(1, 0); online = false; boot(); run(5); put_in(0, 0, 0, 0x61, 4); run(20); put_in(0, 0, 1, 0x62, 4); run(20);
    CHECK(!strcmp(slot(1)->uid, "61020304") && !strcmp(slot(2)->uid, "62020304"));
    boot(); restart(&ch[0][0]); run(40); CHECK(!strcmp(slot(1)->uid, "61020304") && !strcmp(slot(2)->uid, "62020304")); CHECK(!slot(1)->looked_up);

    // Read without the parts that name it: nothing is sent until they are in.
    shelf(1, 0); online = true; poor_reads = 2; boot(); run(5); put_in(0, 0, 0, 0x71, 4); run(4); CHECK(posts == 0 && slot(1)->tagged && !slot(1)->looked_up);
    run(40); CHECK(poor_reads == 0 && posts == 1 && !strcmp(slot(1)->name, "Spool 71"));
    // The same for an NTAG that stopped after its first page.
    shelf(1, 0); poor_reads = 2; boot(); run(5); put_in(0, 0, 0, 0x73, 7); run(4); CHECK(posts == 0 && slot(1)->tagged);
    run(40); CHECK(poor_reads == 0 && posts == 1 && !strcmp(slot(1)->name, "Spool 73"));
    // One that never gives them is sent as it is in the end, once.
    shelf(1, 0); poor_reads = 1000; boot(); run(5); put_in(0, 0, 0, 0x72, 4); run(120); CHECK(posts == 1); poor_reads = 0;

    // Named, and one not used: its sensor and a tag beside it change nothing. Kept over a restart.
    shelf(1, 0); online = true; boot(); run(5); shelf_name(1, "Top l\303\251ft, by the door"); shelf_do(SHELF_USE, 2, 0); run(3); put_in(0, 0, 1, 0x81, 4); run(10);
    CHECK(!strcmp(slot(1)->label, "Top l\303\251ft, by t")); CHECK(slot(2)->off && slot(2)->state == SL_EMPTY && !slot(2)->tagged);
    boot(); run(5); CHECK(!strcmp(slot(1)->label, "Top l\303\251ft, by t") && slot(2)->off && !slot(1)->off);
    shelf_do(SHELF_USE, 2, 1); run(20); CHECK(!slot(2)->off && slot(2)->state == SL_FULL && slot(2)->tagged);
    shelf_name(1, "123456789012345\303\251"); run(1); CHECK(!strcmp(slot(1)->label, "123456789012345")); shelf_name(1, "12345678901234\303\251"); run(1); CHECK(!strcmp(slot(1)->label, "12345678901234"));

    // Which board is it: both its slots blink, for as long as asked; one slot alone; and one not there.
    shelf(2, 1); boot(); run(5); CHECK(shelf_blink_board(ch[0][1].id, 15)); run(2);
    CHECK(ch[0][1].blink[0] == 3 && ch[0][1].blink[1] == 15 && !ch[0][0].blink[0] && !ch[1][0].blink[0]); CHECK(slot(3)->located && slot(4)->located && !slot(1)->located && !slot(5)->located);
    run(15); CHECK(!slot(3)->located && !slot(4)->located); shelf_do(SHELF_LOCATE, 6, 30); run(1); CHECK(ch[1][0].blink[0] == 2 && slot(6)->located && !slot(5)->located);
    shelf_do(SHELF_LOCATE, 6, 0); run(1); CHECK(ch[1][0].blink[1] == 0 && !slot(6)->located); CHECK(!shelf_blink_board(0xDEAD, 15));

    // The rack it is in, from nuvoxel.com: names and places at once, kept over a restart, saved once, and forgotten.
    static rack_map_t rm; memset(&rm, 0, sizeof(rm)); rm.cols = 12; rm.rows = 4; rm.n = 2; strcpy(rm.name, "Spool Rack");
    rm.bay[0].board = ch[0][0].id; rm.bay[0].col = 2; rm.bay[0].row = 3; strcpy(rm.bay[0].at[0], "A3"); strcpy(rm.bay[0].at[1], "A4");
    rm.bay[1].board = ch[0][1].id; rm.bay[1].col = 0; rm.bay[1].row = 3; strcpy(rm.bay[1].at[0], "A1"); strcpy(rm.bay[1].at[1], "A2");
    CHECK(!strcmp(slot(1)->at, "A1")); shelf_set_rack(&rm); run(1); CHECK(!strcmp(slot(1)->at, "A3") && slot(1)->cell == 2 && slot(3)->cell == 0 && !strcmp(slot(5)->at, "New 1"));
    int saved = writes; shelf_set_rack(&rm); shelf_set_rack(&rm); run(1); CHECK(writes == saved);
    boot(); run(2); CHECK(!strcmp(slot(2)->at, "A4") && !strcmp(s_view->rack, "Spool Rack") && s_view->cols == 4);
    memset(&rm, 0, sizeof(rm)); shelf_set_rack(&rm); run(1); CHECK(!strcmp(slot(1)->at, "A1") && !s_view->rack[0]); boot(); run(2); CHECK(!s_view->rack[0]);

    // Not paired yet: read without keys, then again with them once it is.
    shelf(1, 0); online = false; boot(); run(5); put_in(0, 0, 0, 0xD4, 4); run(20); CHECK(posts == 0); CHECK(slot(1)->tagged && !slot(1)->looked_up);
    online = true; run(60); CHECK(posts == 1 && !strcmp(slot(1)->name, "Spool D4"));
    // nuvoxel.com fails twice.
    fail_posts = 2; put_in(0, 0, 1, 0xE5, 7); run(120); CHECK(!strcmp(slot(2)->name, "Spool E5")); CHECK(posts == 4);

    // Color. It goes with the tag, in the one scan.
    uint32_t paper[4] = {40000, 50000, 30000, 9000}, red[4] = {30000, 4000, 2000, 5000}, teal[4] = {4000, 30000, 20000, 5000};
    #define PAINT(slot, c) memcpy(paint[0][0][slot], c, 16)
    shelf(1, 0); plain_posts = 0; memset(s_out, 0, sizeof(s_out)); boot(); run(5);
    PAINT(0, red); put_in(0, 0, 0, 0x51, 7); run(30); CHECK(posts == 1 && last_color.have && last_color.light[0] == 30000 && !last_color.white[0]);
    // No tag, and not taught white: nothing to say about it.
    ch[0][0].occ[1] = true; PAINT(1, teal); run(60); CHECK(posts == 1 && !slot(2)->plain);
    // White paper is learned, kept, and is not a spool.
    ch[0][0].occ[1] = false; run(5); ch[0][0].occ[1] = true; PAINT(1, paper); run(5); shelf_do(SHELF_WHITE, 2, 0); run(60);
    CHECK(slot(2)->white_taught && !slot(1)->white_taught); CHECK(posts == 1);
    ch[0][0].occ[1] = false; run(5); boot(); run(5); CHECK(slot(2)->white_taught);
    // A spool with no tag: its color, once.
    ch[0][0].occ[1] = true; PAINT(1, teal); run(20); CHECK(plain_posts == 0); run(40); CHECK(plain_posts == 1 && slot(2)->plain && slot(2)->has_color && slot(2)->r == 20);
    run(60); boot(); run(60); CHECK(plain_posts == 1 && slot(2)->plain && slot(2)->r == 20);
    // Out and back in, read a little differently: the same one. Another color: a new one.
    shelf_do(SHELF_COLOR, 2, 0); run(5); ch[0][0].occ[1] = false; run(5); CHECK(!slot(2)->plain);
    uint32_t teal2[4] = {4200, 29000, 20800, 5000}; ch[0][0].occ[1] = true; PAINT(1, teal2); run(60); CHECK(plain_posts == 1 && slot(2)->plain && slot(2)->r == 20);
    ch[0][0].occ[1] = false; run(5); ch[0][0].occ[1] = true; PAINT(1, red); run(60); CHECK(plain_posts == 2 && slot(2)->r == 150);
    // nuvoxel.com fails, then takes it. A tag that turns up late wins.
    ch[0][0].occ[1] = false; run(5); fail_posts = 1; ch[0][0].occ[1] = true; uint32_t gray[4] = {12000, 15000, 9000, 1}; PAINT(1, gray); run(120); CHECK(plain_posts == 4 && slot(2)->plain);
    put_in(0, 0, 1, 0x52, 7); run(20); CHECK(slot(2)->tagged && !slot(2)->plain && !strcmp(slot(2)->name, "Spool 52")); CHECK(last_color.have && last_color.white[0] == 40000);
    // A dead color sensor holds a tag up, but not for good. Paper in the dark teaches nothing.
    no_color = true; take(0, 0, 0); run(5); put_in(0, 0, 0, 0x53, 7); run(10); CHECK(!slot(1)->looked_up); run(20); CHECK(slot(1)->looked_up && !last_color.have); no_color = false;
    uint32_t dark[4] = {5, 5, 5, 5}; PAINT(0, dark); shelf_do(SHELF_WHITE, 1, 0); run(5); CHECK(!slot(1)->white_taught && strstr(s_view->note, "too dark"));

    own_tags(); writing_tags(); testing_tags();

    // A bad cable: one frame in 150 is lost, both ways. It still ends up right, every time.
    for (int k = 0; k < 20; k++) {
    drop = 0; shelf(4, 3); drop = 150; boot(); run(60);
    put_in(0, 0, 0, 0x11, 4); put_in(0, 3, 1, 0x22, 7); put_in(1, 2, 0, 0x33, 7); run(900);
    CHECK(in_order()); CHECK(!strcmp(slot(1)->name, "Spool 11")); CHECK(!strcmp(slot(8)->name, "Spool 22")); CHECK(!strcmp(slot(13)->name, "Spool 33"));
    }
    printf("core: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

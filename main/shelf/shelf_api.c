// The shelf over HTTP and on the serial console, beside the Panel's own (webapi.c, console.c).
//
//   GET  /api/v1/shelf     what is in it, and how each board is. A slot's light is as its sensor read it;
//                          emptyLight is what it reads with nothing in it. left: {percent, from: "recorded"}
//                          or {percent, from: "distance"}, which is rounded, or {level: "full"|"plenty"|"half"|"low",
//                          from: "distance"|"box"}. distance: {reading, zero, low}, in thousandths of a step of 70 mm
//   POST /api/v1/shelf     {"do": "locate"|"teach"|"white"|"color"|"rescan"|"find"|"program"|"name"|"use"|"link"|"unlink", ...}
//                          locate: slot, seconds; or slots ([1, 5]), which blink while all others stop, [] for none.
//                          put-away: item (a spool's id on nuvoxel.com), name, uids (its tags' IDs, none when it has
//                          no tag), slot (none: an empty one), seconds; or stop (true). How it goes is in "putAway"
//                          of the GET.
//                          teach: slot, as ("empty"|"full"|"nothing").
//                          white: slot, with white paper in it. color: slot. program: chain ("A"|"B"), bay (from 1).
//                          name: slot, as (the name, "" for none). use: slot, as ("yes"|"no").
//                          emptylight: slot, as ("r,g,b"): what it read while empty, when that was written down.
//                          gauge: slot, as ("zero,low"): what its distance reads of cardboard where a spool stands, and
//                          of a 1 kg spool with about 22 % left; "none": not measured, so typical values are used.
//                          identify: board (its id) or slot, seconds: blinks that board's white lights.
//                          link: slot, item (a spool's id on nuvoxel.com), move (true: also from another spool).
//                          Then, as on the screen, what it can be written for is in "link" of the GET, and how it
//                          went. write: as, one of those; on a tag with something on it, "yes" then replaces that and
//                          "no" leaves it. unlink: slot.
//                          tagtest: a TEST TOOL, for seeing what a printer does to a tag. slot, uid (the tag's ID, which
//                          has to be in that slot), as: "write" puts a pattern on ALL of a blank tag, never on one with
//                          anything on it; "check" reads it back. Either way the GET of /tag-test says what came of it.
//                          Needs the admin token if one is set.
//   GET  /api/v1/shelf/tag-test  the last tagtest: {step: "running"|"done"|"failed", ...}; after a check, what
//                          differs from the pattern, block by block (tag_test.h)
//   shelf ...              the same on the console; "shelf" alone lists it
#include "shelf.h"
#include "rack_layout.h"
#include "cJSON.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fiq_report.h"
#include "netcfg.h"
#include "panel_model.h"
#include "shelf_ui.h"
#include "tag_test.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static shelf_view_t *view(void)
{
    shelf_view_t *v = heap_caps_malloc(sizeof(*v), MALLOC_CAP_SPIRAM);
    if (v) shelf_view(v);
    return v;
}
static const char *state_word(slot_state_t s) { return s == SL_FULL ? "full" : s == SL_EMPTY ? "empty" : "offline"; }

// Putting a tag on a spool, while that is going on.
static void add_link(cJSON *o)
{
    lk_view_t *l = heap_caps_malloc(sizeof(*l), MALLOC_CAP_SPIRAM);
    if (!l) return;
    shelf_link_view(l);
    if (l->state != LK_IDLE) {
        cJSON *j = cJSON_AddObjectToObject(o, "link");
        cJSON_AddStringToObject(j, "step", lk_state_word(l->state));
        cJSON_AddNumberToObject(j, "slot", l->slot);
        if (l->uid[0]) cJSON_AddStringToObject(j, "tag", l->uid);
        if (l->item.name[0]) cJSON_AddStringToObject(j, "spool", l->item.name);
        if (l->state == LK_ON_OTHER) cJSON_AddStringToObject(j, "onSpool", l->other.name);
        if (l->why[0]) cJSON_AddStringToObject(j, "message", l->why);
        if (l->state == LK_WRITE || l->state == LK_REPLACE) {
            if (l->what.holds[0]) cJSON_AddStringToObject(j, "holds", l->what.holds);
            cJSON *a = l->state == LK_WRITE ? cJSON_AddArrayToObject(j, "choices") : NULL;
            for (int i = 0; a && i < l->what.n; i++) {
                cJSON *c = cJSON_CreateObject();
                cJSON_AddItemToArray(a, c);
                cJSON_AddStringToObject(c, "for", l->what.choice[i].key);
                cJSON_AddStringToObject(c, "name", l->what.choice[i].name);
                if (l->what.choice[i].note[0]) cJSON_AddStringToObject(c, "note", l->what.choice[i].note);
            }
        }
    }
    free(l);
}

static esp_err_t h_get(httpd_req_t *req)
{
    shelf_view_t *v = view();
    if (!v) return httpd_resp_send_500(req);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "present", v->present);
    cJSON_AddBoolToObject(o, "power", v->power);
    cJSON_AddNumberToObject(o, "across", v->across);
    if (v->rack[0]) cJSON_AddStringToObject(o, "rack", v->rack);
    cJSON_AddStringToObject(o, "note", v->note);
    cJSON_AddNumberToObject(o, "bayFirmware", SP_BAY_FW);
    uint8_t *seen = heap_caps_malloc(SP_TOF_LEN, MALLOC_CAP_SPIRAM);
    char *hex = heap_caps_malloc(SP_TOF_LEN * 2 + 1, MALLOC_CAP_SPIRAM);
    int looks = seen && hex ? shelf_tof_seen(seen) : 0;
    if (looks) {                            // what is in a distance sensor: registers, then results (shelf_proto.h)
        for (int i = 2; i < SP_TOF_LEN; i++) snprintf(hex + (i - 2) * 2, 3, "%02x", seen[i]);
        cJSON *l = cJSON_AddObjectToObject(o, "tof");
        cJSON_AddNumberToObject(l, "n", looks);
        cJSON_AddNumberToObject(l, "slot", seen[1] * 2 + seen[0] + 1);
        cJSON_AddStringToObject(l, "data", hex);
    }
    free(seen);
    free(hex);
    cJSON *bays = cJSON_AddArrayToObject(o, "bays"), *slots = cJSON_AddArrayToObject(o, "slots");
    char t[16];
    for (int i = 0; i < v->bays; i++) {
        const shelf_bay_t *b = &v->bay[i];
        cJSON *j = cJSON_CreateObject();
        cJSON_AddItemToArray(bays, j);
        snprintf(t, sizeof(t), "%08lx", (unsigned long)b->id);
        cJSON_AddStringToObject(j, "id", t);
        cJSON_AddStringToObject(j, "chain", b->node > SP_CHAIN_MAX ? "B" : "A");
        cJSON_AddNumberToObject(j, "position", (b->node - 1) % SP_CHAIN_MAX + 1);
        cJSON_AddBoolToObject(j, "online", b->online);
        cJSON_AddStringToObject(j, "type", shelf_board_name(b->type));
        cJSON_AddNumberToObject(j, "firmware", b->fw);
        cJSON_AddBoolToObject(j, "reader", b->flags & SP_S_NFC);
        cJSON_AddBoolToObject(j, "loop", b->flags & SP_S_LOOP);
        cJSON_AddBoolToObject(j, "last", b->flags & SP_S_LAST);
        cJSON_AddNumberToObject(j, "tags", b->tags);
        cJSON_AddBoolToObject(j, "tagInEitherSlot", b->unplaced);
        if (b->counted) {
            static const char *const k[SP_NFC_COUNTS] = {"rounds", "loadMin", "loadAvg", "loadMax", "looks", "otherField", "noise", "picks", "picked", "garbled", "auths", "authOk", "blocks", "blocksOk", "faults"};
            cJSON *n = cJSON_AddObjectToObject(j, "nfc");
            for (int x = 0; x < SP_NFC_COUNTS; x++) cJSON_AddNumberToObject(n, k[x], b->nfc[x]);
        }
        if (b->signaled) {
            static const char *const k[SP_TUNES] = {"gain", "filter", "level", "power"};
            const uint8_t *q = b->signal + SP_TUNES;
            cJSON *n = cJSON_AddObjectToObject(j, "signal");
            cJSON_AddNumberToObject(n, "count", b->signals);
            for (int x = 0; x < SP_TUNES; x++) cJSON_AddNumberToObject(n, k[x], b->signal[x]);
            cJSON_AddNumberToObject(n, "load", q[0] | q[1] << 8);
            cJSON_AddNumberToObject(n, "of", SP_SIGNAL_N);
            cJSON_AddNumberToObject(n, "noise", q[2]);
            cJSON_AddNumberToObject(n, "answered", q[3]);
            cJSON *g = cJSON_AddObjectToObject(n, "tags");
            for (const uint8_t *p = q + 4; p < b->signal + SP_SIGNAL_LEN; p += 5) {
                if (!(p[0] | p[1] | p[2] | p[3])) continue;
                snprintf(t, sizeof(t), "%02X%02X%02X%02X", p[0], p[1], p[2], p[3]);
                cJSON_AddNumberToObject(g, t, p[4]);
            }
        }
        for (int s = 0; s < 2; s++) {
            const shelf_slot_t *k = &v->slot[i * 2 + s];
            j = cJSON_CreateObject();
            cJSON_AddItemToArray(slots, j);
            cJSON_AddNumberToObject(j, "slot", i * 2 + s + 1);
            cJSON_AddStringToObject(j, "at", k->at);
            cJSON_AddStringToObject(j, "state", state_word(k->state));
            cJSON_AddBoolToObject(j, "used", !k->off);
            if (k->located) cJSON_AddTrueToObject(j, "located");
            if (k->label[0]) cJSON_AddStringToObject(j, "label", k->label);
            cJSON_AddBoolToObject(j, "learned", k->learned);
            cJSON_AddBoolToObject(j, "taught", k->taught);
            cJSON_AddBoolToObject(j, "whiteTaught", k->white_taught);
            if (k->mm != SP_MM_NONE) cJSON_AddNumberToObject(j, "mm", k->mm); else cJSON_AddNullToObject(j, "mm");
            if (k->measured) {
                cJSON *l = cJSON_AddObjectToObject(j, "light");
                static const char *const c[4] = {"r", "g", "b", "ir"};
                for (int n = 0; n < 4; n++) cJSON_AddNumberToObject(l, c[n], k->light[n]);
            }
            if (k->empty_known) {
                cJSON *l = cJSON_AddObjectToObject(j, "emptyLight");
                static const char *const c[4] = {"r", "g", "b", "ir"};
                for (int n = 0; n < 4; n++) cJSON_AddNumberToObject(l, c[n], k->empty[n]);
            }
            if (k->has_percent) {
                cJSON *l = cJSON_AddObjectToObject(j, "left");
                cJSON_AddNumberToObject(l, "percent", k->percent);
                cJSON_AddStringToObject(l, "from", !k->about ? "recorded" : k->box ? "box" : "distance");
            }
            if (k->finely || k->gauged) {
                cJSON *l = cJSON_AddObjectToObject(j, "distance");
                if (k->finely) { cJSON_AddNumberToObject(l, "reading", k->reading); cJSON_AddNumberToObject(l, "across", k->across / 10.0); }
                if (k->gauged) { cJSON_AddNumberToObject(l, "zero", k->zero); cJSON_AddNumberToObject(l, "low", k->low); }
            }
            if (v->testing) {
                cJSON *l = cJSON_AddArrayToObject(j, "raw");
                for (int n = 0; n < 3; n++) cJSON_AddItemToArray(l, cJSON_CreateNumber(k->raw[n]));
                l = cJSON_AddArrayToObject(j, "dark");
                for (int n = 0; n < 4; n++) cJSON_AddItemToArray(l, cJSON_CreateNumber(k->dark[n]));
            }
            if (k->has_color) { snprintf(t, sizeof(t), "#%02x%02x%02x", k->r, k->g, k->b); cJSON_AddStringToObject(j, "color", t); }
            if (k->plain) cJSON_AddBoolToObject(j, "noTag", true);
            if (!k->tagged) continue;
            cJSON_AddStringToObject(j, "tag", k->uid);
            if (tag_use_word(k->use)) cJSON_AddStringToObject(j, "tagUse", tag_use_word(k->use));
            if (k->item[0]) cJSON_AddStringToObject(j, "itemId", k->item);
            if (k->clash) cJSON_AddStringToObject(j, "tagProblem", k->clash == CLASH_TWO_SPOOLS ? "two_spools" : "in_two_slots");
            cJSON_AddStringToObject(j, "name", k->name);
            cJSON_AddStringToObject(j, "material", k->material);
            const spool_info_t *f = &k->info;
            const struct { const char *k; double v; } n[] = {{"nozzleMin", f->nozzle_min}, {"nozzleMax", f->nozzle_max}, {"bed", f->bed}, {"dryTemp", f->dry},
                {"dryHours", f->dry_hours}, {"grams", f->grams}, {"meters", f->meters}, {"diameter", f->diameter / 100.0}};
            for (unsigned x = 0; x < sizeof(n) / sizeof(n[0]); x++) if (n[x].v > 0) cJSON_AddNumberToObject(j, n[x].k, n[x].v);
            if (f->brand[0]) cJSON_AddStringToObject(j, "brand", f->brand);
            if (f->color[0]) cJSON_AddStringToObject(j, "colorName", f->color);
            if (f->code[0]) cJSON_AddStringToObject(j, "colorCode", f->code);
            if (f->made[0]) cJSON_AddStringToObject(j, "made", f->made);
        }
    }
    if (v->put.step != PUT_OFF) {
        static const char *const w[] = {"", "waiting", "wrong_slot", "done", "no_room"};
        cJSON *p = cJSON_AddObjectToObject(o, "putAway");
        cJSON_AddStringToObject(p, "step", w[v->put.step]);
        cJSON_AddStringToObject(p, "name", v->put.name);
        if (v->put.item[0]) cJSON_AddStringToObject(p, "item", v->put.item);
        if (v->put.slot) cJSON_AddNumberToObject(p, "slot", v->put.slot);
        if (v->put.wrong) cJSON_AddNumberToObject(p, "in", v->put.wrong);
    }
    free(v);
    add_link(o);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_type(req, "application/json");
    esp_err_t e = s ? httpd_resp_sendstr(req, s) : httpd_resp_send_500(req);
    cJSON_free(s);
    return e;
}

void shelf_net(shelf_net_t *o)
{
    static panel_model_t m;                       // only the screen's task calls this
    panel_model_snapshot(&m);
    strlcpy(o->ip, m.eth_up ? m.my_ip : m.wifi_up ? m.wifi_ip : "", sizeof(o->ip));
    strlcpy(o->code, m.fiq_code, sizeof(o->code));
    o->cloud = fiq_report_connected();
}

static bool allowed(httpd_req_t *req)
{
    if (!netcfg_token_configured()) return true;
    char h[80] = "";
    if (httpd_req_get_hdr_value_str(req, "Authorization", h, sizeof(h)) != ESP_OK || strncmp(h, "Bearer ", 7)) return false;
    return netcfg_token_ok(h + 7, strlen(h + 7));
}

static const char *identify(const char *board, int seconds)
{
    char *end;
    uint32_t id = (uint32_t)strtoul(board, &end, 16);
    if (!*board || *end) return "Which board? Give its id.";
    return shelf_blink_board(id, seconds < 0 ? 0 : seconds > 240 ? 240 : seconds) ? NULL : "That board is not on this shelf.";
}

// Slots by number, or as nuvoxel.com has them, by board and side. Those that are not here are left out.
static uint64_t slots_read(const cJSON *a)
{
    uint64_t out = 0;
    const cJSON *e;
    shelf_view_t *v = view();
    if (!v) return 0;
    cJSON_ArrayForEach(e, a) {
        const char *b = cJSON_GetStringValue(cJSON_GetObjectItem(e, "board"));
        const cJSON *side = cJSON_GetObjectItem(e, "side");
        int slot = cJSON_IsNumber(e) ? e->valueint : 0;
        uint32_t id = b ? (uint32_t)strtoul(b, NULL, 16) : 0;
        for (int i = 0; id && cJSON_IsNumber(side) && i < v->bays; i++) if (v->bay[i].id == id) slot = i * 2 + 1 + (side->valueint == 1);
        if (slot >= 1 && slot <= v->bays * 2) out |= 1ull << (slot - 1);
    }
    free(v);
    return out;
}

// A spool to put away: what nuvoxel.com sends, here or as an answer, and what the HTTP API takes. NULL: done.
static const char *put_away(const cJSON *o)
{
    if (cJSON_IsTrue(cJSON_GetObjectItem(o, "stop"))) return shelf_put(NULL) ? NULL : "Busy. Try again.";
    const char *item = cJSON_GetStringValue(cJSON_GetObjectItem(o, "item")), *board = cJSON_GetStringValue(cJSON_GetObjectItem(o, "board"));
    const cJSON *slot = cJSON_GetObjectItem(o, "slot"), *side = cJSON_GetObjectItem(o, "side"), *sec = cJSON_GetObjectItem(o, "seconds"), *e;
    if (!item || !item_id_ok(item)) return "Which spool? Give its id on nuvoxel.com.";
    put_ask_t *a = calloc(1, sizeof(*a));
    if (!a) return "Busy. Try again.";
    text_copy(a->item, sizeof(a->item), item);
    text_copy(a->name, sizeof(a->name), cJSON_GetStringValue(cJSON_GetObjectItem(o, "name")));
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(o, "uids")) {
        const char *u = cJSON_GetStringValue(e);
        if (u && a->n < PUT_UIDS && strlen(u) >= 8 && strlen(u) < sizeof(a->uid[0])) strcpy(a->uid[a->n++], u);
    }
    a->slot = cJSON_IsNumber(slot) ? slot->valueint : 0;
    a->board = board ? (uint32_t)strtoul(board, NULL, 16) : 0;
    a->side = cJSON_IsNumber(side) && side->valueint == 1;
    a->seconds = cJSON_IsNumber(sec) ? sec->valueint : PUT_S;
    bool ok = shelf_put(a);
    free(a);
    return ok ? NULL : "Busy. Try again.";
}

// From nuvoxel.com. layout: {v: 1, name, cols, rows, bays: [{board, col, row, names: [left, right]}]}, cols 0
// when the shelf is in no rack. locate: {board, seconds}, to see which
// board it is, or {slots: [{board, side}], seconds}: those and no others, [] none. put-away: {item, name, uids, board,
// side, seconds} or {stop: true}. tags: {v: 1, uids: [...]}, tags whose spool changed.
void shelf_message(const char *what, const cJSON *o)
{
    if (!strcmp(what, "put-away")) {
        const char *why = put_away(o);
        if (why) ESP_LOGW("shelf", "put away: %s", why);
        return;
    }
    if (!strcmp(what, "locate") && cJSON_IsArray(cJSON_GetObjectItem(o, "slots"))) {
        const cJSON *s = cJSON_GetObjectItem(o, "seconds");
        shelf_light(slots_read(cJSON_GetObjectItem(o, "slots")), cJSON_IsNumber(s) ? s->valueint : 30);
        return;
    }
    if (!strcmp(what, "locate")) {
        const char *b = cJSON_GetStringValue(cJSON_GetObjectItem(o, "board"));
        const cJSON *s = cJSON_GetObjectItem(o, "seconds");
        const char *why = b ? identify(b, cJSON_IsNumber(s) ? s->valueint : 15) : "no board named";
        if (why) ESP_LOGW("shelf", "locate: %s", why);
        return;
    }
    if (!strcmp(what, "tags")) {
        tag_uid_t *u = heap_caps_malloc(sizeof(*u) * TAG_UIDS_MAX, MALLOC_CAP_SPIRAM);
        if (u) shelf_tags_changed(u, uids_read(o, u, TAG_UIDS_MAX));
        free(u);
        return;
    }
    const cJSON *v = cJSON_GetObjectItem(o, "v"), *cols = cJSON_GetObjectItem(o, "cols"), *rows = cJSON_GetObjectItem(o, "rows"), *b;
    if (strcmp(what, "layout") || !cJSON_IsNumber(v) || v->valueint != 1 || !cJSON_IsNumber(cols)) return;
    rack_map_t *m = calloc(1, sizeof(*m));
    if (!m) return;
    if (cols->valueint >= 2 && cols->valueint <= RACK_COLS_MAX && cJSON_IsNumber(rows) && rows->valueint >= 1 && rows->valueint <= RACK_ROWS_MAX) {
        m->cols = (uint8_t)cols->valueint;
        m->rows = (uint8_t)rows->valueint;
        const char *n = cJSON_GetStringValue(cJSON_GetObjectItem(o, "name"));
        strlcpy(m->name, n && *n ? n : "Rack", sizeof(m->name));
        cJSON_ArrayForEach(b, cJSON_GetObjectItem(o, "bays")) {
            const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(b, "board"));
            const cJSON *c = cJSON_GetObjectItem(b, "col"), *r = cJSON_GetObjectItem(b, "row"), *names = cJSON_GetObjectItem(b, "names");
            const char *l = cJSON_GetStringValue(cJSON_GetArrayItem(names, 0)), *g = cJSON_GetStringValue(cJSON_GetArrayItem(names, 1));
            if (m->n == RACK_BAYS) break;
            if (!id || !l || !g || !cJSON_IsNumber(c) || !cJSON_IsNumber(r) || c->valueint < 0 || c->valueint + 1 >= m->cols || r->valueint < 0 || r->valueint >= m->rows) continue;
            rack_bay_t *k = &m->bay[m->n++];
            k->board = (uint32_t)strtoul(id, NULL, 16);
            k->col = (uint8_t)c->valueint;
            k->row = (uint8_t)r->valueint;
            strlcpy(k->at[0], l, sizeof(k->at[0]));
            strlcpy(k->at[1], g, sizeof(k->at[1]));
        }
    } else if (cols->valueint) { free(m); return; }         // not one this can show
    shelf_set_rack(m);
    free(m);
}

// Put the tag in a slot on a spool, or (item NULL) take it off the one it is on. NULL: under way.
static const char *link(int slot, const char *item, bool move)
{
    shelf_view_t *v = view();
    if (!v) return "Busy. Try again.";
    const shelf_slot_t k = slot >= 1 && slot <= v->bays * 2 ? v->slot[slot - 1] : (shelf_slot_t){0};
    bool there = slot >= 1 && slot <= v->bays * 2;
    free(v);
    if (!there) return "Which one? Give its number.";
    if (!k.tagged) return "No tag is read in this slot.";
    if (!item) return !k.item[0] ? "This tag is not on a spool." : shelf_do(SHELF_UNLINK, slot, 0) ? NULL : "Busy. Try again.";
    if (!item_id_ok(item)) return "Which spool? Give its id on nuvoxel.com.";
    if (k.use == TU_CHANGING) return "This tag changes its ID, so it can't be used.";
    if (k.use == TU_NONE) return "nuvoxel.com has not said yet what this tag is on.";
    if (k.clash) return k.clash == CLASH_TWO_SPOOLS ? "Tags of two spools are read in this slot." : "This tag is read in two slots at once.";
    return shelf_link(slot, item, move) ? NULL : "Busy. Try again.";
}

// What the tag just linked is written for, or the answer to replacing what is on it. NULL: under way.
static const char *write_for(const char *as)
{
    lk_view_t *l = heap_caps_malloc(sizeof(*l), MALLOC_CAP_SPIRAM);
    if (!l) return "Busy. Try again.";
    shelf_link_view(l);
    const char *why = "No tag is waiting for that.";
    if (l->state == LK_REPLACE) why = strcmp(as, "yes") && strcmp(as, "no") ? "Replace what is on it, yes or no?" : shelf_do(as[0] == 'y' ? SHELF_YES : SHELF_NO, 0, 0) ? NULL : "Busy. Try again.";
    else if (l->state == LK_WRITE) {
        why = "That can't be written on this tag.";
        for (int i = 0; i < l->what.n; i++) if (!strcmp(as, l->what.choice[i].key)) why = shelf_link_for(as) ? NULL : "Busy. Try again.";
    }
    free(l);
    return why;
}

static const char *tag_test(int slot, const char *uid, const char *as)
{
    char u[17];
    size_t n = strlen(uid);
    if (slot < 1 || slot > SLOTS_MAX) return "Which one? Give its number.";
    if ((n != 8 && n != 14 && n != 16) || strspn(uid, "0123456789abcdefABCDEF") != n) return "Which tag? Give its ID, as the slot shows it.";
    if (strcmp(as, "write") && strcmp(as, "check")) return "Write, or check?";
    for (size_t i = 0; i <= n; i++) u[i] = (char)(uid[i] >= 'a' ? uid[i] - 32 : uid[i]);
    return shelf_tag_test(slot, u, !strcmp(as, "write")) ? NULL : "Busy. Try again.";
}
static esp_err_t h_test(httpd_req_t *req)
{
    static const char *const w[] = {"none", "running", "done", "failed"};
    tag_test_t *t = heap_caps_malloc(sizeof(*t), MALLOC_CAP_SPIRAM);
    if (!t) return httpd_resp_send_500(req);
    shelf_tag_tested(t);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "step", w[t->step]);
    if (t->step) {
        cJSON_AddStringToObject(o, "did", t->write ? "write" : "check");
        cJSON_AddNumberToObject(o, "slot", t->slot);
        cJSON_AddStringToObject(o, "tag", t->uid);
        if (t->why[0]) cJSON_AddStringToObject(o, "message", t->why);
        if (t->step == TT_DONE && !t->write) tag_test_compare(&t->t, t->data, t->n, o);
    }
    free(t);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    httpd_resp_set_type(req, "application/json");
    esp_err_t e = s ? httpd_resp_sendstr(req, s) : httpd_resp_send_500(req);
    cJSON_free(s);
    return e;
}

// NULL when it was passed on, else what is wrong with it.
static const char *run(const char *what, int slot, int seconds, const char *as, const char *chain)
{
    bool ok;
    if (!strcmp(what, "rescan")) ok = shelf_do(SHELF_RESCAN, 0, 0);
    else if (!strcmp(what, "readers")) {    // as: "all", "turns" or the number of the only bay to read
        int n = atoi(as);
        if (strcmp(as, "all") && strcmp(as, "turns") && (n < 1 || n > BAYS_MAX)) return "All, turns, or the number of a bay?";
        ok = shelf_do(SHELF_READERS, 0, !strcmp(as, "all") ? 0 : !strcmp(as, "turns") ? 1 : 1 + n);
    } else if (!strcmp(what, "signal")) ok = shelf_do(SHELF_SIGNAL, 0, 0);
    else if (!strcmp(what, "tune")) {       // as: four hex digits, gain filter level power, f: the chip's own. slot: the bay, 0 all
        char *end;
        unsigned long n = strtoul(as, &end, 16);
        if (strlen(as) != 4 || *end || slot < 0 || slot > BAYS_MAX) return "Four hex digits: gain, filter, level, power.";
        ok = shelf_do(SHELF_TUNE, slot, (int)n);
    } else if (!strcmp(what, "tape")) {
        if (strcmp(as, "30") && strcmp(as, "60")) return "How many LEDs in a meter, 30 or 60?";
        ok = shelf_do(SHELF_TAPE, 0, atoi(as));
    } else if (!strcmp(what, "forget")) ok = shelf_do(SHELF_FORGET, 0, 0);
    else if (!strcmp(what, "test")) {       // as: "white", "tape", both or neither
        int n = seconds < 0 ? 0 : seconds > 240 ? 240 : seconds;
        ok = shelf_do(SHELF_TEST, 0, n | (strstr(as, "white") ? 256 : 0) | (strstr(as, "tape") ? 512 : 0));
    } else if (!strcmp(what, "find")) ok = shelf_do(SHELF_ENUMERATE, 0, 0);
    else if (!strcmp(what, "across")) {
        int n = atoi(as);
        shelf_view_t *v = view();
        bool rack = v && v->rack[0];
        free(v);
        if (rack) return "nuvoxel.com says how this rack is laid out.";
        if (n < 2 || n > RACK_ACROSS_MAX || n % 2) return "How many slots in a row? An even number, 2 to 12.";
        ok = shelf_do(SHELF_ACROSS, 0, n);
    } else if (slot < 1 || slot > SLOTS_MAX) return "Which one? Give its number.";
    else if (!strcmp(what, "locate")) ok = shelf_do(SHELF_LOCATE, slot, seconds < 0 ? 0 : seconds > 240 ? 240 : seconds);
    else if (!strcmp(what, "identify")) ok = shelf_do(SHELF_BLINK, slot, seconds < 0 ? 0 : seconds > 240 ? 240 : seconds);
    else if (!strcmp(what, "color")) ok = shelf_do(SHELF_COLOR, slot, 0);
    else if (!strcmp(what, "tof")) {        // as: "look", "reset" or a register and its value, "04=07"
        unsigned r = 0, x = 0;
        int n = 0;
        bool set = sscanf(as, "%2x=%2x%n", &r, &x, &n) == 2 && !as[n];
        bool light = sscanf(as, "light%2x/%2x%n", &r, &x, &n) == 2 && !as[n];      // its color sensor: how, and by what. The log says
        if (light) return shelf_tof(slot, SP_TOF_LIGHT, (int)r, (int)x) ? NULL : "Busy. Try again.";
        if (!set && strcmp(as, "look") && strcmp(as, "reset")) return "Look, reset, or a register and its value?";
        ok = shelf_tof(slot, set ? SP_TOF_SET : !strcmp(as, "look") ? SP_TOF_LOOK : SP_TOF_RESET, (int)r, (int)x);
    }
    else if (!strcmp(what, "gauge")) {
        int z = 0, l = 0, n = 0;
        if (strcmp(as, "none") && (sscanf(as, "%d,%d%n", &z, &l, &n) != 2 || as[n])) return "What it reads at zero and of a low spool, or none?";
        if (n && (z < -1000 || z > 1000 || l - z < 500 || l - z > 1500)) return "That is not what a slot reads.";
        ok = shelf_gauge(slot, z, l);
    }
    else if (!strcmp(what, "emptylight")) {
        int v[3], n = 0;
        if (sscanf(as, "%d,%d,%d%n", &v[0], &v[1], &v[2], &n) != 3 || as[n]) return "Its red, green and blue?";
        for (int i = 0; i < 3; i++) if (v[i] < 50 || v[i] >= 1 << 18) return "That is not what an empty slot reads.";
        ok = shelf_empty_light(slot, (const uint32_t[3]){(uint32_t)v[0], (uint32_t)v[1], (uint32_t)v[2]});
    }
    else if (!strcmp(what, "white")) ok = shelf_do(SHELF_WHITE, slot, 0);
    else if (!strcmp(what, "name")) ok = shelf_name(slot, as);
    else if (!strcmp(what, "use")) {
        if (strcmp(as, "yes") && strcmp(as, "no")) return "Is it used, yes or no?";
        ok = shelf_do(SHELF_USE, slot, !strcmp(as, "yes"));
    } else if (!strcmp(what, "teach")) {
        int c = !strcmp(as, "empty") ? SP_CAL_EMPTY : !strcmp(as, "full") ? SP_CAL_FULL : !strcmp(as, "nothing") ? SP_CAL_CLEAR : -1;
        if (c < 0) return "Teach it as empty, full or nothing.";
        ok = shelf_do(SHELF_CALIBRATE, slot, c);
    } else if (!strcmp(what, "program")) {
        int c = !strcasecmp(chain, "A") ? 0 : !strcasecmp(chain, "B") ? 1 : -1;
        if (c < 0) return "Chain A or B?";
        ok = shelf_do(SHELF_FLASH, slot, c);
    } else return "Not something the shelf does.";
    return ok ? NULL : "Busy. Try again.";
}

static esp_err_t h_post(httpd_req_t *req)
{
    enum { BODY = 1024 };
    char *b = malloc(BODY);
    if (!b) return httpd_resp_send_500(req);
    if (!allowed(req)) { free(b); httpd_resp_set_status(req, "401 Unauthorized"); return httpd_resp_sendstr(req, "{\"error\":\"The admin token is missing or wrong.\"}"); }
    int n = req->content_len < BODY ? httpd_req_recv(req, b, req->content_len) : 0;
    cJSON *o = n > 0 && n == (int)req->content_len ? cJSON_ParseWithLength(b, (size_t)n) : NULL;
    free(b);
    const char *what = cJSON_GetStringValue(cJSON_GetObjectItem(o, "do"));
    const char *as = cJSON_GetStringValue(cJSON_GetObjectItem(o, "as")), *chain = cJSON_GetStringValue(cJSON_GetObjectItem(o, "chain"));
    const cJSON *slot = cJSON_GetObjectItem(o, what && !strcmp(what, "program") ? "bay" : "slot"), *sec = cJSON_GetObjectItem(o, "seconds");
    const char *board = cJSON_GetStringValue(cJSON_GetObjectItem(o, "board"));
    bool on = what && !strcmp(what, "link"), off = what && !strcmp(what, "unlink");
    const char *item = cJSON_GetStringValue(cJSON_GetObjectItem(o, "item"));
    const char *uid = cJSON_GetStringValue(cJSON_GetObjectItem(o, "uid"));
    const cJSON *slots = cJSON_GetObjectItem(o, "slots");
    const char *why = what && !strcmp(what, "put-away") ? put_away(o)
                    : what && !strcmp(what, "locate") && cJSON_IsArray(slots) ? shelf_light(slots_read(slots), cJSON_IsNumber(sec) ? sec->valueint : 30) ? NULL : "Busy. Try again."
                    : on || off ? link(cJSON_IsNumber(slot) ? slot->valueint : 0, off ? NULL : item ? item : "", cJSON_IsTrue(cJSON_GetObjectItem(o, "move")))
                    : what && !strcmp(what, "write") ? write_for(as ? as : "")
                    : what && !strcmp(what, "tagtest") ? tag_test(cJSON_IsNumber(slot) ? slot->valueint : 0, uid ? uid : "", as ? as : "")
                    : what && !strcmp(what, "identify") && board ? identify(board, cJSON_IsNumber(sec) ? sec->valueint : 15)
                    : what ? run(what, cJSON_IsNumber(slot) ? slot->valueint : 0, cJSON_IsNumber(sec) ? sec->valueint : 30, as ? as : "", chain ? chain : "")
                           : "Send {\"do\": ...}.";
    cJSON_Delete(o);
    httpd_resp_set_type(req, "application/json");
    if (!why) { httpd_resp_set_status(req, "202 Accepted"); return httpd_resp_sendstr(req, "{\"ok\":true}"); }
    char e[96];
    snprintf(e, sizeof(e), "{\"error\":\"%s\"}", why);
    if (e[0] && !what) strcpy(e, "{\"error\":\"Send a JSON body with do in it.\"}");
    httpd_resp_set_status(req, "400 Bad Request");
    return httpd_resp_sendstr(req, e);
}

void shelf_api_register(void *h)
{
    const httpd_uri_t u[] = {
        {.uri = "/api/v1/shelf", .method = HTTP_GET, .handler = h_get},
        {.uri = "/api/v1/shelf", .method = HTTP_POST, .handler = h_post},
        {.uri = "/api/v1/shelf/tag-test", .method = HTTP_GET, .handler = h_test},
    };
    for (size_t i = 0; i < sizeof(u) / sizeof(*u); i++) httpd_register_uri_handler(h, &u[i]);
}

static int cmd_shelf(int argc, char **argv)
{
    if (argc > 1) {
        bool prog = !strcmp(argv[1], "program");
        const char *a = argc > 2 ? argv[2] : "", *b = argc > 3 ? argv[3] : "";
        const char *why = !strcmp(argv[1], "link") ? link(atoi(a), b, argc > 4 && !strcmp(argv[4], "move")) : !strcmp(argv[1], "unlink") ? link(atoi(a), NULL, false) : prog ? run("program", atoi(b), 0, "", a) : run(argv[1], atoi(a), *b ? atoi(b) : 30, b, "");
        printf("%s\n", why ? why : "ok (see \"shelf\" for the outcome)");
        if (why) printf("usage: shelf | locate <slot> [seconds] | identify <slot> [seconds] | teach <slot> empty|full|nothing | white <slot> | color <slot> | name <slot> <name> | use <slot> yes|no | link <slot> <item id> [move] | unlink <slot> | rescan | find | program A|B <bay>\n");
        return why != NULL;
    }
    shelf_view_t *v = view();
    if (!v) return 1;
    printf("5 V %s, %d bays%s%s\n", v->power ? "present" : "MISSING", v->bays, v->note[0] ? ": " : "", v->note);
    for (int i = 0; i < v->bays; i++) {
        const shelf_bay_t *b = &v->bay[i];
        printf("bay %d (chain %c, board %d, id %08lx, firmware %d): %s, reader %s, loop %s, %d tags%s%s\n", i + 1,
               b->node > SP_CHAIN_MAX ? 'B' : 'A', (b->node - 1) % SP_CHAIN_MAX + 1, (unsigned long)b->id, b->fw, b->online ? "online" : "OFFLINE",
               b->flags & SP_S_NFC ? "ok" : "FAILED", b->flags & SP_S_LOOP ? "fitted" : "MISSING", b->tags,
               b->unplaced ? ", one could be in either slot" : "", b->flags & SP_S_LAST ? ", last (end resistor on)" : "");
        for (int s = 0; s < 2; s++) {
            const shelf_slot_t *k = &v->slot[i * 2 + s];
            printf("  slot %d: %s, distance sensor %s", i * 2 + s + 1, state_word(k->state), k->sensor ? "ok" : "FAILED");
            if (k->mm != SP_MM_NONE) printf(", %d mm", k->mm);
            printf("%s%s", k->taught ? "" : ", not taught", k->white_taught ? "" : ", white not taught");
            if (k->measured) printf(", light %lu %lu %lu", (unsigned long)k->light[0], (unsigned long)k->light[1], (unsigned long)k->light[2]);
            if (k->empty_known) printf(", %lu %lu %lu when empty", (unsigned long)k->empty[0], (unsigned long)k->empty[1], (unsigned long)k->empty[2]);
            if (k->has_percent) printf(", %s%d%% left", k->about ? "about " : "", k->percent);
            if (k->box) printf(" (in its box)");
            if (k->tagged) printf(", tag %s %s %s", k->uid, k->material, k->name);
            printf("\n");
        }
    }
    free(v);
    return 0;
}

// What nuvoxel.com is told this can do, beside the Panel's own (fiq_report.c calls it), in
// NuVoxel Scan's words where it has the same thing.
typedef struct { int readers, distances, colors, used; uint32_t sum; } made_of_t;    // sum: changes when any of it does
static made_of_t caps_of(const shelf_view_t *v)
{
    made_of_t m = {.sum = 2166136261u ^ (uint32_t)v->present ^ (uint32_t)v->power << 1};
    for (int i = 0; i < v->bays; i++) {
        const shelf_bay_t *b = &v->bay[i];
        const shelf_slot_t *k = &v->slot[i * 2];
        m.readers += b->online && (b->flags & (SP_S_NFC | SP_S_LOOP)) == (SP_S_NFC | SP_S_LOOP);
        uint32_t is = b->id ^ (uint32_t)b->fw << 16 ^ (uint32_t)b->node << 8 ^ (uint32_t)(b->flags & (SP_S_NFC | SP_S_LOOP)) ^ (uint32_t)b->online;
        for (int s = 0; s < 2; s++) {
            m.used += !k[s].off;
            m.distances += b->online && k[s].sensor;
            m.colors += b->online && k[s].color_sensor;
            is = is * 31 + (uint32_t)(k[s].off | k[s].sensor << 1 | k[s].color_sensor << 2);
        }
        m.sum = (m.sum ^ is) * 16777619u;
    }
    return m;
}
static cJSON *part(cJSON *caps, const char *key, const char *chip, int count)
{
    cJSON *o = cJSON_AddObjectToObject(caps, key);
    cJSON_AddBoolToObject(o, "detected", count > 0);
    cJSON_AddStringToObject(o, "chip", chip);
    cJSON_AddNumberToObject(o, "count", count);
    return o;
}
void shelf_caps(cJSON *caps)
{
    shelf_view_t *v = view();
    if (!v) return;
    if (!v->present) { free(v); return; }
    made_of_t m = caps_of(v);
    cJSON *s = cJSON_AddObjectToObject(caps, "shelf");
    cJSON_AddNumberToObject(s, "bays", v->bays);
    cJSON_AddNumberToObject(s, "slots", v->bays * 2);
    cJSON_AddNumberToObject(s, "slotsUsed", m.used);
    cJSON_AddBoolToObject(s, "layout", true);              // it takes shelf/layout and shelf/locate
    cJSON_AddNumberToObject(s, "lights", 1);               // and single slots in shelf/locate, and shelf/put-away
    cJSON_AddNumberToObject(s, "bayFirmware", SP_BAY_FW);
    // The boards, in the order they are wired: the breakout, then each bay board with what is on it.
    cJSON_AddBoolToObject(cJSON_AddObjectToObject(s, "breakout"), "power", v->power);
    cJSON *a = cJSON_AddArrayToObject(s, "boards");
    for (int i = 0; i < v->bays; i++) {
        const shelf_bay_t *b = &v->bay[i];
        const shelf_slot_t *k = &v->slot[i * 2];
        char id[12];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddItemToArray(a, o);
        snprintf(id, sizeof(id), "%08lx", (unsigned long)b->id);
        cJSON_AddStringToObject(o, "id", id);
        cJSON_AddStringToObject(o, "chain", b->node > SP_CHAIN_MAX ? "B" : "A");
        cJSON_AddNumberToObject(o, "position", (b->node - 1) % SP_CHAIN_MAX + 1);
        cJSON_AddBoolToObject(o, "online", b->online);
        if (!b->online) continue;                 // what is on it is not known now
        cJSON_AddStringToObject(o, "type", shelf_board_name(b->type));
        cJSON_AddNumberToObject(o, "firmware", b->fw);
        cJSON_AddBoolToObject(o, "reader", b->flags & SP_S_NFC);
        cJSON_AddBoolToObject(o, "antenna", b->flags & SP_S_LOOP);
        cJSON_AddNumberToObject(o, "distance", k[0].sensor + k[1].sensor);
        cJSON_AddNumberToObject(o, "color", k[0].color_sensor + k[1].color_sensor);
    }
    part(caps, "nfc", "PN5180", m.readers);
    part(caps, "distanceSensor", "GP2AP03VT00F", m.distances);
    part(caps, "colorSensor", "LTR-381", m.colors);
    free(v);
}
// Which spool is in which slot, for fiq/d/<hw>/shelf/slots: {v: 1, slots: [{board, side: 0 left | 1 right,
// state: "full" | "empty" | "unknown", uid, taught, left}]}, all of the shelf each time. uid only when its tag is
// known. taught: it was shown what empty or full looks like, so nuvoxel.com goes by its "empty" whatever is
// recorded there. Told again when a board gets another place in the rack.
// left: the percent shown for one of the owner's spools, when it comes from the distance and has stood still
// (left_steady), so the spool's record can follow it. Never one from the record, a box or a rough step. Told
// again when it becomes another, or the record does; nuvoxel.com decides whether to write it.
// Slots that are not used are left out. NULL when there is nothing new to say. A spool that left is told almost
// at once; one put in once its tag is known, or has had a few seconds to be. again: say it anyway.
#define SLOTS_STILL_US 3000000
#define SLOTS_LEFT_US  300000
static uint64_t s_told;                           // the slots last told as full
static int told_left(const shelf_slot_t *k) { return k->state == SL_FULL && k->tagged ? k->tell : 0; }
char *shelf_slots_json(bool again)
{
    static uint32_t sent, seen;
    static int64_t since;
    static bool ever;
    shelf_view_t *v = view();
    if (!v) return NULL;
    uint64_t full = 0;
    bool waiting = false;                         // one just put in, its tag not read yet
    uint32_t h = 2166136261u;
    for (const char *c = v->rack; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    for (int i = 0; i < v->bays * 2; i++) {
        const shelf_slot_t *k = &v->slot[i];
        if (k->state == SL_FULL) full |= 1ull << i;
        if (k->state == SL_FULL && !k->tagged && !k->plain && !(s_told >> i & 1)) waiting = true;
        const uint32_t w[2] = {v->bay[i / 2].id, (uint32_t)k->state | (uint32_t)k->off << 4 | (uint32_t)k->taught << 5 | (uint32_t)told_left(k) << 8 | (told_left(k) ? (uint32_t)k->record << 16 : 0)};
        for (int b = 0; b < 8; b++) h = (h ^ ((const uint8_t *)w)[b]) * 16777619u;
        for (const char *c = k->at; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
        for (const char *c = k->state == SL_FULL && k->tagged ? k->uid : ""; *c; c++) h = (h ^ (uint8_t)*c) * 16777619u;
    }
    int64_t now = esp_timer_get_time();
    if (again) ever = false;
    if (h != seen) { seen = h; since = now; }
    if (!v->present || !v->bays || (ever && h == sent) || now - since < (ever && (!waiting || s_told & ~full) ? SLOTS_LEFT_US : SLOTS_STILL_US)) { free(v); return NULL; }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "v", 1);
    cJSON *a = cJSON_AddArrayToObject(o, "slots");
    for (int i = 0; i < v->bays * 2; i++) {
        const shelf_slot_t *k = &v->slot[i];
        if (k->off) continue;
        char id[12];
        snprintf(id, sizeof(id), "%08lx", (unsigned long)v->bay[i / 2].id);
        cJSON *s = cJSON_CreateObject();
        cJSON_AddItemToArray(a, s);
        cJSON_AddStringToObject(s, "board", id);
        cJSON_AddNumberToObject(s, "side", i % 2);
        cJSON_AddStringToObject(s, "state", !v->power || k->state == SL_OFFLINE ? "unknown" : k->state == SL_FULL ? "full" : "empty");
        if (v->power && k->state == SL_FULL && k->tagged) cJSON_AddStringToObject(s, "uid", k->uid);
        if (k->taught) cJSON_AddTrueToObject(s, "taught");
        if (v->power && told_left(k)) cJSON_AddNumberToObject(s, "left", told_left(k));
    }
    free(v);
    char *j = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (j) { sent = h; ever = true; s_told = full; }
    return j;
}

// For fiq/d/<hw>/shelf/put-away: a spool that was put away is in its slot. One with no tag, nuvoxel.com could
// not know of otherwise. Only once it was told that the slot is full: it goes by that.
char *shelf_put_json(void)
{
    static uint16_t told;
    shelf_view_t *v = view();
    if (!v) return NULL;
    char *j = NULL;
    const int at = v->put.done_slot - 1;
    if (v->put.count != told && (at < 0 || at >= v->bays * 2 || v->slot[at].state == SL_EMPTY)) told = v->put.count;      // taken out again
    if (v->put.count != told && (s_told >> at & 1)) {
        char id[12];
        cJSON *o = cJSON_CreateObject();
        snprintf(id, sizeof(id), "%08lx", (unsigned long)v->bay[at / 2].id);
        cJSON_AddNumberToObject(o, "v", 1);
        cJSON_AddStringToObject(o, "item", v->put.done);
        cJSON_AddStringToObject(o, "board", id);
        cJSON_AddNumberToObject(o, "side", at % 2);
        j = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        if (j) told = v->put.count;
    }
    free(v);
    return j;
}

static void caps_tick(void *arg)
{
    static uint32_t seen, was;
    (void)arg;
    if (shelf_version() == seen) return;
    shelf_view_t *v = view();
    if (!v) return;
    seen = v->version;
    uint32_t now = caps_of(v).sum;
    if (was && now != was) fiq_report_caps_changed();
    was = now;
    free(v);
}

void shelf_api_start(void)
{
    const esp_timer_create_args_t ta = {.callback = caps_tick, .name = "shelf_caps"};
    esp_timer_handle_t t;
    if (esp_timer_create(&ta, &t) == ESP_OK) esp_timer_start_periodic(t, 5000000);
    const esp_console_cmd_t c = {.command = "shelf", .help = "the bays and slots; \"shelf help\" for what it can do", .func = cmd_shelf};
    esp_console_cmd_register(&c);
}

// See tag_link.h.
#include "tag_link.h"
#include <stdio.h>
#include <string.h>

const char LK_CHANGING_ID[] = "This tag changes its ID, so it can't be used";

const char *lk_state_word(lk_state_t s)
{
    static const char *const w[] = {"idle", "looking", "choose", "saving", "on_other", "sure", "other_side", "done", "failed"};
    return (unsigned)s < sizeof(w) / sizeof(w[0]) ? w[s] : "";
}

static void to(lk_t *l, lk_state_t s, uint32_t now)
{
    l->v.state = s;
    l->since = now;
    l->away = 0;
    l->version++;
}
static void begin(lk_t *l, int slot, const char *uid)
{
    uint32_t seq = l->seq + 1, version = l->version;
    memset(l, 0, sizeof(*l));
    l->seq = seq;                                            // an answer to what was asked before is not for this
    l->version = version;
    l->v.slot = slot;
    text_copy(l->v.uid, sizeof(l->v.uid), uid);
}
static void ask(lk_t *l, int what, const char *item, bool move)
{
    memset(&l->act, 0, sizeof(l->act));
    l->act.what = what;
    l->act.seq = ++l->seq;
    l->act.move = move;
    text_copy(l->act.uid, sizeof(l->act.uid), l->v.uid);
    text_copy(l->act.item, sizeof(l->act.item), item);
}
static void link_it(lk_t *l, bool move, uint32_t now) { ask(l, LKA_LINK, l->v.item.id, move); to(l, LK_LINKING, now); }
static void end(lk_t *l, uint32_t now) { l->act.what = LKA_NONE; l->seq++; to(l, LK_IDLE, now); }
static void turn(lk_t *l, uint32_t now) { l->v.second = true; l->until = now + LK_SIDE_MS; to(l, LK_SIDE, now); }
static void failed(lk_t *l, const char *why, uint32_t now) { l->act.what = LKA_NONE; text_copy(l->v.why, sizeof(l->v.why), why); to(l, LK_FAILED, now); }

void lk_offer(lk_t *l, int slot, const char *uid, uint32_t now) { begin(l, slot, uid); ask(l, LKA_CHOICES, "", false); to(l, LK_ASKING, now); }
void lk_link(lk_t *l, int slot, const char *uid, const char *item, bool move, uint32_t now)
{
    begin(l, slot, uid);
    text_copy(l->v.item.id, sizeof(l->v.item.id), item);
    link_it(l, move, now);
}
void lk_side(lk_t *l, int slot, const char *uid, const spool_item_t *item, uint32_t now)
{
    begin(l, slot, uid);
    l->v.item = *item;
    text_copy(l->first, sizeof(l->first), uid);
    turn(l, now);
}
void lk_fail(lk_t *l, int slot, const char *why, uint32_t now) { begin(l, slot, ""); failed(l, why, now); }
void lk_slot(lk_t *l, int slot) { if (l->v.slot != slot) { l->v.slot = slot; l->version++; } }

void lk_pick(lk_t *l, const char *item, uint32_t now)
{
    if (l->v.state != LK_CHOICES) return;                    // another tag came since
    for (int i = 0; i < l->v.page.n; i++) if (!strcmp(l->v.page.item[i].id, item)) {
        l->v.item = l->v.page.item[i];
        l->v.busy = false;
        l->v.why[0] = 0;
        link_it(l, false, now);
        return;
    }
}
static void look(lk_t *l, const char *brand, const char *color, int from, uint32_t now)
{
    if (l->v.state != LK_CHOICES || !l->v.page.paged || l->v.busy || from < 0 || from > UINT16_MAX) return;
    ask(l, LKA_CHOICES, "", false);
    text_copy(l->act.brand, sizeof(l->act.brand), brand);
    text_copy(l->act.color, sizeof(l->act.color), color);
    l->act.from = (uint16_t)from;
    l->v.busy = true;
    l->v.why[0] = 0;
    l->since = now;
    l->version++;
}
void lk_brand(lk_t *l, const char *key, uint32_t now) { if (!key[0] || item_id_ok(key)) look(l, key, l->v.page.color, 0, now); }
void lk_color(lk_t *l, const char *key, uint32_t now) { if (!key[0] || item_id_ok(key)) look(l, l->v.page.brand, key, 0, now); }
void lk_page(lk_t *l, int from, uint32_t now) { look(l, l->v.page.brand, l->v.page.color, from, now); }
static void not_looked(lk_t *l, uint32_t now)                // the list stays as it was
{
    l->v.busy = false;
    text_copy(l->v.why, sizeof(l->v.why), "nuvoxel.com did not answer. Try again");
    l->since = now;
    l->version++;
}
void lk_yes(lk_t *l, uint32_t now)
{
    if (l->v.state == LK_ON_OTHER) link_it(l, true, now);
    else if (l->v.state == LK_SURE) link_it(l, false, now);
}
void lk_no(lk_t *l, uint32_t now)
{
    if (l->v.second && (l->v.state == LK_ON_OTHER || l->v.state == LK_SURE)) {    // not this one: wait for the right one
        text_copy(l->skip, sizeof(l->skip), l->v.uid);
        l->v.why[0] = 0;
        turn(l, now);
    } else if (l->v.state != LK_IDLE) end(l, now);
}

void lk_answer(lk_t *l, const lk_answer_t *a, uint32_t now)
{
    if (a->to.seq != l->seq) return;
    if (a->to.what == LKA_CHOICES && (l->v.state == LK_ASKING || (l->v.state == LK_CHOICES && l->v.busy))) {
        if (a->said != LA_OK && l->v.busy) { not_looked(l, now); return; }
        if (a->said != LA_OK) { failed(l, a->said == LA_NOT_YET ? "nuvoxel.com cannot do this yet" : a->said == LA_CHANGING ? LK_CHANGING_ID : "nuvoxel.com did not answer. Try again", now); return; }
        l->v.page = a->page;
        text_copy(l->v.page.brand, sizeof(l->v.page.brand), a->to.brand);
        text_copy(l->v.page.color, sizeof(l->v.page.color), a->to.color);
        l->v.busy = false;
        to(l, LK_CHOICES, now);
        return;
    }
    if (a->to.what != LKA_LINK || l->v.state != LK_LINKING) return;
    switch (a->said) {
    case LA_OK:
        if (!a->to.item[0]) { end(l, now); return; }         // taken off
        if (a->has_item) l->v.item = a->item;
        l->v.why[0] = 0;
        if (l->v.second) { to(l, LK_DONE, now); return; }
        text_copy(l->first, sizeof(l->first), l->v.uid);
        turn(l, now);
        return;
    case LA_ON_OTHER:
        l->v.other = a->item;
        to(l, LK_ON_OTHER, now);
        return;
    case LA_CHANGING: failed(l, LK_CHANGING_ID, now); return;
    case LA_NO_ITEM: failed(l, "That spool is not on nuvoxel.com any more", now); return;
    case LA_NOT_YET: failed(l, "nuvoxel.com cannot do this yet", now); return;
    case LA_NO_ANSWER: failed(l, "nuvoxel.com did not answer. Try again", now); return;
    }
}

static bool past(uint32_t t, uint32_t now) { return (int32_t)(now - t) >= 0; }

// The other side's tag, once it is read.
static void look_at_side(lk_t *l, const lk_see_t *see, uint32_t now)
{
    bool wait = false;
    for (int i = 0; i < see->n; i++) {
        const lk_tag_t *t = &see->tag[i];
        if (!strcmp(t->uid, l->first) || !strcmp(t->uid, l->skip)) continue;
        if (!t->known) { wait = true; continue; }
        if (t->twice) continue;
        if (t->use == TU_LINKED && !strcmp(t->is.id, l->v.item.id)) {
            text_copy(l->v.uid, sizeof(l->v.uid), t->uid);
            to(l, LK_DONE, now);
            return;
        }
        if (t->use == TU_CHANGING) {
            text_copy(l->skip, sizeof(l->skip), t->uid);
            text_copy(l->v.why, sizeof(l->v.why), LK_CHANGING_ID);
            l->until = now + LK_SIDE_MS;
            l->version++;
            continue;
        }
        if (t->use != TU_FREE && !(t->use == TU_LINKED && t->is.id[0])) continue;
        text_copy(l->v.uid, sizeof(l->v.uid), t->uid);
        l->v.why[0] = 0;
        l->v.other = t->is;
        if (t->use == TU_LINKED) to(l, LK_ON_OTHER, now);
        else if (!text_fits(t->is.brand, l->v.item.brand) || !text_fits(t->is.material, l->v.item.material)) to(l, LK_SURE, now);
        else link_it(l, false, now);
        return;
    }
    if (past(l->until + (wait ? LK_LATE_MS : 0), now)) end(l, now);
}

void lk_tick(lk_t *l, const lk_see_t *see, uint32_t now)
{
    uint32_t age = now - l->since;
    switch (l->v.state) {
    case LK_IDLE: return;
    case LK_LINKING: if (age > LK_WAIT_MS) { l->seq++; failed(l, "nuvoxel.com did not answer. Try again", now); } return;
    case LK_DONE: if (age > LK_DONE_MS) end(l, now); return;
    case LK_FAILED: if (age > LK_SAID_MS) end(l, now); return;
    default: break;
    }
    // Lifted out to be turned around, the slot is empty for a moment.
    if (see->here) l->away = 0;
    else if (!l->away) l->away = now | 1;
    else if (now - l->away > LK_AWAY_MS) { end(l, now); return; }
    if (l->v.state == LK_SIDE) { if (see->here) look_at_side(l, see, now); else if (past(l->until + LK_LATE_MS, now)) end(l, now); return; }
    if (l->v.busy && age > LK_WAIT_MS) { l->seq++; not_looked(l, now); return; }
    if (age > (l->v.state == LK_ASKING ? LK_WAIT_MS : LK_IDLE_MS)) { end(l, now); return; }
    if (l->v.second || !see->here) return;
    // Still about the tag that is in the slot?
    if (see->clash) { failed(l, "Tags of two spools are read here. Move one of them, and try again", now); return; }
    if (!see->in.uid[0] || !strcmp(see->in.uid, l->v.uid) || !see->in.known) return;
    if (see->in.use == TU_FREE) lk_offer(l, l->v.slot, see->in.uid, now);
    else end(l, now);
}

bool lk_next(lk_t *l, lk_act_t *out)
{
    if (l->act.what == LKA_NONE) return false;
    *out = l->act;
    l->act.what = LKA_NONE;
    return true;
}

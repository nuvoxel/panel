// See slot_map.h.
#include "slot_map.h"
#include <string.h>

static sm_tag_t *find(slot_map_t *m, const uint8_t *uid, uint8_t len)
{
    for (int i = 0; i < SM_TAGS; i++)
        if (m->tag[i].used && m->tag[i].len == len && !memcmp(m->tag[i].uid, uid, len)) return &m->tag[i];
    return NULL;
}

static sm_tag_t *holder(slot_map_t *m, int slot, bool present_only)
{
    for (int i = 0; i < SM_TAGS; i++) {
        sm_tag_t *t = &m->tag[i];
        if (t->used && t->slot == slot && (t->present || !present_only)) return t;
    }
    return NULL;
}

void sm_init(slot_map_t *m) { memset(m, 0, sizeof(*m)); }

void sm_remember(slot_map_t *m, int slot, const uint8_t *uid, uint8_t len)
{
    if (slot < 0 || slot > 1 || len > 8) return;
    memcpy(m->was[slot], uid, len);
    m->was_len[slot] = len;
}

static bool recent(const slot_map_t *m, int s, uint32_t now)
{
    return m->filled[s] && now - m->filled[s] <= SM_FILL_MS;
}

static int choose(slot_map_t *m, const sm_tag_t *t, uint32_t now)
{
    bool fit[2];
    for (int s = 0; s < 2; s++) fit[s] = m->occ[s] && !holder(m, s, false);
    if (!m->known[0] || !m->known[1]) return -1;          // wait to hear about both slots
    if (!fit[0] && !fit[1]) {
        // Both have a tag, or are empty. The one full slot's may only be silent: this one is passing by, unless it stays.
        if (m->occ[0] == m->occ[1]) return -1;
        int s = m->occ[0] ? 0 : 1;
        return !holder(m, s, true) && now - t->seen >= SM_QUIET_MS ? s : -1;
    }
    if (fit[0] != fit[1]) return fit[0] ? 0 : 1;
    // Both are full and free. A slot filled while we watched beats what was there before.
    bool r0 = recent(m, 0, now), r1 = recent(m, 1, now);
    if (r0 != r1) return r0 ? 0 : 1;
    if (!r0)
        for (int s = 0; s < 2; s++)
            if (m->was_len[s] == t->len && !memcmp(m->was[s], t->uid, t->len)) return s;
    return -1;
}

static bool place(slot_map_t *m, uint32_t now)
{
    bool changed = false;
    for (bool again = true; again;) {                      // placing one can decide the other
        again = false;
        for (int i = 0; i < SM_TAGS; i++) {
            sm_tag_t *t = &m->tag[i];
            if (!t->used || !t->present || t->slot >= 0) continue;
            int s = choose(m, t, now);
            if (s < 0) continue;
            // With one slot left and two tags unplaced, "the only slot left" says nothing.
            int waiting = 0;
            for (int k = 0; k < SM_TAGS; k++) waiting += m->tag[k].used && m->tag[k].present && m->tag[k].slot < 0;
            bool was = m->was_len[s] == t->len && !memcmp(m->was[s], t->uid, t->len);
            int full = m->occ[0] + m->occ[1];
            if (waiting > 1 && full > 1 && !was && !recent(m, s, now)) continue;
            // One was just taken out. If this tag was here before that, it may be the one that
            // left: wait and see whether it still answers, or another one went.
            uint32_t gone = m->emptied[1 - s];
            bool before = (int32_t)(t->seen - gone) < 0 && !(m->left && (int32_t)(m->left - gone) >= 0);
            if ((waiting > 1 || before) && full == 1 && !was && gone && now - gone < SM_WRONG_MS) continue;
            // The slot was full long before this tag came: it may be on a spool on its way to the
            // other slot. Not so just after the start, when everything is new.
            if (!was && !recent(m, s, now) && t->seen - m->began > SM_FILL_MS && now - t->seen < SM_PASS_MS) continue;
            sm_tag_t *old = holder(m, s, false);           // one that stopped answering
            if (old) memset(old, 0, sizeof(*old));
            if (was && !m->filled[s]) t->kept = true;
            t->slot = (int8_t)s;
            memcpy(m->was[s], t->uid, 8);
            m->was_len[s] = t->len;
            changed = again = true;
        }
    }
    return changed;
}

// The slot just filled and nothing in the bay answers that could be in it: the tag that rolled past is.
static void rolled_in(slot_map_t *m, int slot, uint32_t now)
{
    if (!m->roll_len || now - m->roll_at > SM_ROLL_MS || holder(m, slot, false) || sm_unplaced(m)) return;
    for (int i = 0; i < SM_TAGS; i++) {
        if (m->tag[i].used) continue;
        m->tag[i] = (sm_tag_t){.used = true, .len = m->roll_len, .slot = (int8_t)slot, .seen = now};
        memcpy(m->tag[i].uid, m->roll, 8);
        memcpy(m->was[slot], m->roll, 8);
        m->was_len[slot] = m->roll_len;
        break;
    }
    m->roll_len = 0;
}

bool sm_slot(slot_map_t *m, int slot, bool occupied, uint32_t now)
{
    if (slot < 0 || slot > 1) return false;
    if (m->known[slot] && m->occ[slot] == occupied) return false;
    bool first = !m->known[slot];
    m->known[slot] = true;
    m->occ[slot] = occupied;
    if (first && m->known[1 - slot]) m->began = now;
    if (occupied) {
        m->filled[slot] = first ? 0 : now;
        // Not said again until it answers: after a restart a silent one is still the one it was.
        if (first && m->was_len[slot] && !find(m, m->was[slot], m->was_len[slot]))
            for (int i = 0; i < SM_TAGS; i++) {
                if (m->tag[i].used) continue;
                m->tag[i] = (sm_tag_t){.used = true, .kept = true, .len = m->was_len[slot], .slot = (int8_t)slot, .seen = now};
                memcpy(m->tag[i].uid, m->was[slot], 8);
                break;
            }
        // A tag that turned up just before this slot filled, in the other that was full already: it was on its way here.
        sm_tag_t *t = holder(m, 1 - slot, true);
        if (!first && t && now - t->seen < SM_PASS_MS && (int32_t)(t->seen - m->filled[1 - slot]) > SM_PASS_MS) {
            m->was_len[1 - slot] = 0;
            t->slot = (int8_t)slot;
            memcpy(m->was[slot], t->uid, 8);
            m->was_len[slot] = t->len;
        }
        if (!first) rolled_in(m, slot, now);
    }
    else {
        m->emptied[slot] = now;
        m->filled[slot] = 0;
        m->was_len[slot] = 0;                              // whatever comes next is another spool
        sm_tag_t *t = holder(m, slot, false);
        if (t && !t->present) memset(t, 0, sizeof(*t));
    }
    place(m, now);
    return true;
}

bool sm_tag(slot_map_t *m, const uint8_t *uid, uint8_t len, uint32_t now)
{
    if (len == 0 || len > 8) return false;
    sm_tag_t *t = find(m, uid, len);
    if (m->roll_len == len && !memcmp(m->roll, uid, len)) m->roll_len = 0;
    if (t) {
        if (t->present) return false;
        t->present = true;                                 // it stopped answering for a while
    } else {
        for (int i = 0; i < SM_TAGS && !t; i++) if (!m->tag[i].used) t = &m->tag[i];
        for (int i = 0; i < SM_TAGS && !t; i++) if (!m->tag[i].present) t = &m->tag[i];
        if (!t) return false;
        memset(t, 0, sizeof(*t));
        t->used = t->present = true;
        t->len = len;
        memcpy(t->uid, uid, len);
        t->slot = -1;
        t->seen = now;
    }
    place(m, now);
    return true;
}

bool sm_gone(slot_map_t *m, const uint8_t *uid, uint8_t len, uint32_t now)
{
    sm_tag_t *t = find(m, uid, len);
    if (!t || !t->present) return false;
    t->present = false;
    // Its slot is still full: the spool is there and the tag is only hard to read.
    if (t->slot >= 0 && m->occ[t->slot]) return false;
    if (t->slot < 0) {
        m->left = now;
        // Not when a slot emptied meanwhile: then it was on its way out.
        bool out = false;
        for (int s = 0; s < 2; s++) out |= m->emptied[s] && (int32_t)(m->emptied[s] - t->seen) >= 0;
        if (!out) { memcpy(m->roll, t->uid, 8); m->roll_len = t->len; m->roll_at = now; }
    }
    memset(t, 0, sizeof(*t));
    place(m, now);
    return true;
}

void sm_drop(slot_map_t *m, const uint8_t *uid, uint8_t len, uint32_t now)
{
    sm_tag_t *t = find(m, uid, len);
    if (t) memset(t, 0, sizeof(*t));
    if (m->roll_len == len && !memcmp(m->roll, uid, len)) m->roll_len = 0;
    for (int s = 0; s < 2; s++) if (m->was_len[s] == len && !memcmp(m->was[s], uid, len)) m->was_len[s] = 0;
    place(m, now);
}

bool sm_tick(slot_map_t *m, uint32_t now)
{
    bool changed = false;
    for (int i = 0; i < SM_TAGS; i++) {
        sm_tag_t *t = &m->tag[i];
        if (!t->used || !t->present || t->slot < 0 || m->occ[t->slot]) continue;
        if (now - m->emptied[t->slot] < SM_WRONG_MS) continue;
        // Its slot is empty and it still answers: it was in the other one all along.
        m->was_len[t->slot] = 0;
        t->slot = -1;
        changed = true;
    }
    return place(m, now) || changed;
}

const sm_tag_t *sm_in(const slot_map_t *m, int slot)
{
    if (!m->occ[slot]) return NULL;
    return holder((slot_map_t *)m, slot, false);
}

const sm_tag_t *sm_unplaced(const slot_map_t *m)
{
    for (int i = 0; i < SM_TAGS; i++)
        if (m->tag[i].used && m->tag[i].present && m->tag[i].slot < 0) return &m->tag[i];
    return NULL;
}

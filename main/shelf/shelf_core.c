// See shelf.h. Everything here runs on one task; others see copies (shelf_view) and ask
// through a queue (shelf_do).
#include "shelf.h"
#include "rack_layout.h"
#include "slot_light.h"
#include "slot_map.h"
#include "slot_sense.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "shelf";
extern const uint8_t BAY_IMAGE[] asm("_binary_bay_bin_start"), BAY_IMAGE_END[] asm("_binary_bay_bin_end");

// The boards this firmware carries the firmware of. Whenever the boards are counted, each that
// runs another version than the one here is given this one.
typedef struct { uint8_t type, fw; const char *name; const uint8_t *image, *end; } board_fw_t;
static const board_fw_t BOARDS[] = {
    {SP_TYPE_BAY, SP_BAY_FW, "bay", BAY_IMAGE, BAY_IMAGE_END},
};
static const board_fw_t *board_fw(uint8_t type)             // NULL: a board newer than this firmware
{
    for (size_t i = 0; i < sizeof(BOARDS) / sizeof(BOARDS[0]); i++) if (BOARDS[i].type == type) return &BOARDS[i];
    return NULL;
}
const char *shelf_board_name(uint8_t type) { const board_fw_t *b = board_fw(type); return b ? b->name : "unknown"; }

#define OFFLINE_MS   8000            // a card says how it is every second; reading a tag can hold it up
#define MISMATCH_MS  25000
#define POOR_MAX     5               // reads without the parts that name a spool, before it is sent as it is
#define POOR_MS      3000            // between those
#define UNREAD_MS    60000           // seen this long ago and still not read: the message was lost
#define RETRY_MS     30000
#define COLOR_MS     15000           // a card reading a tag gets to its color sensor late
#define UNTAGGED_MS  30000           // full this long with no tag read: it has none
#define ECHO_MS      30000           // nuvoxel.com says so soon after we linked a tag that its link changed: it is our own
#define BY_ID_MS     3000            // silent this long in its slot without having been read: its id has to do
#define STRAY_MS     5000            // a tag in no slot answers this long: it is not only carried past
#define SATURATED    262000          // the sensor counts to 18 bits
// What an empty slot returns of its own light (slot_light.h): EMPTY_TAKES readings that agree.
#define LEFT_MOVED   120             // thousandths of a step, 8 mm: it was moved, not read a little differently
#define EMPTY_MS     120000          // empty this long first
#define EMPTY_TAKES  3
#define EMPTY_GAP_MS 10000           // between them
#define EMPTY_SURE_MS 5000           // still empty this long after the last: nobody was reaching in
#define EMPTY_AGAIN_MS (24 * 3600 * 1000)
#define EMPTY_START_MS (6 * 3600 * 1000)    // after a restart, when it is known from before
#define EMPTY_RETRY_MS (30 * 60 * 1000)     // they did not agree, or the sensor did not answer
#define EMPTY_SAME   30              // counts: not another reading than the one kept
#define FLASH_GAP_MS 3000            // between two white lights nobody asked for, in the whole shelf

// A tag we have met. Kept after its spool leaves, so that moving a spool from one slot to
// another, or a restart, is not reported to nuvoxel.com as a new scan.
#define TAGS 96
typedef struct {
    bool     used, asked, done;
    bool     read;                   // its data came, or the board gave up on it; until then only its id is known
    sp_tag_t t;
    uint8_t *data;                   // until nuvoxel.com has it
    int      n;
    char     name[48], material[20];
    spool_info_t info;
    bool     has_color;
    uint8_t  r, g, b;
    uint32_t seen, retry;
    uint8_t  poor;                                // reads that missed what names it
    uint8_t  use;                                 // tag_use_t
    char     item[40];                            // the owner's spool it is on
    bool     again;                               // known, and to be looked up once more
    bool     by_id;                               // asked about with its id alone: it was gone before it was read
    bool     stale;                               // what was asked no longer counts: its link changed since
    uint32_t linked;                              // when we linked it, 0 not since the start
    bool     has_left;                            // nuvoxel.com has an amount on record. It says so when that changes (shelf_tags_changed),
    uint8_t  left;                                // so it stays through a move and a restart. Percent
    uint16_t core, net, full;                     // spool_item_t
    bool     presumed, measured;                  // spool_item_t
} tag_t;

typedef struct {
    uint32_t id, heard, mismatch;
    uint8_t  node, fw, type;                      // type: SP_TYPE_*
    bool     online, resend, missed;
    bool     off[2];
    char     label[2][16];
    sp_state_t st;
    bool     have_st;
    slot_map_t map;
    tag_uid_t side[SM_TAGS];                      // tags on the other side of a spool whose own is in a slot
    int      sides;
    ss_cal_t cal[2];                              // what its slots were taught, as it says
    // Per slot. All but white and empty is about the spool in it now, and forgotten when it leaves.
    uint32_t light[2][4], white[2][3];            // white[s][0] 0: not taught
    uint32_t dark[2][4];
    uint8_t  raw[2][3];
    bool     counted, signaled;
    uint16_t nfc[SP_NFC_COUNTS], signals;
    uint8_t  signal[SP_SIGNAL_LEN];
    bool     measured[2], plain[2], plain_asked[2];
    uint8_t  plain_rgb[2][4];                     // [3]: it has a color
    uint32_t color_asked[2], white_asked[2], since[2], plain_retry[2];
    left_sense_t left[2];
    bool     finely[2];
    int16_t  reading[2];                          // SP_MSG_LEFT, smoothed
    int8_t   about[2];                            // the percent shown for it, 0 none yet
    uint32_t about_at[2];                         // since when it is that one
    left_cal_t gauge[2];                          // of the slot, and kept
    uint32_t empty[2][4];                         // what it returns with nothing in it. [s][1] 0: not known
    uint32_t take[2][EMPTY_TAKES][4], take_at[2]; // being measured
    uint32_t empty_asked[2], empty_next[2];       // empty_next: not before, 0 any time
    uint8_t  takes[2];
} card_t;

// What is kept of a card's slots across a restart (NVS, by the card's own id).
typedef struct { uint8_t len, uid[8]; char name[48], material[20]; uint8_t has_color, r, g, b, plain, looked_up; } kept_slot_t;

// Beside it, under a key of its own, so that what older firmware kept still counts.
typedef struct { uint8_t len, uid[8]; spool_info_t info; } kept_info_t;

// The same, for the owner's spool a tag is on.
typedef struct { uint8_t len, uid[8], use; char item[40]; } kept_link_t;

// How much is left on it, which no older firmware kept. left: LEFT_UNKNOWN, none on record
// presumed: bit 0, and bit 1 for measured (spool_item_t), which older firmware kept as 0.
typedef struct { uint8_t len, uid[8], left, presumed; uint16_t core, net, full; } kept_left_t;
#define LEFT_UNKNOWN 255

// What the owner set for a card's slots.
typedef struct { char label[2][16]; uint8_t off[2]; } kept_set_t;

static tag_t       *s_tags;
static EXT_RAM_BSS_ATTR card_t s_card[BAYS_MAX];
static int          s_n, s_on_chain[2];
static sp_rx_t      s_rx[SP_NODES + 1];
static uint32_t     s_locate[SLOTS_MAX];          // until when
static put_t        s_put;                        // the spool being put away
static put_ask_t    s_put_what, *s_put_next;
static bool         s_put_new;                    // to start with the next picture
static uint16_t     s_put_count;
static char         s_put_done[40];
static uint8_t      s_put_done_slot;
static uint32_t     s_test_until;                 // SHELF_TEST, 0 off
static bool         s_test_tape;
static int          s_readers;                    // SHELF_READERS
static struct { int at; uint32_t sent, since; int done, late; bool open; } s_turn;
static bool         s_have, s_power, s_want_enum;     // s_have: there is a shelf
static uint32_t     s_enum_at, s_tried[16];
static int          s_tried_n;
static struct { bool got; uint8_t node, cmd, result, arg, fw; uint32_t id; } s_ack;

static SemaphoreHandle_t s_mx;
static shelf_view_t *s_view;
static QueueHandle_t s_cmds;
static nvs_handle_t  s_nvs;
static ss_cal_t      s_learned;                             // what slots nobody taught go by; kept, so that a new shelf starts with it too

// Spools with no tag that were lately taken out, by color: one that comes back is not new.
#define OUT_MAX 8
static struct { uint16_t part[3]; uint8_t rgb[4]; bool used; } s_out[OUT_MAX];
static int s_out_next;
typedef struct { uint8_t cmd; int16_t slot, arg; char text[40]; } ask_t;

// Putting a tag on a spool (tag_link.h), and the slot it is about.
static lk_t       *s_lk;
static lk_view_t  *s_lk_view;                     // what others see of it (s_mx)
static volatile uint32_t s_lk_version;
static struct { uint32_t board, began; uint8_t side; bool beside; } s_at;    // beside: the slot next to it was empty
static bool        s_links;                       // nuvoxel.com says whether tags are on a spool
static tag_uid_t  *s_changed;                     // said by nuvoxel.com and not taken yet (s_mx)
static int         s_changed_n;
#define CHANGED_MAX (TAG_UIDS_MAX * 4)
static bool        s_changed_all;                 // more than that

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000) | 1; }

static int s_across = RACK_ACROSS;
static uint8_t s_tape = 60;
static bool s_working;
static rack_map_t    s_rack, *s_rack_next;                // s_rack_next: said, and not taken yet (s_mx)
static rack_placed_t s_placed;
static const char *sn(int slot) { static char t[8]; return slot >= 1 && slot <= s_n * 2 && s_placed.at[slot - 1][0] ? s_placed.at[slot - 1] : slot_name(slot, s_across, t); }   // the shelf's task only
static void note(const char *fmt, ...)
{
    char b[96];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof(b), fmt, a);
    va_end(a);
    if (b[0]) ESP_LOGI(TAG, "%s", b);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_view->note, b, sizeof(s_view->note));
    s_view->version++;
    xSemaphoreGive(s_mx);
}

bool shelf_present(void) { return s_have; }
uint32_t shelf_version(void) { return s_view ? s_view->version : 0; }
void shelf_view(shelf_view_t *out)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = *s_view;
    xSemaphoreGive(s_mx);
}
bool shelf_do(shelf_cmd_t cmd, int slot, int arg)
{
    ask_t a = {.cmd = cmd, .slot = (int16_t)slot, .arg = (int16_t)arg};
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
bool shelf_empty_light(int slot, const uint32_t rgb[3])
{
    ask_t a = {.cmd = SHELF_EMPTY_LIGHT, .slot = (int16_t)slot};
    memcpy(a.text, rgb, 12);
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
bool shelf_gauge(int slot, int zero, int low)
{
    ask_t a = {.cmd = SHELF_GAUGE, .slot = (int16_t)slot};
    left_cal_t c = {(int16_t)zero, (int16_t)low};
    memcpy(a.text, &c, sizeof(c));
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
static uint8_t s_tof_seen[SP_TOF_LEN];
static int s_tof_n;
bool shelf_tof(int slot, int what, int reg, int value)
{
    ask_t a = {.cmd = SHELF_TOF, .slot = (int16_t)slot, .text = {(char)what, (char)reg, (char)value}};
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
int shelf_tof_seen(uint8_t *out)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = s_tof_n;
    memcpy(out, s_tof_seen, SP_TOF_LEN);
    xSemaphoreGive(s_mx);
    return n;
}
bool shelf_light(uint64_t slots, int seconds)
{
    ask_t a = {.cmd = SHELF_LIGHT, .arg = (int16_t)(seconds < 0 ? 0 : seconds > 240 ? 240 : seconds)};
    memcpy(a.text, &slots, sizeof(slots));
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
bool shelf_put(const put_ask_t *a)
{
    if (!s_cmds) return false;
    put_ask_t *n = NULL;
    if (a) {
        if (!(n = heap_caps_malloc(sizeof(*n), MALLOC_CAP_SPIRAM))) return false;
        memcpy(n, a, sizeof(*n));
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    put_ask_t *was = s_put_next;
    s_put_next = n;
    xSemaphoreGive(s_mx);
    free(was);
    ask_t q = {.cmd = SHELF_PUT};
    return xQueueSend(s_cmds, &q, 0) == pdTRUE;
}
bool shelf_blink_board(uint32_t board, int seconds)
{
    int slot = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < s_view->bays; i++) if (s_view->bay[i].id == board) slot = i * 2 + 1;
    xSemaphoreGive(s_mx);
    return slot && shelf_do(SHELF_BLINK, slot, seconds);
}
void shelf_set_rack(const rack_map_t *m)
{
    rack_map_t *n = heap_caps_malloc(sizeof(*n), MALLOC_CAP_SPIRAM);
    if (!n) return;
    memcpy(n, m, sizeof(*n));
    xSemaphoreTake(s_mx, portMAX_DELAY);
    rack_map_t *was = s_rack_next;
    s_rack_next = n;
    xSemaphoreGive(s_mx);
    free(was);
}
static void rack_load(void)
{
    size_t n = sizeof(s_rack);
    if (nvs_get_blob(s_nvs, "rack", &s_rack, &n) != ESP_OK || n != sizeof(s_rack)) memset(&s_rack, 0, sizeof(s_rack));
}
static void rack_take(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    rack_map_t *n = s_rack_next;
    s_rack_next = NULL;
    xSemaphoreGive(s_mx);
    if (!n) return;
    if (memcmp(n, &s_rack, sizeof(s_rack))) {              // said again at every connection
        memcpy(&s_rack, n, sizeof(s_rack));
        if (s_rack.cols) ESP_LOGI(TAG, "in the rack \"%s\", %d of its bays placed", s_rack.name, s_rack.n);
        else ESP_LOGI(TAG, "not in a rack");
        if (nvs_set_blob(s_nvs, "rack", &s_rack, sizeof(s_rack)) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) ESP_LOGW(TAG, "could not save the rack");
    }
    free(n);
}
bool shelf_name(int slot, const char *name)
{
    ask_t a = {.cmd = SHELF_NAME, .slot = (int16_t)slot};
    text_copy(a.text, sizeof(((card_t *)0)->label[0]), name);
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}

bool shelf_link(int slot, const char *item, bool move)
{
    ask_t a = {.cmd = SHELF_LINK, .slot = (int16_t)slot, .arg = move};
    if (!item_id_ok(item)) return false;
    text_copy(a.text, sizeof(a.text), item);
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
static bool ask_text(shelf_cmd_t cmd, const char *text)
{
    ask_t a = {.cmd = (uint8_t)cmd};
    text_copy(a.text, sizeof(a.text), text);
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
bool shelf_link_pick(const char *item) { return ask_text(SHELF_PICK, item); }
bool shelf_link_for(const char *key) { return ask_text(SHELF_FOR, key); }
static tag_test_t *s_test;                        // s_mx
bool shelf_tag_test(int slot, const char *uid, bool write)
{
    ask_t a = {.cmd = SHELF_TAG_TEST, .slot = (int16_t)slot, .arg = write};
    text_copy(a.text, sizeof(a.text), uid);
    return s_cmds && xQueueSend(s_cmds, &a, 0) == pdTRUE;
}
void shelf_tag_tested(tag_test_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!s_test) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = *s_test;
    xSemaphoreGive(s_mx);
}
bool shelf_link_brand(const char *key) { return ask_text(SHELF_BRAND, key); }
bool shelf_link_color(const char *key) { return ask_text(SHELF_HUE, key); }
uint32_t shelf_link_version(void) { return s_lk_version; }
void shelf_link_view(lk_view_t *out)
{
    if (!s_lk_view) { memset(out, 0, sizeof(*out)); return; }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = *s_lk_view;
    xSemaphoreGive(s_mx);
}
void shelf_tags_changed(const tag_uid_t *uid, int n)
{
    if (!s_changed) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    for (int i = 0; i < n; i++) {
        bool there = false;
        for (int k = 0; k < s_changed_n && !there; k++) there = !memcmp(&s_changed[k], &uid[i], sizeof(*uid));
        if (there) continue;
        if (s_changed_n == CHANGED_MAX) { s_changed_all = true; break; }
        s_changed[s_changed_n++] = uid[i];
    }
    xSemaphoreGive(s_mx);
}

// ── tags ─────────────────────────────────────────────────────────────────────
static tag_t *tag_find(const uint8_t *uid, uint8_t len)
{
    for (int i = 0; i < TAGS; i++)
        if (s_tags[i].used && s_tags[i].t.uid_len == len && !memcmp(s_tags[i].t.uid, uid, len)) return &s_tags[i];
    return NULL;
}
static bool tag_on_shelf(const tag_t *t)
{
    for (int i = 0; i < s_n; i++)
        for (int k = 0; k < SM_TAGS; k++) {
            const sm_tag_t *m = &s_card[i].map.tag[k];
            if (m->used && m->len == t->t.uid_len && !memcmp(m->uid, t->t.uid, m->len)) return true;
            if (k < s_card[i].sides && s_card[i].side[k].len == t->t.uid_len && !memcmp(s_card[i].side[k].b, t->t.uid, t->t.uid_len)) return true;
        }
    return false;
}
static tag_t *tag_add(const uint8_t *uid, uint8_t len)
{
    tag_t *t = tag_find(uid, len), *old = NULL;
    if (t) return t;
    for (int i = 0; i < TAGS && !t; i++) if (!s_tags[i].used) t = &s_tags[i];
    for (int i = 0; i < TAGS && !t; i++)
        if (!tag_on_shelf(&s_tags[i]) && (!old || (int32_t)(s_tags[i].seen - old->seen) < 0)) old = &s_tags[i];
    if (!t) t = old;
    if (!t) return NULL;
    free(t->data);
    memset(t, 0, sizeof(*t));
    t->used = true;
    t->t.uid_len = len;
    memcpy(t->t.uid, uid, len);
    return t;
}

// ── what is kept ─────────────────────────────────────────────────────────────
static void card_key(const card_t *c, char k[12]) { snprintf(k, 12, "c%08lx", (unsigned long)c->id); }
static void info_key(const card_t *c, char k[12]) { snprintf(k, 12, "i%08lx", (unsigned long)c->id); }
static void white_key(const card_t *c, char k[12]) { snprintf(k, 12, "w%08lx", (unsigned long)c->id); }

static void empty_key(const card_t *c, char k[12]) { snprintf(k, 12, "e%08lx", (unsigned long)c->id); }

static void link_key(const card_t *c, char k[12]) { snprintf(k, 12, "l%08lx", (unsigned long)c->id); }
static void left_key(const card_t *c, char k[12]) { snprintf(k, 12, "p%08lx", (unsigned long)c->id); }
static void gauge_key(const card_t *c, char k[12]) { snprintf(k, 12, "g%08lx", (unsigned long)c->id); }
static void set_key(const card_t *c, char k[12]) { snprintf(k, 12, "s%08lx", (unsigned long)c->id); }

static void card_load(card_t *c)
{
    kept_set_t set;
    size_t sn = sizeof(set);
    char sk[12];
    set_key(c, sk);
    if (nvs_get_blob(s_nvs, sk, &set, &sn) == ESP_OK && sn == sizeof(set))
        for (int s = 0; s < 2; s++) {
            strlcpy(c->label[s], set.label[s], sizeof(c->label[s]));
            c->off[s] = set.off[s];
        }
    kept_slot_t k[2];
    size_t n = sizeof(k);
    char key[12];
    card_key(c, key);
    sm_init(&c->map);
    size_t wn = sizeof(c->white);
    char wk[12];
    white_key(c, wk);
    if (nvs_get_blob(s_nvs, wk, c->white, &wn) != ESP_OK || wn != sizeof(c->white)) memset(c->white, 0, sizeof(c->white));
    size_t en = sizeof(c->empty);
    empty_key(c, wk);
    if (nvs_get_blob(s_nvs, wk, c->empty, &en) != ESP_OK || en != sizeof(c->empty)) memset(c->empty, 0, sizeof(c->empty));
    size_t gn = sizeof(c->gauge);
    gauge_key(c, wk);
    if (nvs_get_blob(s_nvs, wk, c->gauge, &gn) != ESP_OK || gn != sizeof(c->gauge)) memset(c->gauge, 0, sizeof(c->gauge));
    for (int s = 0; s < 2; s++) c->empty_next[s] = c->empty[s][1] ? (now_ms() + EMPTY_START_MS) | 1 : 0;
    if (nvs_get_blob(s_nvs, key, k, &n) != ESP_OK || n != sizeof(k)) return;
    kept_info_t f[2];
    size_t fn = sizeof(f);
    info_key(c, key);
    bool have_info = nvs_get_blob(s_nvs, key, f, &fn) == ESP_OK && fn == sizeof(f);
    kept_link_t l[2];
    size_t ln = sizeof(l);
    link_key(c, key);
    bool have_link = nvs_get_blob(s_nvs, key, l, &ln) == ESP_OK && ln == sizeof(l);      // not from older firmware
    kept_left_t p[2];
    size_t pn = sizeof(p);
    left_key(c, key);
    bool have_left = nvs_get_blob(s_nvs, key, p, &pn) == ESP_OK && pn == sizeof(p);
    for (int s = 0; s < 2; s++) {
        if (k[s].plain) {
            c->plain[s] = true;
            memcpy(c->plain_rgb[s], (uint8_t[4]){k[s].r, k[s].g, k[s].b, k[s].has_color}, 4);
            continue;
        }
        if (!k[s].len || k[s].len > 8) continue;
        sm_remember(&c->map, s, k[s].uid, k[s].len);
        bool on = have_link && l[s].len == k[s].len && !memcmp(l[s].uid, k[s].uid, l[s].len) && l[s].use <= TU_CHANGING;
        bool amount = have_left && p[s].len == k[s].len && !memcmp(p[s].uid, k[s].uid, p[s].len);
        tag_t *t = tag_add(k[s].uid, k[s].len);
        if (!t || t->done) continue;
        // Asked again: only which slot it was in is known, or it was read badly, or older firmware kept less of it. One
        // that is silent where it rests cannot say so itself, so its id has to do (only_id).
        if (!k[s].looked_up || (k[s].len == 4 && !have_info) || (!k[s].name[0] && !k[s].material[0]) || (on && l[s].use == TU_LINKED && !amount)) {
            t->seen = now_ms() - BY_ID_MS;
            continue;
        }
        t->done = true;
        t->seen = now_ms();
        memcpy(t->name, k[s].name, sizeof(t->name));
        memcpy(t->material, k[s].material, sizeof(t->material));
        if (have_info && f[s].len == k[s].len && !memcmp(f[s].uid, k[s].uid, f[s].len)) {
            t->info = f[s].info;
            t->info.color[sizeof(t->info.color) - 1] = t->info.brand[sizeof(t->info.brand) - 1] = t->info.code[sizeof(t->info.code) - 1] = t->info.made[sizeof(t->info.made) - 1] = 0;
        }
        t->name[sizeof(t->name) - 1] = t->material[sizeof(t->material) - 1] = 0;
        t->has_color = k[s].has_color; t->r = k[s].r; t->g = k[s].g; t->b = k[s].b;
        if (t->has_color) clear_color(t->info.color, &t->r, &t->g, &t->b);
        if (amount) {
            t->has_left = p[s].left <= 100;
            t->left = t->has_left ? p[s].left : 0;
            t->core = p[s].core;
            t->full = p[s].full;
            t->net = p[s].net;
            t->presumed = p[s].presumed & 1;
            t->measured = p[s].presumed >> 1 & 1;
        }
        if (on) {
            t->use = l[s].use;
            l[s].item[sizeof(l[s].item) - 1] = 0;
            text_copy(t->item, sizeof(t->item), l[s].item);
        }
    }
}

// Writes a record of a card's, if it is another one than is there.
static void keep(const char *key, const void *d, size_t size)
{
    uint8_t was[sizeof(kept_slot_t) * 2 + sizeof(kept_info_t) * 2];
    size_t n = sizeof(was);
    assert(size <= sizeof(was));
    bool there = nvs_get_blob(s_nvs, key, was, &n) == ESP_OK && n == size;
    if (!there) memset(was, 0, size);
    if (!memcmp(was, d, size)) return;                      // none, and nothing to say: the same
    if (nvs_set_blob(s_nvs, key, d, size) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) ESP_LOGW(TAG, "could not save %s", key);
}

static void card_save(const card_t *c)
{
    kept_slot_t k[2], was[2];
    kept_info_t f[2], fwas[2];
    kept_link_t l[2];
    kept_left_t p[2];
    memset(p, 0, sizeof(p));
    memset(l, 0, sizeof(l));
    memset(k, 0, sizeof(k));
    memset(f, 0, sizeof(f));
    for (int s = 0; s < 2; s++) {
        const sm_tag_t *m = sm_in(&c->map, s);
        const uint8_t *uid = m ? m->uid : c->map.was[s];
        uint8_t len = m ? m->len : c->map.was_len[s];
        if (!m && c->plain[s]) {
            const uint8_t *p = c->plain_rgb[s];
            k[s].plain = 1; k[s].r = p[0]; k[s].g = p[1]; k[s].b = p[2]; k[s].has_color = p[3];
            continue;
        }
        // Just started: its tag is not read yet, so what it was stays kept until the slot is empty.
        if (!m && c->map.known[s] && !c->map.occ[s]) continue;
        const tag_t *t = len ? tag_find(uid, len) : NULL;
        if (!len) continue;
        k[s].len = len;                                     // with or without nuvoxel.com: which slot it is in
        memcpy(k[s].uid, uid, len);
        if (!t || !t->done) continue;                       // not looked up yet: ask again after a restart
        k[s].looked_up = 1;
        f[s].len = len;
        memcpy(f[s].uid, uid, len);
        f[s].info = t->info;
        if (t->use) {
            l[s].len = len;
            memcpy(l[s].uid, uid, len);
            l[s].use = t->use;
            strlcpy(l[s].item, t->item, sizeof(l[s].item));
            p[s].len = len;
            memcpy(p[s].uid, uid, len);
            p[s].left = t->has_left ? t->left : LEFT_UNKNOWN;
            p[s].core = t->core;
            p[s].full = t->full;
            p[s].net = t->net;
            p[s].presumed = (uint8_t)(t->presumed | t->measured << 1);
        }
        strlcpy(k[s].name, t->name, sizeof(k[s].name));
        strlcpy(k[s].material, t->material, sizeof(k[s].material));
        k[s].has_color = t->has_color; k[s].r = t->r; k[s].g = t->g; k[s].b = t->b;
    }
    char key[12];
    link_key(c, key);
    keep(key, l, sizeof(l));
    left_key(c, key);
    keep(key, p, sizeof(p));
    size_t fn = sizeof(fwas);
    info_key(c, key);
    if (!(nvs_get_blob(s_nvs, key, fwas, &fn) == ESP_OK && fn == sizeof(fwas) && !memcmp(fwas, f, sizeof(f))) &&
        (nvs_set_blob(s_nvs, key, f, sizeof(f)) != ESP_OK || nvs_commit(s_nvs) != ESP_OK)) ESP_LOGW(TAG, "could not save card %08lx", (unsigned long)c->id);
    size_t n = sizeof(was);
    card_key(c, key);
    if (nvs_get_blob(s_nvs, key, was, &n) == ESP_OK && n == sizeof(was) && !memcmp(was, k, sizeof(k))) return;
    if (nvs_set_blob(s_nvs, key, k, sizeof(k)) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) ESP_LOGW(TAG, "could not save card %08lx", (unsigned long)c->id);
}

// ── a tag's link to a spool ──────────────────────────────────────────────────
static void read_again(tag_t *t, uint32_t now)              // its data is gone since nuvoxel.com had it
{
    t->read = false;
    t->retry = 0;
    t->poor = 0;
    t->seen = now - UNREAD_MS;                              // within a second
}
// How well a slot can claim the tag it holds: 2, it filled as the tag turned up (*far apart); 1, it had it before a restart.
#define CLAIM_MS 30000
static int claim(const card_t *c, int s, const sm_tag_t *m, uint32_t *far)
{
    uint32_t in = c->map.filled[s], d = m->seen > in ? m->seen - in : in - m->seen;
    *far = d;
    return in && d <= CLAIM_MS ? 2 : m->kept ? 1 : 0;
}
// It was there well before slot s of c was filled, and has not left since: it is not what came into s.
static bool settled(const sm_tag_t *m, const card_t *c, int s)
{
    uint32_t in = c->map.filled[s];
    return in && (m->kept || (int32_t)(in - m->seen) > CLAIM_MS);
}
// A tag can be heard two bays away (ISO 15693 above all), and is in one: another bay's claim to it is the better one.
static bool elsewhere(const card_t *c, const uint8_t *uid, uint8_t len)
{
    int mine = -1, at = -1;
    uint32_t far = 0, d;
    const sm_tag_t *held = NULL;
    for (int s = 0; s < 2; s++) { const sm_tag_t *m = sm_in(&c->map, s); if (m && m->len == len && !memcmp(m->uid, uid, len)) { held = m; at = s; mine = claim(c, s, m, &far); } }
    // Not in a slot here yet, and one was just filled.
    for (int s = 0; s < 2 && at < 0; s++) if (c->map.occ[s] && c->map.filled[s] && now_ms() - c->map.filled[s] <= CLAIM_MS && !sm_in(&c->map, s)) at = s;
    for (int i = 0; i < s_n * 2; i++) {
        const card_t *o = &s_card[i / 2];
        const sm_tag_t *m = o == c || !o->online || o->off[i % 2] ? NULL : sm_in(&o->map, i % 2);
        if (!m || m->len != len || memcmp(m->uid, uid, len)) continue;
        if (at >= 0 && settled(m, c, at)) return true;
        if (at >= 0 && !held) continue;                     // let it be placed, then compare
        if (held && settled(held, o, i % 2)) continue;
        int theirs = claim(o, i % 2, m, &d);
        if (theirs > mine || (theirs == 2 && mine == 2 && d + 1500 < far)) return true;
    }
    return false;
}
static bool map_tag(card_t *c, const uint8_t *uid, uint8_t len, uint32_t now)
{
    for (int i = 0; i < c->sides; i++) if (c->side[i].len == len && !memcmp(c->side[i].b, uid, len)) return false;
    if (c->sides < SM_TAGS && elsewhere(c, uid, len)) {
        sm_drop(&c->map, uid, len, now);
        tag_uid_t *u = &c->side[c->sides++];
        *u = (tag_uid_t){.len = len};
        memcpy(u->b, uid, len);
        return true;
    }
    return sm_tag(&c->map, uid, len, now);
}
static bool map_gone(card_t *c, const uint8_t *uid, uint8_t len, uint32_t now)
{
    for (int i = 0; i < c->sides; i++) if (c->side[i].len == len && !memcmp(c->side[i].b, uid, len)) { c->side[i] = c->side[--c->sides]; return false; }
    return sm_gone(&c->map, uid, len, now);
}
// A spool with a tag on each side can answer twice. The second is not a spool of its own that could be in
// either slot: it stands aside for as long as the first is in one.
static bool other_side_of(const card_t *c, const tag_t *t)
{
    if (!t || t->use != TU_LINKED || !t->item[0]) return false;
    for (int s = 0; s < 2; s++) {
        const sm_tag_t *m = sm_in(&c->map, s);
        const tag_t *o = m ? tag_find(m->uid, m->len) : NULL;
        if (o && o != t && o->use == TU_LINKED && !strcmp(o->item, t->item)) return true;
    }
    return false;
}
static void other_sides(card_t *c, uint32_t now)
{
    bool changed = false;
    for (int i = c->sides - 1; i >= 0; i--) {
        tag_uid_t u = c->side[i];
        if (other_side_of(c, tag_find(u.b, u.len)) || elsewhere(c, u.b, u.len)) continue;
        c->side[i] = c->side[--c->sides];
        changed |= sm_tag(&c->map, u.b, u.len, now);
    }
    for (int k = 0; k < SM_TAGS && c->sides < SM_TAGS; k++) {
        sm_tag_t m = c->map.tag[k];
        bool away = m.used && elsewhere(c, m.uid, m.len);
        if (!away && (!m.used || !m.present || m.slot >= 0 || !other_side_of(c, tag_find(m.uid, m.len)))) continue;
        if (away) { sm_drop(&c->map, m.uid, m.len, now); changed = true; }
        else changed |= sm_gone(&c->map, m.uid, m.len, now);
        if (!m.present) continue;
        tag_uid_t *u = &c->side[c->sides++];
        *u = (tag_uid_t){.len = m.len};
        memcpy(u->b, m.uid, m.len);
    }
    if (changed) card_save(c);
}

static void uid_text(const uint8_t *uid, int len, char out[17]) { out[0] = 0; for (int k = 0; k < len; k++) snprintf(out + k * 2, 3, "%02X", uid[k]); }
static bool uid_bytes(const char *s, tag_uid_t *u)
{
    size_t n = strlen(s);
    if (!n || n > 16 || n % 2) return false;
    *u = (tag_uid_t){.len = (uint8_t)(n / 2)};
    for (size_t i = 0; i < n / 2; i++) { unsigned v; if (sscanf(s + i * 2, "%2x", &v) != 1) return false; u->b[i] = (uint8_t)v; }
    return true;
}

static bool empty_slot(const card_t *c, int s) { return c->map.known[s] && !c->map.occ[s]; }
// The slot, not this one, that has the same tag in it now.
static bool in_two_slots(const card_t *c, int s, const uint8_t *uid, uint8_t len)
{
    for (int i = 0; i < s_n * 2; i++) {
        const card_t *o = &s_card[i / 2];
        if ((o == c && i % 2 == s) || !o->online || o->off[i % 2]) continue;
        const sm_tag_t *m = sm_in(&o->map, i % 2);
        if (m && m->present && m->len == len && !memcmp(m->uid, uid, len)) return true;
    }
    return false;
}
static tag_clash_t clash_in(const card_t *c, int s, uint32_t now)
{
    const sm_tag_t *m = sm_in(&c->map, s);
    const tag_t *t = m && m->present && c->online && !c->off[s] ? tag_find(m->uid, m->len) : NULL;
    if (!t) return CLASH_NONE;
    if (in_two_slots(c, s, m->uid, m->len)) return CLASH_TWO_SLOTS;
    if (!empty_slot(c, 1 - s)) return CLASH_NONE;           // another tag may be the other slot's
    for (int k = 0; k < SM_TAGS; k++) {
        const sm_tag_t *n = &c->map.tag[k];
        if (!n->used || !n->present || n->slot >= 0 || now - n->seen < STRAY_MS) continue;
        const tag_t *o = tag_find(n->uid, n->len);
        if (!o || !o->done || !t->done || o->use != t->use) continue;
        if (t->use == TU_LINKED ? t->item[0] && o->item[0] && strcmp(t->item, o->item) != 0
                                : t->use == TU_FREE && !(text_fits(t->info.brand, o->info.brand) && text_fits(t->material, o->material))) return CLASH_TWO_SPOOLS;
    }
    return CLASH_NONE;
}

static void tag_is(const tag_t *t, spool_item_t *i)
{
    *i = (spool_item_t){.has_color = t->has_color, .r = t->r, .g = t->g, .b = t->b, .percent = t->has_left ? (int8_t)t->left : -1, .core = t->core, .net = t->net, .full = t->full, .presumed = t->presumed, .measured = t->measured};
    text_copy(i->id, sizeof(i->id), t->item);
    text_copy(i->name, sizeof(i->name), t->name[0] ? t->name : t->material);
    text_copy(i->brand, sizeof(i->brand), t->info.brand);
    text_copy(i->material, sizeof(i->material), t->material);
    text_copy(i->color, sizeof(i->color), t->info.color);
}
static void tag_put_on(tag_t *t, const spool_item_t *i, uint32_t now)      // it is on this spool now
{
    item_info(i, t->material, &t->info);
    if (i->has_color || !text_fits(t->material, i->material)) { t->has_color = i->has_color; t->r = i->r; t->g = i->g; t->b = i->b; }
    text_copy(t->name, sizeof(t->name), i->name);
    text_copy(t->material, sizeof(t->material), i->material);
    text_copy(t->item, sizeof(t->item), i->id);
    t->use = TU_LINKED;
    t->has_left = i->percent >= 0;
    t->left = t->has_left ? (uint8_t)i->percent : 0;
    t->core = i->core;
    t->full = i->full;
    t->net = i->net;
    t->presumed = i->presumed;
    t->measured = i->measured;
    t->done = true;
    t->again = false;
    t->stale = t->asked;                                    // an answer on its way is from before
    t->linked = now;
}
static void tag_forget(tag_t *t, uint32_t now)
{
    if (t->done && t->linked && now - t->linked < ECHO_MS) t->again = true;    // go on showing it meanwhile
    else if (t->done && !tag_on_shelf(t)) { t->again = true; t->has_left = false; }    // used in a printer, say: shown as soon as it is back, its amount once that is known
    else {
        t->done = t->again = t->has_color = t->has_left = false;
        t->core = t->net = t->full = 0;
        memset(t->name, 0, sizeof(t->name));
        memset(t->material, 0, sizeof(t->material));
        memset(t->item, 0, sizeof(t->item));
        memset(&t->info, 0, sizeof(t->info));
        t->use = TU_NONE;
    }
    free(t->data);
    t->data = NULL;
    t->n = 0;
    t->stale = t->asked;
    read_again(t, now);
}
static void save_all(void) { for (int i = 0; i < s_n; i++) card_save(&s_card[i]); }

static void take_changed(void)
{
    static tag_uid_t *u;
    if (!s_changed_n && !s_changed_all) return;
    if (!u && !(u = heap_caps_malloc(sizeof(*u) * CHANGED_MAX, MALLOC_CAP_SPIRAM))) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int n = s_changed_n;
    bool all = s_changed_all;
    memcpy(u, s_changed, sizeof(u[0]) * (size_t)n);
    s_changed_n = 0;
    s_changed_all = false;
    xSemaphoreGive(s_mx);
    uint32_t now = now_ms();
    int known = 0;
    for (int i = 0; i < TAGS; i++) {
        tag_t *t = &s_tags[i];
        bool it = t->used && all;
        for (int k = 0; t->used && !it && k < n; k++) it = u[k].len == t->t.uid_len && !memcmp(u[k].b, t->t.uid, u[k].len);
        if (it) { tag_forget(t, now); known++; }
    }
    ESP_LOGI(TAG, "the links of %d tags changed, %d of them known here", n, known);
    if (known) save_all();
}

// ── writing on a tag ─────────────────────────────────────────────────────────
// One at a time. The board that hears the tag looks at it again itself, writes, and reads it back (tag_write.h).
#define WRITE_AGAIN_MS 1500                       // it did not say that it has it
#define WRITE_TRIES    4
#define WRITE_LATE_MS  (SP_WRITE_MS + 25000)
static struct { bool on, taken, test; uint32_t board, sent, began; int tries, n; uint8_t m[SP_DOWN_MAX]; } s_wr;
static bool cmd(uint8_t node, uint8_t c, const uint8_t *arg, int n);
static card_t *card_by_id(uint32_t id) { for (int i = 0; i < s_n; i++) if (s_card[i].id == id) return &s_card[i]; return NULL; }
static const char *chip_of(const tag_t *t)        // as nuvoxel.com calls those it has something to write on
{
    return !t ? "" : t->t.type == SP_TAG_ISO15693 ? "iso15693" : t->t.type == SP_TAG_NTAG ? "ntag" : "";
}
static void test_says(int step, const char *why)
{
    if (!s_test) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_test->step = step;
    text_copy(s_test->why, sizeof(s_test->why), why);
    xSemaphoreGive(s_mx);
}
static void write_done(int result, uint32_t now)
{
    char uid[17];
    if (!s_wr.on) return;
    s_wr.on = false;
    uid_text(s_wr.m + 1, s_wr.m[0], uid);
    ESP_LOGI(TAG, "tag %s: %s, result %d", uid, s_wr.test ? "test" : "written", result);
    if (s_wr.test) {
        static const char *const w[] = {"", "", "The board did not take that.", "The tag did not answer.", "There is something on the tag. Only a blank one is used.", "The tag is locked, or not on the factory's key.",
            "The tag is too small.", "Not a kind of tag this works with.", "The tag does not let itself be written.", "It stopped part way. Do it again to go on."};
        test_says(result == SP_W_OK ? TT_DONE : TT_FAILED, result == SP_W_OK ? "" : result < 0 || result > SP_W_PART ? "The board did not answer." : w[result]);
        return;
    }
    tag_t *t = tag_find(s_wr.m + 1, s_wr.m[0]);
    if (t && (result == SP_W_OK || result == SP_W_PART)) { t->again = t->done; if (t->asked) t->stale = true; else read_again(t, now); }      // nuvoxel.com is told what it says now
    lk_wrote(s_lk, uid, result, now);
}
static void write_send(uint32_t now)
{
    card_t *c = card_by_id(s_wr.board);
    s_wr.sent = now;
    s_wr.tries++;
    if (!c || !c->online) return;
    sp_tx_t t;
    uint8_t d[8];
    int n;
    sp_tx_begin(&t, SP_MSG_WRITE, s_wr.m, (uint16_t)s_wr.n);
    while ((n = sp_tx_next(&t, d)) > 0) if (!bus_send(SP_ID(SP_K_MSG_DOWN, c->node), d, n)) break;
}
// NULL, or why not.
static const char *write_start(const card_t *c, const tag_t *t, uint8_t flags, const tag_contents_t *w, uint32_t now)
{
    if (s_wr.on) return "A tag is being written already.";
    if (!c || !c->online || !t) return "The tag is not read now.";
    if (c->fw < SP_BAY_FW_WRITE) return "This board's firmware is too old for that.";
    sp_write_t h = {.uid_len = t->t.uid_len, .flags = flags, .first = w ? w->first : 0, .last = w ? w->last : 0};
    memcpy(h.uid, t->t.uid, 8);
    memset(&s_wr, 0, sizeof(s_wr));
    sp_write_pack(&h, s_wr.m);
    if (w) memcpy(s_wr.m + SP_WRITE_HDR, w->data, (size_t)w->len);
    s_wr.n = SP_WRITE_HDR + (w ? w->len : 0);
    s_wr.board = c->id;
    s_wr.began = now;
    s_wr.on = true;
    s_wr.test = flags & (SP_WRITE_PATTERN | SP_WRITE_DUMP);
    write_send(now);
    return NULL;
}
static void write_tick(uint32_t now)
{
    if (!s_wr.on) return;
    if (!s_wr.taken && now - s_wr.sent > WRITE_AGAIN_MS) { if (s_wr.tries < WRITE_TRIES) write_send(now); else write_done(-1, now); }
    else if (now - s_wr.began > WRITE_LATE_MS) write_done(-1, now);
}
// From the board that was asked, about the tag it was asked about.
static void wrote(const card_t *c, const uint8_t *d, int n, uint32_t now)
{
    if (!s_wr.on || n != SP_WROTE_LEN || c->id != s_wr.board || memcmp(d, s_wr.m, 9)) return;
    if (d[9] == SP_W_TAKEN) s_wr.taken = true; else write_done(d[9], now);
}
static void dumped(const card_t *c, const uint8_t *d, int n)
{
    sp_tag_t h;
    if (!s_wr.on || !s_wr.test || !s_test || c->id != s_wr.board || !sp_tag_unpack(d, (size_t)n, &h) || h.uid_len != s_wr.m[0] || memcmp(h.uid, s_wr.m + 1, h.uid_len)) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_test->t = h;
    s_test->n = n - SP_TAG_HDR;
    memcpy(s_test->data, d + SP_TAG_HDR, (size_t)s_test->n);
    xSemaphoreGive(s_mx);
}
static void tag_test(const ask_t *a, const card_t *c, int s)
{
    uint32_t now = now_ms();
    if (!s_test && !(s_test = heap_caps_calloc(1, sizeof(*s_test), MALLOC_CAP_SPIRAM))) return;
    if (s_wr.on && s_wr.test) return;
    const sm_tag_t *m = sm_in(&c->map, s);
    char uid[17] = "";
    if (m) uid_text(m->uid, m->len, uid);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    memset(s_test, 0, sizeof(*s_test));
    s_test->step = TT_RUNNING;
    s_test->write = a->arg;
    s_test->slot = a->slot;
    text_copy(s_test->uid, sizeof(s_test->uid), a->text);
    xSemaphoreGive(s_mx);
    const char *why = strcmp(uid, a->text) || !m->present ? "That tag is not in this slot." : write_start(c, tag_find(m->uid, m->len), a->arg ? SP_WRITE_PATTERN : SP_WRITE_DUMP, NULL, now);
    if (why) test_says(TT_FAILED, why);
}

static card_t *link_card(void) { for (int i = 0; i < s_n; i++) if (s_card[i].id == s_at.board) return &s_card[i]; return NULL; }
static void link_at(const card_t *c, int s)                  // what follows is about this slot
{
    s_at.board = c->id;
    s_at.side = (uint8_t)s;
    s_at.began = now_ms();
    s_at.beside = empty_slot(c, 1 - s) && !c->off[1 - s];
}
static bool heard_beside(const card_t *c, const sm_tag_t *m)      // another board hears it too, or has it in a slot
{
    for (int i = 0; i < s_n; i++) {
        const card_t *o = &s_card[i];
        if (o == c || !o->online) continue;
        for (int k = 0; k < SM_TAGS; k++) {
            const sm_tag_t *x = &o->map.tag[k];
            if (x->used && (x->present || x->slot >= 0) && x->len == m->len && !memcmp(x->uid, m->uid, m->len)) return true;
            if (k < o->sides && o->side[k].len == m->len && !memcmp(o->side[k].b, m->uid, m->len)) return true;
        }
    }
    return false;
}
// It can only be on the spool in slot s of c. A tag reaches several bays, so what the others did counts too.
static bool only_of(const card_t *c, int s, const sm_tag_t *m)
{
    uint32_t in = c->map.filled[s];
    #define NEAR(t) ((t) && ((t) > m->seen ? (t) - m->seen : m->seen - (t)) <= CLAIM_MS)
    if (!empty_slot(c, 1 - s) || c->off[1 - s] || m->kept || !NEAR(in) || heard_beside(c, m)) return false;
    for (int i = 0; i < s_n * 2; i++) {
        const card_t *o = &s_card[i / 2];
        if (o == c && i % 2 == s) continue;
        if (!o->online || o->off[i % 2] || !o->map.known[i % 2]) return false;      // what is in there nobody knows
        if (NEAR(o->map.filled[i % 2]) || NEAR(o->map.emptied[i % 2])) return false;
    }
    return true;
    #undef NEAR
}
static void link_see(lk_see_t *o, uint32_t now)
{
    memset(o, 0, sizeof(*o));
    card_t *c = link_card();
    lk_slot(s_lk, c ? (int)(c - s_card) * 2 + s_at.side + 1 : 0);
    if (!c || !c->online) return;
    int s = s_at.side;
    #define SINCE(t, from) ((t) && (int32_t)((t) - (from)) >= 0)
    // Turned around, it went into the slot beside it: that was empty, and was filled once this one no longer was full.
    if (s_lk->v.state == LK_SIDE && s_at.beside && empty_slot(c, s) && c->map.occ[1 - s] && !c->off[1 - s] && SINCE(c->map.filled[1 - s], c->map.emptied[s] - 1500)) {
        s_at.side = (uint8_t)(s = 1 - s);
        lk_slot(s_lk, (int)(c - s_card) * 2 + s + 1);
    }
    o->here = c->map.known[s] && c->map.occ[s] && !c->off[s];
    if (!o->here) return;
    o->clash = clash_in(c, s, now);
    const sm_tag_t *in = sm_in(&c->map, s);
    uint32_t out = c->map.emptied[s];
    bool lifted = SINCE(out, s_at.began) && !SINCE(c->map.filled[1 - s], s_at.began) && !SINCE(c->map.emptied[1 - s], s_at.began);
    for (int k = 0; k < SM_TAGS && o->n < LK_TAGS; k++) {
        const sm_tag_t *m = &c->map.tag[k];
        const tag_t *t = m->used ? tag_find(m->uid, m->len) : NULL;
        if (!t) continue;
        // One in no slot is this spool's if there is no other it could be on, or it came with this one.
        bool ours = m == in || (m->slot < 0 && m->present && now - m->seen >= STRAY_MS && !heard_beside(c, m) && (empty_slot(c, 1 - s) || (lifted && SINCE(m->seen, out))));
        if (!ours) continue;
        lk_tag_t *g = m == in ? &o->in : &o->tag[o->n];
        uid_text(m->uid, m->len, g->uid);
        g->use = t->use;
        g->known = t->done && !t->again;
        g->twice = in_two_slots(c, s, m->uid, m->len);
        tag_is(t, &g->is);
        if (m == in) { if (!m->present) continue; o->tag[o->n] = *g; }
        o->n++;
    }
    // Another that came with this spool: nothing else came or went meanwhile, and no other board hears it.
    for (int k = 0; k < SM_TAGS && !o->has_also; k++) {
        const sm_tag_t *m = &c->map.tag[k];
        const tag_t *t = m->used && m != in ? tag_find(m->uid, m->len) : NULL;
        if (!t || m->slot >= 0 || !m->present || now - m->seen < STRAY_MS || !only_of(c, s, m)) continue;
        o->has_also = true;
        uid_text(m->uid, m->len, o->also.uid);
        o->also.use = t->use;
        o->also.known = t->done && !t->again;
        o->also.twice = in_two_slots(c, s, m->uid, m->len);
        tag_is(t, &o->also.is);
    }
    #undef SINCE
}
static void link_answered(lk_answer_t *a)
{
    uint32_t now = now_ms();
    tag_uid_t u;
    tag_t *t = a->to.what == LKA_LINK && uid_bytes(a->to.uid, &u) ? tag_find(u.b, u.len) : NULL;
    if (t) {
        spool_item_t *i = heap_caps_calloc(1, sizeof(*i), MALLOC_CAP_SPIRAM);
        if (i && a->has_item) *i = a->item;
        if (a->said == LA_OK && !a->to.item[0]) { t->linked = 0; tag_forget(t, now); }        // its contents say what it was
        else if (i && a->has_item && (a->said == LA_OK || a->said == LA_ON_OTHER)) tag_put_on(t, i, now);
        else if (a->said == LA_CHANGING) t->use = TU_CHANGING;
        free(i);
        save_all();
    }
    if (a->to.what == LKA_CONTENTS && uid_bytes(a->to.uid, &u)) strlcpy(a->chip, chip_of(tag_find(u.b, u.len)), sizeof(a->chip));
    lk_answer(s_lk, a, now);
}
static void link_run(void)
{
    static lk_see_t *see;
    uint32_t now = now_ms();
    if (!s_lk || (!see && !(see = heap_caps_calloc(1, sizeof(*see), MALLOC_CAP_SPIRAM)))) return;
    for (lk_answer_t *a; (a = tags_answer());) { link_answered(a); free(a); }
    for (int i = 0; i < s_n; i++) other_sides(&s_card[i], now);
    if (s_lk->v.state != LK_IDLE) { link_see(see, now); lk_tick(s_lk, see, now); }
    static lk_act_t act;
    write_tick(now);
    while (lk_next(s_lk, &act)) {
        tag_uid_t u;
        const card_t *on = link_card();
        const tag_t *t = (act.what == LKA_CONTENTS || act.what == LKA_WRITE) && uid_bytes(act.uid, &u) ? tag_find(u.b, u.len) : NULL;
        if (act.what == LKA_WRITE) {
            if (write_start(on, t, act.replace ? SP_WRITE_REPLACE : 0, &s_lk->v.what, now)) lk_wrote(s_lk, act.uid, -1, now);
            continue;
        }
        // A kind nothing is written on, or a board that cannot: not even asked.
        const bool no = act.what == LKA_CONTENTS && (!chip_of(t)[0] || !on || on->fw < SP_BAY_FW_WRITE);
        act.board = s_at.board;
        act.side = s_at.side;
        if (!no && cloud_ready() && tags_ask(&act)) continue;
        lk_answer_t *a = heap_caps_calloc(1, sizeof(*a), MALLOC_CAP_SPIRAM);
        if (!a) break;
        a->to = act;
        a->said = no ? LA_NOT_YET : LA_NO_ANSWER;
        lk_answer(s_lk, a, now);
        free(a);
    }
    if (s_lk->version == s_lk_version) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *s_lk_view = s_lk->v;
    s_lk_version = s_lk->version;
    xSemaphoreGive(s_mx);
}

// ── the picture others see ───────────────────────────────────────────────────
static void putting(shelf_view_t *v, uint32_t now)
{
    static put_slot_t s[SLOTS_MAX];
    _Static_assert((int)PS_FULL == SL_FULL && (int)PS_EMPTY == SL_EMPTY && SLOTS_MAX <= FL_SLOTS, "front_light.h");
    const int n = v->bays * 2;
    if (s_put_new || s_put.step) {
        for (int i = 0; i < n; i++) {
            const shelf_slot_t *k = &v->slot[i];
            bool ours = k->tagged && k->item[0] && !strcmp(k->item, s_put_what.item);
            for (int u = 0; u < s_put_what.n && k->tagged; u++) ours |= !strcmp(k->uid, s_put_what.uid[u]);
            s[i] = (put_slot_t){.state = v->power ? k->state : PS_OFFLINE, .off = k->off, .tagged = k->tagged, .ours = ours, .other = k->tagged && !ours && k->looked_up};
        }
        if (s_put_new) {
            int slot = s_put_what.slot;
            for (int i = 0; i < v->bays && !slot; i++) if (s_put_what.board && v->bay[i].id == s_put_what.board) slot = i * 2 + 1 + (s_put_what.side & 1);
            put_start(&s_put, s_put_what.n > 0, slot, s, n, now, s_put_what.seconds);
            s_put_new = false;
        }
        if (put_run(&s_put, s, n, now)) {
            s_put_count++;
            s_put_done_slot = (uint8_t)s_put.slot;
            memcpy(s_put_done, s_put_what.item, sizeof(s_put_done));
            ESP_LOGI(TAG, "put away in %s", v->slot[s_put.slot - 1].at);
        }
    }
    v->put.step = s_put.step;
    v->put.count = s_put_count;
    v->put.done_slot = s_put_done_slot;
    memcpy(v->put.done, s_put_done, sizeof(v->put.done));
    if (s_put.step) {
        v->put.slot = (uint8_t)s_put.slot;
        v->put.wrong = (uint8_t)s_put.wrong;
        memcpy(v->put.name, s_put_what.name, sizeof(v->put.name));
        memcpy(v->put.item, s_put_what.item, sizeof(v->put.item));
    }
    for (int i = 0; i < n; i++) v->slot[i].front = front_of(&s_put, i + 1, v->slot[i].located, v->tape_lit);
}

static void publish(void)
{
    rack_take();
    static shelf_view_t *v;
    if (!v) v = heap_caps_calloc(1, sizeof(*v), MALLOC_CAP_SPIRAM);
    if (!v) return;
    memset(v, 0, sizeof(*v));
    uint32_t now = now_ms();
    v->present = s_have;
    v->power = s_power;
    v->bays = s_n;
    v->across = s_across;
    v->tape = s_tape;
    uint32_t id[BAYS_MAX];
    for (int i = 0; i < s_n; i++) id[i] = s_card[i].id;
    rack_place(&s_rack, id, s_n, s_across, &s_placed);
    memcpy(v->rack, s_rack.name, sizeof(v->rack));
    v->cols = s_placed.cols;
    v->cells = s_placed.cells;
    v->testing = s_test_until && (int32_t)(s_test_until - now) > 0;
    v->tape_lit = v->testing && s_test_tape;
    for (int i = 0; i < s_n; i++) {
        card_t *c = &s_card[i];
        v->bay[i] = (shelf_bay_t){.online = c->online, .node = c->node, .fw = c->fw, .type = c->type, .flags = c->st.flags, .id = c->id,
                                  .tags = c->st.tags, .unplaced = sm_unplaced(&c->map) != NULL,
                                  .counted = c->counted, .signaled = c->signaled, .signals = c->signals};
        memcpy(v->bay[i].nfc, c->nfc, sizeof(c->nfc));
        memcpy(v->bay[i].signal, c->signal, sizeof(c->signal));
        for (int s = 0; s < 2; s++) {
            shelf_slot_t *o = &v->slot[i * 2 + s];
            o->sensor = c->have_st && c->st.sensors & SP_N_TOF(s);
            o->color_sensor = c->have_st && c->st.sensors & SP_N_COLOR(s);
            o->taught = c->st.sensors & SP_N_CAL(s);
            o->learned = !o->taught && s_learned.full_mm;
            o->mm = c->have_st ? c->st.mm[s] : SP_MM_NONE;
            // A sensor that stopped answering says nothing about the slot, whatever it said last.
            bool deaf = c->have_st && !(c->st.sensors & SP_N_TOF(s));
            o->state = !c->online || !c->map.known[s] || deaf ? SL_OFFLINE : c->map.occ[s] ? SL_FULL : SL_EMPTY;
            o->off = c->off[s];
            if (o->off && c->online) o->state = SL_EMPTY;
            memcpy(o->label, c->label[s], sizeof(o->label));
            memcpy(o->at, s_placed.at[i * 2 + s], sizeof(o->at));
            o->cell = s_placed.cell[i * 2 + s];
            o->located = s_locate[i * 2 + s] && (int32_t)(s_locate[i * 2 + s] - now) > 0;
            o->measured = c->measured[s];
            uint32_t white[3];
            o->white_taught = sl_white(c->white[s], c->empty[s], white);
            memcpy(o->light, c->light[s], sizeof(o->light));
            o->empty_known = c->empty[s][1];
            memcpy(o->empty, c->empty[s], sizeof(o->empty));
            memcpy(o->dark, c->dark[s], sizeof(o->dark));
            memcpy(o->raw, c->raw[s], sizeof(o->raw));
            o->finely = c->finely[s] && o->state == SL_FULL;
            if (o->finely) { o->reading = c->reading[s]; o->across = (uint16_t)left_across(c->reading[s], &c->gauge[s]); }
            o->gauged = left_cal_ok(&c->gauge[s]);
            if (o->gauged) { o->zero = c->gauge[s].zero; o->low = c->gauge[s].low; }
            const sm_tag_t *m = sm_in(&c->map, s);
            const tag_t *t = m ? tag_find(m->uid, m->len) : NULL;
            if (o->state == SL_FULL) {
                const left_t step = (left_t)c->left[s].step;
                // An AMS's amount comes first, and what is on record of a spool in a bag: so nuvoxel.com says. Then the distance, and
                // only then an amount it calls a guess. But filament only goes down: a distance clearly under an AMS's reading or
                // a scale's says the spool was used since, and is shown (left_used). Only from a slot that was measured: the
                // typical values of one that was not are too far off to say so.
                const bool said = t && t->use == TU_LINKED && t->has_left, firm = said && !t->presumed;
                o->box = (!said || t->presumed) && step == LEFT_FULL && c->measured[s] && t && t->has_color && sl_in_box(c->light[s], c->white[s], c->empty[s], t->r, t->g, t->b);
                // And anything else gets a percent too, however rough: a number that is off says more than none.
                int p = o->box || !c->finely[s] || (firm && !(t->measured && o->gauged)) ? LEFT_NO
                      : left_about(left_percent(c->reading[s], &c->gauge[s], t ? t->core : 0, !t ? 0 : t->info.grams ? t->info.grams : t->net, t ? t->full : 0), c->about[s]);
                if (firm && !left_used(p, t->left)) p = LEFT_NO;
                if (c->about[s] != (int8_t)(p < 0 ? 0 : p)) c->about_at[s] = now;
                c->about[s] = (int8_t)(p < 0 ? 0 : p);
                o->tell = t && t->use == TU_LINKED && left_steady(c->about[s], now - c->about_at[s]) ? (uint8_t)c->about[s] : 0;
                o->record = said ? (uint8_t)(t->left + 1) : 0;
                if (p < 0 && (!said || t->presumed) && step) { o->left = step; p = left_rough(step); }
                o->about = p >= 0;
                o->has_percent = o->about || said;
                if (o->has_percent) o->percent = o->about ? (uint8_t)p : t->left;
            }
            if (!t && c->plain[s] && o->state == SL_FULL) {
                const uint8_t *p = c->plain_rgb[s];
                o->plain = true;
                o->r = p[0]; o->g = p[1]; o->b = p[2]; o->has_color = p[3];
            }
            if (!t) continue;
            o->tagged = true;
            uid_text(m->uid, m->len, o->uid);
            o->looked_up = t->done;
            o->use = t->use;
            o->clash = clash_in(c, s, now);
            strlcpy(o->item, t->item, sizeof(o->item));
            strlcpy(o->name, t->name, sizeof(o->name));
            strlcpy(o->material, t->material, sizeof(o->material));
            o->info = t->info;
            o->has_color = t->has_color; o->r = t->r; o->g = t->g; o->b = t->b;
        }
    }
    putting(v, now);
    xSemaphoreTake(s_mx, portMAX_DELAY);
    v->version = s_view->version;
    memcpy(v->note, s_view->note, sizeof(v->note));
    v->working = s_working;
    if (memcmp(v, s_view, sizeof(*v))) { v->version++; *s_view = *v; }
    xSemaphoreGive(s_mx);
}

// ── talking to cards ─────────────────────────────────────────────────────────
static bool cmd(uint8_t node, uint8_t c, const uint8_t *arg, int n)
{
    uint8_t d[8] = {c};
    if (n) memcpy(d + 1, arg, (size_t)n);
    return bus_send(SP_ID(SP_K_CMD, node), d, 1 + n);
}

static card_t *card_of(uint8_t node)
{
    for (int i = 0; i < s_n; i++) if (s_card[i].node == node) return &s_card[i];
    return NULL;
}

static void taught_white(card_t *c, int s, const uint32_t v[4])
{
    int n = (int)(c - s_card) * 2 + s + 1;
    c->white_asked[s] = 0;
    for (int i = 0; i < 3; i++) {
        if (v[i] < 200 || (c->empty[s][1] && v[i] < c->empty[s][i] + SL_SIGNAL)) { note("Slot %s: too dark. Is the white paper where a spool would be?", sn(n)); return; }
        if (v[i] > SATURATED) { note("Slot %s: too bright. Move the paper back a little", sn(n)); return; }
    }
    memcpy(c->white[s], v, sizeof(c->white[s]));
    char k[12];
    white_key(c, k);
    bool ok = nvs_set_blob(s_nvs, k, c->white, sizeof(c->white)) == ESP_OK && nvs_commit(s_nvs) == ESP_OK;
    // The paper is not a spool: do not report it as one.
    c->plain[s] = true;
    memset(c->plain_rgb[s], 0, 4);
    note(ok ? "Slot %s now knows how white looks" : "Slot %s could not save it", sn(n));
}

// ── what slots nobody taught go by ───────────────────────────────────────────
static void send_learned(uint8_t node)
{
    uint8_t d[4];
    if (!s_learned.full_mm) return;
    memcpy(d, &s_learned.empty_mm, 2);
    memcpy(d + 2, &s_learned.full_mm, 2);
    cmd(node, SP_CMD_DEFAULTS, d, 4);
}
static void learn(void)
{
    static ss_cal_t all[SLOTS_MAX];
    ss_cal_t now;
    for (int i = 0; i < s_n; i++) memcpy(&all[i * 2], s_card[i].cal, sizeof(s_card[i].cal));
    if (!ss_learn(all, s_n * 2, &now) || !memcmp(&now, &s_learned, sizeof(now))) return;
    s_learned = now;
    if (nvs_set_blob(s_nvs, "learned", &now, sizeof(now)) == ESP_OK) nvs_commit(s_nvs);
    ESP_LOGI(TAG, "a slot nobody taught now counts as full at about %u mm", now.full_mm);
    send_learned(0);
}

static void on_msg(card_t *c, const sp_rx_t *r)
{
    const uint8_t *d = r->buf;
    uint32_t now = now_ms();
    switch (r->type) {
    case SP_MSG_TAG: {
        sp_tag_t h;
        if (!sp_tag_unpack(d, r->len, &h)) break;
        tag_t *t = tag_add(h.uid, h.uid_len);
        if (!t) break;
        t->seen = now;
        t->t = h;
        t->read = true;
        if (t->by_id && !t->asked) { t->by_id = false; t->again = t->done; }     // now it can say for itself
        if ((!t->done || t->again) && !t->asked) {
            free(t->data);
            t->n = r->len - SP_TAG_HDR;
            t->data = t->n ? heap_caps_malloc((size_t)t->n, MALLOC_CAP_SPIRAM) : NULL;
            if (t->data) memcpy(t->data, d + SP_TAG_HDR, (size_t)t->n); else t->n = 0;
            t->retry = 0;
        }
        if (map_tag(c, h.uid, h.uid_len, now)) card_save(c);
        break;
    }
    case SP_MSG_TAG_SEEN: {                                 // enough to show it, with or without nuvoxel.com
        sp_tag_t h;
        if (!sp_tag_unpack(d, r->len, &h)) break;
        tag_t *t = tag_add(h.uid, h.uid_len);
        if (!t) break;
        t->seen = now;
        if (!t->read && !t->done) t->t = h;
        if (map_tag(c, h.uid, h.uid_len, now)) card_save(c);
        break;
    }
    case SP_MSG_TAG_GONE:
        if (r->len == 9 && d[0] <= 8 && map_gone(c, d + 1, d[0], now)) card_save(c);
        break;
    case SP_MSG_CAL:
        if (r->len != SP_CAL_LEN) break;
        for (int s = 0; s < 2; s++) { memcpy(&c->cal[s].empty_mm, d + s * 4, 2); memcpy(&c->cal[s].full_mm, d + s * 4 + 2, 2); }
        send_learned(c->node);
        learn();
        break;
    case SP_MSG_WROTE: wrote(c, d, r->len, now); break;
    case SP_MSG_DUMP: dumped(c, d, r->len); break;
    case SP_MSG_NEED_KEYS:
        if (r->len == 5 && (!cloud_ready() || !cloud_ask_keys(c->node, d, d[4]))) cmd(c->node, SP_CMD_NO_KEYS, d, 4);
        break;
    case SP_MSG_COLOR:
        if (r->len == SP_COLOR_LEN && d[0] < 2) {
            uint32_t v[4];
            int s = d[0];
            memcpy(v, d + 2, 16);
            if (c->white_asked[s] && now - c->white_asked[s] < COLOR_MS) { taught_white(c, s, v); break; }
            if (c->empty_asked[s]) {
                c->empty_asked[s] = 0;
                c->take_at[s] = now;
                memcpy(c->take[s][c->takes[s]++], v, 16);
                break;
            }
            memcpy(c->light[s], v, 16);
            c->measured[s] = true;
        }
        break;
    case SP_MSG_LEFT:
        if (r->len == SP_LEFT_LEN && d[0] < 2 && c->map.occ[d[0]]) {
            int s = d[0], v = (int16_t)(d[2] | d[3] << 8), was = c->reading[s];
            c->reading[s] = (int16_t)(!c->finely[s] || abs(v - was) > LEFT_MOVED ? v : was + (v - was) / 4);
            c->finely[s] = true;
        }
        break;
    case SP_MSG_RAW:
        if (r->len == SP_RAW_LEN && d[0] == 0) memcpy(c->raw, d + 1, 6);
        else if (r->len == SP_COLOR_LEN && d[0] == 1 && d[1] < 2) memcpy(c->dark[d[1]], d + 2, 16);
        break;
    case SP_MSG_TOF:
        if (r->len != SP_TOF_LEN) break;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        memcpy(s_tof_seen, d, SP_TOF_LEN);
        s_tof_seen[1] = (uint8_t)(c - s_card);
        s_tof_n++;
        xSemaphoreGive(s_mx);
        break;
    case SP_MSG_NFC:
        if (r->len == SP_NFC_LEN) { memcpy(c->nfc, d, SP_NFC_LEN); c->counted = true; }
        else if (r->len == SP_SIGNAL_LEN) { memcpy(c->signal, d, SP_SIGNAL_LEN); c->signaled = true; c->signals++; }
        break;
    case SP_MSG_LOG: ESP_LOGI(TAG, "bay %d: %.*s", (int)(c - s_card) + 1, r->len, (const char *)d); break;
    }
}

// A slot's light as parts of white, in thousandths.
static bool light_part(const card_t *c, int s, uint16_t part[3])
{
    uint32_t v[4], w[3];
    if (!c->measured[s] || !sl_white(c->white[s], c->empty[s], w) || !sl_over(c->light[s], c->empty[s], v)) return false;
    for (int i = 0; i < 3; i++) {
        uint64_t p = (uint64_t)v[i] * 1000 / w[i];
        part[i] = p > 2000 ? 2000 : (uint16_t)p;
    }
    return true;
}

static void new_in_slot(card_t *c, int s)                   // it was filled or emptied, or we just started
{
    uint16_t part[3];
    bool full = c->map.occ[s];
    if (!full && c->plain[s] && c->plain_rgb[s][3] && light_part(c, s, part)) {
        memcpy(s_out[s_out_next].part, part, sizeof(part));
        memcpy(s_out[s_out_next].rgb, c->plain_rgb[s], 4);
        s_out[s_out_next].used = true;
        s_out_next = (s_out_next + 1) % OUT_MAX;
    }
    if (!full) c->plain[s] = false;
    c->measured[s] = c->plain_asked[s] = false;
    memset(&c->left[s], 0, sizeof(c->left[s]));
    c->finely[s] = false;
    c->about[s] = 0;
    c->empty_asked[s] = c->takes[s] = 0;
    c->color_asked[s] = c->plain_retry[s] = 0;
    c->since[s] = c->heard;
}

// The color of what is in a slot, for a scan, without the slot's own. 1: here. 0: wait. -1: there will be none.
static int slot_color(card_t *c, int s, cloud_color_t *out)
{
    uint32_t now = now_ms();
    if (c->measured[s]) {
        out->have = sl_over(c->light[s], c->empty[s], out->light);
        sl_white(c->white[s], c->empty[s], out->white);
        return out->have ? 1 : -1;
    }
    if (!c->online || !(c->st.sensors & SP_N_COLOR(s))) return -1;
    if (!c->color_asked[s]) {
        uint8_t a = (uint8_t)s;
        if (cmd(c->node, SP_CMD_COLOR, &a, 1)) c->color_asked[s] = now;
        return 0;
    }
    return now - c->color_asked[s] < COLOR_MS ? 0 : -1;
}

// A spool with no tag: nuvoxel.com gets its color, once.
static void look_at_untagged(card_t *c, int s, bool ready, int have)
{
    uint32_t now = now_ms();
    if (!c->online || !c->map.known[s] || !c->map.occ[s]) return;
    if (sm_in(&c->map, s)) { c->plain[s] = false; return; }
    const uint8_t works = SP_S_NFC | SP_S_LOOP;
    uint32_t w[3];
    if (c->plain[s] || c->plain_asked[s] || !sl_white(c->white[s], c->empty[s], w) || (c->st.flags & works) != works) return;
    // A tag is being read, or one could be this slot's: not known to have none.
    if (have != c->st.tags || sm_unplaced(&c->map) || now - c->since[s] < UNTAGGED_MS) return;
    cloud_color_t col = {0};
    uint16_t p[3];
    if (slot_color(c, s, &col) < 0 && c->measured[s]) {     // too dark to have a color: there is nothing to send
        c->plain[s] = true;
        memset(c->plain_rgb[s], 0, 4);
        card_save(c);
        return;
    }
    if (!light_part(c, s, p)) return;
    for (int i = 0; i < OUT_MAX; i++) {
        bool same = s_out[i].used;
        for (int k = 0; same && k < 3; k++) same = abs(p[k] - s_out[i].part[k]) <= 15 + s_out[i].part[k] / 12;
        if (!same) continue;
        s_out[i].used = false;
        c->plain[s] = true;
        memcpy(c->plain_rgb[s], s_out[i].rgb, 4);
        card_save(c);
        return;
    }
    if (!ready || (c->plain_retry[s] && (int32_t)(c->plain_retry[s] - now) > 0)) return;
    c->plain_asked[s] = cloud_ask_scan(NULL, NULL, 0, &col, c->id, (uint8_t)s);
}

static uint32_t s_flash_at;                                 // the last white light nobody asked for
static bool quiet_light(const card_t *c, int s, uint32_t now)     // one may go on now
{
    bool found = false;
    for (int k = 0; k < 2; k++) { uint32_t u = s_locate[(c - s_card) * 2 + k]; found |= u && (int32_t)(u - now) > 0; }
    return c->online && c->st.sensors & SP_N_COLOR(s) && !c->white_asked[s] && !found && !(s_test_until && (int32_t)(s_test_until - now) > 0) &&
           now - s_flash_at >= FLASH_GAP_MS;
}

static void empty_done(card_t *c, int s, uint32_t now)
{
    uint32_t mean[4];
    bool agree = true, other = !c->empty[s][1];
    for (int i = 0; i < 4; i++) {
        uint32_t lo = UINT32_MAX, hi = 0, sum = 0;
        for (int k = 0; k < EMPTY_TAKES; k++) { uint32_t v = c->take[s][k][i]; sum += v; lo = v < lo ? v : lo; hi = v > hi ? v : hi; }
        mean[i] = (sum + EMPTY_TAKES / 2) / EMPTY_TAKES;
        if (i == 3) break;
        agree = agree && hi - lo <= 4 * SL_NOISE;
        other = other || (mean[i] > c->empty[s][i] ? mean[i] - c->empty[s][i] : c->empty[s][i] - mean[i]) > EMPTY_SAME;
    }
    c->takes[s] = 0;
    c->empty_next[s] = (now + (agree ? EMPTY_AGAIN_MS : EMPTY_RETRY_MS)) | 1;
    if (!agree || !other || mean[1] < SL_SIGNAL) return;    // the last: its white light does not work
    memcpy(c->empty[s], mean, sizeof(mean));
    char k[12];
    empty_key(c, k);
    keep(k, c->empty, sizeof(c->empty));
    ESP_LOGI(TAG, "slot %s returns %lu %lu %lu when empty", sn((int)(c - s_card) * 2 + s + 1), (unsigned long)mean[0], (unsigned long)mean[1], (unsigned long)mean[2]);
}
// An empty slot is measured by itself, once it has been left alone for a while, and again a day later.
// tags: those that answer and are not known to be in the other slot, which could be on a spool it does not see.
static void look_at_empty(card_t *c, int s, bool tags, uint32_t now)
{
    if (!c->online || !empty_slot(c, s) || c->off[s] || tags || !(c->st.sensors & SP_N_TOF(s)) || now - c->since[s] < EMPTY_MS) { c->empty_asked[s] = c->takes[s] = 0; return; }
    if (c->takes[s] == EMPTY_TAKES) { if (now - c->take_at[s] >= EMPTY_SURE_MS) empty_done(c, s, now); return; }
    if (c->empty_asked[s]) {
        if (now - c->empty_asked[s] < COLOR_MS) return;
        c->empty_asked[s] = c->takes[s] = 0;
        c->empty_next[s] = (now + EMPTY_RETRY_MS) | 1;
    }
    if ((c->empty_next[s] && (int32_t)(c->empty_next[s] - now) > 0) || (c->takes[s] && now - c->take_at[s] < EMPTY_GAP_MS) || !quiet_light(c, s, now)) return;
    uint8_t a = (uint8_t)s;
    if (cmd(c->node, SP_CMD_COLOR, &a, 1)) c->empty_asked[s] = s_flash_at = now;
}
// A spool as near as one in its box: its color tells, once.
static void look_at_near(card_t *c, int s, uint32_t now)
{
    const sm_tag_t *m = sm_in(&c->map, s);
    const tag_t *t = m ? tag_find(m->uid, m->len) : NULL;
    if (c->left[s].step != LEFT_FULL || !c->empty[s][1] || c->measured[s] || c->color_asked[s] || !t || !t->done || !t->has_color || t->has_left ||
        !sl_unlike_cardboard(t->r, t->g, t->b) || !quiet_light(c, s, now)) return;
    cloud_color_t col;
    slot_color(c, s, &col);
    s_flash_at = now;
}

static bool s_late;                                         // a board with old firmware is about: see settle()

// Its sensor sees nothing at all, and its tag still answers: a dark or clear spool, not an empty slot. One taken
// out reads as far away, and that counts at once.
static bool held_by_tag(const card_t *c, int s)
{
    if (!c->map.occ[s] || c->off[s] || c->st.flags & SP_S_OCC(s) || c->st.mm[s] != SP_MM_NONE) return false;
    const sm_tag_t *m = sm_in(&c->map, s);
    return m && m->present;
}

static void on_frame(const bus_frame_t *f)
{
    if (f->ext) {                                           // a card with no number
        sp_hello_t h;
        if ((f->id & ~0x00FFFFFFu) != SP_HELLO_BASE || f->len != 8) return;
        sp_hello_unpack(f->d, &h);
        if (h.fw < SP_BAY_FW_LATCH) s_late = true;
        uint32_t since = now_ms() - s_enum_at;
        bool known = false;
        for (int i = 0; i < s_n; i++) if (s_card[i].id == h.uid) { known = true; s_card[i].resend = true; }
        // One that cannot be numbered goes on saying hello: do not start over each time.
        if (since > (known ? 3000 : RETRY_MS) || (!known && s_n == 0 && since > 3000)) { ESP_LOGI(TAG, "board %08lx has no number", (unsigned long)h.uid); s_want_enum = true; }
        return;
    }
    uint8_t node = SP_NODE(f->id), kind = SP_KIND(f->id);
    if (kind == SP_K_ACK && f->len == 8) {
        s_ack.got = true; s_ack.node = node; s_ack.cmd = f->d[0]; s_ack.result = f->d[1]; s_ack.arg = f->d[2]; s_ack.fw = f->d[3];
        s_ack.id = f->d[4] | f->d[5] << 8 | f->d[6] << 16 | (uint32_t)f->d[7] << 24;
    }
    if (kind == SP_K_ACK && f->len == 8 && f->d[0] == SP_CMD_TURN && s_turn.at < s_n && s_card[s_turn.at].node == node) s_turn.open = false;
    card_t *c = card_of(node);
    if (!c) return;
    c->heard = now_ms();
    c->online = true;
    if (kind == SP_K_STATE && f->len == 8) {
        sp_state_t old = c->st;
        sp_state_unpack(f->d, &c->st);
        c->have_st = true;
        bool changed = false;
        for (int s = 0; s < 2; s++) {
            if ((c->st.sensors & SP_N_TOF(s) || c->off[s]) && !held_by_tag(c, s)) if (sm_slot(&c->map, s, !c->off[s] && c->st.flags & SP_S_OCC(s), c->heard)) {
                changed = true;
                new_in_slot(c, s);
            }
            if (c->map.occ[s]) left_feed(&c->left[s], c->st.sensors & SP_N_TOF(s) ? c->st.mm[s] : SP_MM_NONE);
        }
        if (changed) card_save(c);
        // Something new was plugged in after the last card. A blank one cannot say so itself.
        int at = (int)(c - s_card) + 1;
        bool last = at == s_on_chain[0] || at == s_n;
        if (last && (old.flags & SP_S_LAST) && !(c->st.flags & SP_S_LAST)) { ESP_LOGI(TAG, "bay %d says one more is plugged in after it", at); s_want_enum = true; }
    } else if (kind == SP_K_MSG_UP && node <= SP_NODES && sp_rx_frame(&s_rx[node], f->d, f->len)) on_msg(c, &s_rx[node]);
}

static void pump(int ms)
{
    uint32_t t = now_ms();
    bus_frame_t f;
    do { if (bus_recv(&f, 10)) on_frame(&f); } while (now_ms() - t < (uint32_t)ms);
}

// Whose reader has its field on. The next one starts as soon as this one says it is done.
#define TURN_LATE_MS 1000
static void turns(void)
{
    uint32_t now = now_ms();
    if (!s_readers || !s_n) return;
    if (s_turn.open && now - s_turn.sent < TURN_LATE_MS) return;
    if (s_turn.open) s_turn.late++; else s_turn.done++;
    if (s_readers > 1) s_turn.at = s_readers - 2;
    else for (int i = 0; i < s_n; i++) { s_turn.at = (s_turn.at + 1) % s_n; if (s_card[s_turn.at].online) break; }
    if (s_turn.at >= s_n) { s_turn.at = 0; return; }
    if (now - s_turn.since > 15000) {
        ESP_LOGI(TAG, "readers: %d turns and %d late in %lu ms", s_turn.done, s_turn.late, (unsigned long)(now - s_turn.since));
        s_turn.since = now;
        s_turn.done = s_turn.late = 0;
    }
    uint8_t node = s_card[s_turn.at].node;
    s_turn.open = cmd(0, SP_CMD_TURN, &node, 1);
    s_turn.sent = now;
}

// Sends and waits for this node's answer to this command.
static bool ask(uint8_t to, uint8_t from, uint8_t c, const uint8_t *arg, int n, int tries, int ms)
{
    while (tries--) {
        s_ack.got = false;
        cmd(to, c, arg, n);
        uint32_t t = now_ms();
        bus_frame_t f;
        while (now_ms() - t < (uint32_t)ms) {
            if (bus_recv(&f, 10)) on_frame(&f);
            if (s_ack.got && s_ack.node == from && s_ack.cmd == c) return true;
        }
    }
    return false;
}

// ── numbering and programming ────────────────────────────────────────────────
static uint8_t s_again;                                     // times one that did not answer was looked for again
static bool s_tail[2];                                      // something after the last card does not answer

// A board busy with a tag gets to a command late, and one with old firmware looks only then at
// whether it is its turn. So nobody else gets a turn until all of them have caught up.
static void settle(void) { if (s_late) pump(400); }

static void number_cards(void)
{
    static EXT_RAM_BSS_ATTR card_t next[BAYS_MAX];
    int n = 0;
    memset(next, 0, sizeof(next));
    memset(s_tail, 0, sizeof(s_tail));
    cmd(0, SP_CMD_ENUM_BEGIN, NULL, 0);
    pump(50);
    cmd(0, SP_CMD_ENUM_BEGIN, NULL, 0);
    pump(400);                                              // a card busy with a tag looks up now and then
    for (int c = 0; c < 2; c++) {
        s_on_chain[c] = 0;
        if (!bus_present(c)) continue;
        bus_select(c, true);
        for (int i = 0; i < SP_CHAIN_MAX; i++) {
            uint8_t node = (uint8_t)(c * SP_CHAIN_MAX + i + 1), on = 1;
            if (!ask(0, node, SP_CMD_ASSIGN, &node, 1, 4, 500)) { s_tail[c] = true; break; }
            settle();
            card_t *k = &next[n++];
            for (int o = 0; o < s_n; o++) if (s_card[o].id == s_ack.id) *k = s_card[o];
            if (k->id != s_ack.id) { memset(k, 0, sizeof(*k)); k->id = s_ack.id; k->resend = true; card_load(k); }
            k->node = node;
            k->fw = s_ack.fw;
            k->type = SP_ASSIGN_TYPE(s_ack.arg);
            k->online = true;
            k->heard = now_ms();
            s_on_chain[c]++;
            if (!SP_ASSIGN_NEXT(s_ack.arg)) break;                          // nothing after it
            if (i + 1 == SP_CHAIN_MAX || !ask(node, node, SP_CMD_PASS, &on, 1, 3, 500)) break;
        }
        if (s_tail[c]) settle();
        bus_select(c, false);
    }
    const int put_was = s_put.slot - 1;
    const uint32_t put_at = s_put.step && put_was >= 0 && put_was < s_n * 2 ? s_card[put_was / 2].id : 0;
    memcpy(s_card, next, sizeof(s_card));
    s_n = n;
    s_late = s_tail[0] || s_tail[1];
    for (int i = 0; i < n; i++) if (s_card[i].fw < SP_BAY_FW_LATCH) s_late = true;
    cmd(0, SP_CMD_ENUM_END, NULL, 0);
    pump(50);
    cmd(0, SP_CMD_ENUM_END, NULL, 0);
    send_learned(0);
    for (int i = 0; i < s_n; i++)
        if (s_card[i].resend && cmd(s_card[i].node, SP_CMD_RESEND, NULL, 0)) s_card[i].resend = false;
    memset(s_locate, 0, sizeof(s_locate));
    if (s_put.step) {                                       // its slot may have another number now
        int slot = 0;
        for (int i = 0; i < n && put_at; i++) if (s_card[i].id == put_at) slot = i * 2 + 1 + put_was % 2;
        put_moved(&s_put, slot);
    }
    ESP_LOGI(TAG, "%d on chain A, %d on chain B", s_on_chain[0], s_on_chain[1]);
}

// Program the board at a position (from 0) on a chain: the first one from here, any other
// from the one before it, which copies its own: so that must be the same type and up to date.
// NULL when done.
static const char *program_(int chain, int pos, bool force, bool *not_blank)
{
    *not_blank = false;
    const card_t *first = &s_card[chain ? s_on_chain[0] : 0];
    bool known = pos < s_on_chain[chain];                   // else it has not said what it is
    uint8_t type = known ? first[pos].type : pos ? first[pos - 1].type : SP_TYPE_BAY;
    const board_fw_t *b = board_fw(type);
    if (!b) return "this Panel does not know this kind of board: update the Panel";
    if (pos && first[pos - 1].type != type) return "the board before it is of another kind and cannot program it";
    if (pos && first[pos - 1].fw != b->fw) return "the board before it needs its own update first";
    note("Programming bay board %d on chain %c", pos + 1, 'A' + chain);
    publish();
    if (pos == 0) return bus_program(chain, b->image, (uint32_t)(b->end - b->image), force, not_blank);
    uint8_t before = (uint8_t)(chain * SP_CHAIN_MAX + pos), f = force;
    if (!ask(before, before, SP_CMD_CLONE, &f, 1, 1, 300000)) return "the board before it did not finish";
    *not_blank = s_ack.result == SP_E_NOT_BLANK;
    switch (s_ack.result) {
    case SP_OK: return NULL;
    case SP_E_NO_NEXT: return "nothing is plugged in there";
    case SP_E_NOT_BLANK: return "it has firmware but does not answer. Check its plugs";
    case SP_E_VERIFY: return "what was written read back differently";
    default: return "its programming wires did not answer";
    }
}

static const char *program(int chain, int pos, bool force, bool *not_blank)
{
    s_working = true;
    const char *why = program_(chain, pos, force, not_blank);
    s_working = false;
    publish();
    return why;
}

static bool tried(uint32_t id)                              // each board gets one go at an update per start
{
    for (int i = 0; i < s_tried_n && i < 16; i++) if (s_tried[i] == id) return true;
    s_tried[s_tried_n++ % 16] = id;
    if (s_tried_n > 16) s_tried_n = 16;
    return false;
}

// Whether there is a shelf, for the next start: it can come up before its 5 V does.
static void remember(bool there)
{
    uint8_t was = 0, is = 1;
    size_t n = 1;
    if (!there || (nvs_get_blob(s_nvs, "here", &was, &n) == ESP_OK && was == is)) return;
    if (nvs_set_blob(s_nvs, "here", &is, 1) == ESP_OK) nvs_commit(s_nvs);
}

static void enumerate(void)
{
    s_want_enum = false;
    note("Looking for bay boards");
    char bad[96] = "";
    for (int round = 0; round < 2 * SP_NODES; round++) {
        number_cards();
        if (s_tail[0] || s_tail[1]) number_cards();         // a frame got lost, or two took one number: once more before writing to it
        publish();
        int chain = -1, pos = 0;
        bool force = false, not_blank;
        for (int i = 0; i < s_n && chain < 0; i++) {        // in order: each is updated from the one before
            const board_fw_t *b = board_fw(s_card[i].type);
            if ((!b || s_card[i].fw != b->fw) && !tried(s_card[i].id)) {
                chain = i >= s_on_chain[0];
                pos = chain ? i - s_on_chain[0] : i;
                force = true;
            }
        }
        static uint32_t gone[2];                            // when a silent board was last tried
        for (int c = 0; c < 2 && chain < 0; c++)
            if (s_tail[c] && s_on_chain[c] < SP_CHAIN_MAX && (!gone[c] || now_ms() - gone[c] > 5000)) { chain = c; pos = s_on_chain[c]; gone[c] = now_ms(); }
        if (chain < 0) break;
        const char *why = program(chain, pos, force, &not_blank);
        if (why) {
            snprintf(bad, sizeof(bad), "Bay board %d on chain %c: %s", pos + 1, 'A' + chain, why);
            ESP_LOGW(TAG, "%s", bad);
            if (!force) gone[chain] = now_ms();
            if (!force) break;
        } else { bad[0] = 0; gone[chain] = 0; }
        pump(3000);                                         // it starts, and finds its sensors
    }
    s_enum_at = now_ms();
    s_want_enum = false;
    note("%s", bad);
    remember(s_n > 0);
}

// ── asked for from outside ───────────────────────────────────────────────────
static void link_ask(const ask_t *a, const card_t *c, int s)
{
    uint32_t now = now_ms();
    const sm_tag_t *m = sm_in(&c->map, s);
    const tag_t *t = m && !c->off[s] ? tag_find(m->uid, m->len) : NULL;
    tag_clash_t clash = clash_in(c, s, now);
    char uid[17];
    link_at(c, s);
    const char *why = !t ? "No tag is read in this slot" : clash == CLASH_TWO_SPOOLS ? "Tags of two spools are read here. Move one of them, and try again" :
                      clash == CLASH_TWO_SLOTS ? "This tag is read in two slots at once" : t->use == TU_CHANGING ? LK_CHANGING_ID :
                      t->use == TU_NONE ? "nuvoxel.com has not said yet what this tag is on" :
                      a->cmd != SHELF_OFFER && a->cmd != SHELF_LINK && !t->item[0] ? "This tag is not on a spool" : NULL;
    // Whatever else is read, a tag can always be taken off the spool it is on.
    if (why && !(a->cmd == SHELF_UNLINK && t && t->item[0])) { lk_fail(s_lk, a->slot, why, now); return; }
    uid_text(m->uid, m->len, uid);
    if (a->cmd == SHELF_OFFER) lk_offer(s_lk, a->slot, uid, now);
    else if (a->cmd == SHELF_LINK) lk_link(s_lk, a->slot, uid, a->text, a->arg, now);
    else if (a->cmd == SHELF_UNLINK) lk_link(s_lk, a->slot, uid, "", false, now);
    else {
        spool_item_t i;
        tag_is(t, &i);
        lk_side(s_lk, a->slot, uid, &i, now);
    }
}

static void do_ask(const ask_t *a)
{
    if (a->cmd == SHELF_ENUMERATE) { s_want_enum = true; return; }
    if (a->cmd == SHELF_RESCAN) { cmd(0, SP_CMD_RESCAN, NULL, 0); return; }
    if (a->cmd == SHELF_LIGHT) {
        uint64_t slots;
        memcpy(&slots, a->text, sizeof(slots));
        uint32_t now = now_ms();
        for (int i = 0; i < s_n; i++) {
            uint8_t on[2] = {(uint8_t)(a->arg ? slots >> (i * 2) & 3 : 0), (uint8_t)a->arg}, off[2] = {0, 0};
            for (int k = 0; k < 2; k++) {
                uint32_t *u = &s_locate[i * 2 + k];
                if (on[0] & 1 << k) *u = (now + (uint32_t)a->arg * 1000) | 1;
                else { if (*u) off[0] |= (uint8_t)(1 << k); *u = 0; }
            }
            if (off[0]) cmd(s_card[i].node, SP_CMD_BLINK, off, 2);
            if (on[0]) cmd(s_card[i].node, SP_CMD_BLINK, on, 2);
        }
        return;
    }
    if (a->cmd == SHELF_PUT) {
        xSemaphoreTake(s_mx, portMAX_DELAY);
        put_ask_t *n = s_put_next;
        s_put_next = NULL;
        xSemaphoreGive(s_mx);
        memset(&s_put, 0, sizeof(s_put));
        s_put_new = n != NULL;
        if (n) memcpy(&s_put_what, n, sizeof(*n));
        free(n);
        return;
    }
    if (a->cmd == SHELF_SIGNAL) { cmd(0, SP_CMD_SIGNAL, NULL, 0); return; }
    if (a->cmd == SHELF_TUNE) {
        uint8_t d[SP_TUNES];
        for (int i = 0; i < SP_TUNES; i++) { d[i] = (uint16_t)a->arg >> (12 - 4 * i) & 15; if (d[i] == 15) d[i] = SP_TUNE_AS_IS; }
        if (a->slot <= s_n) cmd(a->slot ? s_card[a->slot - 1].node : 0, SP_CMD_TUNE, d, SP_TUNES);
        return;
    }
    if (a->cmd == SHELF_TAPE) {
        s_tape = (uint8_t)a->arg;
        if (nvs_set_u8(s_nvs, "tape", s_tape) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) ESP_LOGW(TAG, "could not save the tape");
        return;
    }
    if (a->cmd == SHELF_TEST) {
        uint8_t d[2] = {a->arg & 256 ? 3 : 0, (uint8_t)a->arg};
        s_test_until = d[1] ? now_ms() + d[1] * 1000u : 0;
        s_test_tape = a->arg & 512;
        cmd(0, SP_CMD_TEST, d, 2);
        return;
    }
    if (a->cmd == SHELF_READERS) { s_readers = a->arg; memset(&s_turn, 0, sizeof(s_turn)); s_turn.since = now_ms(); return; }
    if (a->cmd == SHELF_FORGET) {
        static const uint8_t none[4];
        bool ok = true;
        memset(&s_learned, 0, sizeof(s_learned));
        ok = nvs_set_blob(s_nvs, "learned", &s_learned, sizeof(s_learned)) == ESP_OK;
        for (int i = 0; i < s_n; i++) {
            char k[12];
            memset(s_card[i].white, 0, sizeof(s_card[i].white));
            white_key(&s_card[i], k);
            ok = nvs_set_blob(s_nvs, k, s_card[i].white, sizeof(s_card[i].white)) == ESP_OK && ok;
            memset(s_card[i].empty, 0, sizeof(s_card[i].empty));
            memset(s_card[i].empty_next, 0, sizeof(s_card[i].empty_next));
            empty_key(&s_card[i], k);
            keep(k, s_card[i].empty, sizeof(s_card[i].empty));
        }
        ok = nvs_commit(s_nvs) == ESP_OK && ok;
        cmd(0, SP_CMD_DEFAULTS, none, 4);
        note(ok ? "Forgot what the slots were learned to look like" : "Could not save that it was forgotten");
        return;
    }
    if (a->cmd == SHELF_ACROSS) {
        if (a->arg < 2 || a->arg > RACK_ACROSS_MAX || a->arg % 2) return;
        s_across = a->arg;
        if (nvs_set_u8(s_nvs, "across", (uint8_t)a->arg) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) ESP_LOGW(TAG, "could not save slots across");
        return;
    }
    if (a->cmd == SHELF_FLASH) {
        bool nb;
        if (a->arg < 0 || a->arg > 1 || a->slot < 1 || a->slot > SP_CHAIN_MAX || a->slot > s_on_chain[a->arg] + 1) { note("No such bay board"); return; }
        const char *why = program(a->arg, a->slot - 1, true, &nb);
        pump(3000);
        enumerate();
        if (why) note("Bay board %d on chain %c: %s", a->slot, 'A' + a->arg, why);
        return;
    }
    if (a->cmd == SHELF_YES) { lk_yes(s_lk, now_ms()); return; }
    if (a->cmd == SHELF_NO) { lk_no(s_lk, now_ms()); return; }
    if (a->cmd == SHELF_PICK) { lk_pick(s_lk, a->text, now_ms()); return; }
    if (a->cmd == SHELF_FOR) { lk_use(s_lk, a->text, now_ms()); return; }
    if (a->cmd == SHELF_BRAND) { lk_brand(s_lk, a->text, now_ms()); return; }
    if (a->cmd == SHELF_HUE) { lk_color(s_lk, a->text, now_ms()); return; }
    if (a->cmd == SHELF_PAGE) { lk_page(s_lk, a->arg, now_ms()); return; }
    int i = (a->slot - 1) / 2;
    uint8_t s = (uint8_t)((a->slot - 1) % 2);
    if (a->slot < 1 || i >= s_n) { note("There is no slot %d", a->slot); return; }
    uint8_t node = s_card[i].node;
    if (a->cmd >= SHELF_OFFER && a->cmd <= SHELF_LINK) { link_ask(a, &s_card[i], s); return; }
    if (a->cmd == SHELF_TAG_TEST) { tag_test(a, &s_card[i], s); return; }
    if (a->cmd == SHELF_USE || a->cmd == SHELF_NAME) {
        card_t *c = &s_card[i];
        if (a->cmd == SHELF_NAME) memcpy(c->label[s], a->text, sizeof(c->label[s]));
        else {
            if (c->off[s] && a->arg) c->map.known[s] = false;       // its sensor says, within a second
            c->off[s] = !a->arg;
        }
        kept_set_t set = {.off = {c->off[0], c->off[1]}};
        memcpy(set.label, c->label, sizeof(set.label));
        char k[12];
        set_key(c, k);
        if (nvs_set_blob(s_nvs, k, &set, sizeof(set)) != ESP_OK || nvs_commit(s_nvs) != ESP_OK) note("Slot %s could not save it", sn(a->slot));
        return;
    }
    if (a->cmd == SHELF_TOF) {
        uint8_t d[4] = {(uint8_t)s, (uint8_t)a->text[0], (uint8_t)a->text[1], (uint8_t)a->text[2]};
        cmd(node, SP_CMD_TOF, d, 4);
        return;
    }
    if (a->cmd == SHELF_GAUGE) {                            // both are in text
        card_t *c = &s_card[i];
        memcpy(&c->gauge[s], a->text, sizeof(c->gauge[s]));
        c->about[s] = 0;
        char k[12];
        gauge_key(c, k);
        keep(k, c->gauge, sizeof(c->gauge));
        return;
    }
    if (a->cmd == SHELF_EMPTY_LIGHT) {                      // its red, green and blue are in text
        uint32_t v[4] = {0};
        card_t *c = &s_card[i];
        memcpy(v, a->text, 12);
        memcpy(c->empty[s], v, sizeof(v));
        c->empty_next[s] = (now_ms() + EMPTY_AGAIN_MS) | 1;
        char k[12];
        empty_key(c, k);
        keep(k, c->empty, sizeof(c->empty));
        return;
    }
    if (a->cmd == SHELF_WHITE) {
        if (!(s_card[i].st.sensors & SP_N_COLOR(s))) { note("Slot %s: its color sensor does not work", sn(a->slot)); return; }
        s_card[i].white_asked[s] = now_ms();
        cmd(node, SP_CMD_COLOR, &s, 1);
        note("Slot %s: reading the white paper", sn(a->slot));
    } else if (a->cmd == SHELF_LOCATE || a->cmd == SHELF_BLINK) {
        uint8_t d[2] = {a->cmd == SHELF_BLINK ? 3 : (uint8_t)(1 << s), (uint8_t)(a->arg > 255 ? 255 : a->arg)};
        for (int k = 0; k < 2; k++) if (d[0] & 1 << k) s_locate[i * 2 + k] = a->arg ? now_ms() + (uint32_t)a->arg * 1000 : 0;
        if (a->cmd == SHELF_LOCATE) cmd(node, SP_CMD_BLINK, d, 2);
        else if (!ask(node, node, SP_CMD_BLINK, d, 2, 2, 400)) note("Bay board %d on chain %c did not answer", (node - 1) % SP_CHAIN_MAX + 1, node > SP_CHAIN_MAX ? 'B' : 'A');
    }
    else if (a->cmd == SHELF_COLOR) cmd(node, SP_CMD_COLOR, &s, 1);
    else if (a->cmd == SHELF_CALIBRATE) {
        uint8_t d[2] = {s, (uint8_t)a->arg};
        const char *what = a->arg == SP_CAL_FULL ? "full" : a->arg == SP_CAL_EMPTY ? "empty" : "nothing";
        if (!ask(node, node, SP_CMD_CALIBRATE, d, 2, 1, 1500)) note("Slot %s did not answer", sn(a->slot));
        else if (s_ack.result == SP_OK) note("Slot %s now knows how %s looks", sn(a->slot), what);
        else if (s_ack.result == SP_E_ARG) note("Slot %s: full and empty look the same to its sensor", sn(a->slot));
        else if (s_ack.result == SP_E_SENSOR) note("Slot %s: its distance sensor sees nothing", sn(a->slot));
        else note("Slot %s could not save it", sn(a->slot));
    }
}

static void on_cloud(cloud_result_t *r)
{
    if (r->kind == CR_KEYS) {
        if (r->ok) {
            uint8_t m[SP_KEYS_LEN], d[8];
            memcpy(m, r->uid, 4);
            m[4] = r->more;
            memcpy(m + 5, r->keys, 96);
            sp_tx_t t;
            int n;
            sp_tx_begin(&t, SP_MSG_KEYS, m, sizeof(m));
            while ((n = sp_tx_next(&t, d)) > 0) if (!bus_send(SP_ID(SP_K_MSG_DOWN, r->node), d, n)) break;
            memset(m, 0, sizeof(m));
        } else cmd(r->node, SP_CMD_NO_KEYS, r->uid, 4);
        memset(r, 0, sizeof(*r));
        return;
    }
    if (!r->len) {                                          // a spool with no tag
        for (int i = 0; i < s_n; i++) {
            card_t *c = &s_card[i];
            int s = r->slot;
            if (c->id != r->card || !c->plain_asked[s]) continue;      // gone since
            c->plain_asked[s] = false;
            if (!r->ok) { c->plain_retry[s] = now_ms() + RETRY_MS; continue; }
            c->plain[s] = true;
            memcpy(c->plain_rgb[s], (uint8_t[4]){r->r, r->g, r->b, r->has_color}, 4);
            card_save(c);
        }
        return;
    }
    tag_t *t = tag_find(r->uid, r->len);
    if (!t) return;
    t->asked = false;
    if (t->stale) {
        t->stale = false;
        if (!t->done || t->again) read_again(t, now_ms());
        return;
    }
    if (!r->ok) { t->retry = now_ms() + RETRY_MS; return; }
    t->done = true;
    free(t->data);
    t->data = NULL;
    t->n = 0;
    strlcpy(t->name, r->name, sizeof(t->name));
    strlcpy(t->material, r->material, sizeof(t->material));
    t->info = r->info;
    t->has_color = r->has_color; t->r = r->r; t->g = r->g; t->b = r->b;
    t->again = false;
    if (t->by_id && t->read) { t->by_id = false; t->again = true; read_again(t, now_ms()); }      // read meanwhile
    t->use = r->use;
    t->has_left = r->has_left;
    t->left = r->left;
    t->core = r->core;
    t->full = r->full;
    t->net = r->net;
    t->presumed = r->presumed;
    t->measured = r->measured;
    strlcpy(t->item, r->item, sizeof(t->item));
    if (r->use && !s_links) {                               // it did not use to say, or older firmware did not keep it
        s_links = true;
        for (int i = 0; i < TAGS; i++)
            if (s_tags[i].used && s_tags[i].done && !s_tags[i].use && !s_tags[i].asked) { s_tags[i].again = true; read_again(&s_tags[i], now_ms()); }
    }
    save_all();
}

// How much of a tag's data its message takes up, from where that starts. 0: there is none.
static int message_end(const uint8_t *d, int n, int at)
{
    while (at + 1 < n) {
        if (d[at] == 0x00) { at++; continue; }
        int len = d[at + 1], head = 2;
        if (len == 0xFF) {
            if (at + 3 >= n) return 0;
            len = d[at + 2] << 8 | d[at + 3];
            head = 4;
        }
        if (d[at] == 0x03) return len ? at + head + len : 0;
        if (d[at] == 0xFE) return 0;
        at += head + len;
    }
    return 0;
}

// Whether what was read of a tag holds what it says of its spool.
static bool named(const tag_t *t)
{
    if (t->t.type == SP_TAG_MIFARE_CLASSIC) return (t->t.ok & 3) == 3;      // its first two sectors
    const uint8_t *d = t->data;
    if (t->n < 20) return false;
    int end = 0, all = 0;                                   // all: what it says it holds
    if (t->t.type == SP_TAG_NTAG) {
        if (d[12] == 0xE1) { end = message_end(d, t->n, 16); all = 16 + d[14] * 8; }
    } else if ((d[0] == 0xE1 || d[0] == 0xE2) && d[1] >> 6 == 1) {
        end = message_end(d, t->n, d[2] ? 4 : 8);
        all = d[2] * 8;
    } else return false;                                    // it starts with neither: read badly
    // Without a message its maker has a layout of its own, all of them in the first 180 bytes.
    if (!end) end = all && all < 180 ? all : 160;
    return t->n >= (end < SP_TAG_DATA_MAX ? end : SP_TAG_DATA_MAX);
}

// In a slot, silent there, and never read: it only rolled past the antenna.
static bool only_id(const tag_t *t, uint32_t now)
{
    if (t->read || (t->done && !t->again) || now - t->seen < BY_ID_MS) return false;
    for (int k = 0; k < s_n * 2; k++) {
        const sm_tag_t *m = sm_in(&s_card[k / 2].map, k % 2);
        if (m && !m->present && m->len == t->t.uid_len && !memcmp(m->uid, t->t.uid, m->len)) return true;
    }
    return false;
}

static void every_second(void)
{
    static bool was_ready;
    uint32_t now = now_ms();
    bool ready = cloud_ready();
    // Tags read before pairing were read without keys.
    if (ready && !was_ready) {
        bool again = false;
        for (int i = 0; i < TAGS; i++) {
            tag_t *t = &s_tags[i];
            if (t->used && !t->done && !t->asked && t->t.type == SP_TAG_MIFARE_CLASSIC && t->t.units < 16) { t->read = false; t->seen = now; again = true; }
        }
        if (again) cmd(0, SP_CMD_RESCAN, NULL, 0);
    }
    was_ready = ready;
    for (int i = 0; i < s_n; i++) {
        card_t *c = &s_card[i];
        if (c->online && now - c->heard > OFFLINE_MS) { c->online = false; ESP_LOGW(TAG, "bay %d stopped answering", i + 1); }
        if (sm_tick(&c->map, now)) card_save(c);
        // A message lost on the way: what the card counts and what we know stay different.
        int have = c->sides;
        for (int k = 0; k < SM_TAGS; k++) have += c->map.tag[k].used && c->map.tag[k].present;
        for (int s = 0; s < 2; s++) {
            look_at_untagged(c, s, ready, have);
            bool stray = have != c->st.tags;
            for (int k = 0; k < SM_TAGS; k++) stray |= c->map.tag[k].used && c->map.tag[k].present && c->map.tag[k].slot != 1 - s;
            look_at_empty(c, s, stray, now);
            look_at_near(c, s, now);
            if (c->white_asked[s] && now - c->white_asked[s] > COLOR_MS) { c->white_asked[s] = 0; note("Slot %s: its color sensor did not answer", sn(i * 2 + s + 1)); }
        }
        for (int k = 0; k < SM_TAGS; k++) {
            const sm_tag_t *m = &c->map.tag[k];
            tag_t *t = c->online && m->used && m->present ? tag_find(m->uid, m->len) : NULL;
            if (!t || t->read || (t->done && !t->again) || now - t->seen < UNREAD_MS) continue;
            t->seen = now;
            uint8_t id[7] = {0};
            memcpy(id, m->uid, m->len < 7 ? m->len : 7);
            cmd(c->node, SP_CMD_READ, id, 7);
        }
        if (!c->online || !c->have_st || have == c->st.tags) c->mismatch = 0;
        else if (!c->mismatch) c->mismatch = now;
        else if (now - c->mismatch > MISMATCH_MS) {
            c->mismatch = 0;
            c->sides = 0;
            for (int k = 0; k < SM_TAGS; k++) {
                sm_tag_t m = c->map.tag[k];
                if (m.used && m.present) sm_gone(&c->map, m.uid, m.len, now);
            }
            cmd(c->node, SP_CMD_RESEND, NULL, 0);
        }
    }
    for (int i = 0; ready && i < TAGS; i++) {
        tag_t *t = &s_tags[i];
        if (!t->used || (!t->read && !only_id(t, now)) || (t->done && !t->again) || t->asked || (t->retry && (int32_t)(t->retry - now) > 0) || !tag_on_shelf(t)) continue;
        // With the color of the slot it is in. A tag whose slot is not known goes without,
        // after a wait: moving a spool may still settle it.
        cloud_color_t col = {0};
        bool placed = false, wait = false;
        for (int k = 0; k < s_n * 2; k++) {
            const sm_tag_t *m = sm_in(&s_card[k / 2].map, k % 2);
            if (!m || m->len != t->t.uid_len || memcmp(m->uid, t->t.uid, m->len)) continue;
            placed = true;
            wait = slot_color(&s_card[k / 2], k % 2, &col) == 0;
        }
        if (wait || (!placed && now - t->seen < COLOR_MS)) continue;
        // Without what names it nuvoxel.com cannot say what it is: read it again.
        if (t->read && !named(t) && t->poor < POOR_MAX) {
            t->poor++;
            t->read = false;
            t->seen = now - UNREAD_MS + POOR_MS;
            continue;
        }
        if (t->again && !named(t) && t->use != TU_LINKED) { t->again = false; continue; }      // what is known says more
        if (!t->read) t->by_id = true;
        t->asked = cloud_ask_scan(&t->t, t->data, t->n, &col, 0, 0);
    }
    // Boards that cannot say hello: blank, or on a chain where nothing was found.
    if (now - s_enum_at > RETRY_MS)
        for (int c = 0; c < 2; c++) if (!s_on_chain[c] && !s_tail[c] && bus_present(c)) s_want_enum = true;
    // A board went away and something else is there now: it was swapped for another.
    for (int i = 0; i < s_n; i++) {
        card_t *c = &s_card[i];
        int ch = i >= s_on_chain[0], pos = ch ? i - s_on_chain[0] : i;
        if (c->online) { c->missed = false; continue; }
        if (c->missed || now - c->heard < 2 * OFFLINE_MS) continue;
        if (pos ? c[-1].online && !(c[-1].st.flags & SP_S_LAST) : bus_present(ch)) { c->missed = true; s_want_enum = true; }
    }
    // One that is there and does not answer gets a few more goes.
    if (!s_tail[0] && !s_tail[1]) s_again = 0;
    else if (now - s_enum_at > RETRY_MS && s_again < 3) { s_again++; s_want_enum = true; }
}

static void task(void *arg)
{
    (void)arg;
    uint32_t second = 0;
    int up = 0;
    uint8_t here = 0;
    size_t hn = 1;
    size_t ln = sizeof(s_learned);
    if (nvs_get_blob(s_nvs, "learned", &s_learned, &ln) != ESP_OK || ln != sizeof(s_learned)) memset(&s_learned, 0, sizeof(s_learned));
    uint8_t across;
    if (nvs_get_u8(s_nvs, "across", &across) == ESP_OK && across >= 2 && across <= RACK_ACROSS_MAX && across % 2 == 0) s_across = across;
    uint8_t tape;
    if (nvs_get_u8(s_nvs, "tape", &tape) == ESP_OK && (tape == 30 || tape == 60)) s_tape = tape;
    s_have = nvs_get_blob(s_nvs, "here", &here, &hn) == ESP_OK && here;
    while (!s_have) {                                       // a Panel without a shelf stays here
        up = bus_power() ? up + 1 : 0;
        if (up >= 10) s_have = true;
        else vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "there is a shelf");
    bus_start();
    leds_start();
    if (!bus_power()) note("The shelf has no 5 V power");
    up = 0;
    for (;;) {
        ask_t a;
        if (!bus_power()) {
            if (s_power) { s_power = false; bus_enable(false); note("The shelf has no 5 V power"); }
            for (int i = 0; i < s_n; i++) s_card[i].online = false;
            up = 0;
            while (xQueueReceive(s_cmds, &a, 0) == pdTRUE)
                if (a.cmd == SHELF_REMOVE) {
                    uint8_t no = 0;
                    if (nvs_set_blob(s_nvs, "here", &no, 1) == ESP_OK) nvs_commit(s_nvs);
                    s_have = false;                         // its power coming back finds it again
                }
            publish();
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (!s_power) {
            if (++up < 10) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
            s_power = s_have = true;
            bus_enable(true);
            pump(1500);                                     // the boards start and find their sensors
            enumerate();
        }
        for (uint32_t t = now_ms(); now_ms() - t < 50;) {
            bus_frame_t f;
            turns();
            if (bus_recv(&f, 10)) on_frame(&f);
        }
        cloud_result_t r;
        while (cloud_result(&r)) on_cloud(&r);
        while (xQueueReceive(s_cmds, &a, 0) == pdTRUE) do_ask(&a);
        if (s_want_enum) enumerate();
        take_changed();
        if (now_ms() - second > 1000) { second = now_ms(); every_second(); }
        link_run();
        publish();
    }
}

void shelf_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_cmds = xQueueCreate(8, sizeof(ask_t));
    s_view = heap_caps_calloc(1, sizeof(*s_view), MALLOC_CAP_SPIRAM);
    s_tags = heap_caps_calloc(TAGS, sizeof(tag_t), MALLOC_CAP_SPIRAM);
    s_lk = heap_caps_calloc(1, sizeof(*s_lk), MALLOC_CAP_SPIRAM);
    s_lk_view = heap_caps_calloc(1, sizeof(*s_lk_view), MALLOC_CAP_SPIRAM);
    s_changed = heap_caps_calloc(CHANGED_MAX, sizeof(*s_changed), MALLOC_CAP_SPIRAM);
    uint8_t *b = heap_caps_malloc((SP_NODES + 1) * SP_MSG_MAX, MALLOC_CAP_SPIRAM);
    assert(s_view && s_tags && s_lk && s_lk_view && s_changed && b);
    for (int i = 0; i <= SP_NODES; i++) s_rx[i] = (sp_rx_t){.buf = b + i * SP_MSG_MAX, .cap = SP_MSG_MAX};
    ESP_ERROR_CHECK(nvs_open("shelf", NVS_READWRITE, &s_nvs));
    rack_load();
    bus_init();
    cloud_start();
    xTaskCreatePinnedToCore(task, "shelf", 8192, NULL, 6, NULL, 1);   // writes flash: an internal stack
}

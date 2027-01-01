// NuVoxel Panel with a shelf on its J7 breakout: what the shelf is made of and what is in it.
// Every Panel has this; it does nothing until a breakout with its 5 V is found.
//
//   shelf_core.c  one task owns the bus and all of this: numbers the bay boards, programs
//                 them, matches tags to slots
//   shelf_bus.c   the wires: CAN, the two chains' data lines, the shared clock
//   shelf_cloud.c asks nuvoxel.com for tag keys, and what a tag is
//   shelf_tags.c  asks it which spool a tag of one's own is on (tag_link.c: the steps; tag_item.c: its answers)
//   shelf_logo.c  the logos of the brands on the screen
//   shelf_leds.c  the tape along the front (front_light.h: what it says)
//   shelf_ui.c    the screen            shelf_api.c  HTTP and serial console
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "front_light.h"
#include "rack_layout.h"
#include "slot_light.h"
#include "shelf_proto.h"
#include "tag_link.h"

#define BAYS_MAX   SP_NODES
#define SLOTS_MAX  (BAYS_MAX * 2)

// Why nothing is offered for a tag, though it is read.
typedef enum { CLASH_NONE = 0, CLASH_TWO_SPOOLS, CLASH_TWO_SLOTS } tag_clash_t;     // tags of two spools in one slot; one ID in two

typedef enum { SL_OFFLINE = 0, SL_EMPTY, SL_FULL } slot_state_t;

typedef struct {
    slot_state_t state;
    bool     sensor;             // its distance sensor works
    bool     color_sensor;       // so does its color sensor
    bool     taught;             // its distances were taught
    uint16_t mm;                 // SP_MM_NONE: nothing in range
    bool     tagged;             // we know which tag is in it
    char     uid[17];
    bool     looked_up;          // nuvoxel.com has answered for the tag
    uint8_t  use, clash;         // tag_use_t: is the tag on one of the owner's spools; tag_clash_t
    char     item[40];           // that spool, on nuvoxel.com
    char     name[48], material[20];
    spool_info_t info;
    bool     has_color;
    uint8_t  r, g, b;
    bool     off;                // not used: whatever its sensors say, it is empty
    char     at[8];              // which one it is: "A1", or as nuvoxel.com names it
    uint16_t cell;               // where it stands (rack_layout.h)
    char     label[16];          // what its owner calls it, "" nothing
    bool     located;            // its lights are on for somebody looking for it
    uint8_t  front;              // front_t: what its light at the front says
    bool     plain;              // full, and its spool has no tag; its color is the one measured
    bool     measured;           // light[] is what its color sensor read of this spool
    bool     learned;            // not taught: it goes by what the other slots were taught
    bool     white_taught;       // it has read white paper, so its readings can become a color
    uint32_t light[4];           // r, g, b, ir: lit minus unlit, as read, with the slot's own in it
    bool     empty_known;
    uint32_t empty[4];           // what it reads with nothing in it (slot_light.h)
    bool     has_percent;        // how much is left, as recorded on nuvoxel.com; left is then LEFT_NONE
    bool     about;              // has_percent, but worked out from its distance
    uint8_t  percent;
    uint8_t  left;               // left_t: roughly, from its distance
    bool     box;                // and surely in its cardboard box
    uint8_t  tell;               // percent, when it is worth telling nuvoxel.com: one of the owner's spools, a fine reading, shown long enough (left_steady). 0: not
    uint8_t  record;             // 1 + the percent nuvoxel.com has on record for it, 0 none
    bool     finely, gauged;     // reading is known; zero and low are
    uint16_t across;            // how far across its filament is by that, in tenths of a mm
    int16_t  reading, zero, low; // what SP_MSG_LEFT says, and what it is compared with (left_cal_t)
    uint32_t dark[4];            // SHELF_TEST: unlit
    uint8_t  raw[3];             // SHELF_TEST: its distance sensor's status, coarse and fine
} shelf_slot_t;

typedef struct {
    bool     online;
    uint8_t  node, fw, type, flags;    // type: SP_TYPE_*, flags: SP_S_*
    uint32_t id;
    uint8_t  tags;               // tags answering
    bool     counted, signaled;  // the two that follow were sent
    uint16_t nfc[SP_NFC_COUNTS]; // NF_*, over the last SP_NFC_MS
    uint8_t  signal[SP_SIGNAL_LEN]; uint16_t signals;   // SHELF_SIGNAL's latest, and how many there were
    bool     unplaced;           // one of them could be in either slot
} shelf_bay_t;

typedef struct {
    uint32_t     version;        // changes with every change
    bool         present;        // there is a shelf, now or since before (its power can be off)
    bool         power;          // the breakout has its 5 V
    uint8_t      tape;           // LEDs in a meter of the tape
    bool         testing, tape_lit;  // SHELF_TEST is on; it holds the tape lit
    bool         working;        // programming a board
    struct {                     // a spool being put away (front_light.h)
        uint8_t  step, slot, wrong;     // put_step_t; from 1, 0 none
        char     name[48], item[40];
        uint16_t count;          // how many reached their slot since the start, and the last of them
        char     done[40];
        uint8_t  done_slot;
    } put;
    int          bays;
    int          across;         // slots in one row of a rack nobody described
    char         rack[40];       // the rack it is in on nuvoxel.com, "" not said
    int          cols, cells;    // the grid the slots stand in
    shelf_bay_t  bay[BAYS_MAX];
    shelf_slot_t slot[SLOTS_MAX];   // slot number n (from 1) is slot[n - 1]
    char         note[96];       // what it is doing, or what is wrong; "" when nothing
} shelf_view_t;

void     shelf_start(void);
bool     shelf_present(void);
uint32_t shelf_version(void);
const char *shelf_board_name(uint8_t type);             // "bay"
void     shelf_view(shelf_view_t *out);

typedef enum { SHELF_LOCATE = 1, SHELF_CALIBRATE, SHELF_COLOR, SHELF_WHITE, SHELF_RESCAN, SHELF_ENUMERATE, SHELF_FLASH, SHELF_USE, SHELF_NAME, SHELF_REMOVE, SHELF_ACROSS, SHELF_BLINK,
               SHELF_OFFER, SHELF_SIDE, SHELF_UNLINK, SHELF_YES, SHELF_NO, SHELF_LINK, SHELF_PICK, SHELF_BRAND, SHELF_HUE, SHELF_PAGE,
               SHELF_TEST, SHELF_FORGET, SHELF_READERS, SHELF_SIGNAL, SHELF_TUNE, SHELF_TAPE, SHELF_EMPTY_LIGHT, SHELF_TOF, SHELF_LIGHT, SHELF_PUT, SHELF_FOR, SHELF_TAG_TEST, SHELF_GAUGE } shelf_cmd_t;
// slot from 1. arg: LOCATE seconds (0: off); CALIBRATE SP_CAL_*; FLASH chain (0 A, 1 B), slot being the
// position on it from 1. WHITE: read the white paper that is in the slot now. Queued; the outcome is in view.note.
// REMOVE: forget that there was a shelf, when its power is off.
// LOCATE lights one slot (the tape and its white light); BLINK both slots of the bay that slot is in, to
// tell which board it is.
// ACROSS: arg slots in a row, an even number.
// USE: arg 0, the slot is not used; 1, it is.
// TEST, for trying the sensors out: arg seconds (0: off) + 256 to hold the white lights lit + 512 for the tape.
// READERS: arg 0, all read when they like; 1, they take turns; 1 + n, only the n-th bay reads. Not kept.
// SIGNAL: each reader says how well it hears the tags there. TUNE, for trying readers out: slot the bay (0: all),
// arg four hex digits, SP_TUNE_* from the top one, f for the chip's own. Not kept.
// TAPE: arg LEDs in a meter of the tape along the front, 30 or 60.
// FORGET what slots nobody taught go by, every slot's white, and what it reads when empty.
// Its tag (tag_link.h): OFFER which spool is it on; SIDE add the spool's other side; UNLINK take it off. YES and
// NO answer what shelf_link_view shows. LINK and PICK: shelf_link, shelf_link_pick.
// FOR: shelf_link_for. TAG_TEST: shelf_tag_test.
// PAGE: arg, the first of the choices wanted, from 0. BRAND and HUE: shelf_link_brand, shelf_link_color.
bool shelf_link(int slot, const char *item, bool move); // put the slot's tag on this spool
bool shelf_link_pick(const char *item);                 // one of the choices shown
bool shelf_link_for(const char *key);                   // what the tag is for, one of those shown
// A test tool (tag_test.h), over HTTP only: a pattern on all of the blank tag in this slot, or the whole tag back.
bool shelf_tag_test(int slot, const char *uid, bool write);
typedef struct {
    enum { TT_NONE = 0, TT_RUNNING, TT_DONE, TT_FAILED } step;
    bool     write;
    int      slot;
    char     uid[17], why[80];      // why: TT_FAILED
    sp_tag_t t;                     // not write: what was read
    int      n;
    uint8_t  data[SP_TAG_DATA_MAX];
} tag_test_t;
void shelf_tag_tested(tag_test_t *out);                 // the last one. Large: not on a stack
bool shelf_link_brand(const char *key);                 // only the choices of this brand, "" all
bool shelf_link_color(const char *key);
void     shelf_link_view(lk_view_t *out);               // which step it is at. Large: not on a stack
uint32_t shelf_link_version(void);                      // changes with it
void shelf_tags_changed(const tag_uid_t *uid, int n);   // forget what is known of these, and look them up again
// The spool to put away: its id on nuvoxel.com, its tags' IDs in hex (n 0: it has none), and the slot it goes in
// (slot from 1, else board and side; neither: an empty one).
typedef struct { char item[40], name[48], uid[PUT_UIDS][17]; int n, slot, seconds; uint32_t board; uint8_t side; } put_ask_t;
bool shelf_put(const put_ask_t *a);                     // NULL: stop
void shelf_put_ask(const char *item);                   // ask nuvoxel.com where it goes, then start (shelf_tags.c)
uint32_t shelf_put_version(void);                       // changes with what that came to
void shelf_put_said(char *out, int n);
bool shelf_light(uint64_t slots, int seconds);          // these slots, bit 0 the first, blink; all others stop. 0: none
bool shelf_blink_board(uint32_t board, int seconds);    // by its id; false: not on this shelf
void shelf_set_rack(const rack_map_t *m);               // kept across a restart. Zeroed: not in one
bool shelf_do(shelf_cmd_t cmd, int slot, int arg);
bool     shelf_tof(int slot, int what, int reg, int value);   // SP_TOF_*: look into its distance sensor
int      shelf_tof_seen(uint8_t *out);                         // the last SP_MSG_TOF, SP_TOF_LEN bytes; how many came, 0 none. out[1]: the bay, from 0
bool     shelf_empty_light(int slot, const uint32_t rgb[3]);   // what it read while empty, when that is known already
bool     shelf_gauge(int slot, int zero, int low);             // left_cal_t of this slot, kept. 0, 0: none, so typical values are used
bool shelf_name(int slot, const char *name);            // cut to what label holds; "" for none

// ── shelf_print.c ──────────────────────────────────────────────────────────────────
typedef struct { char id[40], name[40], detail[56]; bool ready; } shelf_printer_t;
#define SHELF_PRINTERS 8
void shelf_printers_ask(void);                          // get the owner's label printers from nuvoxel.com
int  shelf_printers(shelf_printer_t *out);              // how many (out holds SHELF_PRINTERS); -1: not known yet
void shelf_print(const shelf_slot_t *s, const char *printer);
uint32_t shelf_print_version(void);                     // changes with the list and with what it says
void shelf_print_said(char *out, int n);                // how it is going, "" nothing to say

// ── shelf_bus.c ────────────────────────────────────────────────────────────────────
typedef struct { uint32_t id; bool ext; uint8_t len; uint8_t d[8]; } bus_frame_t;
void bus_init(void);                                    // only looks for power
void bus_start(void);                                   // there is a breakout: the rest
bool bus_power(void);                                   // SHELF_ON
void bus_enable(bool on);                               // CAN on; off also holds the lines low
bool bus_send(uint32_t id, const uint8_t *d, int len);
bool bus_recv(bus_frame_t *f, int ms);
void bus_select(int chain, bool on);                    // pull a chain's data line low
bool bus_present(int chain);                            // something is plugged into it
// Program the first board of a chain over its two wires. force: even if it is not blank.
// NULL when done, else why not (static text).
const char *bus_program(int chain, const uint8_t *image, uint32_t len, bool force, bool *not_blank);

// ── shelf_cloud.c ──────────────────────────────────────────────────────────────────
typedef struct {
    enum { CR_KEYS = 1, CR_SCAN } kind;
    bool    ok;
    uint8_t uid[8], len;         // len 0: a scan of a spool with no tag, in this slot:
    uint32_t card;
    uint8_t slot;
    // keys
    uint8_t node, more, keys[96];
    // scan
    uint8_t use;                 // tag_use_t
    char    item[40];            // the owner's spool it is on, "" none
    char    name[48], material[20];
    spool_info_t info;
    bool    has_color;
    uint8_t r, g, b;
    bool    has_left;            // how much is left of that spool, in percent
    uint8_t left;
    uint16_t core, net, full;    // spool_item_t
    bool    presumed, measured;
} cloud_result_t;
void cloud_start(void);
bool cloud_ready(void);                                 // connected and paired
bool cloud_ask_keys(uint8_t node, const uint8_t uid[4], uint8_t set);
typedef struct { bool have; uint32_t light[4], white[3]; } cloud_color_t;   // white[0] 0: not taught
// t NULL: a spool with no tag, in this card's slot. Copies what it is given.
bool cloud_ask_scan(const sp_tag_t *t, const uint8_t *data, int n, const cloud_color_t *color, uint32_t card, uint8_t slot);
bool cloud_result(cloud_result_t *out);                 // false when none is waiting

// ── shelf_tags.c ───────────────────────────────────────────────────────────────────
bool tags_ask(const lk_act_t *a);                       // false: busy. Both only from the shelf's task
lk_answer_t *tags_answer(void);                         // NULL when none is waiting. free() it

// ── shelf_logo.c ───────────────────────────────────────────────────────────────────
#define SHELF_LOGO_W 148
#define SHELF_LOGO_H 40
#define SHELF_LOGO_BYTES (SHELF_LOGO_W * SHELF_LOGO_H * 2)   // RGB565 on white, rows from the top
// The logo of a brand: a number that stands for it, 0 while there is none. Copied to px (may be NULL)
// unless that is the one it has already. ask: it is on the screen, so get it when it is not known.
// Never waits for the network. Only the screen's task calls this.
uint32_t shelf_logo(const char *brand, bool ask, uint32_t have, uint8_t *px);

void leds_start(void);
void shelf_api_start(void);                             // the console commands
struct cJSON;
void shelf_message(const char *what, const struct cJSON *o);   // "layout", "locate", "put-away" or "tags", from nuvoxel.com
char *shelf_put_json(void);                             // a spool was put in its slot; NULL nothing new
char *shelf_slots_json(bool again);                     // what is in which slot, NULL nothing new (fiq_report.c)
void shelf_caps(struct cJSON *caps);                    // what nuvoxel.com is told (fiq_report.c)
void shelf_api_register(void *httpd);                   // webapi.c

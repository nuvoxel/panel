// The e-ink screen's pages on the CrowPanel 2.13 Relay: what to show for the board's
// state, and what its wheel and buttons do. Plain C with no ESP-IDF: shelf_label.c
// feeds it the state and the keys, and draws what it renders; test/host renders every
// page to a picture.
//
// Controls (the help page says the same):
//   wheel up / down   choose: an item, a position, a menu line
//   wheel press       on the label: the shelf's list; on an item: pick it up; on a
//                     position: drop it there (a confirm page follows); press again: yes
//   hold the wheel    the menu: Device, Refresh shelf, Help, Screen test
//   top button        on the label: the top spool's details; elsewhere: back to the label
//   bottom button     on the label: the bottom spool's details; elsewhere: back (Exit)
//   hold a button     back to the label
//   a minute idle     back to the label
//   hold BOOT 5 s     forget the Wi-Fi (relay_main.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum { UI_NET_SETUP, UI_NET_JOINING, UI_NET_WRONG_PASSWORD, UI_NET_NOT_FOUND, UI_NET_FAILED, UI_NET_UP } ui_net_t;
typedef enum { UI_SHELF_UNKNOWN, UI_SHELF_NONE, UI_SHELF_SET } ui_shelf_t;

typedef struct {
    char id[40];
    char title[64];
    char brand[40];
    char material[16];
    char color[32];
    char amount[16];
    int  slot;              // 1 is the leftmost; 0 when not said
    char slot_name[8];      // "Left", "Right", "3"
    bool movable;           // stands in the place itself, which has positions
    char where[80];
} ui_item_t;

#define UI_ITEMS_MAX 40

typedef struct {
    // Wi-Fi
    ui_net_t net;
    char ssid[33];          // the network it is set to join
    char ap[33];            // its own setup network, NuVoxel-Relay-XXXX
    bool ap_open;
    char ip[16];
    int  rssi;              // 0 when unknown
    bool offline_long;      // the network has been down a while (a short drop keeps the label)
    // nuvoxel.com
    bool registered;        // has a device token
    bool connected;
    bool paired;
    bool refused;           // HTTP 403: its identity does not match
    char code[12];          // the pairing code while unpaired
    // the shelf chosen for this screen
    ui_shelf_t shelf;
    char place[48];
    char within[48];
    int  slots;
    bool left_right;
    const ui_item_t *items;
    int  n_items;
    int  more;
    bool have_label;
    // the device
    char version[32];
    char hw[24];
    char update[48];        // "Up to date", "2026.12.18.001 available", ...
} ui_state_t;

// What the screen shows when nobody is using it.
typedef enum {
    UI_SCR_WIFI_SETUP, UI_SCR_WIFI_JOINING, UI_SCR_WIFI_FAILED, UI_SCR_CONNECTING, UI_SCR_REFUSED,
    UI_SCR_PAIR, UI_SCR_NO_SHELF, UI_SCR_LOADING, UI_SCR_LABEL,
} ui_screen_t;
ui_screen_t ui_resting(const ui_state_t *s);
// A screen that comes and goes in a few seconds (joining, connecting): shelf_label.c
// waits a moment before drawing it.
bool ui_screen_passing(ui_screen_t s);

typedef enum {
    UI_PG_REST, UI_PG_LIST, UI_PG_DETAIL, UI_PG_MOVE, UI_PG_CONFIRM, UI_PG_RESULT,
    UI_PG_MENU, UI_PG_DEVICE, UI_PG_HELP, UI_PG_TEST,
} ui_page_t;

typedef enum {
    UI_EV_UP, UI_EV_DOWN, UI_EV_PRESS, UI_EV_HOLD,          // the wheel
    UI_EV_TOP, UI_EV_BOTTOM, UI_EV_TOP_HOLD, UI_EV_BOTTOM_HOLD,
    UI_EV_IDLE,
} ui_ev_t;

typedef enum { UI_ACT_NONE, UI_ACT_MOVE, UI_ACT_REFRESH } ui_act_t;

typedef struct {
    ui_page_t page;
    ui_page_t from;         // where the detail page goes back to
    int cursor, top;        // the list: the chosen line and the first one shown
    int item;               // the item a detail, move or confirm page is about
    char item_id[40];       // the same, by id: the list may change under it
    int target;             // the position chosen on the move page
    int menu;
    bool busy;              // a move is being saved
    bool ok;
    char note[96];          // what the result page says
    ui_act_t act;           // asked of shelf_label.c; it clears it
} ui_t;

void ui_init(ui_t *u);
// A key. Returns true when the page may have changed.
bool ui_event(ui_t *u, const ui_state_t *s, ui_ev_t ev);
// The items changed (a new list from nuvoxel.com): keep pages pointing at the same item.
void ui_items_changed(ui_t *u, const ui_state_t *s);
// The move asked for (UI_ACT_MOVE, with u->item_id and u->target) was saved, or not.
void ui_move_done(ui_t *u, bool ok, const char *msg);
// Draw the page (the resting screen when page is UI_PG_REST). label is the shelf
// label from nuvoxel.com, or NULL.
void ui_render(const ui_t *u, const ui_state_t *s, const uint8_t *label, uint8_t *fb);
// The QR codes' text, for the host test.
void ui_pair_url(const char *code, char *out, int n);
void ui_wifi_qr(const char *ap, char *out, int n);

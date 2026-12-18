// See eink_ui.h.
#include "eink_ui.h"
#include <stdio.h>
#include <string.h>
#include "eink_gfx.h"

#define HEAD_H   20          // the black band at the top of a page
#define ROW_H    20
#define ROWS     5           // list and menu lines under the band
#define PAD      4
#define QR_SIDE  100         // 3 dots a module for a version 3 code: about 19 mm across

static const char *const MENU[] = { "Device", "Refresh shelf", "Help", "Screen test", "Back to the label" };
#define MENU_N ((int)(sizeof(MENU) / sizeof(MENU[0])))

ui_screen_t ui_resting(const ui_state_t *s)
{
    if (s->refused) return UI_SCR_REFUSED;
    if (s->net != UI_NET_UP) {
        // A short drop keeps the label: the shelf is still what it was.
        if (s->paired && s->have_label && s->shelf != UI_SHELF_NONE && !s->offline_long) return UI_SCR_LABEL;
        if (s->net == UI_NET_SETUP) return UI_SCR_WIFI_SETUP;
        return s->net == UI_NET_JOINING ? UI_SCR_WIFI_JOINING : UI_SCR_WIFI_FAILED;
    }
    if (!s->paired) return s->code[0] ? UI_SCR_PAIR : UI_SCR_CONNECTING;
    if (s->shelf == UI_SHELF_NONE) return UI_SCR_NO_SHELF;
    return s->have_label ? UI_SCR_LABEL : UI_SCR_LOADING;
}

bool ui_screen_passing(ui_screen_t s)
{
    return s == UI_SCR_WIFI_JOINING || s == UI_SCR_CONNECTING || s == UI_SCR_LOADING;
}

void ui_init(ui_t *u)
{
    memset(u, 0, sizeof(*u));
    u->page = UI_PG_REST;
}

// The shelf's own pages make sense only while its label is what rests on the screen.
static bool shelf_pages(const ui_state_t *s)
{
    return ui_resting(s) == UI_SCR_LABEL && s->shelf == UI_SHELF_SET && s->n_items > 0;
}

static void pick(ui_t *u, const ui_state_t *s, int i)
{
    if (i < 0) i = 0;
    if (i >= s->n_items) i = s->n_items - 1;
    u->item = i;
    strncpy(u->item_id, s->items[i].id, sizeof(u->item_id) - 1);
    u->item_id[sizeof(u->item_id) - 1] = 0;
}

static void open_detail(ui_t *u, const ui_state_t *s, int i, ui_page_t from)
{
    pick(u, s, i);
    u->from = from;
    u->page = UI_PG_DETAIL;
}

static void scroll_to(ui_t *u)
{
    if (u->cursor < u->top) u->top = u->cursor;
    if (u->cursor >= u->top + ROWS) u->top = u->cursor - ROWS + 1;
}

// Pick the item up: the move page, starting at where it stands.
static void pick_up(ui_t *u, const ui_state_t *s, ui_page_t from)
{
    const ui_item_t *it = &s->items[u->item];
    if (!it->movable || s->slots < 2) return;
    u->target = it->slot >= 1 && it->slot <= s->slots ? it->slot : 1;
    u->from = from;
    u->page = UI_PG_MOVE;
}

static const ui_item_t *at_slot(const ui_state_t *s, int slot, const char *except)
{
    for (int i = 0; i < s->n_items; i++)
        if (s->items[i].slot == slot && strcmp(s->items[i].id, except)) return &s->items[i];
    return NULL;
}

bool ui_event(ui_t *u, const ui_state_t *s, ui_ev_t ev)
{
    ui_page_t was = u->page;
    int c = u->cursor, it = u->item, tg = u->target, mn = u->menu;
    bool shelf = shelf_pages(s);
    if (ev == UI_EV_IDLE || ev == UI_EV_TOP_HOLD || ev == UI_EV_BOTTOM_HOLD) {
        u->page = UI_PG_REST;
        return u->page != was;
    }
    if (ev == UI_EV_HOLD) {
        u->page = UI_PG_MENU;
        u->menu = 0;
        return true;
    }
    switch (u->page) {
    case UI_PG_REST:
        if (!shelf) break;
        if (ev == UI_EV_TOP) open_detail(u, s, 0, UI_PG_REST);
        else if (ev == UI_EV_BOTTOM) open_detail(u, s, s->n_items > 1 ? 1 : 0, UI_PG_REST);
        else { u->page = UI_PG_LIST; u->cursor = u->top = 0; }
        break;
    case UI_PG_LIST:
        if (!shelf) { u->page = UI_PG_REST; break; }
        if (ev == UI_EV_UP && u->cursor > 0) u->cursor--;
        else if (ev == UI_EV_DOWN && u->cursor < s->n_items - 1) u->cursor++;
        else if (ev == UI_EV_PRESS) {
            pick(u, s, u->cursor);
            if (s->items[u->item].movable && s->slots >= 2) pick_up(u, s, UI_PG_LIST);
            else open_detail(u, s, u->cursor, UI_PG_LIST);
        } else if (ev == UI_EV_TOP) open_detail(u, s, u->cursor, UI_PG_LIST);
        else if (ev == UI_EV_BOTTOM) u->page = UI_PG_REST;
        scroll_to(u);
        break;
    case UI_PG_DETAIL:
        if (!shelf) { u->page = UI_PG_REST; break; }
        if (ev == UI_EV_UP && u->item > 0) pick(u, s, u->item - 1);
        else if (ev == UI_EV_DOWN && u->item < s->n_items - 1) pick(u, s, u->item + 1);
        else if (ev == UI_EV_PRESS) {
            ui_page_t back = u->from;
            pick_up(u, s, UI_PG_DETAIL);
            if (u->page == UI_PG_MOVE) u->cursor = u->item; else u->from = back;
        } else if (ev == UI_EV_TOP) u->page = UI_PG_REST;
        else if (ev == UI_EV_BOTTOM) {
            u->page = u->from == UI_PG_LIST ? UI_PG_LIST : UI_PG_REST;
            if (u->page == UI_PG_LIST) { u->cursor = u->item; scroll_to(u); }
        }
        break;
    case UI_PG_MOVE:
        if (!shelf) { u->page = UI_PG_REST; break; }
        if (ev == UI_EV_UP && u->target > 1) u->target--;
        else if (ev == UI_EV_DOWN && u->target < s->slots) u->target++;
        else if (ev == UI_EV_PRESS) {
            if (u->target == s->items[u->item].slot) {        // put back where it was
                u->page = UI_PG_LIST; u->cursor = u->item; scroll_to(u);
            } else u->page = UI_PG_CONFIRM;
        } else if (ev == UI_EV_TOP) u->page = UI_PG_REST;
        else if (ev == UI_EV_BOTTOM) {
            if (u->from == UI_PG_DETAIL) u->page = UI_PG_DETAIL;
            else { u->page = UI_PG_LIST; u->cursor = u->item; scroll_to(u); }
        }
        break;
    case UI_PG_CONFIRM:
        if (!shelf) { u->page = UI_PG_REST; break; }
        if (ev == UI_EV_PRESS) {
            u->act = UI_ACT_MOVE;
            u->busy = true;
            u->ok = false;
            snprintf(u->note, sizeof(u->note), "Saving...");
            u->page = UI_PG_RESULT;
        } else if (ev == UI_EV_TOP) u->page = UI_PG_REST;
        else if (ev == UI_EV_BOTTOM) u->page = UI_PG_MOVE;
        break;
    case UI_PG_RESULT:
        if (u->busy) { if (ev == UI_EV_TOP) u->page = UI_PG_REST; break; }
        if (ev == UI_EV_TOP || !shelf) u->page = UI_PG_REST;
        else if (ev == UI_EV_PRESS || ev == UI_EV_BOTTOM) { u->page = UI_PG_LIST; scroll_to(u); }
        break;
    case UI_PG_MENU:
        if (ev == UI_EV_UP && u->menu > 0) u->menu--;
        else if (ev == UI_EV_DOWN && u->menu < MENU_N - 1) u->menu++;
        else if (ev == UI_EV_PRESS) {
            switch (u->menu) {
            case 0: u->page = UI_PG_DEVICE; break;
            case 1: u->act = UI_ACT_REFRESH; u->page = UI_PG_REST; break;
            case 2: u->page = UI_PG_HELP; break;
            case 3: u->page = UI_PG_TEST; break;
            default: u->page = UI_PG_REST; break;
            }
        } else if (ev == UI_EV_TOP || ev == UI_EV_BOTTOM) u->page = UI_PG_REST;
        break;
    case UI_PG_DEVICE: case UI_PG_HELP: case UI_PG_TEST:
        if (ev == UI_EV_PRESS || ev == UI_EV_BOTTOM) u->page = UI_PG_MENU;
        else if (ev == UI_EV_TOP) u->page = UI_PG_REST;
        break;
    }
    return u->page != was || u->cursor != c || u->item != it || u->target != tg || u->menu != mn ||
           u->act != UI_ACT_NONE;
}

void ui_items_changed(ui_t *u, const ui_state_t *s)
{
    if (u->cursor >= s->n_items) u->cursor = s->n_items > 0 ? s->n_items - 1 : 0;
    if (u->cursor < 0) u->cursor = 0;
    scroll_to(u);
    if (u->page == UI_PG_REST || u->page == UI_PG_MENU || u->page == UI_PG_DEVICE || u->page == UI_PG_HELP ||
        u->page == UI_PG_TEST)
        return;
    int found = -1;
    for (int i = 0; i < s->n_items && found < 0; i++)
        if (!strcmp(s->items[i].id, u->item_id)) found = i;
    if (found >= 0) u->item = found;
    else if (u->page == UI_PG_LIST || u->page == UI_PG_RESULT) u->item = u->cursor;
    else u->page = s->n_items ? UI_PG_LIST : UI_PG_REST;     // it went: back to what is there
    if (u->page != UI_PG_REST && !shelf_pages(s) && !(u->page == UI_PG_RESULT && u->busy)) u->page = UI_PG_REST;
}

void ui_move_done(ui_t *u, bool ok, const char *msg)
{
    u->busy = false;
    u->ok = ok;
    snprintf(u->note, sizeof(u->note), "%s", msg ? msg : "");
    u->cursor = u->item;
}

void ui_pair_url(const char *code, char *out, int n) { snprintf(out, (size_t)n, "https://nuvoxel.com/devices?pair=%s", code); }
void ui_wifi_qr(const char *ap, char *out, int n) { snprintf(out, (size_t)n, "WIFI:T:nopass;S:%s;;", ap); }

// ── drawing ──────────────────────────────────────────────────────────────────

static void head(uint8_t *fb, const char *left, const char *right)
{
    gfx_fill(fb, 0, 0, GFX_W, HEAD_H, true);
    int rw = right && right[0] ? gfx_text_width(&eink_font_small, right) + PAD : 0;
    if (rw) gfx_text_right(fb, &eink_font_small, GFX_W - PAD, 3, right, false);
    gfx_text_fit(fb, &eink_font_body, PAD, 1, GFX_W - 2 * PAD - rw, left, false);
}

static void hint(uint8_t *fb, const char *s)
{
    gfx_text_fit(fb, &eink_font_small, PAD, GFX_H - eink_font_small.line, GFX_W - 2 * PAD, s, true);
}

// "L", "R" or the number, in a box at x, y.
static void mark(uint8_t *fb, const ui_state_t *s, const ui_item_t *it, int x, int y, int side, bool black)
{
    if (it->slot <= 0) return;
    char m[12];
    if (s->left_right) snprintf(m, sizeof(m), "%s", it->slot == 1 ? "L" : "R");
    else snprintf(m, sizeof(m), "%d", it->slot);
    gfx_fill(fb, x, y, side, side, black);
    int w = gfx_text_width(&eink_font_small, m);
    gfx_text(fb, &eink_font_small, x + (side - w) / 2, y + (side - eink_font_small.line) / 2, m, !black);
}

static void slot_words(const ui_state_t *s, int slot, char *out, size_t n)
{
    if (s->left_right) snprintf(out, n, "%s", slot == 1 ? "the left" : "the right");
    else snprintf(out, n, "position %d", slot);
}

static void screen(uint8_t *fb, const ui_state_t *s, ui_screen_t scr)
{
    char t[128];
    const eink_font_t *B = &eink_font_body, *S = &eink_font_small, *T = &eink_font_title;
    switch (scr) {
    case UI_SCR_WIFI_SETUP: {
        head(fb, "Set up Wi-Fi", NULL);
        ui_wifi_qr(s->ap, t, sizeof(t));
        int q = gfx_qr_side(t, QR_SIDE);
        if (q) gfx_qr(fb, t, GFX_W - q - 1, HEAD_H + 1, QR_SIDE);
        int w = GFX_W - q - PAD - 2;
        gfx_text(fb, S, PAD, 24, "1. On a phone, join", true);
        gfx_text_fit(fb, gfx_text_width(B, s->ap) <= w ? B : S, PAD, 38, w, s->ap, true);
        gfx_text(fb, S, PAD, 62, "2. Open", true);
        gfx_text_fit(fb, B, PAD, 76, w, "192.168.4.1", true);
        gfx_text_fit(fb, S, PAD, 100, w, "Or scan to join", true);
        break;
    }
    case UI_SCR_WIFI_JOINING:
        head(fb, "Wi-Fi", NULL);
        gfx_text(fb, B, PAD, 28, "Joining", true);
        gfx_text_fit(fb, T, PAD, 48, GFX_W - 2 * PAD, s->ssid, true);
        gfx_text(fb, S, PAD, 84, "This takes a few seconds.", true);
        break;
    case UI_SCR_WIFI_FAILED: {
        head(fb, "Wi-Fi", NULL);
        gfx_text(fb, B, PAD, 22, "Couldn't join", true);
        gfx_text_fit(fb, T, PAD, 40, GFX_W - 2 * PAD, s->ssid, true);
        const char *why = s->net == UI_NET_WRONG_PASSWORD ? "The password is wrong." :
                          s->net == UI_NET_NOT_FOUND ? "That network is not in range." : "It did not answer.";
        gfx_text_fit(fb, S, PAD, 66, GFX_W - 2 * PAD, why, true);
        if (s->ap_open) snprintf(t, sizeof(t), "Join %s to change it, or hold BOOT 5 s to start over.", s->ap);
        else snprintf(t, sizeof(t), "Hold BOOT 5 s to start over.");
        gfx_paragraph(fb, S, PAD, 80, GFX_W - 2 * PAD, 3, t, true);
        break;
    }
    case UI_SCR_CONNECTING:
    case UI_SCR_LOADING:
        head(fb, "NuVoxel Relay", NULL);
        gfx_text(fb, B, PAD, 40, scr == UI_SCR_LOADING ? "Loading the shelf..." : "Connecting to nuvoxel.com...", true);
        snprintf(t, sizeof(t), "%s  %s", s->ssid, s->ip);
        gfx_text_fit(fb, S, PAD, 70, GFX_W - 2 * PAD, t, true);
        break;
    case UI_SCR_REFUSED:
        head(fb, "nuvoxel.com refused this board", NULL);
        gfx_paragraph(fb, B, PAD, 26, GFX_W - 2 * PAD, 5,
                      "This board was reset. Remove it at nuvoxel.com/devices, then it pairs again.", true);
        break;
    case UI_SCR_PAIR: {
        head(fb, "Add this Relay", NULL);
        ui_pair_url(s->code, t, sizeof(t));
        int q = gfx_qr_side(t, QR_SIDE);
        if (q) gfx_qr(fb, t, GFX_W - q - 1, HEAD_H + 1, QR_SIDE);
        int w = GFX_W - q - PAD - 2;
        const eink_font_t *code = gfx_text_width(&eink_font_big, s->code) <= w ? &eink_font_big : T;
        gfx_text(fb, code, PAD, 24, s->code, true);
        gfx_paragraph(fb, S, PAD, 72, w, 3, "Enter the code at nuvoxel.com/devices, or scan.", true);
        break;
    }
    case UI_SCR_NO_SHELF:
        head(fb, "Paired", NULL);
        gfx_text(fb, T, PAD, 26, "Pick a shelf", true);
        gfx_paragraph(fb, B, PAD, 54, GFX_W - 2 * PAD, 3, "for this screen at nuvoxel.com/devices", true);
        break;
    case UI_SCR_LABEL:
        break;                                       // drawn by the caller
    }
}

static void list(uint8_t *fb, const ui_t *u, const ui_state_t *s)
{
    char n[24];
    snprintf(n, sizeof(n), "%d/%d", u->cursor + 1, s->n_items + s->more);
    head(fb, s->place, n);
    for (int r = 0; r < ROWS && u->top + r < s->n_items; r++) {
        const ui_item_t *it = &s->items[u->top + r];
        int y = HEAD_H + 1 + r * ROW_H;
        bool sel = u->top + r == u->cursor;
        if (sel) gfx_fill(fb, 0, y, GFX_W, ROW_H, true);
        mark(fb, s, it, PAD, y + 2, 16, !sel);
        int aw = it->amount[0] ? gfx_text_width(&eink_font_small, it->amount) + PAD : 0;
        if (aw) gfx_text_right(fb, &eink_font_small, GFX_W - PAD, y + 3, it->amount, !sel);
        gfx_text_fit(fb, &eink_font_body, PAD + 20, y + 1, GFX_W - 2 * PAD - 20 - aw, it->title, !sel);
    }
}

static void detail(uint8_t *fb, const ui_t *u, const ui_state_t *s)
{
    const ui_item_t *it = &s->items[u->item];
    char t[128], n[24];
    snprintf(n, sizeof(n), "%d/%d", u->item + 1, s->n_items + s->more);
    if (it->slot_name[0]) snprintf(t, sizeof(t), "%s - %s", it->slot_name, s->place);
    else snprintf(t, sizeof(t), "%s", s->place);
    head(fb, t, n);
    int y = 22;
    gfx_text_fit(fb, &eink_font_title, PAD, y, GFX_W - 2 * PAD, it->title, true);
    y += eink_font_title.line + 2;
    t[0] = 0;
    if (it->brand[0]) snprintf(t, sizeof(t), "%s", it->brand);
    if (it->material[0]) snprintf(t + strlen(t), sizeof(t) - strlen(t), "%s%s", t[0] ? " - " : "", it->material);
    if (t[0]) { gfx_text_fit(fb, &eink_font_body, PAD, y, GFX_W - 2 * PAD, t, true); y += eink_font_body.line; }
    if (it->color[0]) {
        snprintf(t, sizeof(t), "Color: %s", it->color);
        gfx_text_fit(fb, &eink_font_body, PAD, y, GFX_W - 2 * PAD, t, true);
        y += eink_font_body.line;
    }
    if (it->amount[0]) {
        snprintf(t, sizeof(t), "Remaining: %s", it->amount);
        gfx_text_fit(fb, &eink_font_body, PAD, y, GFX_W - 2 * PAD, t, true);
        y += eink_font_body.line;
    }
    if (it->where[0] && y + eink_font_small.line <= GFX_H)
        gfx_text_fit(fb, &eink_font_small, PAD, GFX_H - eink_font_small.line, GFX_W - 2 * PAD, it->where, true);
}

static void move(uint8_t *fb, const ui_t *u, const ui_state_t *s)
{
    const ui_item_t *it = &s->items[u->item];
    char t[128];
    snprintf(t, sizeof(t), "Move %s", it->title);
    head(fb, t, NULL);
    int y = 30;
    if (s->left_right) {
        for (int k = 1; k <= 2; k++) {
            int x = k == 1 ? PAD : GFX_W / 2 + PAD / 2, w = GFX_W / 2 - PAD - PAD / 2;
            if (k == u->target) gfx_fill(fb, x, y, w, 40, true); else gfx_frame(fb, x, y, w, 40);
            gfx_text_center(fb, &eink_font_title, x, w, y + 8, k == 1 ? "Left" : "Right", k != u->target);
            if (k == it->slot) gfx_text_center(fb, &eink_font_small, x, w, y + 42, "it is here now", true);
        }
    } else {
        int box = 30, gap = 4, fit = (GFX_W - 2 * PAD + gap) / (box + gap);
        int first = u->target - fit / 2;
        if (first > s->slots - fit + 1) first = s->slots - fit + 1;
        if (first < 1) first = 1;
        for (int k = first; k <= s->slots && k < first + fit; k++) {
            int x = PAD + (k - first) * (box + gap);
            char n[12];
            snprintf(n, sizeof(n), "%d", k);
            if (k == u->target) gfx_fill(fb, x, y, box, box + 6, true); else gfx_frame(fb, x, y, box, box + 6);
            gfx_text_center(fb, &eink_font_body, x, box, y + 9, n, k != u->target);
            if (k == it->slot) gfx_fill(fb, x + 6, y + box + 9, box - 12, 3, true);   // where it stands now
        }
    }
    const ui_item_t *o = at_slot(s, u->target, it->id);
    if (u->target == it->slot) snprintf(t, sizeof(t), "It stands here now.");
    else if (o) snprintf(t, sizeof(t), "Now there: %s", o->title);
    else snprintf(t, sizeof(t), "Nothing there now.");
    gfx_text_fit(fb, &eink_font_small, PAD, 89, GFX_W - 2 * PAD, t, true);
    hint(fb, "Turn to choose. Press to put it there.");
}

static void confirm(uint8_t *fb, const ui_t *u, const ui_state_t *s)
{
    const ui_item_t *it = &s->items[u->item];
    char t[128], w[24];
    head(fb, "Move it?", NULL);
    gfx_text_fit(fb, &eink_font_body, PAD, 24, GFX_W - 2 * PAD, it->title, true);
    slot_words(s, u->target, w, sizeof(w));
    snprintf(t, sizeof(t), "to %s", w);
    gfx_text_fit(fb, &eink_font_title, PAD, 44, GFX_W - 2 * PAD, t, true);
    const ui_item_t *o = at_slot(s, u->target, it->id);
    if (o) {
        snprintf(t, sizeof(t), "%s moves to where it was.", o->title);
        gfx_paragraph(fb, &eink_font_small, PAD, 72, GFX_W - 2 * PAD, 2, t, true);
    }
    hint(fb, "Press: yes. Bottom button: no.");
}

static void result(uint8_t *fb, const ui_t *u)
{
    head(fb, u->busy ? "Moving" : u->ok ? "Moved" : "Not moved", NULL);
    gfx_paragraph(fb, &eink_font_body, PAD, 30, GFX_W - 2 * PAD, 3, u->note, true);
    if (!u->busy) hint(fb, "Press to go back.");
}

static void menu(uint8_t *fb, const ui_t *u)
{
    head(fb, "Menu", NULL);
    for (int i = 0; i < MENU_N && i < ROWS; i++) {
        int y = HEAD_H + 1 + i * ROW_H;
        if (i == u->menu) gfx_fill(fb, 0, y, GFX_W, ROW_H, true);
        gfx_text(fb, &eink_font_body, PAD, y + 1, MENU[i], i != u->menu);
    }
}

static void device(uint8_t *fb, const ui_state_t *s)
{
    char t[7][80];
    head(fb, "This Relay", NULL);
    if (s->net == UI_NET_UP && s->rssi) snprintf(t[0], sizeof(t[0]), "Wi-Fi: %s (%d dBm)", s->ssid, s->rssi);
    else snprintf(t[0], sizeof(t[0]), "Wi-Fi: %s", s->ssid[0] ? s->ssid : "not set up");
    snprintf(t[1], sizeof(t[1]), "Address: %s", s->net == UI_NET_UP ? s->ip : "none");
    snprintf(t[2], sizeof(t[2]), "nuvoxel.com: %s%s", s->refused ? "refused" : s->paired ? "Paired" : "Not paired",
             s->connected ? ", online" : "");
    snprintf(t[3], sizeof(t[3]), "Version: %s", s->version);
    snprintf(t[4], sizeof(t[4]), "Update: %s", s->update[0] ? s->update : "not checked yet");
    snprintf(t[5], sizeof(t[5]), "ID: %s", s->hw);
    snprintf(t[6], sizeof(t[6]), "Shelf: %s", s->shelf == UI_SHELF_SET ? s->place : "none chosen");
    for (int i = 0; i < 7; i++)
        gfx_text_fit(fb, &eink_font_small, PAD, HEAD_H + 2 + i * eink_font_small.line, GFX_W - 2 * PAD, t[i], true);
}

static void help(uint8_t *fb)
{
    static const char *const lines[] = {
        "Wheel: choose. Press: open, pick up, drop.",
        "Hold the wheel: this menu.",
        "Top button: the top spool, or the label.",
        "Bottom button: the bottom spool, or back.",
        "Hold a button: back to the label.",
        "Hold BOOT 5 s: forget the Wi-Fi.",
    };
    head(fb, "Controls", NULL);
    for (int i = 0; i < 6; i++)
        gfx_text_fit(fb, &eink_font_small, PAD, HEAD_H + 4 + i * (eink_font_small.line + 2), GFX_W - 2 * PAD, lines[i], true);
}

// A line on every edge and words at each: whether the picture sits right on the panel.
static void test_page(uint8_t *fb)
{
    const eink_font_t *S = &eink_font_small;
    gfx_frame(fb, 0, 0, GFX_W, GFX_H);
    gfx_text_center(fb, S, 0, GFX_W, 2, "TOP", true);
    gfx_text_center(fb, S, 0, GFX_W, GFX_H - S->line - 2, "BOTTOM", true);
    gfx_text(fb, S, 3, (GFX_H - S->line) / 2, "LEFT", true);
    gfx_text_right(fb, S, GFX_W - 3, (GFX_H - S->line) / 2, "RIGHT", true);
    gfx_text_center(fb, S, 0, GFX_W, 36, "One line on each edge,", true);
    gfx_text_center(fb, S, 0, GFX_W, 50, "none doubled or missing.", true);
    gfx_fill(fb, 2, 2, 6, 6, true);                  // the top left corner
}

void ui_render(const ui_t *u, const ui_state_t *s, const uint8_t *label, uint8_t *fb)
{
    gfx_clear(fb);
    switch (u->page) {
    case UI_PG_LIST:    if (shelf_pages(s)) { list(fb, u, s); return; } break;
    case UI_PG_DETAIL:  if (shelf_pages(s)) { detail(fb, u, s); return; } break;
    case UI_PG_MOVE:    if (shelf_pages(s)) { move(fb, u, s); return; } break;
    case UI_PG_CONFIRM: if (shelf_pages(s)) { confirm(fb, u, s); return; } break;
    case UI_PG_RESULT:  result(fb, u); return;
    case UI_PG_MENU:    menu(fb, u); return;
    case UI_PG_DEVICE:  device(fb, s); return;
    case UI_PG_HELP:    help(fb); return;
    case UI_PG_TEST:    test_page(fb); return;
    case UI_PG_REST:    break;
    }
    ui_screen_t scr = ui_resting(s);
    if (scr == UI_SCR_LABEL && label) memcpy(fb, label, GFX_BYTES);
    else if (scr == UI_SCR_LABEL) screen(fb, s, UI_SCR_LOADING);
    else screen(fb, s, scr);
}

// NuVoxel Panel for the ESP32-S3 CYD — the screens, 320x240 landscape on 2.8 inches.
//
// What it shows follows from where the device is: joining Wi-Fi, adding it to an account,
// then the machines nuvoxel.com links to it (machine_view.h): a list, and one machine at a
// time when touched or when there is only one. With no machine linked, its home is what it
// does as a bridge; the Wi-Fi sign opens that page at any time, and from it Bluetooth,
// Settings and Diagnostics. It shows; nothing here moves a machine.
//
// Colors, type and idiom are the 4.3 inch Panel's (main/ui.c). Everything runs on the LVGL
// task: a timer looks for changes four times a second.
#include "ui_cyd.h"
#include "bsp_cyd.h"
#include "fiq_report.h"
#include "lp.h"
#include "machine_view.h"
#include "panel_model.h"
#include "prefs.h"
#include "ota.h"
#include "relay.h"
#include "spoolman.h"
#include "update.h"
#include "fonts/mmk_roboto.h"
#include "fonts/mmk_lucide.h"
#include "esp_app_desc.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "lvgl.h"
#include <stdio.h>
#include <string.h>

#define C_BG_TOP 0x1F1B47
#define C_BG_BOT 0x16395C
#define C_TEXT   0xFFFFFF
#define C_SUBTLE 0xC9CFDC
#define C_MUTED  0x9AA3B5
#define C_ACCENT 0x5AC8FA
#define C_GREEN  0x3DDC97
#define C_RED    0xFF5A5F
#define C_WARN   0xFFC14D
#define C_TRACK  0x3A4060

#define W     320
#define H     240
#define PAD   10
#define BAR   34
#define G_WIFI "\xEE\x86\xAE"

static const lv_font_t *F14, *F16, *F20, *F28, *F52, *I18;
static lv_obj_t *s_root, *s_bar_title, *s_bar_back, *s_bar_wifi;
static lv_obj_t *s_note, *s_note_head, *s_note_text, *s_note_big, *s_note_qr;
static lv_obj_t *s_home, *s_h_dot, *s_h_head, *s_h_val[4], *s_h_hint;
static lv_obj_t *s_bt, *s_b_text, *s_b_msg, *s_b_add, *s_b_test, *s_b_forget;
static lv_obj_t *s_diag, *s_d_text, *s_d_restart;
static lv_obj_t *s_list, *s_one, *s_info, *s_sys, *s_sys_text, *s_sys_bar;
static struct { lv_obj_t *card, *dot, *name, *state, *pct, *bar; } s_row[MV_MAX];
static lv_obj_t *s_o_dot, *s_o_state, *s_o_pct, *s_o_left, *s_o_bar, *s_o_job, *s_o_msg, *s_o_temp[2], *s_o_tcap[2];
static lv_obj_t *s_i_text, *s_i_bright, *s_i_forget;
static char s_ssid[33], s_open[40], s_qr[128];
typedef enum { PG_NONE = 0, PG_HOME, PG_BT, PG_SET, PG_DIAG } page_t;
static page_t s_page;                 // opened by touch, over whatever the device is doing
static int64_t s_forget_us, s_restart_us, s_msg_us;
static mv_machine_t s_m[MV_MAX];

// ── Pieces ───────────────────────────────────────────────────────────────────
static const lv_font_t *ttf(const uint8_t *d, unsigned n, int px)
{
    const lv_font_t *f = lv_tiny_ttf_create_data_ex(d, n, px, LV_FONT_KERNING_NONE, 64);
    return f ? f : LV_FONT_DEFAULT;
}

static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

static lv_obj_t *card(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = box(p, x, y, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_opa(o, 24, 0);
    lv_obj_set_style_radius(o, 10, 0);
    return o;
}

static lv_obj_t *lbl(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, int w)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(c), 0);
    lv_label_set_text(l, "");
    lv_obj_set_pos(l, x, y);
    if (w) lv_obj_set_width(l, w);
    return l;
}

static lv_obj_t *line(lv_obj_t *p, const lv_font_t *f, uint32_t c, int x, int y, int w)
{
    lv_obj_t *l = lbl(p, f, c, x, y, w);
    lv_obj_set_height(l, lv_font_get_line_height(f));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    return l;
}

static lv_obj_t *progress(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *b = lv_bar_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, h / 2, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_TRACK), 0);
    lv_obj_set_style_radius(b, h / 2, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
    return b;
}

static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, const char *text, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = card(p, x, y, w, h);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(b, 90, LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lbl(b, F16, C_TEXT, 0, 0, 0);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

static void text(lv_obj_t *l, const char *s) { if (strcmp(lv_label_get_text(l), s)) lv_label_set_text(l, s); }
static void color(lv_obj_t *l, uint32_t c) { lv_obj_set_style_text_color(l, lv_color_hex(c), 0); }
static void vis(lv_obj_t *o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

static uint32_t state_color(mv_state_t s)
{
    switch (s) {
    case MV_RUNNING: case MV_DONE: return C_GREEN;
    case MV_BUSY:   return C_ACCENT;
    case MV_PAUSED: return C_WARN;
    case MV_ERROR:  return C_RED;
    case MV_IDLE:   return C_SUBTLE;
    default:        return C_MUTED;
    }
}

static void left_text(const mv_status_t *s, char *b, size_t n)
{
    b[0] = 0;
    if (s->left_min < 0) return;
    if (s->left_min >= 60) snprintf(b, n, "%d h %d min left", s->left_min / 60, s->left_min % 60);
    else if (s->left_min > 0) snprintf(b, n, "%d min left", s->left_min);
    else snprintf(b, n, "Almost done");
}

// ── Touches ──────────────────────────────────────────────────────────────────
static void refresh(bool force);
static void on_row(lv_event_t *e)  { strlcpy(s_open, s_m[(int)(intptr_t)lv_event_get_user_data(e)].id, sizeof(s_open)); refresh(true); }
static void go(page_t p) { s_page = p; s_forget_us = s_restart_us = s_msg_us = 0; refresh(true); }
static void on_back(lv_event_t *e)
{
    (void)e;
    if (s_page == PG_NONE) s_open[0] = 0;
    go(s_page > PG_HOME ? PG_HOME : PG_NONE);
}
static void on_page(lv_event_t *e) { go((page_t)(intptr_t)lv_event_get_user_data(e)); }
static void on_bright(lv_event_t *e)
{
    prefs_t p;
    prefs_get(&p);
    int b = p.brightness + (int)(intptr_t)lv_event_get_user_data(e);
    p.brightness = LV_CLAMP(10, b, 100);
    bsp_cyd_backlight(p.brightness);
    prefs_set(&p);
    refresh(true);
}
static void on_flip(lv_event_t *e)
{
    (void)e;
    prefs_t p;
    prefs_get(&p);
    p.flipped = !p.flipped;
    prefs_set(&p);
    bsp_cyd_flip(p.flipped);
}
static void on_forget(lv_event_t *e)
{
    (void)e;
    int64_t now = esp_timer_get_time();
    if (s_forget_us && now - s_forget_us < 5000000) relay_wifi_forget();   // restarts
    s_forget_us = now;
    refresh(true);
}

static void on_bt(lv_event_t *e)
{
    char m[120];
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case 0: lp_pair(m, sizeof(m)); break;
    case 1: lp_test(m, sizeof(m)); break;
    default: lp_forget(m, sizeof(m)); break;
    }
    text(s_b_msg, m);
    s_msg_us = esp_timer_get_time();
    refresh(true);
}
static void on_check(lv_event_t *e) { (void)e; update_check_now(); s_msg_us = esp_timer_get_time(); refresh(true); }
static void on_restart(lv_event_t *e)
{
    (void)e;
    int64_t now = esp_timer_get_time();
    ota_err_t err;
    if (s_restart_us && now - s_restart_us < 5000000) ota_restart("Restarting (from the screen)", true, &err);
    s_restart_us = now;
    refresh(true);
}

// ── Building ─────────────────────────────────────────────────────────────────
static void build(void)
{
    s_root = lv_screen_active();
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_root, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_root, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);

    // The bar: back, what this is, and the Wi-Fi sign, which opens the device's own page.
    s_bar_back = button(s_root, 6, 4, 56, BAR - 6, "Back", on_back, NULL);
    s_bar_title = line(s_root, F16, C_SUBTLE, PAD, 8, 220);
    lv_obj_t *w = button(s_root, W - 46, 4, 40, BAR - 6, G_WIFI, on_page, (void *)PG_HOME);
    s_bar_wifi = lv_obj_get_child(w, 0);
    lv_obj_set_style_text_font(s_bar_wifi, I18, 0);

    // A note with a QR code: setting up, adding to an account, nothing linked yet.
    s_note = box(s_root, 0, BAR, W, H - BAR);
    s_note_head = lbl(s_note, F20, C_TEXT, PAD, 4, W - 2 * PAD);
    s_note_text = lbl(s_note, F14, C_SUBTLE, PAD, 34, 180);
    s_note_big = lbl(s_note, F28, C_ACCENT, PAD, 160, 190);
    s_note_qr = lv_qrcode_create(s_note);
    lv_qrcode_set_size(s_note_qr, 108);
    lv_qrcode_set_dark_color(s_note_qr, lv_color_hex(0x000000));
    lv_qrcode_set_light_color(s_note_qr, lv_color_hex(0xFFFFFF));
    lv_obj_set_style_border_color(s_note_qr, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(s_note_qr, 6, 0);
    lv_obj_set_pos(s_note_qr, W - 120 - PAD, 40);

    // Every machine: a name, a state, how far along. Four fit; more scroll.
    s_list = box(s_root, 0, BAR + 2, W, H - BAR - 2);
    lv_obj_add_flag(s_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    for (int i = 0; i < MV_MAX; i++) {
        lv_obj_t *c = card(s_list, PAD, i * 51, W - 2 * PAD, 46);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_opa(c, 70, LV_STATE_PRESSED);
        lv_obj_add_event_cb(c, on_row, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_row[i].card = c;
        s_row[i].dot = box(c, 10, 17, 12, 12);
        lv_obj_set_style_radius(s_row[i].dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(s_row[i].dot, LV_OPA_COVER, 0);
        s_row[i].name = line(c, F16, C_TEXT, 32, 4, 200);
        s_row[i].state = line(c, F14, C_SUBTLE, 32, 23, 200);
        s_row[i].pct = line(c, F20, C_TEXT, 232, 11, 60);
        lv_obj_set_style_text_align(s_row[i].pct, LV_TEXT_ALIGN_RIGHT, 0);
        s_row[i].bar = progress(c, 10, 42, W - 2 * PAD - 20, 3);
    }

    // One machine.
    s_one = box(s_root, 0, BAR, W, H - BAR);
    s_o_dot = box(s_one, PAD, 12, 14, 14);
    lv_obj_set_style_radius(s_o_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_o_dot, LV_OPA_COVER, 0);
    s_o_state = line(s_one, F28, C_TEXT, PAD + 24, 2, W - 2 * PAD - 24);
    s_o_pct = line(s_one, F52, C_TEXT, PAD, 34, 150);
    s_o_left = lbl(s_one, F16, C_SUBTLE, 160, 46, W - 160 - PAD);
    lv_obj_set_style_text_align(s_o_left, LV_TEXT_ALIGN_RIGHT, 0);
    s_o_bar = progress(s_one, PAD, 98, W - 2 * PAD, 10);
    s_o_job = line(s_one, F16, C_TEXT, PAD, 116, W - 2 * PAD);
    s_o_msg = lbl(s_one, F16, C_SUBTLE, PAD, 48, W - 2 * PAD);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *c = card(s_one, PAD + i * 152, 146, 148, 50);
        s_o_tcap[i] = line(c, F14, C_MUTED, 10, 5, 128);
        lv_label_set_text(s_o_tcap[i], i ? "Bed" : "Nozzle");
        s_o_temp[i] = line(c, F20, C_TEXT, 10, 22, 130);
    }

    // What the device does as a bridge, and the way to its other pages.
    s_home = box(s_root, 0, BAR, W, H - BAR);
    s_h_dot = box(s_home, PAD, 11, 12, 12);
    lv_obj_set_style_radius(s_h_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_h_dot, LV_OPA_COVER, 0);
    s_h_head = line(s_home, F20, C_TEXT, PAD + 20, 4, W - 2 * PAD - 20);
    lv_obj_t *hc = card(s_home, PAD, 34, W - 2 * PAD, 84);
    static const char *const cap[4] = { "Wi-Fi", "Machines", "Spoolman", "Label printer" };
    for (int i = 0; i < 4; i++) {
        lv_label_set_text(line(hc, F14, C_MUTED, 10, 4 + i * 19, 90), cap[i]);
        s_h_val[i] = line(hc, F14, C_TEXT, 102, 4 + i * 19, W - 2 * PAD - 112);
    }
    s_h_hint = lbl(s_home, F14, C_SUBTLE, PAD, 121, W - 2 * PAD);
    static const char *const pg[3] = { "Bluetooth", "Settings", "Diagnostics" };
    for (int i = 0; i < 3; i++) button(s_home, PAD + i * 102, 160, 96, 40, pg[i], on_page, (void *)(intptr_t)(PG_BT + i));

    // Bluetooth: a label printer.
    s_bt = box(s_root, 0, BAR, W, H - BAR);
    s_b_text = lbl(s_bt, F16, C_TEXT, PAD, 4, W - 2 * PAD);
    s_b_msg = lbl(s_bt, F14, C_ACCENT, PAD, 104, W - 2 * PAD);
    s_b_add = button(s_bt, PAD, 160, W - 2 * PAD, 40, "Add a label printer", on_bt, (void *)0);
    s_b_test = button(s_bt, PAD, 160, 146, 40, "Print a test", on_bt, (void *)1);
    s_b_forget = button(s_bt, PAD + 154, 160, 146, 40, "Remove", on_bt, (void *)2);

    // Diagnostics.
    s_diag = box(s_root, 0, BAR, W, H - BAR);
    s_d_text = lbl(s_diag, F14, C_SUBTLE, PAD, 2, W - 2 * PAD);
    button(s_diag, PAD, 164, 146, 38, "Check for update", on_check, NULL);
    s_d_restart = lv_obj_get_child(button(s_diag, PAD + 154, 164, 146, 38, "Restart", on_restart, NULL), 0);

    // Settings.
    s_info = box(s_root, 0, BAR, W, H - BAR);
    s_i_text = lbl(s_info, F14, C_SUBTLE, PAD, 4, W - 2 * PAD);
    button(s_info, PAD, 108, 44, 40, "-", on_bright, (void *)(intptr_t)-15);
    s_i_bright = lbl(s_info, F14, C_TEXT, PAD + 46, 120, 70);
    lv_obj_set_style_text_align(s_i_bright, LV_TEXT_ALIGN_CENTER, 0);
    button(s_info, PAD + 118, 108, 44, 40, "+", on_bright, (void *)(intptr_t)15);
    button(s_info, PAD + 172, 108, 128, 40, "Turn screen", on_flip, NULL);
    s_i_forget = lv_obj_get_child(button(s_info, PAD, 156, W - 2 * PAD, 40, "Change Wi-Fi", on_forget, NULL), 0);

    // Over everything: an update going on.
    s_sys = box(s_root, 0, 0, W, H);
    lv_obj_set_style_bg_color(s_sys, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_opa(s_sys, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_sys, LV_OBJ_FLAG_CLICKABLE);
    s_sys_text = lbl(s_sys, F20, C_TEXT, PAD, 84, W - 2 * PAD);
    lv_obj_set_style_text_align(s_sys_text, LV_TEXT_ALIGN_CENTER, 0);
    s_sys_bar = progress(s_sys, 40, 146, W - 80, 8);
    lv_obj_set_style_bg_color(s_sys_bar, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
}

// ── Showing ──────────────────────────────────────────────────────────────────
static void note(const char *head, const char *body, const char *big, const char *qr)
{
    text(s_note_head, head);
    text(s_note_text, body);
    text(s_note_big, big ? big : "");
    lv_obj_set_width(s_note_text, qr ? 170 : W - 2 * PAD);
    vis(s_note_qr, qr != NULL);
    if (qr && strcmp(qr, s_qr)) {
        strlcpy(s_qr, qr, sizeof(s_qr));
        lv_qrcode_update(s_note_qr, qr, strlen(qr));
    }
}

static void show_bar(lv_obj_t *b, const mv_status_t *s)
{
    vis(b, s->percent >= 0);
    if (s->percent < 0) return;
    lv_bar_set_value(b, s->percent, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(b, lv_color_hex(state_color(s->state)), LV_PART_INDICATOR);
}

static void show_row(int i)
{
    const mv_status_t *s = &s_m[i].st;
    char b[160], left[32];
    lv_obj_set_style_bg_color(s_row[i].dot, lv_color_hex(state_color(s->state)), 0);
    text(s_row[i].name, s_m[i].name);
    left_text(s, left, sizeof(left));
    const char *more = left[0] ? left : s->state == MV_ERROR || s->state == MV_PAUSED ? s->message : "";
    const char *st = mv_state_text(s_m[i].proto, s->state);
    snprintf(b, sizeof(b), "%s%s%s", st, more[0] && strcmp(more, st) ? "  \xC2\xB7  " : "", strcmp(more, st) ? more : "");
    text(s_row[i].state, b);
    b[0] = 0;
    if (s->percent >= 0) snprintf(b, sizeof(b), "%d%%", s->percent);
    text(s_row[i].pct, b);
    show_bar(s_row[i].bar, s);
}

static void show_one(const mv_machine_t *m)
{
    const mv_status_t *s = &m->st;
    char b[96], left[32];
    uint32_t c = state_color(s->state);
    lv_obj_set_style_bg_color(s_o_dot, lv_color_hex(c), 0);
    const char *st = mv_state_text(m->proto, s->state);
    text(s_o_state, st);
    color(s_o_state, c);
    bool prog = s->percent >= 0;
    snprintf(b, sizeof(b), "%d%%", s->percent);
    text(s_o_pct, prog ? b : "");
    left_text(s, left, sizeof(left));
    if (s->layers > 0) snprintf(b, sizeof(b), "%s%sLayer %d of %d", left, left[0] ? "\n" : "", s->layer, s->layers);
    else strlcpy(b, left, sizeof(b));
    text(s_o_left, prog ? b : "");
    show_bar(s_o_bar, s);
    text(s_o_job, s->job);
    lv_obj_set_y(s_o_job, prog ? 116 : 92);
    text(s_o_msg, !prog && strcmp(s->message, st) ? s->message : "");
    const float t[2] = { s->nozzle, s->bed }, g[2] = { s->nozzle_target, s->bed_target };
    for (int i = 0; i < 2; i++) {
        vis(lv_obj_get_parent(s_o_temp[i]), t[i] > MV_NO_TEMP);
        if (t[i] <= MV_NO_TEMP) continue;
        if (g[i] > 0) snprintf(b, sizeof(b), "%.0f / %.0f \xC2\xB0""C", (double)t[i], (double)g[i]);
        else snprintf(b, sizeof(b), "%.0f \xC2\xB0""C", (double)t[i]);
        text(s_o_temp[i], b);
    }
}

static const char *reset_text(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_SW:       return "asked for";
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: return "it stopped responding";
    case ESP_RST_BROWNOUT: return "low voltage";
    default:               return "reset";
    }
}

static const char *signal_text(int rssi) { return rssi > -60 ? "strong signal" : rssi > -72 ? "good signal" : "weak signal"; }

static void show_home(const panel_model_t *m, int machines)
{
    bool joined = m->wifi_up, reg = fiq_report_registered(), on = fiq_report_connected();
    text(s_h_head, !joined ? "No Wi-Fi: trying again" : !reg ? "Not added to an account yet"
                 : on ? "Bridging to nuvoxel.com" : "Connecting to nuvoxel.com\xE2\x80\xA6");
    lv_obj_set_style_bg_color(s_h_dot, lv_color_hex(joined && reg && on ? C_GREEN : C_WARN), 0);
    char b[128];
    wifi_ap_record_t ap;
    if (joined && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) snprintf(b, sizeof(b), "%s, %s", m->wifi_ssid, signal_text(ap.rssi));
    else snprintf(b, sizeof(b), "%s", m->wifi_ssid[0] ? m->wifi_ssid : "not set");
    text(s_h_val[0], b);
    int off = 0;
    for (int i = 0; i < machines; i++) off += s_m[i].st.state == MV_OFFLINE;
    if (!machines) strcpy(b, "none linked");
    else if (off) snprintf(b, sizeof(b), "%d linked, %d offline", machines, off);
    else snprintf(b, sizeof(b), "%d linked", machines);
    text(s_h_val[1], b);
    bool ok;
    int ago = spoolman_last(&ok);
    if (ago < 0) strcpy(b, "ready, not used since start");
    else if (!ok) strcpy(b, "last request got no answer");
    else if (ago < 60) strcpy(b, "in use");
    else if (ago < 3600) snprintf(b, sizeof(b), "last used %d min ago", ago / 60);
    else snprintf(b, sizeof(b), "last used %d h ago", ago / 3600);
    text(s_h_val[2], b);
    lp_info_t p;
    lp_info(&p);
    snprintf(b, sizeof(b), "%s%s", p.paired ? p.name : "none", !p.paired ? "" : p.printing ? ", printing" : p.connected ? ", connected" : ", not connected");
    text(s_h_val[3], b);
    text(s_h_hint, machines ? "" : "To link a machine, open it on nuvoxel.com and choose this Panel under \"Connected through\".");
}

static void show_bt(void)
{
    lp_info_t p;
    lp_info(&p);
    char b[256];
    if (p.searching) strcpy(b, "Looking for a label printer\xE2\x80\xA6\nTurn it on and keep it close.");
    else if (!p.paired) strcpy(b, "No Bluetooth device yet.\nAdd a Phomemo label printer (M110, M120, M220, Q244) and print to it from nuvoxel.com.");
    else {
        char bat[24] = "";
        if (p.connected && p.battery >= 0) snprintf(bat, sizeof(bat), ", battery %d%%", p.battery);
        snprintf(b, sizeof(b), "%s\n%s%s%s%s", p.name, p.printing ? "Printing" : p.connected ? "Connected" : p.detail, bat,
                 p.connected && !p.paper ? "\nOut of labels" : "", p.connected && !p.cover ? "\nCover open" : "");
    }
    text(s_b_text, b);
    if (!s_msg_us) text(s_b_msg, !p.paired && !p.searching && !strncmp(p.detail, "No label", 8) ? p.detail : "");
    vis(s_b_add, !p.paired && !p.searching);
    vis(s_b_test, p.paired && !p.searching);
    vis(s_b_forget, p.paired && !p.searching);
}

static void show_diag(const panel_model_t *m)
{
    char b[480], up[24], wifi[48] = "not connected", upd[96];
    long s = (long)(esp_timer_get_time() / 1000000);
    if (s >= 86400) snprintf(up, sizeof(up), "%ld d %ld h", s / 86400, s / 3600 % 24);
    else snprintf(up, sizeof(up), "%ld h %02ld min", s / 3600, s / 60 % 60);
    wifi_ap_record_t ap;
    if (m->wifi_up && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) snprintf(wifi, sizeof(wifi), "%d dBm, channel %d", ap.rssi, ap.primary);
    update_info_t u;
    update_info(&u);
    if (s_msg_us) strcpy(upd, "checking\xE2\x80\xA6");
    else if (!u.checked) strcpy(upd, "not checked yet");
    else if (!u.ok) snprintf(upd, sizeof(upd), "%.90s", u.error);
    else snprintf(upd, sizeof(upd), "newest release is %.40s", u.rel.version);
    static int crash = -1;
    if (crash < 0) crash = esp_core_dump_image_check() == ESP_OK;
    snprintf(b, sizeof(b), "nuvoxel.com: %s\nWi-Fi: %s\nAddress: %s\nRunning for: %s\nLast start: %s%s\nMemory: %u KB free, lowest %u KB, screen %u KB\nFirmware: %s\nUpdates: %s\nID: %s",
             fiq_report_connected() ? "connected" : "not connected", wifi, m->wifi_up ? m->wifi_ip : "none", up, reset_text(),
             crash ? " (a crash is stored)" : "", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024), (unsigned)(uxTaskGetStackHighWaterMark(NULL) / 1024),
             esp_app_get_description()->version, upd, fiq_report_hardware_id());
    text(s_d_text, b);
    text(s_d_restart, s_restart_us ? "Touch again" : "Restart");
}

static void refresh(bool force)
{
    static uint32_t seen_m, seen_v;
    static const char *seen_wifi;
    static bool seen_reg;
    panel_model_t m;
    panel_model_snapshot(&m);
    const char *wifi = relay_wifi_state();
    bool reg = fiq_report_registered();
    if (s_forget_us && esp_timer_get_time() - s_forget_us > 5000000) { s_forget_us = 0; force = true; }
    if (s_restart_us && esp_timer_get_time() - s_restart_us > 5000000) { s_restart_us = 0; force = true; }
    if (s_msg_us && esp_timer_get_time() - s_msg_us > 6000000) { s_msg_us = 0; force = true; }
    // These pages show things that change by themselves: look once a second.
    static int beat;
    if (++beat >= 4) { beat = 0; if (!lv_obj_has_flag(s_home, LV_OBJ_FLAG_HIDDEN) || s_page || !lv_obj_has_flag(s_note, LV_OBJ_FLAG_HIDDEN)) force = true; }
    if (!force && seen_m == m.version && seen_v == mv_version() && seen_wifi == wifi && seen_reg == reg) return;
    seen_m = m.version; seen_v = mv_version(); seen_wifi = wifi; seen_reg = reg;

    int n = mv_list(s_m, MV_MAX), one = -1;
    bool joined = !strcmp(wifi, "joined");
    for (int i = 0; i < n; i++) if (!strcmp(s_m[i].id, s_open)) one = i;
    if (one < 0) s_open[0] = 0;
    if (n == 1) one = 0;

    vis(s_sys, m.sys != PM_SYS_NORMAL);
    if (m.sys != PM_SYS_NORMAL) {
        text(s_sys_text, m.sys == PM_SYS_UPDATING ? "Updating\xE2\x80\xA6 keep it plugged in" : "Restarting\xE2\x80\xA6");
        vis(s_sys_bar, m.sys == PM_SYS_UPDATING && m.sys_pct >= 0);
        lv_bar_set_value(s_sys_bar, m.sys_pct, LV_ANIM_OFF);
    }

    color(s_bar_wifi, joined ? C_GREEN : C_WARN);
    bool idle = !n && joined && reg;              // working, with nothing linked: the home page
    if (idle && s_page == PG_HOME) s_page = PG_NONE;
    page_t page = s_page ? s_page : idle ? PG_HOME : PG_NONE;
    bool back = s_page || (n > 1 && one >= 0);
    vis(s_bar_back, back);
    lv_obj_set_x(s_bar_title, back ? 72 : PAD);
    lv_obj_set_width(s_bar_title, back ? 196 : 256);

    // With machines to show, they stay up while the Wi-Fi comes back.
    // The setup network stays open a while after joining, for the phone's page; the screen moves on at once.
    vis(s_home, page == PG_HOME);
    vis(s_bt, page == PG_BT);
    vis(s_info, page == PG_SET);
    vis(s_diag, page == PG_DIAG);
    vis(s_note, !page && !n);
    vis(s_list, !page && n && one < 0);
    vis(s_one, !page && one >= 0);
    char b[320], q[128];
    if (page == PG_HOME) { text(s_bar_title, s_page ? "This Panel" : "NuVoxel Panel"); show_home(&m, n); return; }
    if (page == PG_BT) { text(s_bar_title, "Bluetooth"); show_bt(); return; }
    if (page == PG_DIAG) { text(s_bar_title, "Diagnostics"); show_diag(&m); return; }
    if (page == PG_SET) {
        prefs_t p;
        prefs_get(&p);
        text(s_bar_title, "Settings");
        snprintf(b, sizeof(b), "Wi-Fi: %s\nAddress: %s\nName: %s\nnuvoxel.com: %s\nFirmware: %s",
                 m.wifi_ssid[0] ? m.wifi_ssid : "not set", m.wifi_up ? m.wifi_ip : "none", m.hostname,
                 reg ? "added to your account" : "not added yet", esp_app_get_description()->version);
        text(s_i_text, b);
        snprintf(b, sizeof(b), "Light %d%%", p.brightness);
        text(s_i_bright, b);
        text(s_i_forget, s_forget_us ? "Touch again to forget this Wi-Fi" : "Change Wi-Fi");
        return;
    }
    if (one >= 0) {
        text(s_bar_title, s_m[one].name);
        show_one(&s_m[one]);
        return;
    }
    text(s_bar_title, "NuVoxel Panel");
    if (n) {
        for (int i = 0; i < MV_MAX; i++) { vis(s_row[i].card, i < n); if (i < n) show_row(i); }
        return;
    }
    if (joined) {
        if (m.fiq_code[0]) {
            snprintf(q, sizeof(q), "https://nuvoxel.com/hardware/devices?pair=%s", m.fiq_code);
            snprintf(b, sizeof(b), "Joined %s. Now add this Panel to your account: scan this, or go to nuvoxel.com/hardware/devices and type:", m.wifi_ssid);
            note("Wi-Fi is set up", b, m.fiq_code, q);
        } else {
            snprintf(b, sizeof(b), "Joined %s.\nGetting a code from nuvoxel.com\xE2\x80\xA6", m.wifi_ssid);
            note("Wi-Fi is set up", b, NULL, NULL);
        }
    } else {
        if (relay_wifi_setup_open()) {
            const char *why = !strcmp(wifi, "wrong_password") ? "That password was not accepted. "
                            : !strcmp(wifi, "not_found") ? "That network was not found. " : "";
            snprintf(q, sizeof(q), "WIFI:T:nopass;S:%s;;", s_ssid);
            snprintf(b, sizeof(b), "%sScan this with your phone, or join its Wi-Fi:\n\n%s\n\nThe setup page opens by itself. If not, open\n192.168.4.1", why, s_ssid);
            note("Set up Wi-Fi", b, NULL, q);
        } else {
            snprintf(b, sizeof(b), "Joining %s\xE2\x80\xA6", m.wifi_ssid[0] ? m.wifi_ssid : "Wi-Fi");
            note("Starting", b, NULL, NULL);
        }
    }
}

static void tick(lv_timer_t *t) { (void)t; refresh(false); }

void ui_cyd_start(const char *setup_ssid)
{
    strlcpy(s_ssid, setup_ssid, sizeof(s_ssid));
    F14 = ttf(mmk_roboto_regular, mmk_roboto_regular_len, 14);
    F16 = ttf(mmk_roboto_regular, mmk_roboto_regular_len, 16);
    F20 = ttf(mmk_roboto_medium, mmk_roboto_medium_len, 20);
    F28 = ttf(mmk_roboto_medium, mmk_roboto_medium_len, 28);
    F52 = ttf(mmk_roboto_medium, mmk_roboto_medium_len, 52);
    I18 = ttf(mmk_lucide, mmk_lucide_len, 18);
    build();
    refresh(true);
    lv_timer_create(tick, 250, NULL);
}

#if CONFIG_NUVOXEL_CYD_DEMO
void ui_cyd_demo_open(const char *id, int page)
{
    strlcpy(s_open, id, sizeof(s_open));
    s_page = (page_t)page;
    refresh(true);
}
#endif

// NuVoxel Panel for the ESP32-S3 CYD — the screens, 320x240 landscape on 2.8 inches.
//
// What it shows follows from where the device is: joining Wi-Fi, adding it to an account,
// then the machines nuvoxel.com links to it (machine_view.h): a list, and one machine at a
// time when touched or when there is only one. It shows; nothing here moves a machine.
//
// Colors, type and idiom are the 4.3 inch Panel's (main/ui.c). Everything runs on the LVGL
// task: a timer looks for changes four times a second.
#include "ui_cyd.h"
#include "bsp_cyd.h"
#include "fiq_report.h"
#include "machine_view.h"
#include "panel_model.h"
#include "prefs.h"
#include "relay.h"
#include "fonts/mmk_roboto.h"
#include "fonts/mmk_lucide.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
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
static lv_obj_t *s_list, *s_one, *s_info, *s_sys, *s_sys_text, *s_sys_bar;
static struct { lv_obj_t *card, *dot, *name, *state, *pct, *bar; } s_row[MV_MAX];
static lv_obj_t *s_o_dot, *s_o_state, *s_o_pct, *s_o_left, *s_o_bar, *s_o_job, *s_o_msg, *s_o_temp[2], *s_o_tcap[2];
static lv_obj_t *s_i_text, *s_i_bright, *s_i_forget;
static char s_ssid[33], s_open[40], s_qr[128];
static bool s_info_open;
static int64_t s_forget_us;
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
static void on_back(lv_event_t *e) { (void)e; if (s_info_open) s_info_open = false; else s_open[0] = 0; s_forget_us = 0; refresh(true); }
static void on_info(lv_event_t *e) { (void)e; s_info_open = true; s_forget_us = 0; refresh(true); }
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
    lv_obj_t *w = button(s_root, W - 46, 4, 40, BAR - 6, G_WIFI, on_info, NULL);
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

    // The device itself.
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
    bool back = s_info_open || (n > 1 && one >= 0);
    vis(s_bar_back, back);
    lv_obj_set_x(s_bar_title, back ? 72 : PAD);
    lv_obj_set_width(s_bar_title, back ? 196 : 256);

    // With machines to show, they stay up while the Wi-Fi comes back.
    bool setup = !n && (relay_wifi_setup_open() || !joined), pair = !n && joined && !reg;
    vis(s_info, s_info_open);
    vis(s_note, !s_info_open && !n);
    vis(s_list, !s_info_open && n && one < 0);
    vis(s_one, !s_info_open && one >= 0);
    char b[320], q[128];
    if (s_info_open) {
        prefs_t p;
        prefs_get(&p);
        text(s_bar_title, "This Panel");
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
    if (pair) {
        if (m.fiq_code[0]) {
            snprintf(q, sizeof(q), "https://nuvoxel.com/hardware/devices?pair=%s", m.fiq_code);
            note("Add it to your account", "Scan this, or go to nuvoxel.com/hardware/devices, choose Pair a device, and type:", m.fiq_code, q);
        } else note("Connected", "Getting a code from nuvoxel.com\xE2\x80\xA6", NULL, NULL);
    } else if (setup) {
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
    } else {
        note("No machines yet", "On nuvoxel.com, open a printer or laser and choose this Panel under \"Connected through\". It shows up here within a few seconds.", NULL, NULL);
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
void ui_cyd_demo_open(const char *id, bool info)
{
    strlcpy(s_open, id, sizeof(s_open));
    s_info_open = info;
    refresh(true);
}
#endif

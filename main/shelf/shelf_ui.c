// The screen: every slot of the shelf, as it stands. Touch one to light it up, see what
// its sensors say and teach it. 800 x 480. Knows only shelf.h, so it also runs on a computer
// (test/ui).
#include "shelf_ui.h"
#include "shelf.h"
#include "usb_scanner.h"
#include "rack_layout.h"
#include "fonts/mmk_roboto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define W 800
#define H 480
#define BAR 56
#define C_BG     lv_color_hex(0x0E1420)
#define C_TILE   lv_color_hex(0x1B2436)
#define C_EMPTY  lv_color_hex(0x131A28)
#define C_LINE   lv_color_hex(0x33405A)
#define C_TEXT   lv_color_hex(0xF2F5FA)
#define C_DIM    lv_color_hex(0x9AA7BD)
#define C_BLUE   lv_color_hex(0x2F6BFF)
#define C_WARN   lv_color_hex(0xFFB020)
#define C_RED    lv_color_hex(0xFF4D4D)
#define C_GREEN  lv_color_hex(0x2FBF71)

enum { B_CLOSE, B_SETUP, B_BACK, B_EMPTY, B_FULL, B_WHITE, B_FORGET, B_USE, B_PRINT, B_SPOOL, B_SIDE, B_OFF, B_N };
typedef struct { lv_obj_t *box, *color, *num, *mat, *name, *info, *left; } tile_t;
static lv_font_t *F_XS, *F_S, *F_M, *F_L, *F_XL;
static lv_obj_t *s_title, *s_net, *s_grid, *s_big, *s_sub;
static lv_obj_t *s_map;                           // the whole rack in small, when its cards scroll
static lv_obj_t *s_put_bar, *s_put_text, *s_put_stop;    // over the top line, while a spool is being put away
static lv_obj_t *s_mach, *s_m_name, *s_m_state;   // the machine this Panel is also for
static tile_t s_tile[SLOTS_MAX];
static int s_tiles = -1, s_open;                  // s_open: the slot shown in the card, 0 none
static lv_obj_t *s_card, *s_c_title, *s_c_text, *s_c_more, *s_c_left, *s_c_color, *s_c_btn[B_N], *s_c_name;
static bool s_printed;                            // Print was touched in this card
static bool s_c_printed, s_c_put;                 // and in the scanned one; so was Put away
static shelf_slot_t s_label;                      // what the printer picker prints: a slot's spool, or what was scanned
static lv_obj_t *s_code, *s_k_title, *s_k_text, *s_k_more, *s_k_color, *s_k_print, *s_k_put;
static void draw_code(void);
static lv_obj_t *s_pick, *s_p_note, *s_p_btn[SHELF_PRINTERS];   // the printers to choose from, over the card
static shelf_printer_t s_printer[SHELF_PRINTERS];
static char s_last[40];                           // the one used last: first and blue
static lk_view_t *s_l;                            // putting a tag on a spool, as it stands
static void make_link(lv_obj_t *card);
static void ask_off(void);
static void hide_link(void);
static bool new_tag(const shelf_slot_t *s) { return s->tagged && s->use == TU_FREE && !s->clash && !s->name[0] && !s->material[0]; }
// Why its tag cannot be used, "" when it can.
static const char *tag_wrong(const shelf_slot_t *s)
{
    return !s->tagged ? "" : s->clash == CLASH_TWO_SPOOLS ? "Tags of two spools are read here" : s->clash == CLASH_TWO_SLOTS ? "This tag is read in two slots at once" : s->use == TU_CHANGING ? LK_CHANGING_ID : "";
}
static bool s_setup;                              // the card shows how to teach the slot, not its spool
static shelf_view_t *s_v;
static const char *sn(int slot) { return s_v->slot[slot - 1].at; }
static bool s_all;                                // the cards show all that is known
static int s_mat_w;                               // room for the material on one, and its type
static const lv_font_t *s_mat_f;
static int s_name_h;                              // and for the name of its spool over a logo
static uint32_t s_seen = UINT32_MAX;
static shelf_net_t s_n;

static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, lv_color_t c, int radius)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}
static lv_obj_t *text(lv_obj_t *p, int x, int y, int w, const lv_font_t *f, lv_color_t c)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_pos(l, x, y);
    if (w) { lv_obj_set_size(l, w, lv_font_get_line_height(f)); lv_label_set_long_mode(l, LV_LABEL_LONG_DOT); }
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_label_set_text(l, "");
    return l;
}
static void put(lv_obj_t *l, const char *t) { if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t); }
static void show(lv_obj_t *o, bool on) { if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); }

static lv_obj_t *button_at(lv_obj_t *p, int x, int y, int w, int h, const char *t, lv_color_t c, lv_event_cb_t cb, intptr_t id)
{
    lv_obj_t *b = box(p, x, y, w, h, c, 10);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_opa(b, LV_OPA_70, LV_STATE_PRESSED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)id);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, F_S, 0);
    lv_obj_set_style_text_color(l, C_TEXT, 0);
    lv_label_set_text(l, t);
    lv_obj_center(l);
    return b;
}
static void button_put(lv_obj_t *b, const char *t) { put(lv_obj_get_child(b, 0), t); }

// ── a spool, seen end on, in its filament's color ────────────────────────────
#define NO_COLOR 0x1000000u      // not a color: drawn as an outline, unlike a gray spool
static void ring(lv_layer_t *l, lv_point_t c, int outer, int width, int from, int to, lv_color_t color, lv_opa_t opa)
{
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.center = c; d.radius = (uint16_t)outer; d.width = width;
    d.start_angle = from; d.end_angle = to;
    d.color = color; d.opa = opa;
    lv_draw_arc(l, &d);
}
static void spool_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int R = lv_area_get_width(&a) / 2, full = R * 91 / 100, hub = R * 42 / 100, hole = R * 21 / 100, wound = full - hub;
    lv_point_t c = {a.x1 + R, a.y1 + R};
    uint32_t rgb = (uint32_t)(uintptr_t)lv_obj_get_user_data(o);
    if (rgb == NO_COLOR) {
        for (int k = 0; k < 12; k++) ring(l, c, R, R >= 40 ? 3 : 2, k * 30, k * 30 + 18, C_DIM, LV_OPA_COVER);
        ring(l, c, hub, 1, 0, 360, C_DIM, LV_OPA_COVER);
        return;
    }
    lv_color_t f = lv_color_hex(rgb);
    bool dark = lv_color_brightness(f) < 60;
    ring(l, c, R, R - hole, 0, 360, lv_color_hex(0x4A566E), LV_OPA_COVER);              // the plastic, open in the middle
    ring(l, c, full, wound, 0, 360, f, LV_OPA_COVER);
    lv_color_t line = dark ? lv_color_white() : lv_color_black();
    int step = R >= 60 ? 6 : 5;
    if (R >= 28) for (int k = full - step; k > hub + 2; k -= step) ring(l, c, k, 1, 0, 360, line, dark ? 34 : 30);   // the windings
    for (int k = 0; k < 6; k++) {                                                        // light across them, fading at its edges
        ring(l, c, full, wound, 200 + k * 5, 262 - k * 5, lv_color_white(), dark ? 7 : 14);
        ring(l, c, full, wound, 20 + k * 5, 82 - k * 5, lv_color_black(), 5);
    }
    ring(l, c, R, R >= 40 ? 2 : 1, 0, 360, lv_color_hex(0x7C89A3), LV_OPA_COVER);         // the rim's edge
    ring(l, c, hub, 1, 0, 360, lv_color_hex(0x2A3448), LV_OPA_COVER);
}
static lv_obj_t *spool(lv_obj_t *p, int x, int y, int size)
{
    lv_obj_t *o = box(p, x, y, size, size, C_TILE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(o, (void *)(uintptr_t)NO_COLOR);
    lv_obj_add_event_cb(o, spool_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}
static void spool_color(lv_obj_t *o, const shelf_slot_t *s)
{
    void *c = (void *)(uintptr_t)(s->has_color ? (uint32_t)s->r << 16 | (uint32_t)s->g << 8 | s->b : NO_COLOR);
    if (lv_obj_get_user_data(o) == c) return;
    lv_obj_set_user_data(o, c);
    lv_obj_invalidate(o);
}

// ── a brand's logo, on a white chip ──────────────────────────────────────────
// The pixels are the screen's own copy: they change only here, on the task that draws them.
#define CHIP_W 160
#define CHIP_H 48
#define CARD_LOGO 2                                         // s_logo of the opened card; before it, the two large cards'
typedef struct { lv_obj_t *chip, *img; char brand[24]; uint32_t stamp; lv_image_dsc_t dsc; uint8_t *px; } chip_t;   // brand "": not wanted
static chip_t s_logo[3];
static void chip(chip_t *c, lv_obj_t *p, int x, int y)
{
    c->chip = box(p, x, y, CHIP_W, CHIP_H, lv_color_white(), 10);
    lv_obj_remove_flag(c->chip, LV_OBJ_FLAG_CLICKABLE);
    c->img = lv_image_create(c->chip);
    lv_obj_center(c->img);                                  // clear of the round corners
    if (!c->px) c->px = calloc(1, SHELF_LOGO_BYTES);
    c->dsc = (lv_image_dsc_t){
        .header = {.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565, .w = SHELF_LOGO_W, .h = SHELF_LOGO_H, .stride = SHELF_LOGO_W * 2},
        .data_size = SHELF_LOGO_BYTES, .data = c->px};
    lv_image_set_src(c->img, &c->dsc);
    show(c->chip, false);
}
// Show the brand's logo if it is here. False: nothing is shown, and the words have to say it.
static bool chip_put(chip_t *c, const char *brand)
{
    if (!c->chip || !c->px) return false;
    snprintf(c->brand, sizeof(c->brand), "%s", brand);
    uint32_t stamp = brand[0] ? shelf_logo(brand, false, c->stamp, c->px) : 0;
    if (stamp && stamp != c->stamp) { c->stamp = stamp; lv_obj_invalidate(c->img); }
    show(c->chip, stamp != 0);
    return stamp != 0;
}
// Ask for those that are on the screen now. True: one came or went, so draw.
static bool chips_changed(void)
{
    bool changed = false;
    for (int i = 0; i < 3; i++) {
        chip_t *c = &s_logo[i];
        if (!c->chip || !c->brand[0] || !lv_obj_is_visible(lv_obj_get_parent(c->chip))) continue;
        uint32_t stamp = shelf_logo(c->brand, true, 0, NULL), shown = lv_obj_has_flag(c->chip, LV_OBJ_FLAG_HIDDEN) ? 0 : c->stamp;
        changed |= stamp != shown;
    }
    return changed;
}

static lv_obj_t *s_kb;
static void (*s_done)(const char *);
// ── the keyboard ─────────────────────────────────────────────────────────────
static void field_style(lv_obj_t *t)
{
    lv_obj_set_style_text_font(t, F_M, 0);
    lv_obj_set_style_text_color(t, C_TEXT, 0);
    lv_obj_set_style_text_color(t, C_DIM, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(t, C_EMPTY, 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_border_color(t, C_LINE, 0);
    lv_obj_set_style_radius(t, 10, 0);
    lv_obj_set_style_pad_ver(t, 9, 0);
    lv_obj_set_scrollbar_mode(t, LV_SCROLLBAR_MODE_OFF);
}
static void keyboard(lv_obj_t *field, void (*done)(const char *))
{
    s_done = done;
    lv_keyboard_set_textarea(s_kb, field);
    show(s_kb, field != NULL);
}
static void on_kb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_READY && c != LV_EVENT_CANCEL) return;
    lv_obj_t *ta = lv_keyboard_get_textarea(s_kb);
    void (*done)(const char *) = s_done;
    if (c == LV_EVENT_READY && done && ta) done(lv_textarea_get_text(ta));
    keyboard(NULL, NULL);
}

// "Bambu Lab PLA Basic". Some makers' names for a spool begin with their own already.
static const char *full_name(const shelf_slot_t *s)
{
    static char t[80];
    const char *b = s->info.brand;
    if (!b[0] || !strncasecmp(s->name, b, strlen(b))) return s->name;
    snprintf(t, sizeof(t), "%s %s", b, s->name);
    return t;
}

// "Bambu Lab PLA Basic Dark Gray", for a card with no line below its name that says the color. Most names
// end with it already, or with its first word: "PETG Translucent" in "Translucent Teal".
static const char *color_name(const shelf_slot_t *s)
{
    static char t[120];
    const char *n = full_name(s), *c = s->info.color;
    size_t nl = strlen(n), cl = strlen(c);
    if (!cl) return n;
    for (size_t i = 0; i + cl <= nl; i++) if (!strncasecmp(n + i, c, cl)) return n;
    size_t k = cl < nl ? cl : nl;
    while (k && (strncasecmp(n + nl - k, c, k) || (k < nl && n[nl - k - 1] != ' ') || c[k] != ' ')) k--;
    snprintf(t, sizeof(t), "%s %s", n, c + (k ? k + 1 : 0));
    return t;
}

// What the tag says of its filament, a line each. all: every line, else what a print needs.
static void info_text(const spool_info_t *f, bool all, char *t, size_t size)
{
    char *p = t, *e = t + size;
    *t = 0;
#define ADD(...) do { if (p < e) p += snprintf(p, (size_t)(e - p), __VA_ARGS__); } while (0)
    if (all && f->color[0]) { if (f->code[0]) ADD("%s (%s)\n", f->color, f->code); else ADD("%s\n", f->color); }
    if (f->nozzle_min && f->nozzle_max && f->nozzle_min != f->nozzle_max) ADD("Nozzle %d-%d \xC2\xB0""C\n", f->nozzle_min, f->nozzle_max);
    else if (f->nozzle_min || f->nozzle_max) ADD("Nozzle %d \xC2\xB0""C\n", f->nozzle_max ? f->nozzle_max : f->nozzle_min);
    if (f->bed) ADD("Bed %d \xC2\xB0""C\n", f->bed);
    if (all) {
        if (f->dry && f->dry_hours) ADD("Dry at %d \xC2\xB0""C for %d hours\n", f->dry, f->dry_hours);
        if (f->diameter) ADD("%d.%02d mm%s", f->diameter / 100, f->diameter % 100, f->grams || f->meters ? ", " : "\n");
        if (f->grams) ADD("%d g%s", f->grams, f->meters ? ", " : "\n");
        if (f->meters) ADD("%d m\n", f->meters);
        if (f->code[0] && !f->color[0]) ADD("Color code %s\n", f->code);
        if (f->made[0]) ADD("Made %s\n", f->made);
    }
#undef ADD
    size_t n = strlen(t);
    if (n && t[n - 1] == '\n') t[n - 1] = 0;
}

// How much is left: the percent nuvoxel.com has recorded, else what the distance says, in percent or in a word.
static const char *left_text(const shelf_slot_t *s, bool brief)
{
    static char t[20];
    if (s->about) { snprintf(t, sizeof(t), brief ? "~%d%%" : "About %d%% left", s->percent); return t; }
    if (s->has_percent) { snprintf(t, sizeof(t), brief ? "%d%%" : "%d%% left", s->percent); return t; }
    return s->left == LEFT_FULL ? "Full" : s->left == LEFT_PLENTY ? brief ? "Plenty" : "Plenty left" :
           s->left == LEFT_HALF ? brief ? "Half" : "About half" : s->left == LEFT_LOW ? "Low" : "";
}

// ── one slot ─────────────────────────────────────────────────────────────────
static void draw_card(void)
{
    if (!s_open || s_open > s_v->bays * 2) { show(s_card, false); return; }
    const shelf_slot_t *s = &s_v->slot[s_open - 1];
    const shelf_bay_t *b = &s_v->bay[(s_open - 1) / 2];
    char t[420];
    int n = 0;
    snprintf(t, sizeof(t), s_setup ? "Set up slot %s" : s->label[0] ? "Slot %s, %s" : "Slot %s", sn(s_open), s->label);
    put(s_c_title, t);
    if (s_setup) {
        n = s->mm == SP_MM_NONE ? snprintf(t, sizeof(t), "Distance now: nothing in range\n") : snprintf(t, sizeof(t), "Distance now: about %d mm\n", s->mm);
        n += snprintf(t + n, sizeof(t) - n, "Empty and full: %s\nWhite: %s\n\n", s->taught ? "taught" : s->learned ? "as your other slots" : "not taught yet", s->white_taught ? "taught" : "not taught yet");
        snprintf(t + n, sizeof(t) - n, "Empty the slot, or put a spool in, and touch the button that says which. "
                                       "For white, hold a sheet of white paper where the spool would be.");
    } else {
        n = snprintf(t, sizeof(t), "%s\n",
            s->state == SL_OFFLINE ? (b->online ? "Its distance sensor does not work" : "Its bay board does not answer") :
            s->off ? "Not used" : s->state == SL_EMPTY ? "Empty" : !s->tagged ? (b->unplaced ? "A spool. Its tag could be either slot's" : s->plain ? "A spool with no tag" : "A spool, no tag read yet") :
            s->name[0] ? full_name(s) : tag_wrong(s)[0] ? tag_wrong(s) : new_tag(s) ? "New tag. It is not on one of your spools yet" : s->looked_up ? "A tag nuvoxel.com does not know" : s_n.cloud ? "Looking its tag up" : "Its name needs nuvoxel.com");
        if (s->material[0]) n += snprintf(t + n, sizeof(t) - n, "%s\n", s->material);
        info_text(&s->info, true, t + n, sizeof(t) - n);
    }
    put(s_c_text, t);
    chip_put(&s_logo[CARD_LOGO], !s_setup && s->state == SL_FULL && s->name[0] ? s->info.brand : "");
    bool picture = !s_setup && s->state == SL_FULL;
    lv_obj_set_x(s_c_text, picture ? 198 : 24);
    lv_obj_set_width(s_c_text, s_setup ? 690 : picture ? 290 : 400);
    lv_obj_set_y(s_c_text, s_setup ? 128 : 68);
    lv_obj_set_style_text_font(s_c_text, s_setup ? F_S : F_M, 0);
    show(s_c_name, s_setup);
    button_put(s_c_btn[B_USE], s->off ? "Not used" : "In use");
    // Beside it: its tag, and only what is wrong or still to do.
    n = 0;
    t[0] = 0;
    if (s->uid[0]) n += snprintf(t + n, sizeof(t) - n, "Tag %s\n", s->uid);
    if (s->name[0] && tag_wrong(s)[0]) n += snprintf(t + n, sizeof(t) - n, "%s\n", tag_wrong(s));
    if (b->online && !(b->flags & SP_S_NFC)) n += snprintf(t + n, sizeof(t) - n, "The tag reader does not work\n");
    else if (b->online && !(b->flags & SP_S_LOOP)) n += snprintf(t + n, sizeof(t) - n, "No loop board is plugged in\n");
    if (b->online && !s->off && s->sensor && !s->taught && !s->learned) n += snprintf(t + n, sizeof(t) - n, "Not taught empty and full yet\n");
    if (b->online && !s->off && !s->white_taught) snprintf(t + n, sizeof(t) - n, "Not taught white yet, so it cannot measure a color\n");
    if (s_printed) { n = (int)strlen(t); char said[96]; shelf_print_said(said, sizeof(said)); snprintf(t + n, sizeof(t) - n, "\n%s", said); }
    put(s_c_more, t);
    show(s_c_more, !s_setup);
    for (int i = 0; i < B_N; i++) show(s_c_btn[i], i == B_CLOSE || (i == B_SETUP ? !s_setup : i == B_PRINT ? !s_setup && s->state == SL_FULL && (s->material[0] || s->name[0]) && s_n.cloud : s_setup));
    bool tag = !s_setup && s->state == SL_FULL && s->tagged && s_n.cloud;
    bool print = !lv_obj_has_flag(s_c_btn[B_PRINT], LV_OBJ_FLAG_HIDDEN);
    show(s_c_btn[B_SPOOL], tag && s->use == TU_FREE && !s->clash);
    lv_obj_set_x(s_c_btn[B_SPOOL], print ? 236 : 118);
    show(s_c_btn[B_SIDE], tag && s->use == TU_LINKED && s->item[0] && !s->clash);
    show(s_c_btn[B_OFF], tag && s->use == TU_LINKED && s->item[0]);
    show(s_c_color, picture);
    spool_color(s_c_color, s);
    snprintf(t, sizeof(t), "%s%s", left_text(s, false), s->box ? ",\nin its box" : "");
    put(s_c_left, picture ? t : "");
    show(s_card, true);
}

static void open_card(int slot, bool setup)
{
    s_open = slot;
    s_setup = setup;
    s_printed = false;
    show(s_pick, false);
    if (slot > s_v->bays * 2) return;
    lv_textarea_set_text(s_c_name, s_v->slot[slot - 1].label);
    lv_obj_move_foreground(s_card);                              // over the settings too
    shelf_do(SHELF_LOCATE, s_open, 30);
    hide_link();
    draw_card();
}
static void on_tile(lv_event_t *e)
{
    int n = (int)(intptr_t)lv_event_get_user_data(e);
    open_card(n, false);
    if (s_n.cloud && n <= s_v->bays * 2 && s_v->slot[n - 1].state == SL_FULL && new_tag(&s_v->slot[n - 1])) shelf_do(SHELF_OFFER, n, 0);
}

static void named(const char *t) { if (s_open) shelf_name(s_open, t); }
static void on_name(lv_event_t *e) { (void)e; keyboard(s_c_name, named); }

// ── which printer ────────────────────────────────────────────────────────────
static void draw_pick(void)
{
    char said[96];
    int n = shelf_printers(s_printer);
    shelf_print_said(said, sizeof(said));
    for (int i = 1; i < n; i++) if (s_last[0] && !strcmp(s_printer[i].id, s_last)) {
        shelf_printer_t p = s_printer[i];
        memmove(&s_printer[1], &s_printer[0], sizeof(p) * (size_t)i);
        s_printer[0] = p;
    }
    put(s_p_note, n > 0 ? "" : n == 0 && !said[0] ? "No label printer is set up yet. Add one on nuvoxel.com, or pair one in Settings." : said);
    for (int i = 0; i < SHELF_PRINTERS; i++) {
        show(s_p_btn[i], i < n);
        if (i >= n) continue;
        const shelf_printer_t *p = &s_printer[i];
        put(lv_obj_get_child(s_p_btn[i], 0), p->name);
        put(lv_obj_get_child(s_p_btn[i], 1), p->ready ? p->detail : "Offline");
        lv_obj_set_style_text_color(lv_obj_get_child(s_p_btn[i], 0), p->ready ? C_TEXT : C_DIM, 0);
        lv_obj_set_style_bg_color(s_p_btn[i], p->ready && !strcmp(p->id, s_last) ? C_BLUE : p->ready ? C_LINE : C_EMPTY, 0);
    }
}
static void on_printer(lv_event_t *e)
{
    const shelf_printer_t *p = &s_printer[(int)(intptr_t)lv_event_get_user_data(e)];
    if (!p->ready) return;
    memcpy(s_last, p->id, sizeof(s_last));
    if (lv_obj_get_parent(s_pick) == s_code) s_c_printed = true; else s_printed = true;
    shelf_print(&s_label, p->id);
    show(s_pick, false);
    if (lv_obj_get_parent(s_pick) == s_code) draw_code(); else draw_card();
}
static void on_pick_back(lv_event_t *e) { (void)e; show(s_pick, false); }
static void ask_printer(lv_obj_t *card, const shelf_slot_t *what)
{
    s_label = *what;
    lv_obj_set_parent(s_pick, card);
    shelf_printers_ask();
    show(s_pick, true);
    draw_pick();
}
static void make_pick(lv_obj_t *card)
{
    if (s_pick) return;
    s_pick = box(card, 0, 0, W - 64, 376, C_TILE, 16);
    lv_obj_add_flag(s_pick, LV_OBJ_FLAG_CLICKABLE);
    put(text(s_pick, 24, 16, 500, F_L, C_TEXT), "Print on");
    button_at(s_pick, 584, 12, 130, 48, "Back", C_LINE, on_pick_back, 0);
    s_p_note = text(s_pick, 24, 76, 0, F_M, C_DIM);
    lv_obj_set_width(s_p_note, 690);
    for (int i = 0; i < SHELF_PRINTERS; i++) {
        lv_obj_t *b = s_p_btn[i] = box(s_pick, 24 + i % 2 * 350, 74 + i / 2 * 74, 340, 66, C_LINE, 10);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_opa(b, LV_OPA_70, LV_STATE_PRESSED);
        lv_obj_add_event_cb(b, on_printer, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        text(b, 14, 8, 312, F_M, C_TEXT);
        text(b, 14, 38, 312, F_S, C_DIM);
    }
    show(s_pick, false);
}

static void on_button(lv_event_t *e)
{
    keyboard(NULL, NULL);
    switch ((int)(intptr_t)lv_event_get_user_data(e)) {
    case B_CLOSE: show(s_pick, false); shelf_do(SHELF_LOCATE, s_open, 0); s_open = 0; draw_card(); break;
    case B_EMPTY: shelf_do(SHELF_CALIBRATE, s_open, SP_CAL_EMPTY); break;
    case B_FULL:  shelf_do(SHELF_CALIBRATE, s_open, SP_CAL_FULL); break;
    case B_FORGET: shelf_do(SHELF_CALIBRATE, s_open, SP_CAL_CLEAR); break;
    case B_USE:   shelf_do(SHELF_USE, s_open, s_open <= s_v->bays * 2 && s_v->slot[s_open - 1].off); break;
    case B_WHITE: shelf_do(SHELF_WHITE, s_open, 0); break;
    case B_PRINT: if (s_open && s_open <= s_v->bays * 2) ask_printer(s_card, &s_v->slot[s_open - 1]); break;
    case B_SPOOL: shelf_do(SHELF_OFFER, s_open, 0); break;
    case B_SIDE:  shelf_do(SHELF_SIDE, s_open, 0); break;
    case B_OFF:   ask_off(); break;
    case B_SETUP: s_setup = true; draw_card(); break;
    case B_BACK:  s_setup = false; draw_card(); break;
    }
}

static void make_card(lv_obj_t *scr)
{
    s_card = box(scr, 30, BAR + 12, W - 60, 380, C_TILE, 16);
    lv_obj_add_flag(s_card, LV_OBJ_FLAG_CLICKABLE);              // touches do not reach the tiles under it
    lv_obj_set_style_border_width(s_card, 2, 0);
    lv_obj_set_style_border_color(s_card, C_LINE, 0);
    s_c_title = text(s_card, 24, 16, 500, F_L, C_TEXT);
    s_c_color = spool(s_card, 24, 76, 150);
    chip(&s_logo[CARD_LOGO], s_card, 554, 14);                   // beside the title, over what is said of its tag
    s_c_left = text(s_card, 14, 234, 0, F_M, C_TEXT);           // under the picture
    lv_obj_set_width(s_c_left, 170);
    lv_obj_set_style_text_align(s_c_left, LV_TEXT_ALIGN_CENTER, 0);
    s_c_text = text(s_card, 24, 68, 0, F_M, C_TEXT);
    lv_obj_set_width(s_c_text, 380);
    s_c_more = text(s_card, 506, 72, 0, F_S, C_DIM);
    lv_obj_set_width(s_c_more, 214);
    lv_obj_set_style_text_line_space(s_c_more, 6, 0);
    s_c_name = lv_textarea_create(s_card);
    lv_obj_set_pos(s_c_name, 24, 66);
    lv_obj_set_size(s_c_name, 400, 48);
    lv_textarea_set_one_line(s_c_name, true);
    lv_textarea_set_max_length(s_c_name, 15);
    lv_textarea_set_placeholder_text(s_c_name, "Name (optional)");
    field_style(s_c_name);
    lv_obj_add_event_cb(s_c_name, on_name, LV_EVENT_CLICKED, NULL);
#define B(id, x, y, w, t, c) s_c_btn[id] = button_at(s_card, x, y, w, y > 100 ? 64 : 48, t, c, on_button, id)
    B(B_USE, 440, 66, 130, "In use", C_LINE);
    B(B_SETUP, 24, 296, 84, "Set up", C_LINE);
    B(B_PRINT, 118, 296, 108, "Print label", C_LINE);
    B(B_SPOOL, 118, 296, 210, "Which spool is this?", C_BLUE);
    B(B_SIDE, 236, 296, 168, "Add another tag", C_LINE);
    B(B_OFF, 414, 296, 160, "Take this tag off", C_LINE);
    B(B_EMPTY, 24, 296, 122, "Teach empty", C_LINE);
    B(B_FULL, 154, 296, 104, "Teach full", C_LINE);
    B(B_WHITE, 266, 296, 122, "Teach white", C_LINE);
    B(B_FORGET, 396, 296, 88, "Forget", C_LINE);
    B(B_BACK, 492, 296, 84, "Back", C_LINE);
    B(B_CLOSE, 584, 296, 130, "Close", C_BLUE);
#undef B
    make_pick(s_card);
    make_link(s_card);
    show(s_card, false);
}

// ── putting a tag on a spool (tag_link.h), over the card ─────────────────────
#define ROW_H 68
typedef struct { lv_obj_t *box, *color, *name, *more, *why; } choice_t;
static lv_obj_t *s_link, *s_l_title, *s_l_text, *s_l_note, *s_l_color, *s_l_list, *s_l_yes, *s_l_no, *s_l_for[CHOICES_MAX];
static choice_t s_choice[ITEM_PAGE];
static lv_obj_t *s_l_by[2], *s_l_count, *s_l_turn[2];       // the filters, how many there are, and to the page before and after
static lv_obj_t *s_l_sheet, *s_l_s_title, *s_l_opts;        // a filter's choices, over the list
enum { BY_BRAND, BY_COLOR };
static int s_l_which;                                       // the filter that is open
static uint32_t s_l_seen;
static bool s_l_off;                                        // it asks whether to take the tag off

static void item_color(lv_obj_t *o, const spool_item_t *i)
{
    shelf_slot_t s = {.has_color = i->has_color, .r = i->r, .g = i->g, .b = i->b};
    spool_color(o, &s);
}
static void on_choice(lv_event_t *e) { shelf_link_pick(s_l->page.item[(int)(intptr_t)lv_event_get_user_data(e)].id); }
// "SUNLU PLA+ 2.0 Coffee Brown": what its name leaves out is what it is looked for by.
static void choice_name(const spool_item_t *i, char *t, size_t size)
{
    bool brand = i->brand[0] && strncasecmp(i->name, i->brand, strlen(i->brand)), color = i->color[0] && !text_fits(i->name, i->color);
    snprintf(t, size, "%s%s%s%s%s", brand ? i->brand : "", brand ? " " : "", i->name, color ? " " : "", color ? i->color : "");
}
static void draw_choices(void)
{
    for (int i = 0; i < ITEM_PAGE; i++) {
        choice_t *c = &s_choice[i];
        if (i >= s_l->page.n) { if (c->box) show(c->box, false); continue; }
        const spool_item_t *it = &s_l->page.item[i];
        if (!c->box) {                                      // most have few spools without a tag
            c->box = box(s_l_list, 0, i * (ROW_H + 8), 690, ROW_H, C_LINE, 10);
            lv_obj_add_flag(c->box, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_opa(c->box, LV_OPA_70, LV_STATE_PRESSED);
            lv_obj_set_style_border_color(c->box, C_BLUE, 0);
            lv_obj_add_event_cb(c->box, on_choice, LV_EVENT_CLICKED, (void *)(intptr_t)i);
            c->color = spool(c->box, 10, 8, 50);
            c->name = text(c->box, 76, 8, 0, F_M, C_TEXT);
            c->more = text(c->box, 76, 39, 390, F_S, C_DIM);
            c->why = text(c->box, 476, 39, 196, F_S, C_DIM);
            lv_obj_set_style_text_align(c->why, LV_TEXT_ALIGN_RIGHT, 0);
            lv_obj_set_size(c->name, 596, lv_font_get_line_height(F_M));
            lv_label_set_long_mode(c->name, LV_LABEL_LONG_DOT);
        }
        char left[16] = "", t[100];
        choice_name(it, t, sizeof(t));
        put(c->name, t);
        if (it->percent >= 0) snprintf(left, sizeof(left), "%d%% left", it->percent);
        snprintf(t, sizeof(t), "%s%s%s", it->where, it->where[0] && left[0] ? " \u00b7 " : "", left);
        if (!t[0]) snprintf(t, sizeof(t), "%s", it->color[0] ? it->color : it->material);
        put(c->more, t);
        put(c->why, it->why == WHY_HERE ? "Recorded here" : it->why == WHY_TAG ? "Matches the tag" : it->why == WHY_COLOR ? "Close in color" : "");
        lv_obj_set_style_text_color(c->why, it->why == WHY_HERE ? C_TEXT : C_DIM, 0);
        lv_obj_set_style_border_width(c->box, it->why == WHY_HERE ? 2 : 0, 0);
        item_color(c->color, it);
        show(c->box, true);
    }
    const item_page_t *p = &s_l->page;
    int next = p->from + ITEM_PAGE;
    bool on[2] = {p->paged && p->from > 0, p->paged && next < p->total && next <= INT16_MAX};
    for (int i = 0; i < 2; i++) { show(s_l_turn[i], on[i]); lv_obj_set_y(s_l_turn[i], p->n * (ROW_H + 8)); }
}
static void on_turn(lv_event_t *e)
{
    int from = s_l->page.from + (lv_event_get_user_data(e) ? ITEM_PAGE : -ITEM_PAGE);
    shelf_do(SHELF_PAGE, 0, from < 0 ? 0 : from);
}

// What the list can be narrowed to: every brand and color of all the spools, not only of those shown.
static const item_filter_t *filters(int which, int *n, const char **now)
{
    const item_page_t *p = &s_l->page;
    *n = which == BY_BRAND ? p->brands : p->colors;
    *now = which == BY_BRAND ? p->brand : p->color;
    return which == BY_BRAND ? p->by_brand : p->by_color;
}
static void on_option(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e), n;
    const char *now, *key = "";
    const item_filter_t *f = filters(s_l_which, &n, &now);
    if (i > n) return;
    if (i) key = f[i - 1].key;
    show(s_l_sheet, false);
    if (!strcmp(key, now)) return;
    if (s_l_which == BY_BRAND) shelf_link_brand(key); else shelf_link_color(key);
}
static void draw_sheet(void)
{
    int n;
    const char *now;
    const item_filter_t *f = filters(s_l_which, &n, &now);
    bool color = s_l_which == BY_COLOR;
    int cols = color ? 4 : 3, w = color ? 166 : 224, left = color ? 54 : 14;
    put(s_l_s_title, color ? "Which color?" : "Which brand?");
    for (int i = 0; i <= n || i < (int)lv_obj_get_child_count(s_l_opts); i++) {
        lv_obj_t *b = lv_obj_get_child(s_l_opts, i);
        if (i > n) { show(b, false); continue; }
        if (!b) {
            b = button_at(s_l_opts, 0, 0, w, 62, "", C_LINE, on_option, i);
            lv_label_set_long_mode(lv_obj_get_child(b, 0), LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_align(text(b, 0, 0, 44, F_S, C_DIM), LV_TEXT_ALIGN_RIGHT, 0);
            spool(b, 8, 11, 40);
        }
        const item_filter_t *o = i ? &f[i - 1] : NULL;
        lv_obj_t *name = lv_obj_get_child(b, 0), *count = lv_obj_get_child(b, 1), *dot = lv_obj_get_child(b, 2);
        int x = o ? left : 14;
        char t[8] = "";
        if (o) snprintf(t, sizeof(t), "%u", o->count);
        put(name, o ? o->name : color ? "All colors" : "All brands");
        put(count, t);
        lv_obj_set_pos(b, i % cols * (w + (color ? 8 : 9)), i / cols * 70);
        lv_obj_set_width(b, w);
        lv_obj_set_size(name, w - x - (o ? 44 : 8), lv_font_get_line_height(F_S));
        lv_obj_align(name, LV_ALIGN_LEFT_MID, x, 0);
        lv_obj_align(count, LV_ALIGN_RIGHT_MID, -12, 0);
        bool is = !strcmp(o ? o->key : "", now);
        lv_obj_set_style_bg_color(b, is ? C_BLUE : C_LINE, 0);
        lv_obj_set_style_text_color(count, is ? C_TEXT : C_DIM, 0);
        show(dot, color && o);
        if (o) item_color(dot, &(spool_item_t){.has_color = o->has_color, .r = o->r, .g = o->g, .b = o->b});
        show(b, true);
    }
}
static void on_filter(lv_event_t *e)
{
    s_l_which = (int)(intptr_t)lv_event_get_user_data(e);
    draw_sheet();
    lv_obj_scroll_to_y(s_l_opts, 0, LV_ANIM_OFF);
    show(s_l_sheet, true);
}
static void on_sheet_back(lv_event_t *e) { (void)e; show(s_l_sheet, false); }
static void draw_filters(bool on)
{
    const item_page_t *p = &s_l->page;
    char t[48];
    for (int k = 0; k < 2; k++) {
        int n;
        const char *now, *name = "all";
        const item_filter_t *f = filters(k, &n, &now);
        if (now[0]) for (int i = (name = "none left", 0); i < n; i++) if (!strcmp(f[i].key, now)) name = f[i].name;
        snprintf(t, sizeof(t), "%s: %s", k == BY_BRAND ? "Brand" : "Color", name);
        button_put(s_l_by[k], t);
        lv_obj_set_style_bg_color(s_l_by[k], now[0] ? C_BLUE : C_LINE, 0);
        show(s_l_by[k], on);
    }
    if (s_l->why[0]) strcpy(t, "No answer. Try again");
    else if (s_l->busy) strcpy(t, "Getting them");
    else if (p->total > ITEM_PAGE) snprintf(t, sizeof(t), "%d-%d of %d", p->from + 1, p->from + p->n, p->total);
    else snprintf(t, sizeof(t), p->total == 1 ? "1 spool" : "%d spools", p->total);
    put(s_l_count, t);
    lv_obj_set_style_text_color(s_l_count, s_l->why[0] ? C_WARN : C_DIM, 0);
    show(s_l_count, on);
    lv_obj_set_y(s_l_list, on ? 130 : 72);
    lv_obj_set_height(s_l_list, on ? 242 : 300);
    if (!on) show(s_l_sheet, false);
    else if (!lv_obj_has_flag(s_l_sheet, LV_OBJ_FLAG_HIDDEN)) draw_sheet();
}
static void draw_link(void)
{
    const lk_view_t *l = s_l;
    lk_state_t st = s_l_off ? LK_IDLE : l->state;
    if (st == LK_IDLE && !s_l_off) { show(s_link, false); return; }
    char t[320] = "", title[48] = "";
    const char *yes = NULL, *no = "Close";
    bool several = false;
    const spool_item_t *of = &l->item;
    spool_item_t off = {0};
    if (s_l_off) {
        const shelf_slot_t *s = &s_v->slot[s_open - 1];
        off = (spool_item_t){.has_color = s->has_color, .r = s->r, .g = s->g, .b = s->b};
        of = &off;
        strcpy(title, "Take this tag off?");
        snprintf(t, sizeof(t), "The tag is on %s. The spool stays on nuvoxel.com, and the tag can be put on another one.", full_name(s));
        yes = "Take it off"; no = "Keep it";
    }
    bool narrowed = l->page.brand[0] || l->page.color[0], list = st == LK_CHOICES && (l->page.n || narrowed);
    switch (st) {
    case LK_IDLE: break;
    case LK_ASKING:  strcpy(title, "Which spool is this?"); strcpy(t, "Getting your spools from nuvoxel.com"); no = "Not now"; break;
    case LK_CHOICES:
        strcpy(title, "Which spool is this?"); no = "Not now";
        if (!list) strcpy(t, "None of your spools is on nuvoxel.com yet. Add this one there, then touch the slot again.");
        break;
    case LK_LINKING: strcpy(title, "Saving"); snprintf(t, sizeof(t), "%s", l->item.name); no = NULL; break;
    case LK_ON_OTHER:
        strcpy(title, "Move this tag?"); of = &l->other; yes = "Move it here"; no = "No";
        snprintf(t, sizeof(t), "This tag is on %s. Move it here?%s%s", l->other.name, l->item.name[0] ? "\n\nIt will then be on " : "", l->item.name);
        break;
    case LK_SURE:
        strcpy(title, "The same spool?"); of = &l->other; yes = "Yes, add it"; no = "No";
        snprintf(t, sizeof(t), "This tag says %s. Add it to %s all the same?", l->other.name[0] ? l->other.name : "it is another filament", l->item.name);
        break;
    case LK_SIDE:
        strcpy(title, "Add another tag"); no = "Not now";
        snprintf(t, sizeof(t), "%s\n\nPut the tag on the spool, or turn the spool so that its other tag is read.", l->item.name);
        break;
    case LK_DONE:
        strcpy(title, l->retry ? "Linked, but not written" : "Done");
        yes = l->retry ? "Try again" : l->more[0] ? "Yes, add it" : "Add another tag";
        if (l->more[0]) snprintf(t, sizeof(t), "%s\n\nAnother tag is read here too. Is it on this spool?", l->item.name);
        else snprintf(t, sizeof(t), "%s\n\n%s", l->item.name, l->why[0] ? l->why : l->second ? "This tag is on it too." : "The tag is on it. One is enough.");
        break;
    case LK_WRITE:
        no = "Not now"; several = l->what.n > 1;
        strcpy(title, several ? "What is this tag for?" : "Write on the tag too?");
        if (several) { strcpy(t, "It is on your spool. Its details can be written on it for:"); break; }
        yes = "Write it";
        snprintf(t, sizeof(t), "The tag is on %s. Its details can be written on it, for %s.%s%s", l->item.name, l->what.choice[0].name, l->what.choice[0].note[0] ? "\n" : "", l->what.choice[0].note);
        break;
    case LK_REPLACE:
        strcpy(title, "Replace what is on it?"); yes = "Replace it"; no = "Leave it";
        if (l->why[0]) snprintf(t, sizeof(t), "%s", l->why);
        else snprintf(t, sizeof(t), "On the tag now: %s. Replace that with %s?", l->what.holds, l->item.name);
        break;
    case LK_WRITING: strcpy(title, "Writing on the tag"); snprintf(t, sizeof(t), "%s\n\nLeave the spool where it is.", l->item.name); no = NULL; break;
    case LK_FAILED:  strcpy(title, "That did not work"); snprintf(t, sizeof(t), "%s.", l->why); break;
    }
    put(s_l_title, title);
    put(s_l_text, t);
    put(s_l_note, st == LK_SIDE ? l->why : "");
    bool picture = !list && (s_l_off || (st == LK_LINKING && l->item.name[0]) || st == LK_ON_OTHER || st == LK_SURE || st == LK_SIDE || st == LK_DONE || (st == LK_WRITE && !several) || st == LK_REPLACE || st == LK_WRITING);
    show(s_l_color, picture);
    item_color(s_l_color, of);
    lv_obj_set_x(s_l_text, picture ? 198 : 24);
    lv_obj_set_width(s_l_text, picture ? 516 : 690);
    show(s_l_text, !list);
    show(s_l_list, list);
    if (st == LK_CHOICES) draw_choices();
    draw_filters(list && l->page.paged);
    for (int i = 0; i < CHOICES_MAX; i++) {
        show(s_l_for[i], several && i < l->what.n);
        if (!several || i >= l->what.n) continue;
        put(lv_obj_get_child(s_l_for[i], 0), l->what.choice[i].name);
        put(lv_obj_get_child(s_l_for[i], 1), l->what.choice[i].note);
    }
    show(s_l_yes, yes != NULL);
    if (yes) button_put(s_l_yes, yes);
    lv_obj_set_style_bg_color(s_l_yes, st == LK_DONE && !l->retry && !l->more[0] ? C_LINE : C_BLUE, 0);      // one tag is enough
    show(s_l_no, no != NULL);
    if (no) button_put(s_l_no, no);
    // Beside the title when the list needs the rest.
    lv_obj_set_pos(s_l_no, 584, list ? 12 : 296);
    lv_obj_set_height(s_l_no, list ? 48 : 64);
    show(s_link, true);
}
static void on_for(lv_event_t *e) { shelf_link_for(s_l->what.choice[(int)(intptr_t)lv_event_get_user_data(e)].key); }
static void hide_link(void) { s_l_off = false; show(s_link, false); if (s_l->state != LK_IDLE) shelf_do(SHELF_NO, 0, 0); }
static void ask_off(void) { if (s_open < 1 || s_open > s_v->bays * 2) return; s_l_off = true; draw_link(); }
static void on_link(lv_event_t *e)
{
    bool yes = lv_event_get_user_data(e) != NULL;
    if (s_l_off) {
        s_l_off = false;
        if (yes) shelf_do(SHELF_UNLINK, s_open, 0);
        draw_link();
    } else shelf_do(yes ? SHELF_YES : SHELF_NO, 0, 0);
}
static void link_tick(void)
{
    if (shelf_link_version() == s_l_seen) return;
    lk_state_t was = s_l->state;
    int from = s_l->page.from;
    char brand[40], color[40];
    strcpy(brand, s_l->page.brand);
    strcpy(color, s_l->page.color);
    s_l_seen = shelf_link_version();
    shelf_link_view(s_l);
    if (s_l->state != LK_IDLE) {
        s_l_off = false;
        lv_display_trigger_activity(NULL);
        // Its card is under it: opened now if this was not started here, or the spool went to the slot beside it.
        if (s_l->slot && s_l->slot != s_open && s_l->slot <= s_v->bays * 2) { keyboard(NULL, NULL); s_open = s_l->slot; s_setup = s_printed = false; lv_obj_move_foreground(s_card); }
        show(s_pick, false);
        s_setup = false;
        draw_card();
    }
    if (s_l->state == LK_CHOICES && (was != LK_CHOICES || from != s_l->page.from || strcmp(brand, s_l->page.brand) || strcmp(color, s_l->page.color))) lv_obj_scroll_to_y(s_l_list, 0, LV_ANIM_OFF);
    draw_link();
}
static void make_link(lv_obj_t *card)
{
    s_l = calloc(1, sizeof(*s_l));
    s_link = box(card, 0, 0, W - 64, 376, C_TILE, 16);
    lv_obj_add_flag(s_link, LV_OBJ_FLAG_CLICKABLE);
    s_l_title = text(s_link, 24, 16, 540, F_L, C_TEXT);
    s_l_color = spool(s_link, 24, 76, 150);
    s_l_text = text(s_link, 24, 76, 0, F_M, C_TEXT);
    s_l_note = text(s_link, 198, 252, 516, F_S, C_WARN);
    s_l_list = box(s_link, 24, 72, 706, 300, C_TILE, 0);
    lv_obj_add_flag(s_l_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_l_list, LV_DIR_VER);
    for (int k = 0; k < 2; k++) {
        s_l_turn[k] = button_at(s_l_list, k * 349, 0, 341, 60, k ? "Next" : "Previous", C_EMPTY, on_turn, k);
        lv_obj_t *b = s_l_by[k] = button_at(s_link, 24 + k * 262, 70, 254, 50, "", C_LINE, on_filter, k), *name = lv_obj_get_child(b, 0);
        lv_obj_set_size(name, 234, lv_font_get_line_height(F_S));
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    }
    s_l_count = text(s_link, 540, 84, 174, F_S, C_DIM);
    lv_obj_set_style_text_align(s_l_count, LV_TEXT_ALIGN_RIGHT, 0);
    s_l_yes = button_at(s_link, 410, 296, 162, 64, "", C_BLUE, on_link, 1);
    s_l_no = button_at(s_link, 584, 296, 130, 64, "", C_LINE, on_link, 0);
    for (int i = 0; i < CHOICES_MAX; i++) {
        lv_obj_t *b = s_l_for[i] = button_at(s_link, 24 + i % 2 * 350, 132 + i / 2 * 92, 340, 82, "", C_LINE, on_for, i), *name = lv_obj_get_child(b, 0);
        lv_obj_align(name, LV_ALIGN_TOP_LEFT, 16, 8);
        lv_obj_t *note = text(b, 16, 32, 308, F_S, C_DIM);
        lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(note, 2 * lv_font_get_line_height(F_S));
    }
    s_l_sheet = box(s_link, 0, 0, W - 64, 376, C_TILE, 16);
    lv_obj_add_flag(s_l_sheet, LV_OBJ_FLAG_CLICKABLE);
    s_l_s_title = text(s_l_sheet, 24, 16, 540, F_L, C_TEXT);
    button_at(s_l_sheet, 584, 12, 130, 48, "Back", C_LINE, on_sheet_back, 0);
    s_l_opts = box(s_l_sheet, 24, 72, 706, 300, C_TILE, 0);
    lv_obj_add_flag(s_l_opts, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_l_opts, LV_DIR_VER);
    show(s_l_sheet, false);
    show(s_link, false);
}

// ── a barcode was scanned ────────────────────────────────────────────────────
#define CODE_MS 60000
static code_t s_c;
static uint32_t s_c_seen, s_c_at;
static shelf_slot_t code_label(void)
{
    shelf_slot_t s = {.has_color = s_c.has_color, .r = s_c.r, .g = s_c.g, .b = s_c.b};
    snprintf(s.name, sizeof(s.name), "%.*s", (int)sizeof(s.name) - 1, s_c.name);
    snprintf(s.material, sizeof(s.material), "%.*s", (int)sizeof(s.material) - 1, s_c.material);
    snprintf(s.info.brand, sizeof(s.info.brand), "%.*s", (int)sizeof(s.info.brand) - 1, s_c.brand);
    snprintf(s.info.color, sizeof(s.info.color), "%.*s", (int)sizeof(s.info.color) - 1, s_c.color);
    return s;
}
static void draw_code(void)
{
    char t[320];
    bool found = s_c.state == CODE_FOUND, filament = found && s_c.material[0];
    put(s_k_title, s_c.state == CODE_LOOKING ? "Looking it up" : found ? "Scanned" : s_c.state == CODE_UNKNOWN ? "Not in the catalog" : "No answer");
    bool named = found && s_c.brand[0] && strncasecmp(s_c.name, s_c.brand, strlen(s_c.brand));
    int n = found ? snprintf(t, sizeof(t), "%s%s%s", named ? s_c.brand : "", named ? " " : "", s_c.name)
                  : snprintf(t, sizeof(t), "%s", s_c.state == CODE_UNKNOWN ? "nuvoxel.com does not know this code yet. Add the item there, and it will be found the next time." :
                                                 s_c.state == CODE_NO_ANSWER ? s_c.where[0] ? s_c.where : "nuvoxel.com did not answer. Scan it again in a moment." : "");
    if (found && s_c.color[0] && !strstr(s_c.name, s_c.color)) n += snprintf(t + n, sizeof(t) - (size_t)n, "\n%s", s_c.color);
    if (found && !s_c.have) snprintf(t + n, sizeof(t) - (size_t)n, "\n\nYou have none");
    else if (found) snprintf(t + n, sizeof(t) - (size_t)n, "\n\nYou have %d%s%s", s_c.have, s_c.where[0] ? "\n" : "", s_c.where);
    put(s_k_text, t);
    lv_obj_set_x(s_k_text, filament ? 198 : 24);
    lv_obj_set_width(s_k_text, filament ? 510 : 680);
    shelf_slot_t s = code_label();
    show(s_k_color, filament);
    spool_color(s_k_color, &s);
    char said[96] = "";
    if (s_c_put) shelf_put_said(said, sizeof(said));
    else if (s_c_printed) shelf_print_said(said, sizeof(said));
    put(s_k_more, said[0] ? said : s_c.code);
    show(s_k_print, found);
    show(s_k_put, found && s_c.item[0] && shelf_present());
    show(s_code, true);
}
static void on_code_close(lv_event_t *e) { (void)e; show(s_code, false); }
static void on_code_print(lv_event_t *e) { (void)e; s_c_put = false; shelf_slot_t s = code_label(); ask_printer(s_code, &s); }
static void on_code_put(lv_event_t *e) { (void)e; s_c_put = true; shelf_put_ask(s_c.item); draw_code(); }
static void make_code(void)
{
    s_code = box(lv_layer_top(), 30, BAR + 12, W - 60, 380, C_TILE, 16);
    lv_obj_add_flag(s_code, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(s_code, 2, 0);
    lv_obj_set_style_border_color(s_code, C_LINE, 0);
    s_k_title = text(s_code, 24, 16, 680, F_L, C_TEXT);
    s_k_color = spool(s_code, 24, 76, 150);
    s_k_text = text(s_code, 24, 76, 0, F_M, C_TEXT);
    s_k_more = text(s_code, 24, 258, 680, F_S, C_DIM);
    s_k_print = button_at(s_code, 24, 296, 150, 64, "Print label", C_LINE, on_code_print, 0);
    s_k_put = button_at(s_code, 184, 296, 150, 64, "Put away", C_LINE, on_code_put, 0);
    button_at(s_code, 584, 296, 130, 64, "Close", C_BLUE, on_code_close, 0);
    make_pick(s_code);
}
static void code_tick(lv_timer_t *t)
{
    (void)t;
    static uint32_t said;
    bool open = s_code && !lv_obj_has_flag(s_code, LV_OBJ_FLAG_HIDDEN);
    if (usb_scanner_version() != s_c_seen) {
        s_c_seen = usb_scanner_version();
        usb_scanner_last(&s_c);
        if (!s_c.state) return;
        if (!s_code) make_code();
        if (s_c.state == CODE_LOOKING) { s_c_printed = s_c_put = false; if (lv_obj_get_parent(s_pick) == s_code) show(s_pick, false); }
        s_c_at = lv_tick_get();
        lv_display_trigger_activity(NULL);
        draw_code();
    } else if (open && said != shelf_print_version() + shelf_put_version()) {
        said = shelf_print_version() + shelf_put_version();
        s_c_at = lv_tick_get();
        if (lv_obj_get_parent(s_pick) == s_code && !lv_obj_has_flag(s_pick, LV_OBJ_FLAG_HIDDEN)) draw_pick();
        else draw_code();
    } else if (open && lv_tick_elaps(s_c_at) > CODE_MS) show(s_code, false);
}
static void fonts(void)
{
    if (F_S) return;
    F_S = lv_tiny_ttf_create_data_ex(mmk_roboto_regular, mmk_roboto_regular_len, 18, LV_FONT_KERNING_NONE, 96);
    F_XS = lv_tiny_ttf_create_data_ex(mmk_roboto_regular, mmk_roboto_regular_len, 13, LV_FONT_KERNING_NONE, 96);
    F_M = lv_tiny_ttf_create_data_ex(mmk_roboto_medium, mmk_roboto_medium_len, 23, LV_FONT_KERNING_NONE, 96);
    F_L = lv_tiny_ttf_create_data_ex(mmk_roboto_medium, mmk_roboto_medium_len, 34, LV_FONT_KERNING_NONE, 64);
}
void shelf_ui_codes(void) { fonts(); lv_timer_create(code_tick, 200, NULL); }

// ── all slots ────────────────────────────────────────────────────────────────
// ── the rack ─────────────────────────────────────────────────────────────────
#define RACK_H (H - BAR)
static rack_layout_t s_lay;
static uint16_t s_cell[SLOTS_MAX];                          // where each stands
static int s_cols, s_cells;
static int pitch_x(void) { return s_lay.w + s_lay.gap; }
static int pitch_y(void) { return s_lay.h + s_lay.gap; }
static int cell_w(void) { return LV_MIN((RACK_MAP_W - 14) / s_lay.cols, 24); }
static int cell_h(void) { return LV_MIN((RACK_H - 14) / s_lay.rows, 30); }
#define MAP_X 6
static int within(int v, int max) { return v < 0 || max < 0 ? 0 : v > max ? max : v; }
static void rack_to(int x, int y, lv_anim_enable_t anim)
{
    lv_obj_scroll_to(s_grid, within(x, RACK_GAP + s_lay.cols * pitch_x() - s_lay.map_x), within(y, s_lay.rows * pitch_y() - RACK_H), anim);
}
static lv_color_t front_color(const shelf_slot_t *s, lv_color_t else_)      // a spool is being put away: as the shelf's own lights
{
    return s->front == FL_GO ? C_BLUE : s->front == FL_WRONG ? C_RED : s->front == FL_RIGHT ? C_GREEN : else_;
}
static void map_draw(lv_event_t *e)
{
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t o, a;
    lv_obj_get_coords(s_map, &o);
    lv_draw_rect_dsc_t d;
    int cw = cell_w(), ch = cell_h(), gap = cw > 10 ? 4 : cw > 6 ? 2 : 1;
    // What the cards show now.
    int x = lv_obj_get_scroll_x(s_grid) * cw / pitch_x(), y = lv_obj_get_scroll_y(s_grid) * ch / pitch_y();
    lv_draw_rect_dsc_init(&d);
    d.bg_color = C_LINE; d.radius = 5;
    a = (lv_area_t){o.x1 + MAP_X + x - 3, o.y1 + y - 1, o.x1 + MAP_X + LV_MIN(x + s_lay.map_x * cw / pitch_x(), s_lay.cols * cw) + 3 - gap,
                    o.y1 + LV_MIN(y + RACK_H * ch / pitch_y(), s_lay.rows * ch) + 1};
    lv_draw_rect(l, &d, &a);
    for (int i = 0; i < s_tiles; i++) {
        const shelf_slot_t *s = &s_v->slot[i];
        a.x1 = o.x1 + MAP_X + s->cell % s_lay.cols * cw; a.y1 = o.y1 + 1 + s->cell / s_lay.cols * ch;
        a.x2 = a.x1 + cw - gap - 1; a.y2 = a.y1 + ch - 4;
        lv_draw_rect_dsc_init(&d);
        d.radius = cw > 10 ? 3 : 1;
        bool full = s->state == SL_FULL;
        d.bg_color = full && s->has_color ? lv_color_make(s->r, s->g, s->b) : C_EMPTY;
        d.border_width = cw <= 8 && full && s->has_color ? 0 : 1;          // a thin one is all color
        d.border_color = front_color(s, s->located ? C_BLUE : s->state == SL_OFFLINE ? C_WARN : full ? C_DIM : C_LINE);
        if (s->front >= FL_FIND || s->located || s->state == SL_OFFLINE) d.border_width = cw > 8 ? 2 : 1;
        lv_draw_rect(l, &d, &a);
    }
}
static void show_slot(int i, lv_anim_enable_t anim)         // bring its card into view
{
    if (!s_lay.scrolls || i < 0 || i >= s_tiles) return;
    int x = RACK_GAP + s_cell[i] % s_lay.cols * pitch_x(), y = s_cell[i] / s_lay.cols * pitch_y(), sx = lv_obj_get_scroll_x(s_grid), sy = lv_obj_get_scroll_y(s_grid);
    bool in_x = x >= sx && x + s_lay.w <= sx + s_lay.map_x, in_y = y >= sy && y + s_lay.h <= sy + RACK_H;
    if (!in_x || !in_y) rack_to(in_x ? sx : x - (s_lay.map_x - s_lay.w) / 2, in_y ? sy : y - (RACK_H - s_lay.h) / 2, anim);
}
static void on_map(lv_event_t *e)                           // touch or drag: go there
{
    (void)e;
    lv_point_t p;
    lv_area_t o;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_obj_get_coords(s_map, &o);
    rack_to((p.x - o.x1 - MAP_X) * pitch_x() / cell_w() - s_lay.map_x / 2, (p.y - o.y1) * pitch_y() / cell_h() - RACK_H / 2, LV_ANIM_OFF);
}
static void on_scroll(lv_event_t *e) { (void)e; lv_obj_invalidate(s_map); }

static bool same_grid(void)
{
    if (s_v->bays * 2 != s_tiles || s_v->cols != s_cols || s_v->cells != s_cells) return false;
    for (int i = 0; i < s_tiles; i++) if (s_v->slot[i].cell != s_cell[i]) return false;
    return true;
}
static void make_tiles(void)
{
    lv_obj_clean(s_grid);
    memset(s_tile, 0, sizeof(s_tile));
    for (int i = 0; i < CARD_LOGO; i++) s_logo[i].chip = NULL;
    const int n = s_tiles = s_v->bays * 2;
    s_cols = s_v->cols;
    s_cells = s_v->cells;
    for (int i = 0; i < n; i++) s_cell[i] = s_v->slot[i].cell;
    s_lay = rack_layout(s_cells, s_cols, W, RACK_H);
    show(s_map, s_lay.scrolls);
    lv_obj_set_width(s_grid, s_lay.scrolls ? s_lay.map_x : W);
    lv_obj_scroll_to(s_grid, 0, 0, LV_ANIM_OFF);
    if (!n) return;
    const int w = s_lay.w, h = s_lay.h;
    s_all = false;
    if (s_lay.mini) {
        const int pic = LV_MIN(w - 12, h - 62);                         // room for how much is left under it
        const bool high = h >= 170 && w >= 80;                         // few rows yet: the name fits below
        const int my = high ? pic + 30 : h - 25;
        s_mat_w = w - 4;
        s_mat_f = F_S;
        for (int i = 0; i < n; i++) {
            tile_t *t = &s_tile[i];
            t->box = box(s_grid, s_lay.gap + (s_cell[i] % s_lay.cols) * pitch_x(), (s_cell[i] / s_lay.cols) * pitch_y(), w, h, C_TILE, 8);
            lv_obj_set_style_border_width(t->box, 2, 0);
            lv_obj_add_flag(t->box, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(t->box, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));
            t->num = text(t->box, 0, 0, w - 4, F_S, C_DIM);
            t->color = spool(t->box, (w - pic) / 2 - 2, 23, pic);
            t->mat = text(t->box, 0, my, w - 4, F_S, C_TEXT);
            t->name = text(t->box, 4, my + 46, w - 12, F_S, C_DIM);
            lv_label_set_long_mode(t->name, LV_LABEL_LONG_DOT);
            lv_obj_set_height(t->name, LV_MAX(h - my - 54, 10));
            lv_obj_set_style_text_align(t->name, LV_TEXT_ALIGN_CENTER, 0);
            t->left = text(t->box, 0, high ? my + 22 : 23 + pic, w - 4, high ? F_S : F_XS, C_TEXT);
            lv_obj_set_style_text_align(t->left, LV_TEXT_ALIGN_CENTER, 0);
            show(t->name, high);
            lv_obj_set_style_text_align(t->num, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_text_align(t->mat, LV_TEXT_ALIGN_CENTER, 0);
        }
        return;
    }
    s_all = n <= 2;                                         // room for all that is known
    // The picture stands beside the words, or above them on a card that is tall and slim.
    const bool tall = !s_all && h >= 340, wide = !tall && w >= 300, big = !tall && h >= 180 && w >= 150, slim = w < 150;
    const int pic = s_all ? 170 : tall ? LV_MIN(w - 40, 150) : wide ? 112 : big ? 66 : slim ? 26 : 40;
    const int x = slim ? 10 : 14, tw = w - x - (slim ? 6 : 10), top = tall || slim ? tw : tw - pic - (big ? 6 : 2);
    const int my = tall ? pic + 44 : big ? 34 : slim ? 30 : 28;             // where the material is
    const int ny = my + (tall || big ? 48 : slim ? 26 : 36), at = s_all ? 200 : tall && slim ? h - 100 : tall || big ? h - 54 : h;   // the name; what else is known
    s_mat_w = top;
    s_mat_f = tall || big ? F_L : F_M;
    s_name_h = at - CHIP_H - 8 - ny;
    for (int i = 0; i < n; i++) {
        tile_t *t = &s_tile[i];
        t->box = box(s_grid, RACK_GAP + (s_cell[i] % s_lay.cols) * pitch_x(), (s_cell[i] / s_lay.cols) * pitch_y(), w, h, C_TILE, 10);
        lv_obj_set_style_border_width(t->box, 2, 0);
        lv_obj_add_flag(t->box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t->box, on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)(i + 1));
        t->color = spool(t->box, tall ? (w - pic) / 2 - 2 : w - pic - (slim ? 8 : 12), tall ? 34 : slim ? 6 : 10, pic);
        t->num = text(t->box, x, 6, slim && !tall ? tw - pic - 4 : top, F_S, C_DIM);
        t->mat = text(t->box, x, my, top, s_mat_f, C_TEXT);
        t->name = text(t->box, x, ny, wide || s_all ? top : tw, wide || s_all ? F_M : F_S, C_DIM);
        // How much is left: under the picture, or a line of its own where the card is high or slim.
        if (s_all || wide) t->left = text(t->box, w - pic - 12, 10 + pic, pic, F_S, C_TEXT);
        else if (tall || big) t->left = text(t->box, x, at - 24, tw, F_S, C_TEXT);
        else if (slim) t->left = text(t->box, x, ny + 2 * lv_font_get_line_height(F_S) + 2, tw, h >= 140 ? F_S : F_XS, C_TEXT);
        else t->left = text(t->box, w - pic - 24, 49, pic + 20, F_XS, C_TEXT);
        if (s_all || wide || !(tall || big || slim)) lv_obj_set_style_text_align(t->left, LV_TEXT_ALIGN_CENTER, 0);
        if (s_all) chip(&s_logo[i], t->box, x, at - CHIP_H - 8);
        bool room = tall || big || s_all;
        lv_label_set_long_mode(t->name, room ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
        lv_obj_set_height(t->name, room ? at - ny - (s_all || wide ? 4 : 26) : 2 * lv_font_get_line_height(F_S) + 2);
        if (room) {
            t->info = text(t->box, x, at, tw, s_all ? F_M : F_S, s_all ? C_TEXT : C_DIM);
            lv_obj_set_height(t->info, h - at - 6);
            lv_label_set_long_mode(t->info, LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_line_space(t->info, s_all ? 6 : 0, 0);
        }
    }
    if (s_lay.scrolls) {                                    // room under the last row, and after the last column
        lv_obj_t *end = box(s_grid, RACK_GAP + s_lay.cols * pitch_x() - 1, s_lay.rows * pitch_y() - 1, 1, 1, C_BG, 0);
        lv_obj_remove_flag(end, LV_OBJ_FLAG_CLICKABLE);
    }
}
static void put_mat(lv_obj_t *l, const char *m)             // in the smaller type when it would not fit
{
    if (!strcmp(lv_label_get_text(l), m)) return;
    lv_point_t z;
    lv_text_get_size(&z, m, s_mat_f, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(l, z.x <= s_mat_w ? s_mat_f : s_mat_f == F_L ? F_M : s_mat_f == F_M ? F_S : F_XS, 0);
    put(l, m);
}

// A large card's logo stands under the spool's name, which then goes without the brand. Not when the
// name is too long to leave it room: that card stays as it is without a logo.
static bool tile_logo(int i, const shelf_slot_t *s)
{
    lv_point_t z;
    lv_text_get_size(&z, s->name, F_M, 0, 0, s_mat_w, LV_TEXT_FLAG_NONE);        // the name is as wide as the material
    return chip_put(&s_logo[i], s->state == SL_FULL && s->name[0] && z.y <= s_name_h ? s->info.brand : "");
}

#define BH 52
// ── Bays ─────────────────────────────────────────────────────────────────────
static lv_obj_t *s_b_list, *s_b_none, *s_b_text[BAYS_MAX], *s_b_slot[SLOTS_MAX], *s_b_blink[BAYS_MAX];
static int s_b_n = -1, s_b_w;
static lv_obj_t *s_b_across;                       // touch: the next even number, and round again
static void on_across(lv_event_t *e) { (void)e; if (s_v->rack[0]) return; shelf_do(SHELF_ACROSS, 0, s_v->across >= RACK_ACROSS_MAX ? 2 : s_v->across + 2); }
static void on_find(lv_event_t *e) { shelf_do(lv_event_get_user_data(e) ? SHELF_RESCAN : SHELF_ENUMERATE, 0, 0); }
static void on_slot(lv_event_t *e) { open_card((int)(intptr_t)lv_event_get_user_data(e), true); }
static void on_blink(lv_event_t *e) { int n = (int)(intptr_t)lv_event_get_user_data(e); shelf_do(SHELF_BLINK, n, s_v->slot[n - 1].located ? 0 : 15); }   // again: stop
static lv_obj_t *s_b_remove;
static void on_remove(lv_event_t *e) { (void)e; shelf_do(SHELF_REMOVE, 0, 0); }
void shelf_ui_bays(lv_obj_t *p, int w, int h)
{
    s_b_w = w;
    button_at(p, 0, 0, 200, BH, "Look for bay boards", C_LINE, on_find, 0);
    button_at(p, 212, 0, 200, BH, "Read all tags again", C_LINE, on_find, 1);
    s_b_across = button_at(p, 424, 0, w - 424, BH, "", C_LINE, on_across, 0);
    s_b_list = box(p, 0, BH + 12, w, h - BH - 12, C_BG, 0);
    lv_obj_set_style_bg_opa(s_b_list, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_b_list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_b_list, LV_DIR_VER);
    s_b_none = text(p, 0, BH + 24, 0, F_S, C_TEXT);
    lv_obj_set_width(s_b_none, w);
    s_b_remove = button_at(p, 0, BH + 80, 200, BH, "Remove the shelf", C_LINE, on_remove, 0);
}
void shelf_ui_bays_refresh(void)
{
    const shelf_view_t *v = s_v;
    if (!v || !s_b_list) return;
    char ac[48];
    if (v->rack[0]) strlcpy(ac, v->rack, sizeof(ac)); else snprintf(ac, sizeof(ac), "%d slots across", v->across);
    button_put(s_b_across, ac);
    show(s_b_none, !v->bays);
    show(s_b_remove, !v->bays && !v->power);
    put(s_b_none, v->power ? "No bay boards are connected." : "The shelf has no 5 V power.");
    if (v->bays != s_b_n) {
        s_b_n = v->bays;
        lv_obj_clean(s_b_list);
        for (int i = 0; i < s_b_n; i++) {
            lv_obj_t *r = box(s_b_list, 0, i * 74, s_b_w, 66, C_TILE, 10);
            s_b_text[i] = text(r, 12, 9, 0, F_S, C_TEXT);
            lv_obj_set_width(s_b_text[i], s_b_w - 392);
            s_b_blink[i] = button_at(r, s_b_w - 376, 8, 84, 50, "Flash", C_LINE, on_blink, i * 2 + 1);
            for (int s = 0; s < 2; s++) s_b_slot[i * 2 + s] = button_at(r, s_b_w - 284 + s * 140, 8, 132, 50, "", C_LINE, on_slot, i * 2 + s + 1);
        }
    }
    for (int i = 0; i < s_b_n; i++) {
        const shelf_bay_t *b = &v->bay[i];
        const shelf_slot_t *k = &v->slot[i * 2];
        int bad = k[0].sensor ? 2 : 1;
        char t[120], how[48];
        bool taught = (k[0].taught || k[0].learned || k[0].off) && (k[1].taught || k[1].learned || k[1].off), ok = false;
        if (!b->online) strcpy(how, "Not answering");
        else if (!(b->flags & SP_S_NFC)) strcpy(how, "Tag reader not working");
        else if (!(b->flags & SP_S_LOOP)) strcpy(how, "No loop board");
        else if ((!k[0].sensor && !k[0].off) || (!k[1].sensor && !k[1].off)) snprintf(how, sizeof(how), "Slot %s: no distance", sn(i * 2 + (k[0].off ? 2 : bad)));
        else { ok = true; strcpy(how, taught ? "Working" : "Working, not taught"); }
        snprintf(t, sizeof(t), "Chain %c, board %d\n%s", b->node > SP_CHAIN_MAX ? 'B' : 'A', (b->node - 1) % SP_CHAIN_MAX + 1, how);
        put(s_b_text[i], t);
        lv_obj_set_style_text_color(s_b_text[i], ok ? C_TEXT : C_WARN, 0);
        lv_obj_set_style_bg_color(s_b_blink[i], k[0].located && k[1].located ? C_BLUE : C_LINE, 0);
        for (int s = 0; s < 2; s++) {
            if (k[s].label[0]) snprintf(t, sizeof(t), "%s  %.10s", sn(i * 2 + s + 1), k[s].label);
            else snprintf(t, sizeof(t), "Slot %s", sn(i * 2 + s + 1));
            button_put(s_b_slot[i * 2 + s], t);
        }
    }
}


// ── adding it to an account, as NuVoxel Scan does: a code to photograph ──────
static lv_obj_t *s_pair, *s_pair_qr, *s_pair_code;
static bool s_pair_later;
static void on_later(lv_event_t *e) { (void)e; s_pair_later = true; show(s_pair, false); }
static void make_pair(lv_obj_t *scr)
{
    s_pair = box(scr, 30, BAR + 12, W - 60, 380, C_TILE, 16);
    lv_obj_add_flag(s_pair, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(s_pair, 2, 0);
    lv_obj_set_style_border_color(s_pair, C_LINE, 0);
    lv_obj_t *w = box(s_pair, 30, 50, 280, 280, lv_color_white(), 12);
    s_pair_qr = lv_qrcode_create(w);
    lv_qrcode_set_size(s_pair_qr, 240);
    lv_qrcode_set_dark_color(s_pair_qr, lv_color_black());
    lv_qrcode_set_light_color(s_pair_qr, lv_color_white());
    lv_obj_center(s_pair_qr);
    put(text(s_pair, 344, 50, 370, F_L, C_TEXT), "Add this Panel");
    lv_obj_t *l = text(s_pair, 344, 104, 0, F_M, C_DIM);
    lv_obj_set_width(l, 366);
    put(l, "Scan this with your phone, or enter the code at nuvoxel.com/hardware");
    s_pair_code = text(s_pair, 344, 200, 370, F_L, C_TEXT);
    button_at(s_pair, 344, 266, 140, 64, "Not now", C_LINE, on_later, 0);
    show(s_pair, false);
}
static void draw_pair(void)
{
    static char was[sizeof(s_n.code)];
    if (s_n.code[0] && strcmp(was, s_n.code)) {
        char url[64];
        snprintf(url, sizeof(url), "https://nuvoxel.com/hardware?pair=%s", s_n.code);
        lv_qrcode_update(s_pair_qr, url, strlen(url));
        put(s_pair_code, s_n.code);
        strcpy(was, s_n.code);
    }
    show(s_pair, s_n.code[0] && !s_pair_later && !s_open);
}

// A spool is being put away: where it goes, and a way to stop.
static void on_put_stop(lv_event_t *e) { (void)e; shelf_put(NULL); }
static void draw_put(void)
{
    char t[120];
    const int step = s_v->put.step, to = s_v->put.slot, in = s_v->put.wrong, n = s_v->bays * 2;
    const char *name = s_v->put.name[0] ? s_v->put.name : "The spool";
    show(s_put_bar, step != PUT_OFF);
    if (step == PUT_OFF) return;
    if (step == PUT_NO_ROOM) snprintf(t, sizeof(t), "No empty slot for it");
    else if (to < 1 || to > n) snprintf(t, sizeof(t), "Looking for an empty slot");
    else if (step == PUT_DONE) snprintf(t, sizeof(t), "It's in %s: %s", sn(to), name);
    else if (step == PUT_WRONG && in >= 1 && in <= n) snprintf(t, sizeof(t), "It's in %s. It goes in %s", sn(in), sn(to));
    else snprintf(t, sizeof(t), "Put it in %s: %s", sn(to), name);
    put(s_put_text, t);
    lv_obj_set_style_text_color(s_put_text, step == PUT_WRONG ? C_RED : step == PUT_DONE ? C_GREEN : step == PUT_NO_ROOM ? C_WARN : C_TEXT, 0);
    show(s_put_stop, step == PUT_GO || step == PUT_WRONG);
}

static void draw(void)
{
    char t[256];
    if (!same_grid()) make_tiles();
    int full = 0, unused = 0;
    for (int i = 0; i < s_tiles; i++) {
        const shelf_slot_t *s = &s_v->slot[i];
        const shelf_bay_t *b = &s_v->bay[i / 2];
        tile_t *k = &s_tile[i];
        bool is_full = s->state == SL_FULL, off = s->state == SL_OFFLINE;
        full += is_full;
        unused += s->off;
        snprintf(t, sizeof(t), s->label[0] ? "%s  %s" : "%s", sn(i + 1), s->label);
        if (s_lay.mini) snprintf(t, sizeof(t), "%s", sn(i + 1));          // no room for its label
        put(k->num, t);
        lv_obj_set_style_bg_color(k->box, is_full ? C_TILE : C_EMPTY, 0);
        lv_obj_set_style_border_color(k->box, front_color(s, s->located ? C_BLUE : off ? C_WARN : is_full ? C_TILE : C_LINE), 0);
        show(k->color, is_full);
        spool_color(k->color, s);
        put(k->left, is_full ? left_text(s, s_lay.mini || !k->info) : "");
        put_mat(k->mat, off ? (b->online ? "No sensor" : "Offline") : !is_full ? "" : s->material[0] ? s->material : s->tagged && !s->looked_up && s_n.cloud ? "Reading" : s_lay.mini && new_tag(s) ? "New tag" : "Spool");
        bool logo = s_all && i < CARD_LOGO && tile_logo(i, s);
        const char *clash = s->clash == CLASH_TWO_SPOOLS ? "Two spools' tags" : s->clash ? "Tag is in two slots" : NULL;
        put(k->name, is_full && clash ? clash : s->off && !off ? "Not used" : !is_full ? "" : s->name[0] ? logo ? s->name : k->info && s_all ? full_name(s) : color_name(s) : !s->tagged ? (b->unplaced ? "Which slot is its tag in?" : s->plain ? "No tag" : "No tag read") : new_tag(s) ? "New tag" : s->use == TU_CHANGING ? "Tag can't be used" : s->looked_up ? "Unknown tag" : s->uid);
        if (k->info) { if (is_full) info_text(&s->info, s_all, t, sizeof(t)); else t[0] = 0; put(k->info, t); }
        lv_obj_set_style_text_color(k->mat, off ? C_WARN : C_TEXT, 0);
    }
    if (s_v->note[0]) put(s_title, s_v->note);
    else { snprintf(t, sizeof(t), "%d of %d slots full", full, s_tiles - unused); put(s_title, s_tiles ? t : "NuVoxel Panel"); }
    lv_obj_set_style_text_color(s_title, s_v->note[0] ? C_WARN : C_TEXT, 0);

    if (s_n.code[0]) { snprintf(t, sizeof(t), "Pair at nuvoxel.com: %s", s_n.code); put(s_net, t); }
    else put(s_net, s_n.cloud ? s_n.ip : s_n.ip[0] ? (s_n.trying ? (lv_obj_has_flag(s_mach, LV_OBJ_FLAG_HIDDEN) ? "Connecting to nuvoxel.com" : "Connecting") : "nuvoxel.com not reached") : "No network");
    lv_obj_set_style_text_color(s_net, s_n.code[0] ? C_TEXT : C_DIM, 0);
    bool mach = !lv_obj_has_flag(s_mach, LV_OBJ_FLAG_HIDDEN);           // then a note has the network's place too
    show(s_net, !mach || !s_v->note[0]);
    lv_obj_set_width(s_title, !mach ? 408 : s_v->note[0] ? 464 : 252);

    show(s_big, !s_tiles);
    show(s_sub, !s_tiles);
    if (!s_tiles) {
        put(s_big, s_n.code[0] ? s_n.code : !s_v->power ? "No shelf power" : "No bay boards");
        put(s_sub, s_n.code[0] ? "Enter this code at nuvoxel.com to add the shelf" :
                   !s_v->power ? "Plug the 5 V supply into the breakout" : "Plug the first bay board into CHAIN A");
    }
    lv_obj_invalidate(s_map);
    draw_put();
    draw_card();
    draw_pair();
}

static void tick(lv_timer_t *t)
{
    (void)t;
    shelf_net_t n = {0};
    shelf_net(&n);
    static uint64_t was;                              // a spool moved, or something to say: light the screen
    static uint32_t since;                            // on the network without nuvoxel.com
    if (n.cloud || !n.ip[0]) since = 0;
    else if (!since) since = lv_tick_get() | 1;
    n.trying = since && lv_tick_elaps(since) < 45000;
    static uint32_t said;
    if (s_open && said != shelf_print_version()) {
        said = shelf_print_version();
        if (!lv_obj_has_flag(s_pick, LV_OBJ_FLAG_HIDDEN)) draw_pick();
        if (s_printed) draw_card();
    }
    link_tick();
    if (shelf_version() == s_seen && !memcmp(&n, &s_n, sizeof(n))) {
        if (chips_changed()) draw();
        return;
    }
    s_n = n;
    shelf_view(s_v);
    s_seen = s_v->version;
    uint64_t now = 0;
    for (int i = 0; i < s_v->bays * 2; i++) now |= (uint64_t)(s_v->slot[i].state == SL_FULL) << i;
    int moved = now == was ? -1 : __builtin_ctzll(now ^ was);
    bool hands = lv_display_get_inactive_time(NULL) < 4000 && s_lay.scrolls;     // somebody is looking through it
    static int goes;                                  // where a spool is to go: show that slot
    const int to = s_v->put.step == PUT_GO ? s_v->put.slot : s_v->put.step ? goes : 0;
    if (to && to != goes && same_grid()) { lv_display_trigger_activity(NULL); show_slot(to - 1, LV_ANIM_ON); }
    goes = to;
    if (now != was || s_v->note[0]) lv_display_trigger_activity(NULL);
    was = now;
    bool same = same_grid();
    draw();
    if (moved >= 0 && same && !hands) show_slot(moved, LV_ANIM_ON);
}

static void on_settings(lv_event_t *e) { ((void (*)(void))lv_event_get_user_data(e))(); }

#define MACH_W 200
void shelf_ui_machine(const char *name, const char *state, uint32_t color)
{
    if (name) {
        put(s_m_name, name);
        put(s_m_state, state);
        lv_obj_set_style_text_color(s_m_state, lv_color_hex(color), 0);
    }
    if (lv_obj_has_flag(s_mach, LV_OBJ_FLAG_HIDDEN) == !name) return;
    show(s_mach, name != NULL);
    // The line about the network makes room for it.
    lv_obj_set_pos(s_net, name ? 270 : 424, 17);
    lv_obj_set_width(s_net, name ? 686 - MACH_W - 10 - 270 : 262);
    s_seen = UINT32_MAX;
}

void shelf_ui_build(lv_obj_t *scr, void (*settings)(void), void (*machine)(void))
{
    s_v = calloc(1, sizeof(*s_v));
    fonts();
    F_XL = lv_tiny_ttf_create_data_ex(mmk_roboto_medium, mmk_roboto_medium_len, 80, LV_FONT_KERNING_NONE, 32);
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    s_title = text(scr, 14, 14, 408, F_M, C_TEXT);
    s_net = text(scr, 424, 17, 262, F_S, C_DIM);
    button_at(scr, 698, 6, 92, 42, "Settings", C_TILE, on_settings, (intptr_t)settings);
    s_mach = button_at(scr, 690 - MACH_W, 6, MACH_W, 42, "", C_TILE, on_settings, (intptr_t)machine);
    s_m_name = text(s_mach, 10, 3, MACH_W - 20, F_S, C_DIM);
    s_m_state = text(s_mach, 10, 20, MACH_W - 20, F_S, C_TEXT);
    show(s_mach, false);
    s_put_bar = box(scr, 0, 0, 692, BAR, C_BG, 0);
    lv_obj_add_flag(s_put_bar, LV_OBJ_FLAG_CLICKABLE);
    s_put_text = text(s_put_bar, 14, 14, 570, F_M, C_TEXT);
    s_put_stop = button_at(s_put_bar, 598, 6, 86, 42, "Stop", C_LINE, on_put_stop, 0);
    show(s_put_bar, false);
    lv_obj_set_style_text_align(s_net, LV_TEXT_ALIGN_RIGHT, 0);
    s_grid = box(scr, 0, BAR, W, RACK_H, C_BG, 0);
    lv_obj_add_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_grid, LV_OBJ_FLAG_SCROLL_ELASTIC);
    lv_obj_set_scroll_dir(s_grid, LV_DIR_ALL);
    lv_obj_set_scrollbar_mode(s_grid, LV_SCROLLBAR_MODE_OFF);         // the map shows where
    lv_obj_add_event_cb(s_grid, on_scroll, LV_EVENT_SCROLL, NULL);
    s_map = box(scr, W - RACK_MAP_W, BAR, RACK_MAP_W, RACK_H, C_BG, 0);
    lv_obj_set_style_bg_opa(s_map, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_map, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_map, map_draw, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(s_map, on_map, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_map, on_map, LV_EVENT_PRESSING, NULL);
    show(s_map, false);
    s_big = text(scr, 0, 170, W, F_XL, C_TEXT);
    s_sub = text(scr, 0, 280, W, F_M, C_DIM);
    lv_obj_set_style_text_align(s_big, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(s_sub, LV_TEXT_ALIGN_CENTER, 0);
    make_pair(scr);
    make_card(lv_obj_get_screen(scr));                      // over the settings too: they open it
    s_kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(s_kb, W, 214);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    // Its symbols (backspace, OK, arrows) are not in Roboto.
    static lv_font_t *f;
    f = lv_tiny_ttf_create_data_ex(mmk_roboto_regular, mmk_roboto_regular_len, 24, LV_FONT_KERNING_NONE, 64);
    if (f) f->fallback = &lv_font_montserrat_24;
    lv_obj_set_style_text_font(s_kb, f ? f : &lv_font_montserrat_24, LV_PART_ITEMS);
    lv_obj_add_event_cb(s_kb, on_kb, LV_EVENT_ALL, NULL);
    show(s_kb, false);
    tick(NULL);
    lv_timer_create(tick, 100, NULL);
}

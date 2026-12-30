// NuVoxel Panel — the screens. Landscape 800x480, read from 1-2 m across a shop.
//
// Built on the Media Keypad's UI foundation (nuvoxel/MMKeypad firmware-idf/main/ui.c,
// Apache-2.0): its Roboto + Lucide fonts rendered with lv_tiny_ttf (the keypad's
// large-panel path), its design tokens (the indigo-to-blue ground, glass surfaces,
// the C_* palette, filled-button and round-dot styles) and its layout habits (one
// container per page, shown/hidden, labels updated in place). The type scale is the
// keypad's 14/16/24/32 extended upward for distance reading. Roboto's figures are
// tabular, so readouts do not jitter as digits change.
//
// The screen ideas (whole screen in the color of the bit to load, the bit cutting
// now with the next one under it, "machine stopped" with the reason) follow
// JourneyOnLabs/bitcue's screens; no bitcue code or assets are used.
//
// Threading: everything here runs on the LVGL task. An lv_timer reads a
// panel_model snapshot every 200 ms; nothing else touches LVGL.
#include "ui.h"
#include "panel_model.h"
#include "panel_id.h"
#include "machine_choice.h"
#include "main_screen.h"
#include "machine_view.h"
#include "fiq_report.h"
#include "panel_wifi.h"
#include "netcfg.h"
#include "ota.h"
#include "update.h"
#include "prefs.h"
#include "bsp.h"
#include "halo.h"
#include "gamepad.h"
#include "lp.h"
#include "usb_port.h"
#include "usb_printer.h"
#include "crash.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "nuvoxel_logo.h"
#include "fp_icons.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "fonts/mmk_roboto.h"
#include "fonts/mmk_lucide.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "esp_log.h"
#include "sdkconfig.h"
#if CONFIG_FILLA_PANEL_SHELF
#include "shelf_ui.h"
#endif
#if CONFIG_FILLA_PANEL_WIFI_SETUP
#include "relay.h"
#endif

#if !LV_USE_TINY_TTF
#error "FillaPanel's screens need CONFIG_LV_USE_TINY_TTF=y (see sdkconfig.defaults)"
#endif

// ── Design tokens (from the Media Keypad's design system) ────────────────────
#define C_BG_TOP     0x1F1B47   // ground gradient: deep indigo ...
#define C_BG_BOT     0x16395C   // ... to deep blue
#define C_TEXT       0xFFFFFF   // primary text
#define C_SUBTLE     0xC9CFDC   // secondary text
#define C_MUTED      0x8C95A8   // tertiary text, captions
#define C_ACCENT     0x5AC8FA   // interactive tint / homing
#define C_GREEN      0x3DDC97   // running / good
#define C_RED        0xFF5A5F   // alarm
#define C_WARN       0xFFC14D   // waiting for a person (hold, pause)
#define C_GLASS      0xFFFFFF   // surfaces are this at low opacity, never a gray
#define C_TRACK      0x3A4060   // progress track
#define C_FILL_WARN  0xC77A00   // filled amber button (white text clears 3:1 at this size)
#define C_LASER      0xFFB800   // laser warning amber (pm_consumable_color's laser color)
#define OPA_SURFACE        20   // ~8%  resting card
#define OPA_SURFACE_ACTIVE 46   // ~18% emphasized card
#define OPA_SURFACE_PRESS  64   // ~25% finger down

// Two sizes of one layout: 800x480 (4.3 inch), where X() and Y() change nothing, and
// 320x240 (cyd/, 2.8 inch), where every distance is 2/5 across and 1/2 down. L() picks
// between two values where the smaller screen needs its own.
#if CONFIG_FILLA_PANEL_SCREEN_320
#define L(big, small) (small)
#define X(v)    (((v) * 2 + 2) / 5)
#define Y(v)    ((v) / 2)
#else
#define L(big, small) (big)
#define X(v)    (v)
#define Y(v)    (v)
#endif
#define W_SCR   L(800, 320)
#define H_SCR   L(480, 240)
#define PAD     L(24, 10)
#define BAR_H   L(52, 28)       // status bar
#define TOP     (BAR_H + L(8, 3))     // first body row

// ── Type scale ──────────────────────────────────────────────────────────────
// The keypad's roles (caption 14/16, body 16, title 24, head 32) scaled for
// distance: nothing smaller than 18 px, readouts 32-48, headlines 56-96, and the
// bit to load at 200.
static const lv_font_t *T_CAPTION;   // 18 regular   captions (uppercase, muted)
static const lv_font_t *T_SMALL;     // 20 regular   status bar
static const lv_font_t *T_BODY;      // 24 regular   sentences
static const lv_font_t *T_TITLE;     // 32 medium    values, instructions
static const lv_font_t *T_READ;      // 48 medium    position readouts
static const lv_font_t *T_HEAD;      // 56 medium    headlines
static const lv_font_t *T_BIG;       // 96 medium    "Ready", percent
static const lv_font_t *T_BIT;       // 120 medium   the bit cutting now
static const lv_font_t *T_HERO;      // 200 medium   the bit to load
static const lv_font_t *I_SMALL;     // Lucide 22    status bar icons
static const lv_font_t *I_MID;       // Lucide 52    headline icons
static const lv_font_t *I_BIG;       // Lucide 112   disconnected

// Lucide glyphs (all in the keypad's embedded subset, tools/fonts/embed-lucide.sh).
#define G_PLUG   "\xEE\x8D\xBF"   // plug        USB link
#define G_WIFI   "\xEE\x86\xAE"   // wifi        TCP / Wi-Fi link
#define G_BELL   "\xEE\x88\xA4"   // bell-ring   alarm
#define G_PAUSE  "\xEE\x84\xAE"   // pause       hold
#define G_PLAY   "\xEE\x84\xBC"   // play        running
#define G_MOON   "\xEE\x84\x9E"   // moon        asleep
#define G_CHECK  "\xEE\x81\xAC"   // check       ready
#define G_INFO   "\xEE\x83\xB9"   // info

static const lv_font_t *ttf(const uint8_t *data, unsigned len, int px, size_t cache)
{
    lv_font_t *f = lv_tiny_ttf_create_data_ex(data, len, px, LV_FONT_KERNING_NONE, cache);
    return f ? f : LV_FONT_DEFAULT;
}

static void fonts_init(void)
{
    T_CAPTION = ttf(mmk_roboto_regular, mmk_roboto_regular_len, L(18, 11), 64);
    T_SMALL   = ttf(mmk_roboto_regular, mmk_roboto_regular_len, L(20, 12), 64);
    T_BODY    = ttf(mmk_roboto_regular, mmk_roboto_regular_len, L(24, 14), 96);
    T_TITLE   = ttf(mmk_roboto_medium,  mmk_roboto_medium_len,  L(32, 17), 96);
    T_READ    = ttf(mmk_roboto_medium,  mmk_roboto_medium_len,  L(48, 22), 32);
    T_HEAD    = ttf(mmk_roboto_medium,  mmk_roboto_medium_len,  L(56, 24), 64);
    T_BIG     = ttf(mmk_roboto_medium,  mmk_roboto_medium_len,  L(96, 42), 24);
    T_BIT     = ttf(mmk_roboto_medium,  mmk_roboto_medium_len, L(120, 54), 16);
    T_HERO    = ttf(mmk_roboto_medium,  mmk_roboto_medium_len, L(200, 88), 12);
    I_SMALL   = ttf(mmk_lucide, mmk_lucide_len, L(22, 15), 8);
    I_MID     = ttf(mmk_lucide, mmk_lucide_len, L(52, 26), 8);
    I_BIG     = ttf(mmk_lucide, mmk_lucide_len, L(112, 52), 4);
}

// ── Widgets (the keypad's idioms) ────────────────────────────────────────────
static lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

// The keypad's uiSurface(): white at low opacity, no border, rounded.
static void surface(lv_obj_t *o, int radius, bool active)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(C_GLASS), 0);
    lv_obj_set_style_bg_opa(o, active ? OPA_SURFACE_ACTIVE : OPA_SURFACE, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_radius(o, radius, 0);
}

static lv_obj_t *card(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = box(parent, x, y, w, h);
    surface(o, Y(20), false);
    return o;
}

static lv_obj_t *lbl(lv_obj_t *parent, const lv_font_t *f, uint32_t color, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}

// A filled round dot (the keypad's uiRoundStyle, filled): tool color swatches.
static lv_obj_t *dot(lv_obj_t *parent, int size)
{
    lv_obj_t *o = box(parent, 0, 0, size, size);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(o, lv_color_hex(C_GLASS), 0);
    lv_obj_set_style_border_opa(o, LV_OPA_50, 0);
    lv_obj_set_style_border_width(o, size >= 40 ? 3 : 2, 0);
    return o;
}

// One line, cut with "..." (DOTS alone keeps wrapping while the height is content-sized).
static void one_line(lv_obj_t *l, int w)
{
    lv_obj_set_width(l, w);
    lv_obj_set_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, 0)));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
}

static void set_text(lv_obj_t *l, const char *s)
{
    if (strcmp(lv_label_get_text(l), s)) lv_label_set_text(l, s);
}

static void set_vis(lv_obj_t *o, bool on)
{
    if (on) lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
}

static uint32_t hex3(uint8_t r, uint8_t g, uint8_t b) { return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b; }

// Black or white text on a fill, whichever reads (relative luminance, sRGB-ish).
static uint32_t text_on(uint32_t c)
{
    unsigned r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    return (r * 299 + g * 587 + b * 114) / 1000 > 150 ? 0x000000 : 0xFFFFFF;
}

static uint32_t item_color(pm_consumable_t kind, int id)
{
    uint8_t r, g, b;
    pm_consumable_color(kind, id, &r, &g, &b);
    return hex3(r, g, b);
}

static bool is_laser(pm_consumable_t kind, int id) { return pm_tool_kind(kind, id) == PM_TOOL_LASER; }

// The catalog's description, else what the adapter says the number is ("Laser module").
// A probe and an empty spindle are already named by pm_consumable_name().
static const char *item_desc(pm_consumable_t kind, int id, char *buf, int len)
{
    if (pm_consumable_desc(id, buf, len) && buf[0]) return buf;
    snprintf(buf, len, "%s", is_laser(kind, id) ? pm_tool_kind_label(PM_TOOL_LASER) : "");
    return buf;
}

// What to call a tool, big and small. A bit is its number ("T4") with its name under it;
// the laser and the probe are their name ("Laser", "Probe") with the number small ("T8888").
// Returns true for those, whose number matters less than what they are.
static bool tool_words(pm_consumable_t kind, int id, char *big, int bn, char *small, int sn)
{
    pm_tool_kind_t k = pm_tool_kind(kind, id);
    if (kind == PM_CONSUMABLE_TOOL && (k == PM_TOOL_LASER || k == PM_TOOL_PROBE) && id >= 0) {
        snprintf(big, bn, "%s", k == PM_TOOL_LASER ? "Laser" : "Probe");
        char d[64] = "";
        if (k == PM_TOOL_PROBE) pm_probe(d, sizeof(d));
        else pm_consumable_desc(id, d, sizeof(d));
        if (d[0] && strcmp(d, big) != 0) snprintf(small, sn, "T%d  \xC2\xB7  %s", id, d);
        else snprintf(small, sn, "T%d", id);
        return true;
    }
    pm_consumable_name(kind, id, big, bn);
    item_desc(kind, id, small, sn);
    return false;
}

// An A8 icon image (fp_icons.c), colored like a glyph.
static lv_obj_t *icon(lv_obj_t *parent, const lv_image_dsc_t *src, uint32_t color)
{
    lv_obj_t *i = lv_image_create(parent);
    lv_image_set_src(i, src);
    lv_obj_set_style_image_recolor(i, lv_color_hex(color), 0);
    lv_obj_set_style_image_recolor_opa(i, LV_OPA_COVER, 0);
    return i;
}

// ── A bit, drawn from its geometry ──────────────────────────────────────────
// Side view, tip down, to scale: a stub of shank with a chamfered end, the taper to
// the cutting diameter, the fluted length, then the end (square, ball, V or drill
// point). Round parts are shaded as lit cylinders: LVGL here has two-stop gradients,
// so each band is four gradient strips following a lighting curve (dark rim, bright
// highlight left of center, falling off to the right). Cones and balls, whose width
// changes, are shaded row by row. Flutes are helical grooves (their count sets the
// pitch), a corn bit is knurled, and the coating colors the cutting part.
typedef struct { pm_bit_geom_t g; uint32_t fg, bg; bool have; } bit_art_t;

typedef struct { int r, g, b; } rgb_t;

static const rgb_t M_SHANK  = { 178, 182, 190 };   // polished steel / carbide shank
static const rgb_t M_BLACK  = {  40,  40,  44 };   // the laser's nozzle
static rgb_t coat_rgb(uint8_t coat)
{
    switch (coat) {
    case PM_COAT_TIN:   return (rgb_t){ 214, 170,  62 };
    case PM_COAT_BLUE:  return (rgb_t){  64, 112, 205 };
    case PM_COAT_DLC:   return (rgb_t){  58,  54,  70 };
    case PM_COAT_ALTIN: return (rgb_t){ 96,  86, 112 };
    default:            return (rgb_t){ 150, 154, 162 };   // bare carbide
    }
}

static uint32_t rgb_hex(rgb_t c)
{
    c.r = LV_CLAMP(0, c.r, 255); c.g = LV_CLAMP(0, c.g, 255); c.b = LV_CLAMP(0, c.b, 255);
    return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | (uint32_t)c.b;
}

static rgb_t scale_rgb(rgb_t c, float k) { return (rgb_t){ (int)(c.r * k), (int)(c.g * k), (int)(c.b * k) }; }

// A cylinder's color at u (-1 left rim .. 1 right rim), lit from the upper left front.
static uint32_t lit(rgb_t base, float u)
{
    float n = sqrtf(LV_MAX(0.0f, 1.0f - u * u));
    float diff = LV_MAX(0.0f, -0.45f * u + 0.89f * n);
    float h = LV_MAX(0.0f, -0.25f * u + 0.97f * n);
    float spec = powf(h, 24.0f) * 0.55f;
    float k = 0.22f + 0.78f * diff;
    rgb_t c = { (int)(base.r * k + 255 * spec), (int)(base.g * k + 255 * spec), (int)(base.b * k + 255 * spec) };
    return rgb_hex(c);
}

static void grad_rect(lv_layer_t *l, int x1, int y1, int x2, int y2, uint32_t c1, uint32_t c2)
{
    if (x2 < x1 || y2 < y1) return;
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.bg_color = lv_color_hex(c1);
    d.bg_grad.dir = LV_GRAD_DIR_HOR;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = lv_color_hex(c1);
    d.bg_grad.stops[0].opa = LV_OPA_COVER;
    d.bg_grad.stops[0].frac = 0;
    d.bg_grad.stops[1].color = lv_color_hex(c2);
    d.bg_grad.stops[1].opa = LV_OPA_COVER;
    d.bg_grad.stops[1].frac = 255;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}

static void fill_rect(lv_layer_t *l, int x1, int y1, int x2, int y2, uint32_t c, lv_opa_t opa, int r)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(c);
    d.bg_opa = opa;
    d.radius = r;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(l, &d, &a);
}

static void fill_tri(lv_layer_t *l, int ax, int ay, int bx, int by, int cx, int cy, uint32_t c, lv_opa_t opa)
{
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = lv_color_hex(c);
    d.opa = opa;
    d.p[0].x = ax; d.p[0].y = ay;
    d.p[1].x = bx; d.p[1].y = by;
    d.p[2].x = cx; d.p[2].y = cy;
    lv_draw_triangle(l, &d);
}

static void line(lv_layer_t *l, int x1, int y1, int x2, int y2, int w, uint32_t c, lv_opa_t opa)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(c);
    d.opa = opa;
    d.width = w;
    d.p1.x = x1; d.p1.y = y1;
    d.p2.x = x2; d.p2.y = y2;
    lv_draw_line(l, &d);
}

// The lighting curve's knots across a cylinder: four strips between them.
static const float KNOT[5] = { -1.0f, -0.38f, 0.15f, 0.7f, 1.0f };

// One row band of a lit cylinder of half-width r about cx, from y1 to y2.
static void shade_rows(lv_layer_t *l, int cx, int y1, int y2, float r, rgb_t base)
{
    if (r < 0.5f) { fill_rect(l, cx, y1, cx, y2, lit(base, -0.3f), LV_OPA_COVER, 0); return; }
    for (int k = 0; k < 4; k++) {
        int xa = cx + (int)lroundf(KNOT[k] * r), xb = cx + (int)lroundf(KNOT[k + 1] * r) - (k < 3 ? 1 : 0);
        grad_rect(l, xa, y1, xb, y2, lit(base, KNOT[k]), lit(base, KNOT[k + 1]));
    }
}

// A body of revolution whose half-width goes from rt (at y1) to rb (at y2) linearly.
static void shade_cone(lv_layer_t *l, int cx, int y1, int y2, float rt, float rb, rgb_t base)
{
    if (y2 < y1) return;
    if (fabsf(rt - rb) < 0.5f) { shade_rows(l, cx, y1, y2, rt, base); return; }
    for (int y = y1; y <= y2; y++) {
        float t = y2 > y1 ? (float)(y - y1) / (float)(y2 - y1) : 0;
        shade_rows(l, cx, y, y, rt + (rb - rt) * t, base);
    }
}

// The laser module, front view, after the Makera 5 W module: a black body under a
// yellow warning label, the black nozzle below and the air fitting on its right.
static void draw_laser(lv_layer_t *l, const lv_area_t *box)
{
    const int W = lv_area_get_width(box), H = lv_area_get_height(box);
    int nozzle_h = H / 7;
    int bw = LV_MIN(W * 92 / 100, (int)((H - nozzle_h) * 0.78f)), bh = (int)(bw / 0.78f);
    int x0 = box->x1 + (W - bw) / 2, y0 = box->y1 + (H - bh - nozzle_h) / 2;
    const int cx = x0 + bw / 2;
    bool detail = bh >= 60;

    // Nozzle and fitting first, the body over their tops.
    int nt = y0 + bh - 2, nb = nt + nozzle_h;
    shade_cone(l, cx, nt, nb, bw * 0.16f, bw * 0.10f, M_BLACK);
    if (detail) {
        int fy = nt + nozzle_h / 4, fh = LV_MAX(nozzle_h / 3, 3);
        int fx = cx + (int)(bw * 0.16f) + 2;
        grad_rect(l, fx, fy, fx + bw / 10, fy + fh, 0xE6E8EC, 0x8A8E96);        // hex nut
        grad_rect(l, fx + bw / 10 + 1, fy + fh / 4, fx + bw / 10 + bw / 8, fy + fh - fh / 4, 0xD8DADF, 0x7E828A);
        fill_rect(l, cx - 1, nb - 1, cx + 1, nb + 1, 0x3B6CFF, LV_OPA_COVER, LV_RADIUS_CIRCLE);
    }
    // Body.
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_MAX(bw * 6 / 100, 2);
    d.bg_opa = LV_OPA_COVER;
    d.bg_grad.dir = LV_GRAD_DIR_VER;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0].color = lv_color_hex(0x2E2E31); d.bg_grad.stops[0].opa = LV_OPA_COVER; d.bg_grad.stops[0].frac = 0;
    d.bg_grad.stops[1].color = lv_color_hex(0x121214); d.bg_grad.stops[1].opa = LV_OPA_COVER; d.bg_grad.stops[1].frac = 255;
    lv_area_t body = { x0, y0, x0 + bw - 1, y0 + bh - 1 };
    // A dark rim and a light hairline outside it, so the module reads on any card,
    // the amber "laser in use" one included.
    if (detail) {
        lv_draw_rect_dsc_t o;
        lv_draw_rect_dsc_init(&o);
        o.radius = d.radius + 2;
        o.bg_opa = LV_OPA_TRANSP;
        o.border_color = lv_color_hex(0xF4F4F2);
        o.border_opa = LV_OPA_60;
        o.border_width = 1;
        lv_area_t ring = { x0 - 2, y0 - 2, x0 + bw + 1, y0 + bh + 1 };
        lv_draw_rect(l, &o, &ring);
    }
    lv_draw_rect(l, &d, &body);
    // The yellow label.
    int m = LV_MAX(bw * 10 / 100, 2);
    int lx1 = x0 + m, lx2 = x0 + bw - 1 - m, ly1 = y0 + m, ly2 = y0 + bh - 1 - m;
    const uint32_t Y = 0xF3E31C, INK = 0x3A3A36, RED = 0xD93A3A;
    fill_rect(l, lx1, ly1, lx2, ly2, Y, LV_OPA_COVER, 1);
    if (!detail) return;
    const int lw = lx2 - lx1, lh = ly2 - ly1;
    #define LY(f) (ly1 + (int)(lh * (f)))
    #define BAR(f, wf, hf) fill_rect(l, cx - (int)(lw * (wf)) / 2, LY(f), cx + (int)(lw * (wf)) / 2, LY(f) + LV_MAX((int)(lh * (hf)), 1), INK, LV_OPA_COVER, 1)
    BAR(0.04f, 0.62f, 0.035f);           // WAVELENGTH
    BAR(0.10f, 0.66f, 0.035f);           // PEAK POWER
    BAR(0.16f, 0.58f, 0.018f);           // the standards, small
    BAR(0.20f, 0.52f, 0.018f);
    // Four panels: laser triangle, DANGER class 4, two prohibitions.
    int py1 = LY(0.25f), py2 = LY(0.42f), pw = lw / 4;
    line(l, lx1, py1, lx2, py1, 1, INK, LV_OPA_70);
    line(l, lx1, py2, lx2, py2, 1, INK, LV_OPA_70);
    for (int i = 0; i < 4; i++) {
        int px1 = lx1 + i * pw + 1, px2 = lx1 + (i + 1) * pw - 1, pcx = (px1 + px2) / 2, pcy = (py1 + py2) / 2;
        int ph = py2 - py1, rr = LV_MIN(px2 - px1, ph) * 38 / 100;
        fill_rect(l, px1, py1 + 1, px2, py2 - 1, 0xF4F4F2, LV_OPA_COVER, 0);
        if (i == 0) {
            fill_tri(l, pcx, pcy - rr, pcx - rr, pcy + rr * 8 / 10, pcx + rr, pcy + rr * 8 / 10, INK, LV_OPA_COVER);
            int ir = rr * 7 / 10;
            fill_tri(l, pcx, pcy - ir + 1, pcx - ir, pcy + ir * 8 / 10, pcx + ir, pcy + ir * 8 / 10, Y, LV_OPA_COVER);
            fill_rect(l, pcx - 1, pcy, pcx + 1, pcy + 2, INK, LV_OPA_COVER, LV_RADIUS_CIRCLE);
        } else if (i == 1) {
            fill_rect(l, px1, py1 + 1, px2, py1 + ph / 4, RED, LV_OPA_COVER, 0);
            fill_rect(l, pcx - pw / 4, py1 + ph * 45 / 100, pcx + pw / 4, py1 + ph * 55 / 100, INK, LV_OPA_COVER, 0);
            fill_rect(l, pcx - 1, py1 + ph * 65 / 100, pcx + 1, py1 + ph * 85 / 100, INK, LV_OPA_COVER, 0);
        } else {
            fill_rect(l, pcx - rr, pcy - rr, pcx + rr, pcy + rr, RED, LV_OPA_COVER, LV_RADIUS_CIRCLE);
            int ir = rr - LV_MAX(rr / 4, 1);
            fill_rect(l, pcx - ir, pcy - ir, pcx + ir, pcy + ir, 0xF4F4F2, LV_OPA_COVER, LV_RADIUS_CIRCLE);
            fill_rect(l, pcx - ir / 2, pcy - 1, pcx + ir / 2, pcy + 1, INK, LV_OPA_80, 0);
            line(l, pcx - ir * 7 / 10, pcy - ir * 7 / 10, pcx + ir * 7 / 10, pcy + ir * 7 / 10, LV_MAX(rr / 4, 1), RED, LV_OPA_COVER);
        }
    }
    BAR(0.49f, 0.84f, 0.028f);           // AVOID EYE OR SKIN EXPOSURE
    BAR(0.55f, 0.84f, 0.028f);
    line(l, lx1, LY(0.62f), lx2, LY(0.62f), 1, INK, LV_OPA_70);
    BAR(0.67f, 0.74f, 0.038f);           // AVOID EXPOSURE - LASER
    BAR(0.74f, 0.66f, 0.038f);           // RADIATION IS EMITTED
    fill_rect(l, lx1 + lw / 10, LY(0.81f), cx - lw / 12, LY(0.81f) + LV_MAX((int)(lh * 0.038f), 1), INK, LV_OPA_COVER, 1);
    fill_rect(l, cx + lw / 12, LY(0.81f), lx2 - lw / 10, LY(0.81f) + LV_MAX((int)(lh * 0.038f), 1), INK, LV_OPA_COVER, 1);
    int ay = LY(0.86f), ah = LV_MAX(lh / 12, 4);                              // the arrow to the aperture
    fill_rect(l, cx - 1, ay, cx + 1, ay + ah / 2, INK, LV_OPA_COVER, 0);
    fill_tri(l, cx - ah / 3, ay + ah / 2, cx + ah / 3, ay + ah / 2, cx, ay + ah, INK, LV_OPA_COVER);
    #undef BAR
    #undef LY
}

// The probes, after Spinnvill's library models: a stack of round parts, top down.
typedef struct { float h, d_top, d_bot; rgb_t c; } rev_t;

static const rgb_t P_RUBY = { 190, 24, 60 };

static void draw_probe(lv_layer_t *l, const lv_area_t *box, uint8_t style)
{
    // Wired probe, after the real one: the steel shank pin through a flange into a glossy
    // black clamp block (a slot window on its face, a hump with two screws where the coiled
    // cable leaves), then the long steel nose, its chamfer and the gold spring pin.
    static const rev_t wired[] = {
        { 10.0f, 3.175f, 3.175f, { 186, 190, 198 } },   // shank pin
        { 1.0f,  4.6f,   4.6f,   { 170, 176, 186 } },   // flange ring
        { 13.0f, 10.0f,  10.0f,  { 30, 31, 35 } },      // clamp block
        { 17.0f, 6.0f,   6.0f,   { 176, 180, 188 } },   // nose
        { 1.5f,  6.0f,   3.4f,   { 176, 180, 188 } },
        { 0.6f,  2.0f,   2.0f,   { 214, 168, 70 } },    // gold pin's collar
        { 2.4f,  1.4f,   1.4f,   { 214, 168, 70 } },    // gold spring pin
    };
    static const rev_t touch[] = {
        { 8.5f,  3.175f, 3.175f, { 160, 166, 176 } },   // shank
        { 2.0f,  2.5f,   2.5f,   { 160, 166, 176 } },
        { 0.4f,  10.4f,  10.4f,  { 160, 166, 176 } },
        { 0.6f,  16.5f,  17.7f,  { 186, 190, 198 } },   // body, chamfered both ends
        { 20.0f, 17.7f,  17.7f,  { 186, 190, 198 } },
        { 0.9f,  17.7f,  15.9f,  { 186, 190, 198 } },
        { 1.8f,  4.6f,   4.6f,   { 160, 166, 176 } },   // stylus mount
        { 3.0f,  3.0f,   3.0f,   { 160, 166, 176 } },
        { 2.0f,  3.0f,   1.0f,   { 160, 166, 176 } },
        { 5.4f,  1.0f,   1.0f,   { 160, 166, 176 } },   // stylus, the ball below it
    };
    // The rod: a plain 1/8" pin through a black molded T-block whose cable leaves its side.
    static const rev_t rod[] = {
        { 0.4f,  2.6f,   3.175f, { 186, 190, 198 } },   // chamfer
        { 42.2f, 3.175f, 3.175f, { 186, 190, 198 } },   // the pin, the block drawn over it
        { 0.4f,  3.175f, 2.6f,   { 186, 190, 198 } },
    };
    const rev_t *parts = style == PM_PROBE_WIRED ? wired : style == PM_PROBE_ROD ? rod : touch;
    int n = style == PM_PROBE_WIRED ? 7 : style == PM_PROBE_ROD ? 3 : 10;
    float len = 0, wide = 0;
    for (int i = 0; i < n; i++) { len += parts[i].h; wide = LV_MAX(wide, LV_MAX(parts[i].d_top, parts[i].d_bot)); }
    float tail = style == PM_PROBE_3D ? 2.0f : 0.0f;                                    // the ruby ball
    if (style == PM_PROBE_ROD) wide = 8.0f;                                             // the T-block
    float room_w = style == PM_PROBE_3D ? wide : wide * 1.7f;                           // the cables go off to the right
    const int W = lv_area_get_width(box), H = lv_area_get_height(box);
    float k = LV_MIN(W * 0.94f / room_w, H / (len + tail));
    int cx = box->x1 + (style == PM_PROBE_3D ? W / 2 : (int)(W / 2 - wide * k * 0.3f));
    float y = box->y1 + (H - (len + tail) * k) * 0.5f;
    float ybody = 0, body_h = 0;
    for (int i = 0; i < n; i++) {
        const rev_t *r = &parts[i];
        int y1 = (int)y, y2 = (int)(y + r->h * k);
        shade_cone(l, cx, y1, LV_MAX(y2 - 1, y1), LV_MAX(r->d_top * k * 0.5f, 0.6f), LV_MAX(r->d_bot * k * 0.5f, 0.6f), r->c);
        if ((r->h >= 13.0f && r->d_top >= 9.0f) && !body_h) { ybody = y; body_h = r->h * k; }
        y += r->h * k;
    }
    float bw = 0;
    for (int i = 0; i < n; i++) bw = LV_MAX(bw, parts[i].d_top);
    if (style == PM_PROBE_3D) {
        // After the probe itself: the green LED ring a little below the middle, the USB-C
        // port in the upper half, a set screw by the top edge, the ruby ball on the stylus.
        float br = 17.7f * k * 0.5f;
        int gy = (int)(ybody + body_h * 0.47f), gh = LV_MAX((int)(0.8f * k), 2);
        shade_rows(l, cx, gy, gy + gh, br - LV_MAX(0.3f * k, 1.0f), (rgb_t){ 90, 200, 110 });   // the LED ring, green
        int pw = (int)(8.6f * k * 0.5f), ph = LV_MAX((int)(3.0f * k * 0.5f), 2), py = (int)(ybody + body_h * 0.22f);
        fill_rect(l, cx - pw, py - ph, cx + pw, py + ph, 0x16171A, LV_OPA_COVER, ph);
        if (ph >= 3) fill_rect(l, cx - pw * 6 / 10, py - 1, cx + pw * 6 / 10, py + 1, 0x9A9EA6, LV_OPA_COVER, 1);
        int sr = LV_MAX((int)(0.9f * k), 1), sy = (int)(ybody + body_h * 0.07f) + sr;
        fill_rect(l, cx + (int)(br * 0.55f) - sr, sy - sr, cx + (int)(br * 0.55f) + sr, sy + sr, 0x141416, LV_OPA_COVER, LV_RADIUS_CIRCLE);
        float rr = LV_MAX(1.0f * k, 1.5f);
        int by = (int)(y + rr) - 1;
        for (int yy = (int)(by - rr); yy <= (int)(by + rr); yy++) {
            float dy = (float)(yy - by);
            shade_rows(l, cx, yy, yy, sqrtf(LV_MAX(0.0f, rr * rr - dy * dy)), P_RUBY);
        }
        fill_rect(l, cx - (int)(rr * 0.5f), by - (int)(rr * 0.55f), cx - (int)(rr * 0.5f) + LV_MAX((int)(rr * 0.35f), 1),
                  by - (int)(rr * 0.55f) + LV_MAX((int)(rr * 0.35f), 1), 0xFFE6EC, LV_OPA_80, LV_RADIUS_CIRCLE);
    } else if (style == PM_PROBE_ROD) {
        // The T-block over the pin, 12 to 26 mm down, its stem and cable off the right side.
        int top = (int)(box->y1 + (H - (len + tail) * k) * 0.5f);
        int by1 = top + (int)(12.0f * k), by2 = top + (int)(26.0f * k);
        float hw = 3.5f * k;
        shade_rows(l, cx, by1, by2, hw, (rgb_t){ 40, 42, 46 });
        int sy1 = by1 + (int)(4.5f * k), sy2 = by1 + (int)(9.5f * k), sx = cx + (int)hw;
        fill_rect(l, sx - 1, sy1, sx + (int)(3.0f * k), sy2, 0x2C2E32, LV_OPA_COVER, LV_MAX((int)(0.8f * k), 1));
        int cw = LV_MAX((int)(3.0f * k), 2), cyy = (sy1 + sy2) / 2;
        int ex = sx + (int)(3.0f * k), mx = LV_MIN(ex + (int)(4.0f * k), box->x2 - cw);
        line(l, ex, cyy, mx, cyy - (int)(2.0f * k), cw, 0x121214, LV_OPA_COVER);
        line(l, mx, cyy - (int)(2.0f * k), box->x2 - cw / 2, box->y1 + 2, cw, 0x121214, LV_OPA_COVER);
        if (k > 2.0f) line(l, mx - 1, cyy - (int)(2.0f * k) - cw / 3, box->x2 - cw / 2 - cw / 3, box->y1 + 2, 1, 0x5A5C62, LV_OPA_70);
    } else {
        // The block's hump on the right: out 4 mm over its top 7 mm, a slanted underside.
        float br = 5.0f * k;
        int bx = cx + (int)br, by = (int)ybody, ho = (int)(4.0f * k);
        // A light hairline round the black block and hump, so they read on a dark screen.
        {
            lv_draw_rect_dsc_t o;
            lv_draw_rect_dsc_init(&o);
            o.bg_opa = LV_OPA_TRANSP;
            o.border_color = lv_color_hex(0xC8CCD4);
            o.border_opa = LV_OPA_50;
            o.border_width = 1;
            o.radius = 1;
            lv_area_t ba = { cx - (int)br - 1, by - 1, bx + 1, by + (int)body_h };
            lv_draw_rect(l, &o, &ba);
            lv_area_t ha = { bx - 1, by - 1, bx + ho + 1, by + (int)(5.0f * k) + 1 };
            lv_draw_rect(l, &o, &ha);
            line(l, bx + ho, by + (int)(5.0f * k) + 1, bx, by + (int)(9.0f * k) + 1, 1, 0xC8CCD4, LV_OPA_50);
        }
        fill_rect(l, bx - 1, by, bx + ho, by + (int)(5.0f * k), 0x1E1F23, LV_OPA_COVER, LV_MAX((int)(0.6f * k), 1));
        fill_tri(l, bx - 1, by + (int)(5.0f * k), bx + ho, by + (int)(5.0f * k), bx - 1, by + (int)(9.0f * k), 0x1E1F23, LV_OPA_COVER);
        line(l, bx, by + 1, bx + ho - 1, by + 1, 1, 0x6A6C72, LV_OPA_60);                              // its glossy top edge
        int sr = LV_MAX((int)(0.6f * k), 1);
        for (int i = 0; i < 2; i++) {                                                                // two screws
            int sx = bx + ho / 2, sy = by + (int)((1.6f + i * 2.4f) * k);
            fill_rect(l, sx - sr, sy - sr, sx + sr, sy + sr, 0x5A5D64, LV_OPA_COVER, LV_RADIUS_CIRCLE);
        }
        // The slot window on the block's face, the steel inside showing.
        int ww = LV_MAX((int)(1.2f * k), 1), wy1 = by + (int)(3.0f * k), wy2 = by + (int)(9.5f * k);
        fill_rect(l, cx - ww, wy1, cx + ww, wy2, 0x9EA2AA, LV_OPA_COVER, ww);
        if (k > 2.0f) fill_rect(l, cx - ww, wy1, cx - ww / 3, wy2, 0x5C6068, LV_OPA_80, ww);
        // The coiled cable, out of the hump's side and up and away.
        int x0 = bx + ho, y0 = by + (int)(2.5f * k), x1 = box->x2 - 2, y1 = box->y1 + 2;
        int w = LV_MAX((int)(2.2f * k), 2);
        line(l, x0, y0, x1, y1, w, 0x0E0E10, LV_OPA_COVER);
        float dx = (float)(x1 - x0), dy = (float)(y1 - y0), L = LV_MAX(sqrtf(dx * dx + dy * dy), 1.0f);
        float step = LV_MAX(1.6f * k, 3.0f), ux = dx / L, uy = dy / L, half = LV_MAX(1.8f * k, 2.0f);
        for (float t = step * 0.5f; t < L; t += step) {
            int px = x0 + (int)(ux * t), py = y0 + (int)(uy * t);
            line(l, px - (int)(uy * half) - (int)(ux * half * 0.5f), py + (int)(ux * half) - (int)(uy * half * 0.5f),
                    px + (int)(uy * half) + (int)(ux * half * 0.5f), py - (int)(ux * half) + (int)(uy * half * 0.5f),
                    LV_MAX(w / 2, 1), 0x24262A, LV_OPA_COVER);
            if (k > 2.0f)
                line(l, px - (int)(uy * half * 0.6f), py + (int)(ux * half * 0.6f), px, py, 1, 0x6A6D74, LV_OPA_70);
        }
    }
    (void)bw;
}

static void bit_art_draw(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_current_target(e);
    const bit_art_t *a = lv_obj_get_user_data(o);
    if (!a || !a->have) return;
    lv_layer_t *l = lv_event_get_layer(e);
    lv_area_t box;
    lv_obj_get_content_coords(o, &box);
    const pm_bit_geom_t *g = &a->g;
    if (g->shape == PM_SHAPE_LASER) { draw_laser(l, &box); return; }
    if (g->shape == PM_SHAPE_PROBE) { draw_probe(l, &box, g->probe); return; }
    const int W = lv_area_get_width(&box), H = lv_area_get_height(&box);

    float dia = g->diameter_mm;
    float shank = g->shank_mm > 0 ? g->shank_mm : 3.175f;
    if (g->shape == PM_SHAPE_VBIT && dia > shank) shank = dia;
    float tip_deg = g->tip_deg > 0 && g->tip_deg < 170 ? g->tip_deg
                  : g->shape == PM_SHAPE_DRILL ? 118.0f : 60.0f;
    float half_tan = tanf(tip_deg * 0.5f * (float)M_PI / 180.0f);
    // Lengths along the bit, in millimeters.
    float taper = 0, flute = 0, point = 0, top_w = shank, cut_w = dia;
    if (g->shape == PM_SHAPE_VBIT) {
        float tip = g->tip_mm > 0 ? g->tip_mm : dia < shank ? dia : 0;
        float wide = dia > tip * 1.5f && dia < shank ? shank : LV_MAX(dia, shank);
        point = (wide - tip) * 0.5f / half_tan;
        top_w = wide;
        cut_w = tip;
    } else {
        if (dia < shank - 0.2f) taper = (shank - dia) * 0.5f / tanf(20.0f * (float)M_PI / 180.0f);
        flute = g->flute_mm > 0 ? g->flute_mm : LV_MAX(dia * 3.0f, 2.0f);
        if (g->shape == PM_SHAPE_DRILL) point = dia * 0.5f / half_tan;
        if (g->shape == PM_SHAPE_BALL) flute = LV_MAX(flute, dia * 0.5f);
    }
    float body = taper + flute + point;
    float stub = LV_MIN(LV_MAX(body * 0.8f, 6.0f), 14.0f);
    float len = stub + body;
    float scale = LV_MIN(W * 0.92f / LV_MAX(shank, LV_MAX(dia, top_w)), H / len);
    const int cx = box.x1 + W / 2;
    int y = box.y1 + (int)((H - len * scale) * 0.5f);
    const rgb_t cut = coat_rgb(g->coating);

    // Shank, its top edge chamfered.
    float sr = LV_MAX(shank * scale * 0.5f, 2.0f);
    int ch = LV_MAX((int)(sr * 0.25f), 1);
    int y2 = y + (int)(stub * scale);
    shade_cone(l, cx, y, y + ch, sr - ch, sr, M_SHANK);
    shade_rows(l, cx, y + ch + 1, y2, sr, M_SHANK);
    y = y2 + 1;
    float cr = LV_MAX(dia * scale * 0.5f, 1.0f);
    if (taper > 0) {
        y2 = y + (int)(taper * scale);
        shade_cone(l, cx, y, y2, sr, cr, cut);
        y = y2 + 1;
    }
    if (g->shape == PM_SHAPE_VBIT) {
        float tr = LV_MAX(top_w * scale * 0.5f, 2.0f), br = LV_MAX(cut_w * scale * 0.5f, 0.5f);
        y2 = y + (int)(point * scale);
        shade_cone(l, cx, y, y2, tr, br, cut);
        // The flute face: one flat ground into the cone, in shadow.
        fill_tri(l, cx, y, cx + (int)tr, y, cx + (int)br, y2, rgb_hex(scale_rgb(cut, 0.35f)), LV_OPA_60);
        line(l, cx, y, cx + (int)br, y2, 1, lit(cut, -0.4f), LV_OPA_80);
        return;
    }
    // The cutting body.
    int fy1 = y, fy2 = y + (int)(flute * scale);
    int ball = g->shape == PM_SHAPE_BALL ? (int)cr : 0;
    shade_rows(l, cx, fy1, fy2 - ball, cr, cut);
    for (int yy = fy2 - ball + 1; ball && yy <= fy2; yy++) {
        float dy = (float)(yy - (fy2 - ball));
        shade_rows(l, cx, yy, yy, sqrtf(LV_MAX(0.0f, cr * cr - dy * dy)), cut);
    }
    int cw = (int)(cr * 2);
    int end = fy2 - ball;
    uint32_t groove = rgb_hex(scale_rgb(cut, 0.28f));
    if (g->corn && cw >= 5) {
        // Knurled: diamonds both ways.
        int step = LV_MAX(cw / 3, 3);
        for (int sy = fy1 - cw; sy < end; sy += step) {
            int ya = LV_MAX(sy, fy1), yb = LV_MIN(sy + cw, end);
            if (yb <= ya) continue;
            line(l, cx - (int)cr + (ya - sy), ya, cx - (int)cr + (yb - sy), yb, 1, groove, LV_OPA_80);
            line(l, cx + (int)cr - (ya - sy), ya, cx + (int)cr - (yb - sy), yb, 1, groove, LV_OPA_80);
        }
    } else if (cw >= 5) {
        // Helical flutes, traced row by row: at height y a flute's groove sits at angle
        // phi = 2*pi*(y - top)/pitch (+ 2*pi*k/flutes); where it faces us (cos > 0) it
        // shows at x = r*sin(phi). Each groove is shaded as the body is, darker, with a
        // bright cutting edge on its leading side. A 45 degree helix: pitch = pi*D.
        int nf = g->flutes ? g->flutes : 2;
        float pitch = (float)M_PI * cr * 2.0f;
        float gw = nf == 1 ? 0.8f * (float)M_PI : (2.0f * (float)M_PI / nf) * 0.42f;   // groove, radians
        rgb_t dark = scale_rgb(cut, 0.45f);
        for (int yy = fy1; yy <= end; yy++) {
            float phi0 = 2.0f * (float)M_PI * (float)(yy - fy1) / pitch;
            for (int k = 0; k < nf; k++) {
                float c = phi0 + 2.0f * (float)M_PI * k / nf;
                c = fmodf(c + (float)M_PI, 2.0f * (float)M_PI) - (float)M_PI;      // -pi..pi
                float lo = LV_MAX(c - gw * 0.5f, -(float)M_PI * 0.5f), hi = LV_MIN(c + gw * 0.5f, (float)M_PI * 0.5f);
                if (hi <= lo) continue;
                float ua = sinf(lo), ub = sinf(hi);
                int xa = cx + (int)lroundf(ua * cr), xb = cx + (int)lroundf(ub * cr);
                if (xb > xa) grad_rect(l, xa, yy, xb, yy, lit(dark, ua), lit(dark, ub));
                // The cutting edge: the groove's leading side, where it is still in view.
                if (c + gw * 0.5f <= (float)M_PI * 0.5f) {
                    int ex = cx + (int)lroundf(sinf(c + gw * 0.5f) * cr);
                    fill_rect(l, ex, yy, LV_MIN(ex + 1, cx + (int)cr), yy, lit(scale_rgb(cut, 1.25f), ub), LV_OPA_COVER, 0);
                }
            }
        }
    }
    if (g->shape == PM_SHAPE_DRILL) {
        int py = fy2 + (int)(point * scale);
        shade_cone(l, cx, fy2, py, cr, 0.5f, cut);
        line(l, cx, fy2, cx, py, 1, rgb_hex(scale_rgb(cut, 0.4f)), LV_OPA_60);
    } else if (g->shape == PM_SHAPE_FLAT) {
        line(l, cx - (int)cr, fy2, cx + (int)cr, fy2, 1, rgb_hex(scale_rgb(cut, 0.3f)), LV_OPA_COVER);
    }
}

static lv_obj_t *bit_art(lv_obj_t *parent, bit_art_t *a)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(o, a);
    lv_obj_add_event_cb(o, bit_art_draw, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}

// Shows tool `id`'s drawing in fg on a bg card; hides it when its geometry is unknown.
// Returns whether it shows.
static bool bit_art_set(lv_obj_t *o, bit_art_t *a, int id, uint32_t fg, uint32_t bg)
{
    pm_bit_geom_t g = {0};
    bool have;
    pm_tool_kind_t tk = pm_tool_kind(PM_CONSUMABLE_TOOL, id);
    if (tk == PM_TOOL_LASER) { g.shape = PM_SHAPE_LASER; have = true; }
    else if (tk == PM_TOOL_PROBE) { g.shape = PM_SHAPE_PROBE; g.probe = pm_probe(NULL, 0); have = g.probe != PM_PROBE_UNKNOWN; }
    else have = pm_bit_geom(id, &g);
    if (have != a->have || (have && (memcmp(&g, &a->g, sizeof(g)) || fg != a->fg || bg != a->bg))) {
        a->have = have;
        if (have) a->g = g;
        a->fg = fg;
        a->bg = bg;
        lv_obj_invalidate(o);
    }
    lv_obj_set_flag(o, LV_OBJ_FLAG_HIDDEN, !have);
    return have;
}

// ── Formatting ──────────────────────────────────────────────────────────────
static const char *fmt_int(uint32_t v, char *buf, int len)   // 18820 -> "18,820"
{
    char raw[16];
    int n = snprintf(raw, sizeof(raw), "%lu", (unsigned long)v), o = 0;
    for (int i = 0; i < n && o < len - 1; i++) {
        if (i && (n - i) % 3 == 0 && o < len - 2) buf[o++] = ',';
        buf[o++] = raw[i];
    }
    buf[o] = 0;
    return buf;
}

static const char *fmt_dur(uint32_t s, char *buf, int len)   // 6120 -> "1:42:00", 365 -> "6:05"
{
    if (s >= 3600) snprintf(buf, len, "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
                            (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    else snprintf(buf, len, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
    return buf;
}

static const char *job_name(const panel_model_t *m)
{
    static char title[64];
    if (pm_job_title(m->job_path, title, sizeof(title))) return title;   // as the app calls it
    if (!m->job_path[0]) return "Job started elsewhere";
    const char *s = strrchr(m->job_path, '/');
    return s ? s + 1 : m->job_path;
}

// ── State ───────────────────────────────────────────────────────────────────
typedef enum { SCR_CONN = 0, SCR_IDLE, SCR_RUN, SCR_CHANGE, SCR_ALARM, SCR_LINKED, SCR_SETUP, SCR_SHELF, SCR_N } scr_t;

static const machine_adapter_t *s_adapter;
static lv_obj_t *s_root;
static lv_obj_t *s_scr[SCR_N];
static scr_t     s_cur_scr = SCR_N;
static uint32_t  s_seen_version = UINT32_MAX;

// status bar
static lv_obj_t *s_sb, *s_sb_dot, *s_sb_state, *s_sb_idbox, *s_sb_name, *s_sb_id, *s_sb_right;
static lv_obj_t *s_sb_demo, *s_sb_app_i, *s_sb_app, *s_sb_link_i, *s_sb_link;
static lv_obj_t *s_sb_armed, *s_sb_gp_i, *s_sb_gp;   // the Bluetooth gamepad

// boot splash
static lv_obj_t *s_sp;
static uint32_t  s_sp_t0;

// firmware update / restart overlay
static lv_obj_t *s_ov, *s_ov_logo, *s_ov_icon, *s_ov_head, *s_ov_sub, *s_ov_bar;

// settings (long-press the status bar)
static lv_obj_t *s_set, *s_set_ssid, *s_set_pass, *s_set_msg, *s_set_kb, *s_set_pair;

// connection screen
static lv_obj_t *s_cn_icon, *s_cn_head, *s_cn_sub, *s_cn_net, *s_cn_pick;

// idle screen
static lv_obj_t *s_id_icon, *s_id_head, *s_id_sub, *s_id_tool_dot, *s_id_tool, *s_id_tool_desc, *s_id_conn;
static lv_obj_t *s_id_tool_card, *s_id_tool_cap, *s_id_tool_zap;
static lv_obj_t *s_id_pos_cap, *s_id_pos[3];

// running screen
static lv_obj_t *s_rn_card, *s_rn_cap, *s_rn_bit, *s_rn_desc, *s_rn_zap, *s_rn_next_card, *s_rn_quiet;
static lv_obj_t *s_rn_art, *s_id_art;          // the bit, drawn (bit_art)
static bit_art_t s_rn_art_d, s_id_art_d;
#define ART_RN_W X(64)                            // the drawing's column in the run card
#define ART_ID_W X(56)                            // and in the idle tool card
static lv_obj_t *s_rn_row_cap[3];
static lv_obj_t *s_rn_strip_cap[5];
static lv_obj_t *s_rn_next_cap, *s_rn_next_dot, *s_rn_next, *s_rn_next_at, *s_rn_next_msg;
static lv_obj_t *s_rn_job, *s_rn_pct, *s_rn_bar;
static lv_obj_t *s_rn_row_val[3];
static lv_obj_t *s_rn_strip_val[5];
static lv_obj_t *s_rn_hold;

// tool change screen
static lv_obj_t *s_ch_cap, *s_ch_load, *s_ch_out, *s_ch_out_lbl, *s_ch_bit, *s_ch_desc, *s_ch_rule, *s_ch_do, *s_ch_after;
static lv_obj_t *s_ch_zap, *s_ch_art, *s_rn_next_art;
static bit_art_t s_ch_art_d, s_rn_next_art_d;
#define ART_CH_W X(100)                           // the bit to load, on the change screen
#define ART_NX_W X(30)                            // the next bit, in the NEXT card

// alarm screen
static lv_obj_t *s_al_text, *s_al_code, *s_al_strip_val[4];

// ── Builders ────────────────────────────────────────────────────────────────
static lv_obj_t *page(void)
{
    lv_obj_t *p = box(s_root, 0, 0, W_SCR, H_SCR);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    return p;
}

// A row of caption-over-value cells on one card (position strips).
static void strip(lv_obj_t *parent, int x, int y, int w, int h, int n, const char *const *caps, lv_obj_t **vals,
                  lv_obj_t **cap_out)
{
    lv_obj_t *c = card(parent, x, y, w, h);
    int cw = w / n;
    for (int i = 0; i < n; i++) {
        lv_obj_t *cell = box(c, i * cw, 0, cw, h);
        lv_obj_t *cap = lbl(cell, T_CAPTION, C_MUTED, caps[i]);
        lv_obj_set_pos(cap, L(18, 5), Y(10));
        if (cap_out) cap_out[i] = cap;
        vals[i] = lbl(cell, L(T_TITLE, T_BODY), C_TEXT, "-");
        lv_obj_set_pos(vals[i], L(18, 5), Y(34));
    }
}

static void bar_shown(void);
static void open_settings(lv_event_t *e);
static void open_controls(lv_event_t *e);
static void open_choose(lv_event_t *e);
static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, lv_event_cb_t cb);

// Hold anywhere on the bar for 0.6 s to open the settings. Timed here rather than
// with LVGL's long-press, which a finger drifting a few pixels cancels: at the bar's
// far end, where the touch panel is least steady, it often did.
#define SB_HOLD_US 600000
static int64_t s_sb_down_us;

static void sb_hold_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_PRESSED) { s_sb_down_us = esp_timer_get_time(); return; }
    if (c != LV_EVENT_PRESSING) { s_sb_down_us = 0; return; }   // released or lost
    if (s_sb_down_us && esp_timer_get_time() - s_sb_down_us >= SB_HOLD_US) {
        s_sb_down_us = 0;
        open_settings(e);
    }
}

#if CONFIG_FILLA_PANEL_SHELF
static lv_obj_t *s_sb_shelf;
static void to_shelf(lv_event_t *e);
#endif
static void build_status_bar(void)
{
    s_sb = box(s_root, 0, 0, W_SCR, BAR_H);
    // Long-press anywhere on the bar opens the panel's settings: deliberate, and
    // nowhere near the Hold button.
    lv_obj_add_flag(s_sb, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_sb, LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_add_event_cb(s_sb, sb_hold_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_sb, sb_hold_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_sb, sb_hold_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_sb, sb_hold_cb, LV_EVENT_PRESS_LOST, NULL);
    s_sb_dot = dot(s_sb, Y(16));
    lv_obj_set_style_border_width(s_sb_dot, 0, 0);
    lv_obj_align(s_sb_dot, LV_ALIGN_LEFT_MID, PAD, 0);
    s_sb_state = lbl(s_sb, T_TITLE, C_TEXT, "");
    lv_obj_set_style_text_font(s_sb_state, T_BODY, 0);
    lv_obj_align(s_sb_state, LV_ALIGN_LEFT_MID, PAD + X(26), 0);
    // Identity, two lines: "Panel for Makera_Z1P_000123" /
    // "Wi-Fi 192.168.2.22  ·  this panel 192.168.1.52".
    s_sb_idbox = box(s_sb, 0, 0, X(300), BAR_H);
    s_sb_name = lbl(s_sb_idbox, T_CAPTION, C_TEXT, "");
    s_sb_id = lbl(s_sb_idbox, T_CAPTION, C_SUBTLE, "");
    one_line(s_sb_name, X(300));
    one_line(s_sb_id, X(300));
    lv_obj_set_pos(s_sb_name, 0, 3);
    lv_obj_set_pos(s_sb_id, 0, Y(26));
#if CONFIG_FILLA_PANEL_SCREEN_320
    lv_obj_add_flag(s_sb_id, LV_OBJ_FLAG_HIDDEN);              // room for one line: the addresses are in Settings
    lv_obj_set_y(s_sb_name, 8);
#endif

    s_sb_right = box(s_sb, 0, 0, LV_SIZE_CONTENT, BAR_H);
    lv_obj_set_flex_flow(s_sb_right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_sb_right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_sb_right, X(8), 0);
    lv_obj_align(s_sb_right, LV_ALIGN_RIGHT_MID, -PAD, 0);

#if CONFIG_FILLA_PANEL_SHELF
    s_sb_shelf = button(s_sb_right, 0, 0, 92, 40, "Shelf", to_shelf);
    lv_obj_set_style_text_font(lv_obj_get_child(s_sb_shelf, 0), T_SMALL, 0);
    lv_obj_set_style_margin_right(s_sb_shelf, 10, 0);
    lv_obj_add_flag(s_sb_shelf, LV_OBJ_FLAG_HIDDEN);
#endif
    s_sb_demo = lbl(s_sb_right, T_SMALL, 0x000000, "DEMO");
    lv_obj_set_style_bg_color(s_sb_demo, lv_color_hex(C_WARN), 0);
    lv_obj_set_style_bg_opa(s_sb_demo, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_sb_demo, Y(6), 0);
    lv_obj_set_style_pad_hor(s_sb_demo, X(8), 0);
    lv_obj_set_style_pad_ver(s_sb_demo, 2, 0);
    lv_obj_set_style_margin_right(s_sb_demo, X(10), 0);
#if !CONFIG_FILLA_PANEL_UI_DEMO
    lv_obj_add_flag(s_sb_demo, LV_OBJ_FLAG_HIDDEN);
#endif
    // The gamepad: ARMED (Spinnvill's last ack), the pad icon, then battery or pairing.
    s_sb_armed = lbl(s_sb_right, T_SMALL, 0x000000, "ARMED");
    lv_obj_set_style_bg_color(s_sb_armed, lv_color_hex(C_WARN), 0);
    lv_obj_set_style_bg_opa(s_sb_armed, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_sb_armed, Y(6), 0);
    lv_obj_set_style_pad_hor(s_sb_armed, X(8), 0);
    lv_obj_set_style_pad_ver(s_sb_armed, 2, 0);
    lv_obj_add_flag(s_sb_armed, LV_OBJ_FLAG_HIDDEN);
    s_sb_gp_i = icon(s_sb_right, &fp_icon_gamepad_26, C_SUBTLE);
    s_sb_gp   = lbl(s_sb_right, T_SMALL, C_SUBTLE, "");
    lv_obj_set_style_margin_right(s_sb_gp, X(14), 0);
    lv_obj_add_flag(s_sb_gp_i, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sb_gp, LV_OBJ_FLAG_HIDDEN);

    s_sb_app_i  = lbl(s_sb_right, T_SMALL, C_SUBTLE, "App");   // an app is connected through the panel
    s_sb_app    = lbl(s_sb_right, T_SMALL, C_SUBTLE, "");
    lv_obj_set_style_margin_right(s_sb_app, X(14), 0);
    s_sb_link_i = lbl(s_sb_right, I_SMALL, C_SUBTLE, G_PLUG);
    s_sb_link   = lbl(s_sb_right, T_SMALL, C_SUBTLE, "");
}

static void build_conn(void)
{
    lv_obj_t *p = s_scr[SCR_CONN] = page();
    s_cn_icon = lbl(p, I_BIG, C_MUTED, G_PLUG);
    lv_obj_align(s_cn_icon, LV_ALIGN_TOP_MID, 0, Y(74));
    s_cn_head = lbl(p, T_HEAD, C_TEXT, "");
    lv_obj_set_width(s_cn_head, W_SCR - 2 * PAD);
    lv_obj_set_style_text_align(s_cn_head, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_cn_head, LV_ALIGN_TOP_MID, 0, Y(206));
    s_cn_sub = lbl(p, T_BODY, C_SUBTLE, "");
    lv_obj_set_width(s_cn_sub, W_SCR - 2 * PAD);
    lv_obj_set_style_text_align(s_cn_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_cn_sub, LV_ALIGN_TOP_MID, 0, Y(284));
    s_cn_net = lbl(p, T_BODY, C_MUTED, "");
    lv_obj_set_width(s_cn_net, W_SCR - 2 * PAD);
    lv_obj_set_style_text_align(s_cn_net, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_cn_net, LV_ALIGN_BOTTOM_MID, 0, -L(28, 6));
    s_cn_pick = button(p, W_SCR / 2 - X(170), L(350, 164), X(340), L(60, 32), "Choose a machine", open_choose);
}

static void build_idle(void)
{
    lv_obj_t *p = s_scr[SCR_IDLE] = page();
    const int lw = X(456);                      // left column width
    s_id_icon = lbl(p, I_MID, C_GREEN, G_CHECK);
    lv_obj_set_pos(s_id_icon, PAD, TOP + Y(34));
    s_id_head = lbl(p, T_BIG, C_TEXT, "Ready");
    lv_obj_set_pos(s_id_head, PAD + X(70), TOP - Y(4));
    s_id_sub = lbl(p, T_BODY, C_SUBTLE, "");
    one_line(s_id_sub, lw);
    lv_obj_set_pos(s_id_sub, PAD, TOP + Y(112));

    lv_obj_t *tc = s_id_tool_card = card(p, PAD, TOP + Y(156), lw, Y(148));
    lv_obj_set_style_border_color(tc, lv_color_hex(C_LASER), 0);
    s_id_tool_cap = lbl(tc, T_CAPTION, C_MUTED, "IN THE SPINDLE");
    lv_obj_set_pos(s_id_tool_cap, X(20), Y(12));
    s_id_tool_dot = dot(tc, Y(64));
    lv_obj_set_pos(s_id_tool_dot, X(20), Y(50));
    s_id_tool_zap = icon(tc, &fp_icon_zap_56, C_LASER);   // the laser module, in place of the swatch
    lv_obj_set_pos(s_id_tool_zap, X(24), Y(52));
    s_id_tool = lbl(tc, T_HEAD, C_TEXT, "");
    lv_obj_set_pos(s_id_tool, X(100), Y(34));
    s_id_tool_desc = lbl(tc, T_BODY, C_SUBTLE, "");
    one_line(s_id_tool_desc, lw - X(120));
    lv_obj_set_pos(s_id_tool_desc, X(100), Y(104));
    s_id_art = bit_art(tc, &s_id_art_d);
    lv_obj_set_size(s_id_art, ART_ID_W, Y(148) - Y(20));
    lv_obj_set_pos(s_id_art, lw - ART_ID_W - X(16), Y(10));
    lv_obj_add_flag(s_id_art, LV_OBJ_FLAG_HIDDEN);

    s_id_conn = lbl(p, T_SMALL, C_SUBTLE, "");
    one_line(s_id_conn, lw);
    lv_obj_set_pos(s_id_conn, PAD, TOP + Y(312));
    if (s_adapter->stop)
        button(p, PAD, H_SCR - PAD - Y(56), lw, Y(56), "Machine controls", open_controls);

    const int px = PAD + lw + X(20), pw = W_SCR - PAD - px;
    lv_obj_t *pc = card(p, px, TOP + Y(4), pw, H_SCR - TOP - Y(4) - PAD);
    s_id_pos_cap = lbl(pc, T_CAPTION, C_MUTED, "WORK POSITION");
    lv_obj_set_pos(s_id_pos_cap, X(20), Y(14));
    static const char *const ax[3] = {"X", "Y", "Z"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *a = lbl(pc, T_TITLE, C_MUTED, ax[i]);
        lv_obj_set_pos(a, X(20), Y(66) + i * Y(112));
        s_id_pos[i] = lbl(pc, L(T_READ, T_TITLE), C_TEXT, "");
        lv_obj_set_width(s_id_pos[i], pw - X(64));
        lv_obj_set_style_text_align(s_id_pos[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(s_id_pos[i], X(44), Y(54) + i * Y(112));
    }
}

static void hold_cb(lv_event_t *e)
{
    (void)e;
    // Long-press only (LV_EVENT_LONG_PRESSED), so a brush of the screen does nothing.
    if (s_adapter->feed_hold) s_adapter->feed_hold();
}

static void build_run(void)
{
    lv_obj_t *p = s_scr[SCR_RUN] = page();
    const int lw = X(480);
    s_rn_card = box(p, PAD, TOP + Y(4), lw, Y(196));
    lv_obj_set_style_radius(s_rn_card, Y(20), 0);
    lv_obj_set_style_bg_opa(s_rn_card, LV_OPA_COVER, 0);
    s_rn_cap = lbl(s_rn_card, T_CAPTION, C_TEXT, "CUTTING NOW");
    lv_obj_set_pos(s_rn_cap, X(22), Y(14));
    s_rn_bit = lbl(s_rn_card, T_BIT, C_TEXT, "");
    lv_obj_set_pos(s_rn_bit, X(16), Y(30));
    s_rn_desc = lbl(s_rn_card, T_BODY, C_TEXT, "");
    lv_label_set_long_mode(s_rn_desc, LV_LABEL_LONG_MODE_WRAP);
    s_rn_zap = icon(s_rn_card, &fp_icon_zap_56, 0x000000);
    lv_obj_set_pos(s_rn_zap, X(18), Y(50));
    s_rn_art = bit_art(s_rn_card, &s_rn_art_d);
    lv_obj_set_pos(s_rn_art, lw - ART_RN_W - X(18), Y(14));
    lv_obj_add_flag(s_rn_art, LV_OBJ_FLAG_HIDDEN);

    // When the job's file never crossed the panel, the NEXT card goes and the tool card
    // takes its place; this one quiet line says why.
    s_rn_quiet = lbl(p, T_BODY, C_MUTED, "");
    one_line(s_rn_quiet, lw);
    lv_obj_set_pos(s_rn_quiet, PAD + X(4), TOP + Y(284));

    lv_obj_t *nc = s_rn_next_card = card(p, PAD, TOP + Y(212), lw, Y(104));
    s_rn_next_cap = lbl(nc, T_CAPTION, C_MUTED, "NEXT");
    lv_obj_set_pos(s_rn_next_cap, X(20), Y(12));
    s_rn_next_dot = dot(nc, Y(40));
    lv_obj_set_pos(s_rn_next_dot, X(20), Y(46));
    s_rn_next = lbl(nc, T_TITLE, C_TEXT, "");
    lv_obj_set_pos(s_rn_next, X(74), Y(46));
    s_rn_next_at = lbl(nc, T_BODY, C_SUBTLE, "");
    one_line(s_rn_next_at, X(260));
    lv_obj_set_style_text_align(s_rn_next_at, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_rn_next_at, lw - X(20) - X(260), Y(52));
    s_rn_next_art = bit_art(nc, &s_rn_next_art_d);
    lv_obj_set_size(s_rn_next_art, ART_NX_W, Y(104) - Y(20));
    lv_obj_set_pos(s_rn_next_art, lw - ART_NX_W - X(16), Y(10));
    lv_obj_add_flag(s_rn_next_art, LV_OBJ_FLAG_HIDDEN);
    s_rn_next_msg = lbl(nc, T_BODY, C_SUBTLE, "");
    lv_obj_set_width(s_rn_next_msg, lw - X(40));
    lv_obj_set_pos(s_rn_next_msg, X(20), Y(40));

    const int rx = PAD + lw + X(20), rw = W_SCR - PAD - rx;
    s_rn_job = lbl(p, T_SMALL, C_SUBTLE, "");
    one_line(s_rn_job, rw);
    lv_obj_set_pos(s_rn_job, rx, TOP + 2);
    s_rn_pct = lbl(p, T_BIG, C_TEXT, "");
    lv_obj_set_pos(s_rn_pct, rx - X(4), TOP + L(16, 11));
    s_rn_bar = lv_bar_create(p);
    lv_obj_remove_style_all(s_rn_bar);
    lv_obj_set_pos(s_rn_bar, rx, TOP + Y(132));
    lv_obj_set_size(s_rn_bar, rw, Y(18));
    lv_obj_set_style_bg_color(s_rn_bar, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_rn_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_rn_bar, Y(9), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_rn_bar, lv_color_hex(C_GREEN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_rn_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_rn_bar, Y(9), LV_PART_INDICATOR);
    lv_bar_set_range(s_rn_bar, 0, 100);

    static const char *const rows[3] = {"ELAPSED", L("LEFT (EST.)", "LEFT"), "LINE"};
    int nrows = s_adapter->feed_hold ? 2 : 3;      // the hold button takes the third row's place
    for (int i = 0; i < 3; i++) {
        lv_obj_t *c = s_rn_row_cap[i] = lbl(p, T_CAPTION, C_MUTED, rows[i]);
        lv_obj_set_pos(c, rx, TOP + Y(172) + i * Y(46));
        s_rn_row_val[i] = lbl(p, T_TITLE, C_TEXT, "");
        lv_obj_set_width(s_rn_row_val[i], rw - X(100));
        lv_obj_set_style_text_align(s_rn_row_val[i], LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(s_rn_row_val[i], rx + X(100), TOP + Y(160) + i * Y(46));
        if (i >= nrows) { set_vis(c, false); set_vis(s_rn_row_val[i], false); s_rn_row_cap[i] = NULL; }
    }

    static const char *const caps[5] = {"X", "Y", "Z", "FEED", "SPINDLE"};
    strip(p, PAD, TOP + Y(328), W_SCR - 2 * PAD, H_SCR - TOP - Y(328) - PAD + Y(4), 5, caps, s_rn_strip_val, s_rn_strip_cap);

    s_rn_hold = NULL;
    if (s_adapter->feed_hold) {
        // The keypad's filled button (uiBtnStyle), amber, long-press only.
        s_rn_hold = lv_button_create(p);
        lv_obj_remove_style_all(s_rn_hold);
        lv_obj_remove_flag(s_rn_hold, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_pos(s_rn_hold, rx, TOP + Y(254));
        lv_obj_set_size(s_rn_hold, rw, Y(62));
        lv_obj_set_style_radius(s_rn_hold, Y(16), 0);
        lv_obj_set_style_bg_color(s_rn_hold, lv_color_hex(C_FILL_WARN), 0);
        lv_obj_set_style_bg_opa(s_rn_hold, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s_rn_hold, lv_color_darken(lv_color_hex(C_FILL_WARN), 60), LV_STATE_PRESSED);
        lv_obj_t *l = lbl(s_rn_hold, T_BODY, C_TEXT, "Hold  \xC2\xB7  press 1 s");
        lv_obj_center(l);
        lv_obj_add_event_cb(s_rn_hold, hold_cb, LV_EVENT_LONG_PRESSED, NULL);
    }
}

static void build_change(void)
{
    lv_obj_t *p = s_scr[SCR_CHANGE] = page();
    s_ch_cap = lbl(p, T_BODY, C_TEXT, "");
    lv_obj_set_pos(s_ch_cap, PAD, TOP + 2);
    s_ch_load = lbl(p, T_HEAD, C_TEXT, "LOAD");
    lv_obj_set_pos(s_ch_load, PAD, TOP + Y(30));
    s_ch_out = box(p, 0, 0, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(s_ch_out, Y(14), 0);
    lv_obj_set_style_bg_opa(s_ch_out, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_ch_out, 3, 0);
    lv_obj_set_style_pad_hor(s_ch_out, X(16), 0);
    lv_obj_set_style_pad_ver(s_ch_out, Y(8), 0);
    s_ch_out_lbl = lbl(s_ch_out, T_TITLE, C_TEXT, "");
    lv_obj_align(s_ch_out, LV_ALIGN_TOP_RIGHT, -PAD, TOP + Y(38));
    s_ch_bit = lbl(p, T_HERO, C_TEXT, "");
    lv_obj_set_pos(s_ch_bit, PAD - X(10), TOP + Y(70));
    s_ch_zap = icon(p, &fp_icon_zap_112, 0x000000);
    lv_obj_set_pos(s_ch_zap, PAD - X(6), TOP + Y(134));
    s_ch_desc = lbl(p, T_TITLE, C_TEXT, "");
    lv_label_set_long_mode(s_ch_desc, LV_LABEL_LONG_MODE_WRAP);
    s_ch_art = bit_art(p, &s_ch_art_d);
    lv_obj_set_size(s_ch_art, ART_CH_W, Y(368) - (TOP + Y(100)) - Y(12));
    lv_obj_set_pos(s_ch_art, W_SCR - PAD - ART_CH_W, TOP + Y(100));
    lv_obj_add_flag(s_ch_art, LV_OBJ_FLAG_HIDDEN);
    s_ch_rule = box(p, PAD, Y(368), W_SCR - 2 * PAD, 3);
    lv_obj_set_style_bg_opa(s_ch_rule, LV_OPA_70, 0);
    s_ch_do = lbl(p, T_TITLE, C_TEXT, "");
    one_line(s_ch_do, W_SCR - 2 * PAD);
    lv_obj_set_pos(s_ch_do, PAD, Y(382));
    s_ch_after = lbl(p, T_BODY, C_TEXT, "");
    one_line(s_ch_after, W_SCR - 2 * PAD);
    lv_obj_set_pos(s_ch_after, PAD, Y(428));
}

static void build_alarm(void)
{
    lv_obj_t *p = s_scr[SCR_ALARM] = page();
    lv_obj_t *frame = box(p, 0, 0, W_SCR, H_SCR);
    lv_obj_set_style_border_color(frame, lv_color_hex(C_RED), 0);
    lv_obj_set_style_border_width(frame, 8, 0);
    lv_obj_t *ic = lbl(p, I_MID, C_RED, G_BELL);
    lv_obj_set_pos(ic, PAD + X(4), TOP + Y(12));
    lv_obj_set_pos(lbl(p, T_HEAD, C_RED, "Machine stopped"), PAD + X(78), TOP);
    s_al_text = lbl(p, T_READ, C_TEXT, "");
    lv_obj_set_width(s_al_text, W_SCR - 2 * PAD - X(8));
    lv_label_set_long_mode(s_al_text, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(s_al_text, PAD + X(4), TOP + Y(82));
    s_al_code = lbl(p, T_BODY, C_SUBTLE, "");
    lv_obj_set_width(s_al_code, W_SCR - 2 * PAD - X(8));
    lv_label_set_long_mode(s_al_code, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_pos(s_al_code, PAD + X(4), TOP + Y(222));
    static const char *const caps[4] = {"X", "Y", "Z", "TOOL"};
    strip(p, PAD + X(4), TOP + Y(328), W_SCR - 2 * PAD - X(8), H_SCR - TOP - Y(328) - PAD - Y(4), 4, caps, s_al_strip_val, NULL);
}

// ── Refresh ─────────────────────────────────────────────────────────────────
static void set_ground(uint32_t solid)   // solid == UINT32_MAX: the keypad's gradient
{
    if (solid == UINT32_MAX) {
        lv_obj_set_style_bg_color(s_root, lv_color_hex(C_BG_TOP), 0);
        lv_obj_set_style_bg_grad_color(s_root, lv_color_hex(C_BG_BOT), 0);
        lv_obj_set_style_bg_grad_dir(s_root, LV_GRAD_DIR_VER, 0);
    } else {
        lv_obj_set_style_bg_color(s_root, lv_color_hex(solid), 0);
        lv_obj_set_style_bg_grad_dir(s_root, LV_GRAD_DIR_NONE, 0);
    }
}

static void show(scr_t s)
{
    if (s == s_cur_scr) return;
    for (int i = 0; i < SCR_N; i++) if (s_scr[i]) set_vis(s_scr[i], i == (int)s);
    s_cur_scr = s;
}

static void fmt_pos(const panel_model_t *m, int axis, char *b, int n)
{
    if (m->has_pos) snprintf(b, n, "%.3f", (double)m->pos[axis]);
    else snprintf(b, n, "-");
}

// "this panel 192.168.1.52" (Ethernet first; Wi-Fi when that is all there is).
static void panel_addr(const panel_model_t *m, char *b, size_t n)
{
    if (m->eth_up && m->my_ip[0] && m->wifi_up) snprintf(b, n, "%s, %s", m->my_ip, m->wifi_ip);
    else if (m->eth_up && m->my_ip[0]) snprintf(b, n, "%s", m->my_ip);
    else if (m->wifi_up) snprintf(b, n, "%s", m->wifi_ip);
    else snprintf(b, n, "no network");
}

static void update_status_bar(const panel_model_t *m, const char *state, uint32_t dot_color, uint32_t fg)
{
    char b[128], a[40];
    lv_obj_set_style_bg_color(s_sb_dot, lv_color_hex(dot_color), 0);
    lv_obj_set_style_border_color(s_sb_dot, lv_color_hex(fg), 0);
    lv_obj_set_style_border_width(s_sb_dot, dot_color == fg || (dot_color & 0xFFFFFF) == 0 ? 0 : 2, 0);
    set_text(s_sb_state, state);
    lv_obj_update_layout(s_sb_state);

    uint32_t sub = fg == 0xFFFFFF ? C_SUBTLE : fg;
    uint32_t warn = fg == 0xFFFFFF ? C_WARN : fg;
    uint32_t line1 = fg;
    if (m->pair == PM_PAIR_MISMATCH) {
        snprintf(b, sizeof(b), "Different machine: %s (paired: %s)", m->machine_name, m->paired_name);
        line1 = warn;
    } else if (m->sys == PM_SYS_UPDATE_PENDING) {
        snprintf(b, sizeof(b), "Update ready \xC2\xB7 %s", m->sys_msg);
        line1 = warn;
    } else {
        if (mc_is(MC_NONE) || (mc_is(MC_USB) && !mc_has_machine(m))) strlcpy(b, "NuVoxel Panel", sizeof(b));
        else snprintf(b, sizeof(b), "Panel for %s", m->machine_name);
    }
    set_text(s_sb_name, b);
    lv_obj_set_style_text_color(s_sb_name, lv_color_hex(line1), 0);
    panel_addr(m, a, sizeof(a));
    if (m->mach_wifi_ip[0] && m->pair != PM_PAIR_MISMATCH)
        snprintf(b, sizeof(b), "Wi-Fi %s  \xC2\xB7  this panel %s", m->mach_wifi_ip, a);
    else snprintf(b, sizeof(b), "this panel %s", a);
    set_text(s_sb_id, b);
    lv_obj_set_style_text_color(s_sb_id, lv_color_hex(sub), 0);

    if (m->client) snprintf(b, sizeof(b), "%s", m->client_ip[0] ? m->client_ip : "App");
    else b[0] = 0;
    set_text(s_sb_app, b);
    set_vis(s_sb_app, m->client);
    set_vis(s_sb_app_i, m->client);
    bool usb = !strncmp(m->link_desc, "USB", 3), direct = mc_has_machine(m);
    set_vis(s_sb_link_i, direct);
    set_vis(s_sb_link, direct);
    set_text(s_sb_link_i, usb ? G_PLUG : G_WIFI);
    set_text(s_sb_link, m->link != PM_LINK_UP ? "No link" : usb ? "USB" : "Wi-Fi");

    lv_obj_set_style_text_color(s_sb_state, lv_color_hex(fg), 0);
    lv_obj_t *dim[] = {s_sb_app_i, s_sb_app, s_sb_link_i, s_sb_link};
    for (size_t i = 0; i < sizeof(dim) / sizeof(dim[0]); i++)
        lv_obj_set_style_text_color(dim[i], lv_color_hex(sub), 0);
    // An app on the bridge is worth seeing at a glance.
    if (m->client) { lv_obj_set_style_text_color(s_sb_app_i, lv_color_hex(fg == 0xFFFFFF ? C_GREEN : fg), 0); }

    // The gamepad: hidden until one is paired or pairing; green while it drives a
    // Spinnvill, dim while it is away.
    bool gp = m->gp != PM_GP_NONE;
    set_vis(s_sb_gp_i, gp);
    set_vis(s_sb_gp, gp);
    set_vis(s_sb_armed, gamepad_local() || (m->gp == PM_GP_CONNECTED && m->gp_linked && m->gp_armed));
    uint32_t gpc = sub;
    if (m->gp == PM_GP_PAIRING) {
        snprintf(b, sizeof(b), "Pairing\xE2\x80\xA6 %d s", m->gp_pair_left_s);
        gpc = fg == 0xFFFFFF ? C_ACCENT : fg;
    } else if (m->gp == PM_GP_CONNECTED) {
        if (m->gp_battery >= 0) snprintf(b, sizeof(b), "%d%%", m->gp_battery);
        else b[0] = 0;
        if (m->gp_linked) gpc = fg == 0xFFFFFF ? C_GREEN : fg;
        else gpc = fg;
    } else {
        snprintf(b, sizeof(b), "Away");
        gpc = fg == 0xFFFFFF ? C_MUTED : fg;
    }
    set_text(s_sb_gp, b);
    lv_obj_set_style_text_color(s_sb_gp, lv_color_hex(gpc), 0);
    lv_obj_set_style_image_recolor(s_sb_gp_i, lv_color_hex(gpc), 0);
    if (m->gp == PM_GP_CONNECTED && m->gp_battery >= 0 && m->gp_battery <= 15 && fg == 0xFFFFFF)
        lv_obj_set_style_text_color(s_sb_gp, lv_color_hex(C_WARN), 0);

    // The identity block gets whatever room the right-hand group leaves.
    lv_obj_update_layout(s_sb);
    int nx = lv_obj_get_x(s_sb_state) + lv_obj_get_width(s_sb_state) + X(16);
    int w = LV_MAX(0, lv_obj_get_x(s_sb_right) - nx - X(16));
    lv_obj_set_pos(s_sb_idbox, nx, 0);
    lv_obj_set_width(s_sb_idbox, w);
    lv_obj_set_width(s_sb_name, w);
    lv_obj_set_width(s_sb_id, w);
}

static void refresh_conn(const panel_model_t *m)
{
    char b[160];
    bool unplugged = mc_is(MC_USB) && !mc_has_machine(m), none = mc_is(MC_NONE) || unplugged;
    set_vis(s_cn_pick, none);
    // The paired machine's name once known ("Looking for Makera_Z1P_000123").
    const char *name = strcmp(m->machine_name, "Machine") ? m->machine_name : s_adapter->display_name;
    if (none) {
        snprintf(b, sizeof(b), unplugged ? "No machine connected" : "No machine chosen");
        set_text(s_cn_icon, G_INFO);
    } else if (m->link == PM_LINK_DOWN) {
        snprintf(b, sizeof(b), "Looking for the %s", name);
        set_text(s_cn_icon, G_PLUG);
    } else if (m->link == PM_LINK_CONNECTING) {
        snprintf(b, sizeof(b), "Connecting to the %s", name);
        set_text(s_cn_icon, G_PLUG);
    } else if (m->transfer_active) {
        snprintf(b, sizeof(b), "Transferring a file");
        set_text(s_cn_icon, G_INFO);
    } else {
        snprintf(b, sizeof(b), "Waiting for the %s", name);
        set_text(s_cn_icon, G_INFO);
    }
    lv_point_t hs;
    lv_text_get_size(&hs, b, T_HEAD, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_set_style_text_font(s_cn_head, hs.x > W_SCR - 2 * PAD ? T_TITLE : T_HEAD, 0);
    set_text(s_cn_head, b);

    if (none) {
        mv_machine_t *v = malloc(MV_MAX * sizeof(*v));
        int n = v ? mv_list(v, MV_MAX) : 0;
        free(v);
        bool on = fiq_report_connected();
        if (n) snprintf(b, sizeof(b), "%s nuvoxel.com for %d machine%s", on ? "Connected to" : "Connecting to", n, n == 1 ? "" : "s");
        else snprintf(b, sizeof(b), "%s nuvoxel.com", on ? "Connected to" : "Connecting to");
    } else if (m->link == PM_LINK_UP) {
        if (m->have_status && m->status_age_ms != UINT32_MAX)
            snprintf(b, sizeof(b), "Linked (%s), no status for %lu s", m->link_desc, (unsigned long)(m->status_age_ms / 1000));
        else snprintf(b, sizeof(b), "Linked (%s), no status yet", m->link_desc);
    } else {
        snprintf(b, sizeof(b), "%s", m->link_desc[0] ? m->link_desc : mc_is(MC_NET) ? "Check that the machine is on and on this network." : "Check that the machine is on and its cable is in.");
    }
    set_text(s_cn_sub, b);

    if (m->eth_up) snprintf(b, sizeof(b), "Ethernet %s  \xC2\xB7  %s.local", m->my_ip, m->hostname);
    else if (m->wifi_up) snprintf(b, sizeof(b), "Wi-Fi %s  \xC2\xB7  %s.local", m->wifi_ip, m->hostname);
    else snprintf(b, sizeof(b), "No network link");
    set_text(s_cn_net, b);
}

static void refresh_idle(const panel_model_t *m)
{
    char b[96], n[16];
    const char *head = "Ready", *icon = G_CHECK;
    uint32_t ic = C_GREEN;
    switch (m->state) {
    case PM_HOMING: head = "Homing"; icon = G_PLAY; ic = C_ACCENT; break;
    case PM_SLEEP:  head = "Asleep"; icon = G_MOON; ic = C_MUTED; break;
    case PM_IDLE:   break;
    default:        head = m->state_word[0] ? m->state_word : "Unknown"; icon = G_INFO; ic = C_MUTED; break;
    }
    set_text(s_id_head, head);
    set_text(s_id_icon, icon);
    lv_obj_set_style_text_color(s_id_icon, lv_color_hex(ic), 0);
    const char *model = m->mach_model[0] ? m->mach_model : s_adapter->display_name;
    if (m->pair == PM_PAIR_MISMATCH) snprintf(b, sizeof(b), "Not the paired machine: hold the top bar to pair");
    else if (m->firmware[0]) snprintf(b, sizeof(b), "%s  \xC2\xB7  firmware %s", model, m->firmware);
    else snprintf(b, sizeof(b), "%s", model);
    set_text(s_id_sub, b);
    lv_obj_set_style_text_color(s_id_sub, lv_color_hex(m->pair == PM_PAIR_MISMATCH ? C_WARN : C_SUBTLE), 0);

    pm_tool_kind_t tk = pm_tool_kind(m->kind, m->current);
    bool laser = tk == PM_TOOL_LASER, loaded = tk != PM_TOOL_NONE;
    bool named = tool_words(m->kind, m->current, n, sizeof(n), b, sizeof(b));
    set_text(s_id_tool, n);
    set_text(s_id_tool_cap, "IN THE SPINDLE");
    set_vis(s_id_tool_cap, !laser);   // the laser's frame and drawing say it is fitted
    set_vis(s_id_tool_dot, loaded && !named);
    set_vis(s_id_tool_zap, false);
    lv_obj_set_style_border_width(s_id_tool_card, laser ? 3 : 0, 0);
    lv_obj_set_style_bg_color(s_id_tool_dot, lv_color_hex(item_color(m->kind, m->current)), 0);
    // Without its caption the laser's name and number sit centered in the card.
    lv_obj_set_pos(s_id_tool, loaded && !named ? X(100) : X(20), laser ? Y(20) : Y(34));
    lv_obj_set_style_text_color(s_id_tool, lv_color_hex(loaded ? C_TEXT : C_SUBTLE), 0);
    if (!b[0] && !loaded) snprintf(b, sizeof(b), "The spindle is empty");
    set_text(s_id_tool_desc, b);
    bool art = m->kind == PM_CONSUMABLE_TOOL && loaded &&
               bit_art_set(s_id_art, &s_id_art_d, m->current, C_TEXT, C_BG_TOP);
    if (!art) lv_obj_add_flag(s_id_art, LV_OBJ_FLAG_HIDDEN);
    // A long name (a V-bit's angle and tip) takes two smaller lines rather than losing its end.
    int dw = X(456) - (loaded && !named ? X(120) : X(40)) - (art ? ART_ID_W + X(16) : 0);
    lv_point_t sz;
    lv_text_get_size(&sz, b, T_BODY, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    bool two = sz.x > dw;
    const lv_font_t *df = two ? T_SMALL : T_BODY;
    lv_obj_set_style_text_font(s_id_tool_desc, df, 0);
    lv_label_set_long_mode(s_id_tool_desc, two ? LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_size(s_id_tool_desc, dw, lv_font_get_line_height(df) * (two ? 2 : 1));
    lv_obj_set_pos(s_id_tool_desc, loaded && !named ? X(100) : X(22), (two ? L(96, 43) : L(104, 49)) - (laser ? Y(14) : 0));
    lv_obj_set_style_text_color(s_id_tool_desc, lv_color_hex(laser ? C_LASER : C_SUBTLE), 0);

    char a[40];
    panel_addr(m, a, sizeof(a));
    if (m->fiq_code[0]) snprintf(b, sizeof(b), "%s  \xC2\xB7  NuVoxel pairing code %s", m->client ? "App connected" : "No app connected", m->fiq_code);
    else if (m->client) b[0] = 0;   // the header's app icon and address already say so
    else if (m->eth_up || m->wifi_up) snprintf(b, sizeof(b), "No app connected  \xC2\xB7  apps connect to %s", a);
    else snprintf(b, sizeof(b), "No app connected  \xC2\xB7  no network link");
    set_text(s_id_conn, b);
    set_vis(s_id_conn, b[0] != 0);

    set_text(s_id_pos_cap, m->pos_is_work ? "WORK POSITION" : "MACHINE POSITION");
    for (int i = 0; i < 3; i++) { fmt_pos(m, i, b, sizeof(b)); set_text(s_id_pos[i], b); }
}

static void refresh_run(const panel_model_t *m)
{
    char b[96], n[16], t[24];
    bool tool = m->kind == PM_CONSUMABLE_TOOL;
    bool held = m->state != PM_RUNNING;
    bool laser = is_laser(m->kind, m->current);
    // The panel saw this job's file (gcode_scan learned its changes): show what comes
    // next. If not, drop the NEXT card, give its room to the tool card and say why once.
    bool seen = m->job_known;

    uint32_t c = item_color(m->kind, m->current);
    lv_obj_set_style_bg_color(s_rn_card, lv_color_hex(c), 0);
    lv_obj_set_height(s_rn_card, seen ? Y(196) : Y(268));
    uint32_t fg = text_on(c);
    set_text(s_rn_cap, m->state == PM_HOLD ? "HELD WITH" : m->state == PM_PAUSED ? "PAUSED WITH"
                      : m->state == PM_WAITING ? "WAITING WITH" : laser ? "LASER IN USE"
                      : tool ? "CUTTING NOW" : "PRINTING WITH");
    lv_obj_set_style_text_color(s_rn_cap, lv_color_hex(fg), 0);
    lv_obj_set_style_text_opa(s_rn_cap, LV_OPA_80, 0);
    tool_words(m->kind, m->current, n, sizeof(n), b, sizeof(b));
    set_text(s_rn_bit, n);
    lv_obj_set_style_text_color(s_rn_bit, lv_color_hex(fg), 0);
    bool small = strlen(n) > 4;
    lv_obj_set_style_text_font(s_rn_bit, small ? T_HEAD : T_BIT, 0);
    set_vis(s_rn_zap, false);
    lv_obj_set_pos(s_rn_bit, X(16), small ? Y(48) : Y(30));
    set_text(s_rn_desc, b);
    lv_obj_set_style_text_color(s_rn_desc, lv_color_hex(fg), 0);
    bool art = tool && bit_art_set(s_rn_art, &s_rn_art_d, m->current, fg, c);
    if (!art) lv_obj_add_flag(s_rn_art, LV_OBJ_FLAG_HIDDEN);
    int card_h = seen ? Y(196) : Y(268), room = art ? ART_RN_W + X(18) : 0;
    lv_obj_set_size(s_rn_art, ART_RN_W, card_h - Y(28));
    lv_obj_update_layout(s_rn_bit);
    if (seen) {           // beside the number
        int dx = lv_obj_get_x(s_rn_bit) + lv_obj_get_width(s_rn_bit) + X(18);
        lv_obj_set_style_text_font(s_rn_desc, T_BODY, 0);
        lv_obj_set_width(s_rn_desc, LV_MAX(X(120), 480 - dx - 20 - room));
        lv_obj_set_pos(s_rn_desc, dx, small ? Y(64) : Y(74));
    } else {              // the taller card: under it, larger
        lv_obj_set_style_text_font(s_rn_desc, T_TITLE, 0);
        lv_obj_set_width(s_rn_desc, X(480) - X(44) - room);
        lv_obj_set_pos(s_rn_desc, X(22), small ? Y(128) : Y(160));
    }

    // Next change.
    set_vis(s_rn_next_card, seen);
    set_vis(s_rn_quiet, !seen);
    if (!seen)
        set_text(s_rn_quiet, m->job_path[0] ? "File sent another way \xC2\xB7 next tool not known"
                                            : "Started another way \xC2\xB7 next tool not known");
    if (m->changes_total > 0)
        snprintf(b, sizeof(b), "NEXT  \xC2\xB7  %d OF %d CHANGES DONE", m->changes_done, m->changes_total);
    else snprintf(b, sizeof(b), "NEXT");
    set_text(s_rn_next_cap, b);
    bool have_next = seen && m->next >= 0;
    set_vis(s_rn_next_dot, have_next);
    set_vis(s_rn_next, have_next);
    set_vis(s_rn_next_at, have_next);
    set_vis(s_rn_next_msg, !have_next);
    bool next_art = have_next && tool &&
                    bit_art_set(s_rn_next_art, &s_rn_next_art_d, m->next, C_TEXT, C_BG_TOP);
    if (!next_art) lv_obj_add_flag(s_rn_next_art, LV_OBJ_FLAG_HIDDEN);
    if (have_next) {
        lv_obj_set_style_bg_color(s_rn_next_dot, lv_color_hex(item_color(m->kind, m->next)), 0);
        char nd[64];
        bool special = tool_words(m->kind, m->next, n, sizeof(n), nd, sizeof(nd));
        if (special) snprintf(b, sizeof(b), "%s  \xC2\xB7  %s", n, nd);
        else if (nd[0]) snprintf(b, sizeof(b), "%s  \xC2\xB7  %s", n, nd);
        else snprintf(b, sizeof(b), "%s", n);
        set_text(s_rn_next, b);
        snprintf(b, sizeof(b), "at line %s", fmt_int(m->next_line, t, sizeof(t)));
        set_text(s_rn_next_at, b);
        // Named: the name takes the row and the line goes under it, smaller.
        bool named = !special && nd[0];
        int room = X(480) - X(74) - X(20) - (next_art ? ART_NX_W + X(16) : 0);
        lv_obj_set_style_text_font(s_rn_next, named ? T_BODY : T_TITLE, 0);
        one_line(s_rn_next, named ? room : X(480) - X(74) - X(20) - X(150));
        lv_obj_set_pos(s_rn_next, X(74), named ? Y(40) : Y(46));
        lv_obj_set_style_text_font(s_rn_next_at, named ? T_SMALL : T_BODY, 0);
        lv_obj_set_style_text_align(s_rn_next_at, named ? LV_TEXT_ALIGN_LEFT : LV_TEXT_ALIGN_RIGHT, 0);
        one_line(s_rn_next_at, named ? room : X(260));
        lv_obj_set_pos(s_rn_next_at, named ? X(74) : X(480) - X(20) - X(260), named ? Y(70) : Y(52));
    } else {
        set_text(s_rn_next_msg, tool ? "No more tool changes in this job" : "No more filament changes in this job");
    }

    // Progress.
    set_text(s_rn_job, job_name(m));
    snprintf(b, sizeof(b), "%d%%", m->percent);
    set_text(s_rn_pct, b);
    lv_bar_set_value(s_rn_bar, m->percent, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_rn_bar, lv_color_hex(held ? C_WARN : C_GREEN), LV_PART_INDICATOR);
    set_text(s_rn_row_val[0], fmt_dur(m->elapsed_s, t, sizeof(t)));
    // Time left only once it can be estimated; otherwise the row is not shown at all.
    bool est = m->percent >= 3 && m->percent < 100 && m->elapsed_s >= 60;
    if (est) {
        uint32_t left = (uint32_t)((uint64_t)m->elapsed_s * (100 - m->percent) / m->percent);
        snprintf(b, sizeof(b), "~%s", fmt_dur(left, t, sizeof(t)));
        set_text(s_rn_row_val[1], b);
    }
    set_text(s_rn_row_val[2], fmt_int(m->line, t, sizeof(t)));
    const int rx = PAD + X(480) + X(20);
    for (int i = 0, row = 0; i < 3; i++) {
        if (!s_rn_row_cap[i]) continue;              // given to the Hold button
        bool on = i != 1 || est;
        set_vis(s_rn_row_cap[i], on);
        set_vis(s_rn_row_val[i], on);
        if (!on) continue;
        lv_obj_set_pos(s_rn_row_cap[i], rx, TOP + Y(172) + row * Y(46));
        lv_obj_set_pos(s_rn_row_val[i], rx + X(100), TOP + Y(160) + row * Y(46));
        row++;
    }

    for (int i = 0; i < 3; i++) { fmt_pos(m, i, b, sizeof(b)); set_text(s_rn_strip_val[i], b); }
    if (m->feed > 0) snprintf(b, sizeof(b), "%.0f", (double)m->feed); else snprintf(b, sizeof(b), "-");
    set_text(s_rn_strip_val[3], b);
    // With the laser fitted the last cell is its power, not the spindle's RPM.
    set_text(s_rn_strip_cap[4], laser ? "LASER" : "SPINDLE");
    lv_obj_set_style_text_color(s_rn_strip_cap[4], lv_color_hex(laser ? C_LASER : C_MUTED), 0);
    if (laser) {
        if (m->laser_pct >= 0) snprintf(b, sizeof(b), "%.0f%%", (double)m->laser_pct); else snprintf(b, sizeof(b), "-");
    } else if (m->spindle > 0) fmt_int((uint32_t)m->spindle, b, sizeof(b));
    else snprintf(b, sizeof(b), "-");
    set_text(s_rn_strip_val[4], b);

    if (s_rn_hold) set_vis(s_rn_hold, m->state == PM_RUNNING);
}

static void refresh_change(const panel_model_t *m, uint32_t bg, uint32_t fg)
{
    char b[96], n[16], d[64], t[24];
    bool tool = m->kind == PM_CONSUMABLE_TOOL;
    lv_obj_t *fgs[] = {s_ch_cap, s_ch_load, s_ch_bit, s_ch_desc, s_ch_do, s_ch_after};
    for (size_t i = 0; i < sizeof(fgs) / sizeof(fgs[0]); i++)
        lv_obj_set_style_text_color(fgs[i], lv_color_hex(fg), 0);
    lv_obj_set_style_bg_color(s_ch_rule, lv_color_hex(fg), 0);

    if (m->changes_total > 0)
        snprintf(b, sizeof(b), "%s CHANGE %d OF %d", tool ? "TOOL" : "FILAMENT",
                 LV_MIN(m->changes_done + 1, m->changes_total), m->changes_total);
    else snprintf(b, sizeof(b), "%s CHANGE", tool ? "TOOL" : "FILAMENT");
    set_text(s_ch_cap, b);

    tool_words(m->kind, m->to_load, n, sizeof(n), d, sizeof(d));
    set_text(s_ch_bit, m->to_load >= 0 ? n : "?");
    lv_obj_set_style_text_font(s_ch_bit, strlen(n) > 4 ? T_BIG : T_HERO, 0);
    lv_obj_set_pos(s_ch_bit, PAD - X(10), strlen(n) > 4 ? TOP + Y(130) : TOP + Y(70));
    set_vis(s_ch_zap, false);
    set_text(s_ch_desc, d);
    lv_obj_update_layout(s_ch_bit);
    int dx = lv_obj_get_x(s_ch_bit) + lv_obj_get_width(s_ch_bit) + X(20);
    bool art = tool && m->to_load >= 0 && bit_art_set(s_ch_art, &s_ch_art_d, m->to_load, fg, bg);
    if (!art) lv_obj_add_flag(s_ch_art, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_width(s_ch_desc, LV_MAX(X(160), W_SCR - PAD - dx - (art ? ART_CH_W + 20 : 0)));
    lv_obj_set_pos(s_ch_desc, dx, TOP + Y(190));

    // What comes out: a chip in its own color.
    bool out = m->current >= 0 && m->current != m->to_load;
    set_vis(s_ch_out, out);
    if (out) {
        uint32_t oc = item_color(m->kind, m->current);
        if (is_laser(m->kind, m->current)) snprintf(n, sizeof(n), "%s", pm_tool_kind_label(PM_TOOL_LASER));
        else pm_consumable_name(m->kind, m->current, n, sizeof(n));
        snprintf(b, sizeof(b), "%s comes out", n);
        set_text(s_ch_out_lbl, b);
        lv_obj_set_style_bg_color(s_ch_out, lv_color_hex(oc), 0);
        lv_obj_set_style_border_color(s_ch_out, lv_color_hex(fg), 0);
        lv_obj_set_style_text_color(s_ch_out_lbl, lv_color_hex(text_on(oc)), 0);
    }

    pm_consumable_name(m->kind, m->to_load, n, sizeof(n));
    pm_tool_kind_t lk = pm_tool_kind(m->kind, m->to_load);
    if (tool && lk == PM_TOOL_PROBE) snprintf(b, sizeof(b), "Fit the probe, then confirm on the machine.");
    else if (tool && lk == PM_TOOL_LASER) snprintf(b, sizeof(b), "Fit the laser module, then confirm on the machine.");
    else snprintf(b, sizeof(b), "Load %s, then confirm on the machine.", n);
    set_text(s_ch_do, b);

    if (m->job_known && m->next >= 0) {
        pm_consumable_name(m->kind, m->next, n, sizeof(n));
        item_desc(m->kind, m->next, d, sizeof(d));
        snprintf(b, sizeof(b), "After this: %s%s%s at line %s", n,
                 d[0] ? "  \xC2\xB7  " : "", d,
                 fmt_int(m->next_line, t, sizeof(t)));
    } else if (m->job_known) snprintf(b, sizeof(b), "This is the last change in this job.");
    else snprintf(b, sizeof(b), "What comes after this is not known.");
    set_text(s_ch_after, b);
}

static void refresh_alarm(const panel_model_t *m)
{
    char b[160], n[16];
    if (m->alarm_text[0]) set_text(s_al_text, m->alarm_text);
    else {
        snprintf(b, sizeof(b), "The machine reported an alarm%s%s%s.", m->state_word[0] ? " (" : "",
                 m->state_word, m->state_word[0] ? ")" : "");
        set_text(s_al_text, b);
    }
    int k = 0;
    if (m->alarm_code) k = snprintf(b, sizeof(b), "Alarm %d.  ", m->alarm_code);
    snprintf(b + k, sizeof(b) - k, "Clear it on the machine or in the app that is connected to it, then start the job again.");
    set_text(s_al_code, b);
    for (int i = 0; i < 3; i++) { fmt_pos(m, i, b, sizeof(b)); set_text(s_al_strip_val[i], b); }
    set_text(s_al_strip_val[3], pm_consumable_name(m->kind, m->current, n, sizeof(n)));
}

// ── Firmware update / restart overlay ───────────────────────────────────────
static void build_overlay(void)
{
    s_ov = box(s_root, 0, 0, W_SCR, H_SCR);
    lv_obj_set_style_bg_color(s_ov, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_ov, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_ov, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_ov, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_ov, LV_OBJ_FLAG_CLICKABLE);         // swallow touches while it shows
    s_ov_icon = lbl(s_ov, I_BIG, C_ACCENT, G_INFO);
    lv_obj_align(s_ov_icon, LV_ALIGN_TOP_MID, 0, Y(60));
    s_ov_logo = lv_image_create(s_ov);                    // "Restarting…" shows the splash's logo
    lv_image_set_src(s_ov_logo, &nuvoxel_logo);
    lv_obj_align(s_ov_logo, LV_ALIGN_TOP_MID, 0, Y(96));
    s_ov_head = lbl(s_ov, T_HEAD, C_TEXT, "");
    lv_obj_set_width(s_ov_head, W_SCR - 2 * PAD);
    lv_obj_set_style_text_align(s_ov_head, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ov_head, LV_ALIGN_TOP_MID, 0, Y(196));
    s_ov_sub = lbl(s_ov, T_BODY, C_SUBTLE, "");
    lv_obj_set_width(s_ov_sub, W_SCR - 2 * PAD);
    lv_obj_set_style_text_align(s_ov_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_ov_sub, LV_ALIGN_TOP_MID, 0, Y(272));
    s_ov_bar = lv_bar_create(s_ov);
    lv_obj_remove_style_all(s_ov_bar);
    lv_obj_set_size(s_ov_bar, W_SCR - 8 * PAD, Y(18));
    lv_obj_align(s_ov_bar, LV_ALIGN_TOP_MID, 0, Y(340));
    lv_obj_set_style_bg_color(s_ov_bar, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ov_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ov_bar, Y(9), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ov_bar, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_ov_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_ov_bar, Y(9), LV_PART_INDICATOR);
    lv_bar_set_range(s_ov_bar, 0, 100);
    lv_obj_add_flag(s_ov, LV_OBJ_FLAG_HIDDEN);
}

static void refresh_overlay(const panel_model_t *m)
{
    bool on = m->sys == PM_SYS_UPDATING || m->sys == PM_SYS_RESTARTING;
    set_vis(s_ov, on);
    if (!on) return;
    bool upd = m->sys == PM_SYS_UPDATING;
    char b[32];
    if (upd && m->sys_pct >= 0) snprintf(b, sizeof(b), "Updating firmware  %d%%", m->sys_pct);
    else snprintf(b, sizeof(b), "%s", upd ? "Updating firmware" : "Restarting\xE2\x80\xA6");
    set_text(s_ov_head, b);
    set_text(s_ov_sub, m->sys_msg);
    set_vis(s_ov_icon, upd);
    set_vis(s_ov_logo, !upd);
    set_vis(s_ov_bar, upd);
    if (upd) lv_bar_set_value(s_ov_bar, m->sys_pct < 0 ? 0 : m->sys_pct, LV_ANIM_OFF);
}

// ── Boot splash ─────────────────────────────────────────────────────────────
// The NuVoxel logo, "NuVoxel Panel" and the firmware version over everything at boot,
// after the Media Keypad's boot splash (MMKeypad firmware-idf/main/ui.c ui_splash():
// the logo centered on a full-screen layer over the already-built UI, removed by an
// LVGL timer). Here it sits on the panel's own ground rather than the keypad's white
// field, stays at least SPLASH_MIN_MS and until the machine's first status (capped
// at SPLASH_MAX_MS), then fades to the screen that is already live underneath.
// UI only: the network, the bridge and the adapter start beside it, not after it.
#define SPLASH_MIN_MS  2000
#define SPLASH_MAX_MS  4000
#define SPLASH_FADE_MS  400

static void splash_opa(void *obj, int32_t v)
{
    lv_obj_t *o = obj;
    lv_obj_set_style_bg_opa(o, (lv_opa_t)v, 0);
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *c = lv_obj_get_child(o, (int32_t)i);
        lv_obj_set_style_image_opa(c, (lv_opa_t)v, 0);
        lv_obj_set_style_text_opa(c, (lv_opa_t)v, 0);
    }
}

static void splash_gone(lv_anim_t *a)
{
    (void)a;
    lv_obj_delete(s_sp);
    s_sp = NULL;
}

static void splash_tick(lv_timer_t *t)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    uint32_t up = lv_tick_elaps(s_sp_t0);
    if (up < SPLASH_MIN_MS || (!m.have_status && up < SPLASH_MAX_MS)) return;
    lv_timer_delete(t);
    // Fade by opacity per part (ground, image, text) rather than lv_obj's whole-object
    // opa, which would render a full-screen layer for every frame of the fade.
    lv_obj_remove_flag(s_sp, LV_OBJ_FLAG_CLICKABLE);       // touches reach the screen now
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_sp);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_duration(&a, SPLASH_FADE_MS);
    lv_anim_set_exec_cb(&a, splash_opa);
    lv_anim_set_completed_cb(&a, splash_gone);
    lv_anim_start(&a);
}

static void build_splash(void)
{
    s_sp = box(s_root, 0, 0, W_SCR, H_SCR);
    lv_obj_set_style_bg_color(s_sp, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_sp, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_sp, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_sp, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_sp, LV_OBJ_FLAG_CLICKABLE);          // swallow touches while it shows

    lv_obj_t *logo = lv_image_create(s_sp);
    lv_image_set_src(logo, &nuvoxel_logo);
    lv_obj_align(logo, LV_ALIGN_TOP_MID, 0, Y(138));
    lv_obj_t *name = lbl(s_sp, T_HEAD, C_TEXT, "NuVoxel Panel");
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, Y(238));
    char b[64];
    panel_model_t pm;
    panel_model_snapshot(&pm);
    if (mc_has_machine(&pm))
        snprintf(b, sizeof(b), "Firmware %s  \xC2\xB7  %s", esp_app_get_description()->version, s_adapter->display_name);
    else snprintf(b, sizeof(b), "Firmware %s", esp_app_get_description()->version);
    lv_obj_t *ver = lbl(s_sp, T_BODY, C_MUTED, b);
    lv_obj_align(ver, LV_ALIGN_TOP_MID, 0, Y(318));

    s_sp_t0 = lv_tick_get();
    lv_timer_create(splash_tick, 100, NULL);
    // One white-headed sweep in the logo's blue, then the ring goes back to its state.
    halo_sweep((halo_rgb_t){0x3A, 0x81, 0xC3}, 1600);
}

// ── Settings (long-press the status bar) ────────────────────────────────────
// The panel's own settings, in pages like the Keypad's: Display, Network,
// Machine, Diagnostics, Firmware, About. Nothing here moves the machine.
static lv_obj_t *button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    surface(b, Y(14), true);
    lv_obj_set_style_bg_opa(b, OPA_SURFACE_PRESS, LV_STATE_PRESSED);
    lv_obj_t *l = lbl(b, T_BODY, C_TEXT, text);
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    return b;
}

static void button_text(lv_obj_t *b, const char *text)
{
    set_text(lv_obj_get_child(b, 0), text);
}

static lv_obj_t *field(lv_obj_t *parent, int x, int y, int w, const char *placeholder, bool password);

static void kb_show(lv_obj_t *ta)
{
    lv_keyboard_set_textarea(s_set_kb, ta);
    set_vis(s_set_kb, ta != NULL);
#if CONFIG_FILLA_PANEL_SCREEN_320                // the page keeps clear of the keyboard
    static lv_obj_t *pg;
    if (ta) pg = lv_obj_get_parent(ta);
    if (!pg) return;
    lv_obj_set_height(pg, H_SCR - BAR_H - 30 - (ta ? Y(214) : 0));
    lv_obj_update_layout(pg);
    if (ta) lv_obj_scroll_to_view(ta, LV_ANIM_OFF);
#endif
}

static void ta_event(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) kb_show(lv_event_get_target(e));
}

static void kb_event(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY || c == LV_EVENT_CANCEL) kb_show(NULL);
}

static lv_obj_t *field(lv_obj_t *parent, int x, int y, int w, const char *placeholder, bool password)
{
    lv_obj_t *t = lv_textarea_create(parent);
    lv_obj_set_pos(t, x, y);
    lv_obj_set_size(t, w, Y(52));
    lv_textarea_set_one_line(t, true);
    lv_textarea_set_password_mode(t, password);
    lv_textarea_set_placeholder_text(t, placeholder);
    lv_obj_set_style_text_font(t, T_BODY, 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(C_GLASS), 0);
    lv_obj_set_style_bg_opa(t, OPA_SURFACE_ACTIVE, 0);
    lv_obj_set_style_border_width(t, 0, 0);
    lv_obj_set_style_radius(t, Y(12), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(C_MUTED), LV_PART_TEXTAREA_PLACEHOLDER);
#if CONFIG_FILLA_PANEL_SCREEN_320
    lv_obj_set_scrollbar_mode(t, LV_SCROLLBAR_MODE_OFF);
#endif
    lv_obj_add_event_cb(t, ta_event, LV_EVENT_ALL, NULL);
    return t;
}

// A page's message line: what the last button did, or why it could not.
static void msg(lv_obj_t *l, const char *text, uint32_t color)
{
    set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
}

static lv_obj_t *text_block(lv_obj_t *parent, int x, int y, int w)
{
    lv_obj_t *l = lbl(parent, T_SMALL, C_SUBTLE, "");
    lv_obj_set_width(l, w);
    lv_obj_set_pos(l, x, y);
    return l;
}

// ── pages ──
enum { PG_DISPLAY, PG_NETWORK, PG_SHELF, PG_MACHINE, PG_PRINTER, PG_DIAG, PG_FIRMWARE, PG_ABOUT, PG_N };
static const char *const PG_NAME[PG_N] = {"Display", "Network", "Shelf", "Machine", "Printer", "Diagnostics", "Firmware", "About"};
#define RAIL_X  PAD
#define RAIL_W  L(180, 84)
#define PG_X    (RAIL_X + RAIL_W + PAD)
#define PG_Y    L(62, 30)
#define PG_W    (W_SCR - PG_X - PAD)
#define PG_H    (H_SCR - BAR_H - PG_Y)
static lv_obj_t *s_pg[PG_N], *s_tab[PG_N];
static int s_page;

static void show_page(int p)
{
    s_page = p;
    kb_show(NULL);
    for (int i = 0; i < PG_N; i++) {
        set_vis(s_pg[i], i == p);
        surface(s_tab[i], Y(14), i == p);
        lv_obj_set_style_bg_opa(s_tab[i], i == p ? OPA_SURFACE_PRESS : OPA_SURFACE, 0);
    }
    if (p == PG_FIRMWARE) update_list_now();
}

// The tabs, without the one about a shelf when there is none.
static void rail(void)
{
#if CONFIG_FILLA_PANEL_SHELF
    bool shelf = shelf_present();
#else
    bool shelf = false;
#endif
    const int step = shelf ? 45 : L(52, 26);
    for (int i = 0, n = 0; i < PG_N; i++) {
        set_vis(s_tab[i], i != PG_SHELF || shelf);
        lv_obj_set_y(s_tab[i], PG_Y + n * step);
        lv_obj_set_height(s_tab[i], step - L(5, 2));
        n += i != PG_SHELF || shelf;
    }
}

static void tab_cb(lv_event_t *e) { show_page((int)(intptr_t)lv_event_get_user_data(e)); }

// ── Display: brightness, dimming when idle, orientation, halo ──
static const char *const OPT_DIM[PREFS_DIM_AFTER_N] = {"Never", "After 1 min", "After 5 min", "After 15 min", "After 30 min"};
static const char *const OPT_IDLE[PREFS_IDLE_N] = {"Screen off", "5%", "10%", "25%"};
static const uint8_t HALO_STEPS[] = {0, 10, 25, 50, 75, 100};
#define HALO_STEPS_N (sizeof(HALO_STEPS) / sizeof(HALO_STEPS[0]))
static lv_obj_t *s_d_slider, *s_d_bval, *s_d_dim, *s_d_idle, *s_d_flip, *s_d_halo;
#if CONFIG_FILLA_PANEL_SHELF
static const char *const OPT_MAIN[MAIN_N] = {"Automatic", "Shelf", "Machine"};
static const char *const OPT_MAIN_SAYS[MAIN_N] = {"The machine during a job",
                                                  "Also during a job", "Also when it is idle"};
static lv_obj_t *s_d_main, *s_d_main_says, *s_d_row[4], *s_d_row_l[4];
#endif
static main_state_t s_main;          // the shelf or the machine (main_screen.h)
static bool s_dimmed;                // the screen is at its idle level now

static void display_show(const prefs_t *p)
{
    char b[24];
    snprintf(b, sizeof(b), "%u%%", p->brightness);
    set_text(s_d_bval, b);
    button_text(s_d_dim, OPT_DIM[p->dim_after]);
    button_text(s_d_idle, OPT_IDLE[p->idle_level]);
    button_text(s_d_flip, p->flipped ? "Upside down" : "Upright");
    if (p->halo == 0) snprintf(b, sizeof(b), "Off");
    else snprintf(b, sizeof(b), "%u%%", p->halo);
    button_text(s_d_halo, b);
#if CONFIG_FILLA_PANEL_SHELF
    // Only a Panel with a shelf has two things to show. The rows close up to fit one more.
    bool two = shelf_present();
    button_text(s_d_main, OPT_MAIN[p->main_screen]);
    set_text(s_d_main_says, OPT_MAIN_SAYS[p->main_screen]);
    set_vis(lv_obj_get_parent(s_d_main_says), two);
    set_vis(s_d_main, two);
    for (int i = 0; i < 4; i++) {
        int y = two ? 130 + 58 * i : 84 + 64 * i;
        lv_obj_set_y(s_d_row[i], y);
        lv_obj_set_y(s_d_row_l[i], y + 12);
    }
#endif
}

static void bright_cb(lv_event_t *e)
{
    prefs_t p;
    prefs_get(&p);
    p.brightness = (uint8_t)lv_slider_get_value(lv_event_get_target(e));
    bsp_set_backlight(p.brightness);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) prefs_set(&p);
    else { char b[8]; snprintf(b, sizeof(b), "%u%%", p.brightness); set_text(s_d_bval, b); }
}

static void cycle_cb(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_current_target(e);
    prefs_t p;
    prefs_get(&p);
    if (t == s_d_dim) p.dim_after = (p.dim_after + 1) % PREFS_DIM_AFTER_N;
    else if (t == s_d_idle) p.idle_level = (p.idle_level + 1) % PREFS_IDLE_N;
    else if (t == s_d_flip) { p.flipped = !p.flipped; bsp_apply_orientation(p.flipped ? 2 : 0); }
    else if (t == s_d_halo) {
        size_t i = 0;
        while (i < HALO_STEPS_N && HALO_STEPS[i] != p.halo) i++;
        p.halo = HALO_STEPS[(i + 1) % HALO_STEPS_N];
        halo_set_brightness(p.halo);
    }
#if CONFIG_FILLA_PANEL_SHELF
    else if (t == s_d_main) { p.main_screen = (p.main_screen + 1) % MAIN_N; s_main.peek = PEEK_NONE; s_seen_version = UINT32_MAX; }
#endif
    prefs_set(&p);
    display_show(&p);
}

static lv_obj_t *cycler(lv_obj_t *pg, int y, const char *name)
{
    lv_obj_set_pos(lbl(pg, T_BODY, C_SUBTLE, name), 0, y + Y(12));
    lv_obj_t *b = button(pg, PG_W - X(260), y, X(260), Y(52), "", cycle_cb);
    return b;
}

static void build_display(lv_obj_t *pg)
{
    lv_obj_set_pos(lbl(pg, T_CAPTION, C_MUTED, "SCREEN BRIGHTNESS"), 0, 0);
    s_d_slider = lv_slider_create(pg);
    lv_obj_set_pos(s_d_slider, X(8), Y(40));
    lv_obj_set_size(s_d_slider, PG_W - X(120), Y(16));
    lv_slider_set_range(s_d_slider, 10, 100);
    lv_obj_set_style_bg_color(s_d_slider, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_d_slider, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_d_slider, lv_color_hex(C_TEXT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_d_slider, Y(10), LV_PART_KNOB);
    lv_obj_add_event_cb(s_d_slider, bright_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_d_slider, bright_cb, LV_EVENT_RELEASED, NULL);
    s_d_bval = lbl(pg, T_BODY, C_TEXT, "");
    lv_obj_set_pos(s_d_bval, PG_W - X(80), Y(32));
    s_d_dim  = cycler(pg, Y(84),  "Dim when idle");
    s_d_idle = cycler(pg, Y(148), "Dimmed level");
    s_d_flip = cycler(pg, Y(212), "Screen");
    s_d_halo = cycler(pg, Y(276), "Halo light");
#if CONFIG_FILLA_PANEL_SHELF
    lv_obj_t *const rows[] = {s_d_dim, s_d_idle, s_d_flip, s_d_halo};
    for (int i = 0; i < 4; i++) { s_d_row[i] = rows[i]; s_d_row_l[i] = lv_obj_get_child(pg, lv_obj_get_index(rows[i]) - 1); }
    lv_obj_t *t = box(pg, 0, 72, PG_W - 270, 52);
    lbl(t, T_BODY, C_SUBTLE, "Main screen");
    s_d_main_says = lbl(t, T_SMALL, C_MUTED, "");
    lv_obj_set_y(s_d_main_says, 28);
    s_d_main = button(pg, PG_W - 260, 72, 260, 52, "", cycle_cb);
#endif
#if CONFIG_FILLA_PANEL_SCREEN_320
    lv_obj_add_flag(s_d_halo, LV_OBJ_FLAG_HIDDEN);              // it has no light ring
    lv_obj_add_flag(lv_obj_get_child(pg, -2), LV_OBJ_FLAG_HIDDEN);
#endif
}

// Dim or switch off after the chosen idle time; a touch, or anything the machine
// does, wakes it. The touch that wakes it is swallowed, so it never presses a button.
static lv_obj_t *s_wake;

static void wake_cb(lv_event_t *e)
{
    (void)e;
    lv_display_trigger_activity(NULL);
    set_vis(s_wake, false);
}

static void idle_tick(const panel_model_t *m)
{
    static pm_state_t last_state;
    static bool last_job, last_alarm;
    static pm_sys_t last_sys;
    bool alarm = m->alarm_code != 0;
    if (m->state != last_state || m->job_active != last_job || alarm != last_alarm || m->sys != last_sys)
        lv_display_trigger_activity(NULL);
    last_state = m->state; last_job = m->job_active; last_alarm = alarm; last_sys = m->sys;

    prefs_t p;
    prefs_get(&p);
    uint32_t after_ms = (uint32_t)PREFS_DIM_AFTER_MIN[p.dim_after] * 60000u;
    bool want_dim = after_ms && lv_display_get_inactive_time(NULL) >= after_ms;
    if (want_dim && !s_dimmed) {
        s_dimmed = true;
        bsp_set_backlight(PREFS_IDLE_PCT[p.idle_level]);
        set_vis(s_wake, true);
    } else if (!want_dim && s_dimmed) {
        s_dimmed = false;
        bsp_set_backlight(p.brightness);
        set_vis(s_wake, false);
    }
}

static void build_wake(void)
{
    s_wake = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_wake);
    lv_obj_set_size(s_wake, W_SCR, H_SCR);
    lv_obj_add_flag(s_wake, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_wake, wake_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_flag(s_wake, LV_OBJ_FLAG_HIDDEN);
}

// ── Network: Wi-Fi join, and what the panel is on ──
static lv_obj_t *s_n_info;

static void save_wifi(lv_event_t *e)
{
    (void)e;
    char code[32], m[112];
    const char *ssid = lv_textarea_get_text(s_set_ssid);
    if (!ssid[0]) { msg(s_set_msg, "Type the network name first.", C_WARN); return; }
    bool ok = panel_wifi_change(ssid, lv_textarea_get_text(s_set_pass), code, m, sizeof(m));
    lv_textarea_set_text(s_set_pass, "");
    kb_show(NULL);
    if (ok) msg(s_set_msg, "Saved. Joining\xE2\x80\xA6", C_GREEN);
    else msg(s_set_msg, m, C_WARN);
}

static void forget_wifi(lv_event_t *e)
{
    (void)e;
    char code[32], m[112];
    kb_show(NULL);
    if (panel_wifi_change(NULL, NULL, code, m, sizeof(m))) {
        lv_textarea_set_text(s_set_ssid, "");
        msg(s_set_msg, "Panel Wi-Fi forgotten.", C_GREEN);
    } else {
        msg(s_set_msg, m, C_WARN);
    }
}

// ── Machine controls (Panel settings > Diagnostics > Machine controls) ──────────────────
// Stop, jog, unlock, reset. Whether the screen may move the machine is the adapter's
// call (the Z1's z1_policy.h, after Chris (didlawowo)'s OpenSpindle Pi panel): a
// greyed control says why. A press sends one command; nothing repeats.
static lv_obj_t *s_ct, *s_ct_stop, *s_ct_jog[6], *s_ct_unlock, *s_ct_reset, *s_ct_msg;
static lv_obj_t *s_ct_step[3], *s_ct_speed[3];
static const float k_steps[3] = {0.1f, 1.0f, 10.0f}, k_speeds[3] = {0.02f, 0.10f, 0.25f};
static int s_ct_step_i = 1, s_ct_speed_i = 1;
static int64_t s_ct_reset_armed_us, s_ct_msg_us;
static const char k_jog_axis[6] = {'Y', 'X', 'X', 'Y', 'Z', 'Z'};
static const int  k_jog_dir[6] = {1, -1, 1, -1, 1, -1};

static lv_obj_t *ctl_button(lv_obj_t *parent, int x, int y, int w, int h, const char *text, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    surface(b, Y(14), true);
    lv_obj_set_style_bg_opa(b, OPA_SURFACE_PRESS, LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_t *l = lbl(b, T_BODY, C_TEXT, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static void ct_result(const char *what, const char *why)
{
    char b[128];
    if (why) snprintf(b, sizeof(b), "%s not sent: %s.", what, why);
    else snprintf(b, sizeof(b), "%s sent.", what);
    set_text(s_ct_msg, b);
    lv_obj_set_style_text_color(s_ct_msg, lv_color_hex(why ? C_WARN : C_GREEN), 0);
    s_ct_msg_us = esp_timer_get_time();
}

static void ct_stop(lv_event_t *e)   { (void)e; ct_result("Stop", s_adapter->stop()); }
static void ct_unlock(lv_event_t *e) { (void)e; ct_result("Unlock", s_adapter->unlock()); }

static void ct_reset(lv_event_t *e)
{
    (void)e;
    int64_t now = esp_timer_get_time();
    int64_t age = now - s_ct_reset_armed_us;
    if (s_ct_reset_armed_us && age < 5000000) {
        if (age < 600000) return;              // a double tap is not a confirmation
        s_ct_reset_armed_us = 0;
        ct_result("Reset", s_adapter->reset());
        return;
    }
    s_ct_reset_armed_us = now;
    set_text(s_ct_msg, "Reset restarts the machine's controller. Tap Reset again to confirm.");
    lv_obj_set_style_text_color(s_ct_msg, lv_color_hex(C_WARN), 0);
    s_ct_msg_us = now;
}

static void ct_jog(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    char what[32];
    snprintf(what, sizeof(what), "Jog %c%s%g mm", k_jog_axis[i], k_jog_dir[i] > 0 ? "+" : "-", (double)k_steps[s_ct_step_i]);
    ct_result(what, s_adapter->jog(k_jog_axis[i], k_jog_dir[i] * k_steps[s_ct_step_i], k_speeds[s_ct_speed_i]));
}

static void ct_mark(lv_obj_t **row, int sel)
{
    for (int i = 0; i < 3; i++) lv_obj_set_style_bg_opa(row[i], i == sel ? OPA_SURFACE_PRESS * 2 : OPA_SURFACE, 0);
}
static void ct_step(lv_event_t *e)  { s_ct_step_i = (int)(intptr_t)lv_event_get_user_data(e); ct_mark(s_ct_step, s_ct_step_i); }
static void ct_speed(lv_event_t *e) { s_ct_speed_i = (int)(intptr_t)lv_event_get_user_data(e); ct_mark(s_ct_speed, s_ct_speed_i); }

static lv_obj_t *s_ct_gp, *s_ct_gp_sw;
static lv_timer_t *s_gj_timer;

// ── The gamepad, jogging the machine from the panel ─────────────────────────
// NuVoxel Machines' Step mode for a physical Z1 (its docs/gamepad-prototype.md),
// on the panel's own jog: finite single-axis $J steps under z1_policy's rules.
//   Arm (the switch) with the sticks centered and nothing pressed. Never kept.
//   Hold LB, then the left stick or D-pad: one X/Y step; right stick up/down: one Z
//   step. Return to center before the next; the next waits for the machine to report
//   Idle after this one.
//   RB + D-pad left/right: step size. L3: speed. B or X: Stop, and disarm.
//   Disarmed by: the pad disconnecting, the screen closing, a program starting.
// Meanwhile Spinnvill is sent no pad (gamepad_set_local).
enum { GB_A, GB_B, GB_X, GB_Y, GB_LB, GB_RB, GB_LT, GB_RT, GB_BACK, GB_START, GB_L3, GB_R3,
       GB_UP, GB_DOWN, GB_LEFT, GB_RIGHT };
#define GJ_ON   0.6f    // stick past this: a step
#define GJ_REST 0.25f   // every stick inside this: centered again
static uint32_t s_gj_prev;          // buttons last tick
static bool     s_gj_wait_center;   // a step was sent: back to center first
static int64_t  s_gj_sent_us;       // when the last step was sent

static bool gj_centered(const rgp_pad_t *p)
{
    for (int i = 0; i < 4; i++) if (fabsf(p->axes[i]) > GJ_REST) return false;
    return !(p->buttons & ((1u << GB_UP) | (1u << GB_DOWN) | (1u << GB_LEFT) | (1u << GB_RIGHT)));
}

static void gj_disarm(const char *why)
{
    if (!gamepad_local()) return;
    gamepad_set_local(false);
    if (s_gj_timer) { lv_timer_delete(s_gj_timer); s_gj_timer = NULL; }
    if (s_ct_gp_sw) lv_obj_remove_state(s_ct_gp_sw, LV_STATE_CHECKED);
    if (why) ct_result("Gamepad disarmed", why);
}

static void gj_tick(lv_timer_t *t)
{
    (void)t;
    rgp_pad_t p;
    gamepad_pad(&p);
    if (!p.connected) { gj_disarm("the gamepad disconnected"); return; }
    uint32_t b = p.buttons, pressed = b & ~s_gj_prev;
    s_gj_prev = b;
    if (pressed & ((1u << GB_B) | (1u << GB_X))) {
        ct_result("Stop", s_adapter->stop());
        gj_disarm(NULL);
        return;
    }
    if (pressed & (1u << GB_L3)) { s_ct_speed_i = (s_ct_speed_i + 1) % 3; ct_mark(s_ct_speed, s_ct_speed_i); }
    bool lb = b & (1u << GB_LB), rb = b & (1u << GB_RB);
    if (rb && !lb) {
        if ((pressed & (1u << GB_LEFT)) && s_ct_step_i > 0) s_ct_step_i--;
        if ((pressed & (1u << GB_RIGHT)) && s_ct_step_i < 2) s_ct_step_i++;
        ct_mark(s_ct_step, s_ct_step_i);
        s_gj_wait_center = true;
        return;
    }
    if (s_gj_wait_center) { if (gj_centered(&p)) s_gj_wait_center = false; return; }
    if (!lb) return;

    // One axis, by the D-pad or the stick pushed furthest (y is down on a gamepad).
    char axis = 0; int dir = 0;
    float lx = p.axes[0], ly = p.axes[1], ry = p.axes[3];
    if (b & (1u << GB_UP))         { axis = 'Y'; dir = 1; }
    else if (b & (1u << GB_DOWN))  { axis = 'Y'; dir = -1; }
    else if (b & (1u << GB_LEFT))  { axis = 'X'; dir = -1; }
    else if (b & (1u << GB_RIGHT)) { axis = 'X'; dir = 1; }
    else if (fabsf(ry) > GJ_ON && fabsf(ry) >= fabsf(lx) && fabsf(ry) >= fabsf(ly)) { axis = 'Z'; dir = ry < 0 ? 1 : -1; }
    else if (fabsf(lx) > GJ_ON && fabsf(lx) >= fabsf(ly)) { axis = 'X'; dir = lx > 0 ? 1 : -1; }
    else if (fabsf(ly) > GJ_ON) { axis = 'Y'; dir = ly < 0 ? 1 : -1; }
    if (!axis) return;

    // The last step done: the machine reported Idle after it was sent.
    panel_model_t m;
    panel_model_snapshot(&m);
    int64_t now = esp_timer_get_time();
    if (s_gj_sent_us) {
        int64_t status_at = now - (int64_t)m.status_age_ms * 1000;
        if (!m.have_status || m.state != PM_IDLE || status_at < s_gj_sent_us + 250000) return;
    }
    char what[32];
    float mm = dir * k_steps[s_ct_step_i];
    snprintf(what, sizeof(what), "Gamepad: jog %c%s%g mm", axis, dir > 0 ? "+" : "-", (double)k_steps[s_ct_step_i]);
    const char *why = s_adapter->jog(axis, mm, k_speeds[s_ct_speed_i]);
    ct_result(what, why);
    s_gj_wait_center = true;
    if (!why) s_gj_sent_us = now;
}

static void ct_gp_cb(lv_event_t *e)
{
    (void)e;
    if (!lv_obj_has_state(s_ct_gp_sw, LV_STATE_CHECKED)) { gj_disarm(NULL); ct_result("Gamepad disarmed", NULL); return; }
    rgp_pad_t p;
    gamepad_pad(&p);
    const char *why = !p.connected ? "no gamepad connected"
                    : (!gj_centered(&p) || p.buttons) ? "center the sticks and let go of every button"
                    : s_adapter->manual_refusal(true);
    if (why) {
        lv_obj_remove_state(s_ct_gp_sw, LV_STATE_CHECKED);
        ct_result("Gamepad not armed", why);
        return;
    }
    s_gj_prev = p.buttons;
    s_gj_wait_center = false;
    s_gj_sent_us = 0;
    gamepad_set_local(true);
    s_gj_timer = lv_timer_create(gj_tick, 40, NULL);
    ct_result("Gamepad armed: hold LB to jog", NULL);
}

static void close_controls(lv_event_t *e) { (void)e; s_ct_reset_armed_us = 0; gj_disarm(NULL); set_vis(s_ct, false); }

static void open_controls(lv_event_t *e)
{
    (void)e;
    s_ct_reset_armed_us = 0;
    s_ct_msg_us = 0;
    set_vis(s_set, false);
    set_vis(s_ct, true);
}

static void build_controls(void)
{
    if (!s_adapter->stop) return;
    s_ct = box(s_root, 0, BAR_H, W_SCR, H_SCR - BAR_H);
    lv_obj_set_style_bg_color(s_ct, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_ct, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_ct, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_ct, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_ct, LV_OBJ_FLAG_CLICKABLE);
#if !CONFIG_FILLA_PANEL_SCREEN_320                 // there the message has the title's place
    lv_obj_set_pos(lbl(s_ct, T_TITLE, C_TEXT, "Machine controls"), PAD, Y(6));
#endif
    ctl_button(s_ct, W_SCR - PAD - X(140), 2, X(140), Y(48), "Close", close_controls, NULL);

    s_ct_stop = ctl_button(s_ct, PAD, L(62, 32), L(200, 70), L(150, 72), "STOP", ct_stop, NULL);
    lv_obj_set_style_bg_color(s_ct_stop, lv_color_hex(C_RED), 0);
    lv_obj_set_style_bg_opa(s_ct_stop, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(s_ct_stop, LV_OPA_70, LV_STATE_PRESSED);
    s_ct_unlock = ctl_button(s_ct, PAD, L(226, 108), L(200, 70), L(56, 30), "Unlock", ct_unlock, NULL);
    s_ct_reset = ctl_button(s_ct, PAD, L(292, 142), L(200, 70), L(56, 30), "Reset", ct_reset, NULL);

    static const char *const jl[6] = {"Y+", "X\xE2\x88\x92", "X+", "Y\xE2\x88\x92", "Z+", "Z\xE2\x88\x92"};
    static const int jx[6] = {L(330, 144), L(245, 90), L(415, 198), L(330, 144), L(520, 260), L(520, 260)},
                     jy[6] = {L(62, 32), L(140, 66), L(140, 66), L(218, 100), L(62, 32), L(218, 100)};
    for (int i = 0; i < 6; i++) s_ct_jog[i] = ctl_button(s_ct, jx[i], jy[i], L(80, 50), L(70, 31), jl[i], ct_jog, (void *)(intptr_t)i);

    static const char *const sl[3] = {"0.1", "1", "10"}, *const vl[3] = {"2%", "10%", "25%"};
    lv_obj_set_pos(lbl(s_ct, T_CAPTION, C_MUTED, "STEP, MM"), L(622, 90), L(62, 134));
    lv_obj_set_pos(lbl(s_ct, T_CAPTION, C_MUTED, "SPEED"), L(622, 202), L(156, 134));
    for (int i = 0; i < 3; i++) {
        s_ct_step[i] = ctl_button(s_ct, L(622, 90) + i * L(52, 36), L(88, 148), L(48, 33), L(52, 24), sl[i], ct_step, (void *)(intptr_t)i);
        s_ct_speed[i] = ctl_button(s_ct, L(622, 202) + i * L(52, 36), L(182, 148), L(48, 36) - L(0, 3), L(52, 24), vl[i], ct_speed, (void *)(intptr_t)i);
    }
    ct_mark(s_ct_step, s_ct_step_i);
    ct_mark(s_ct_speed, s_ct_speed_i);

    s_ct_msg = lbl(s_ct, T_SMALL, C_MUTED, "");
    lv_obj_set_width(s_ct_msg, L(W_SCR - 2 * PAD - 230, W_SCR - 3 * PAD - X(140)));
    lv_obj_set_pos(s_ct_msg, L(245, PAD), L(300, 1));

    // The gamepad, on or off: off, the panel forwards it as disconnected.
    lv_obj_t *gc = box(s_ct, PAD, L(362, 178), W_SCR - 2 * PAD, L(58, 30));
    surface(gc, Y(14), false);
    lv_obj_t *gi = icon(gc, &fp_icon_gamepad_26, C_TEXT);
    lv_obj_align(gi, LV_ALIGN_LEFT_MID, X(16), 0);
#if !CONFIG_FILLA_PANEL_SCREEN_320                 // the icon says it there
    lv_obj_align(lbl(gc, T_BODY, C_TEXT, "Gamepad jog"), LV_ALIGN_LEFT_MID, X(56), 0);
#endif
    s_ct_gp = lbl(gc, T_SMALL, C_SUBTLE, "");
    lv_obj_align(s_ct_gp, LV_ALIGN_LEFT_MID, L(216, 40), 0);
    s_ct_gp_sw = lv_switch_create(gc);
    lv_obj_set_size(s_ct_gp_sw, X(72), Y(38));
    lv_obj_align(s_ct_gp_sw, LV_ALIGN_RIGHT_MID, -X(16), 0);
    lv_obj_set_style_bg_color(s_ct_gp_sw, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ct_gp_sw, lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_ct_gp_sw, ct_gp_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_flag(s_ct, LV_OBJ_FLAG_HIDDEN);
}

static void ct_enable(lv_obj_t *b, bool on)
{
    if (on) lv_obj_remove_state(b, LV_STATE_DISABLED);
    else lv_obj_add_state(b, LV_STATE_DISABLED);
}

static void refresh_controls(const panel_model_t *m)
{
    if (!s_ct || lv_obj_has_flag(s_ct, LV_OBJ_FLAG_HIDDEN)) return;
    gamepad_info_t g;
    gamepad_info(&g);
    char gb[64];
    if (m->job_active) gj_disarm("a program started");
    if (gamepad_local()) snprintf(gb, sizeof(gb), "Armed: LB + stick to jog, B to stop");
    else if (!g.paired) snprintf(gb, sizeof(gb), "None paired: Settings, Machine");
    else if (g.connected && g.battery >= 0) snprintf(gb, sizeof(gb), "Connected, battery %d%%", g.battery);
    else snprintf(gb, sizeof(gb), g.connected ? "Connected, not armed" : "Paired, not connected");
    set_text(s_ct_gp, gb);
    const char *jog_why = s_adapter->manual_refusal(true), *why = s_adapter->manual_refusal(false);
    ct_enable(s_ct_stop, m->link == PM_LINK_UP);
    for (int i = 0; i < 6; i++) ct_enable(s_ct_jog[i], !jog_why);
    ct_enable(s_ct_unlock, !why);
    ct_enable(s_ct_reset, !why);
    int64_t now = esp_timer_get_time();
    if (s_ct_reset_armed_us && now - s_ct_reset_armed_us >= 5000000) s_ct_reset_armed_us = 0;
    if (s_ct_msg_us && now - s_ct_msg_us < 4000000) return;   // the last press's result, for a few seconds
    char b[160];
    if (why) snprintf(b, sizeof(b), "Jog, unlock and reset are off: %s.", why);
    else if (jog_why) snprintf(b, sizeof(b), "Jog is off: %s.", jog_why);
    else snprintf(b, sizeof(b), "Ready. Stop always works.");
    set_text(s_ct_msg, b);
    lv_obj_set_style_text_color(s_ct_msg, lv_color_hex(why || jog_why ? C_MUTED : C_GREEN), 0);
}

// ── Machine diagnostics (Panel settings > Diagnostics > Machine diagnostics) ─
// What the machine maker's own Diagnose page shows: switch the machine's outputs,
// watch its switches and sensors, read its temperatures, and test the 3D probe.
// The adapter names everything (machine_adapter.h, md_layout_t) and decides when an
// output may go on; closing the screen puts back every output it changed.
#define DG_CW   ((W_SCR - 2 * PAD - X(16)) / 2)
#define DG_IW   ((W_SCR - 2 * PAD - 2 * X(12)) / 3)
static lv_obj_t *s_dg, *s_dg_msg, *s_dg_body;
static lv_obj_t *s_dg_sw[MD_MAX], *s_dg_sl[MD_MAX], *s_dg_val[MD_MAX];
static lv_obj_t *s_dg_in[MD_MAX], *s_dg_read[MD_MAX], *s_dg_probe, *s_dg_probe_btn;
static int s_dg_level[MD_MAX];
static int64_t s_dg_pending_us[MD_MAX], s_dg_msg_us;

static void dg_result(const char *what, const char *why)
{
    char b[160];
    if (why) snprintf(b, sizeof(b), "%s: not sent, %s.", what, why);
    else snprintf(b, sizeof(b), "%s: sent.", what);
    set_text(s_dg_msg, b);
    lv_obj_set_style_text_color(s_dg_msg, lv_color_hex(why ? C_WARN : C_GREEN), 0);
    s_dg_msg_us = esp_timer_get_time();
}

static void dg_level_text(int i)
{
    const md_output_t *o = &s_adapter->diag->out[i];
    char b[24];
    snprintf(b, sizeof(b), "%d %s", s_dg_level[i], o->unit);
    set_text(s_dg_val[i], b);
}

// Switch output i on (at its slider's level) or off, and say what happened.
static void dg_switch(int i, bool on)
{
    const md_output_t *o = &s_adapter->diag->out[i];
    char what[48];
    if (on && o->max) snprintf(what, sizeof(what), "%s on at %d %s", o->name, s_dg_level[i], o->unit);
    else snprintf(what, sizeof(what), "%s %s", o->name, on ? "on" : "off");
    const char *why = s_adapter->diag_set(i, on, s_dg_level[i]);
    dg_result(what, why);
    if (!why) s_dg_pending_us[i] = esp_timer_get_time();
    // Refused: the switch goes back to what the machine says.
    else if (on) lv_obj_remove_state(s_dg_sw[i], LV_STATE_CHECKED);
    else lv_obj_add_state(s_dg_sw[i], LV_STATE_CHECKED);
}

// A momentary output (a laser pulse): on while the finger is down, off when it lifts
// or slides off. The adapter ends it anyway after a few seconds.
static void dg_hold_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    bool down = lv_event_get_code(e) == LV_EVENT_PRESSED;
    const md_output_t *o = &s_adapter->diag->out[i];
    char what[48];
    snprintf(what, sizeof(what), "%s %s", o->name, down ? "on" : "off");
    const char *why = s_adapter->diag_set(i, down, 0);
    if (down || why) dg_result(what, why);
}

static void dg_sw_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    dg_switch(i, lv_obj_has_state(s_dg_sw[i], LV_STATE_CHECKED));
}

static void dg_sl_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    s_dg_level[i] = lv_slider_get_value(s_dg_sl[i]);
    dg_level_text(i);
    // A new level reaches the machine when the finger lifts, if the output is on.
    if (lv_event_get_code(e) == LV_EVENT_RELEASED && lv_obj_has_state(s_dg_sw[i], LV_STATE_CHECKED)) dg_switch(i, true);
}

static void dg_probe_cb(lv_event_t *e)
{
    (void)e;
    int i = s_adapter->diag->probe_out;
    bool on = !lv_obj_has_state(s_dg_sw[i], LV_STATE_CHECKED);
    if (on) lv_obj_add_state(s_dg_sw[i], LV_STATE_CHECKED);
    else lv_obj_remove_state(s_dg_sw[i], LV_STATE_CHECKED);
    dg_switch(i, on);
}

static lv_obj_t *dg_card(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *c = box(parent, x, y, w, h);
    surface(c, Y(14), false);
    return c;
}

static lv_obj_t *dg_dot(lv_obj_t *parent, int x, int y)
{
    lv_obj_t *d = box(parent, x, y, X(18), Y(18));
    lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(d, lv_color_hex(C_TRACK), 0);
    return d;
}

static void close_diagnostics(lv_event_t *e)
{
    (void)e;
    if (!s_dg || lv_obj_has_flag(s_dg, LV_OBJ_FLAG_HIDDEN)) return;
    s_adapter->diag_open(false);
    set_vis(s_dg, false);
}

static void open_diagnostics(lv_event_t *e)
{
    (void)e;
    const md_layout_t *L = s_adapter->diag;
    for (int i = 0; i < L->n_out; i++) {
        s_dg_pending_us[i] = 0;
        if (!L->out[i].momentary) lv_obj_remove_state(s_dg_sw[i], LV_STATE_CHECKED);
    }
    s_dg_msg_us = 0;
    lv_obj_scroll_to_y(s_dg_body, 0, LV_ANIM_OFF);
    s_adapter->diag_open(true);
    set_vis(s_set, false);
    set_vis(s_dg, true);
}

static void build_diagnostics(void)
{
    if (!s_adapter->diag) return;
    const md_layout_t *L = s_adapter->diag;
    s_dg = box(s_root, 0, BAR_H, W_SCR, H_SCR - BAR_H);
    lv_obj_set_style_bg_color(s_dg, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_dg, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_dg, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_dg, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_dg, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(lbl(s_dg, T_TITLE, C_TEXT, "Machine diagnostics"), PAD, Y(6));
    button(s_dg, W_SCR - PAD - X(140), 2, X(140), Y(48), "Close", close_diagnostics);
    s_dg_msg = lbl(s_dg, T_SMALL, C_MUTED, "");
    lv_obj_set_width(s_dg_msg, W_SCR - 2 * PAD);
    lv_obj_set_pos(s_dg_msg, PAD, Y(58));

    // Everything else scrolls.
    s_dg_body = box(s_dg, 0, Y(92), W_SCR, H_SCR - BAR_H - Y(92));
    // box() leaves it unclickable, and LVGL gives a drag only to clickable objects:
    // without this it lands on the backdrop, which cannot scroll.
    lv_obj_add_flag(s_dg_body, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(s_dg_body, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_scroll_dir(s_dg_body, LV_DIR_VER);
    lv_obj_t *b = s_dg_body;
    int y = 0;

    lv_obj_t *warn = lbl(b, T_SMALL, C_SUBTLE,
                         "For checking the machine. An output stays on until you switch it off or close this "
                         "screen, which puts back everything it changed.");
    lv_obj_set_width(warn, W_SCR - 2 * PAD);
    lv_obj_set_pos(warn, PAD, y);
    y += L(62, 48);

    // Outputs, two to a row; a row is as tall as its taller card.
    for (int i = 0; i < L->n_out; i += 2) {
        int h = (L->out[i].max || (i + 1 < L->n_out && L->out[i + 1].max)) ? Y(118) : Y(62);
        for (int k = i; k < i + 2 && k < L->n_out; k++) {
            const md_output_t *o = &L->out[k];
            lv_obj_t *c = dg_card(b, PAD + (k - i) * (DG_CW + X(16)), y, DG_CW, h);
            lv_obj_set_pos(lbl(c, T_BODY, C_TEXT, o->name), X(18), Y(16));
            if (o->momentary) {
                s_dg_sw[k] = button(c, DG_CW - X(18) - X(150), Y(6), X(150), Y(50), "Hold to fire", NULL);
                lv_obj_add_event_cb(s_dg_sw[k], dg_hold_cb, LV_EVENT_PRESSED, (void *)(intptr_t)k);
                lv_obj_add_event_cb(s_dg_sw[k], dg_hold_cb, LV_EVENT_RELEASED, (void *)(intptr_t)k);
                lv_obj_add_event_cb(s_dg_sw[k], dg_hold_cb, LV_EVENT_PRESS_LOST, (void *)(intptr_t)k);
                lv_obj_remove_flag(s_dg_sw[k], LV_OBJ_FLAG_SCROLL_CHAIN);   // a held finger must not scroll away
                lv_obj_set_style_opa(s_dg_sw[k], LV_OPA_40, LV_STATE_DISABLED);
                continue;
            }
            s_dg_sw[k] = lv_switch_create(c);
            lv_obj_set_size(s_dg_sw[k], X(72), Y(38));
            lv_obj_set_pos(s_dg_sw[k], DG_CW - X(18) - X(72), Y(12));
            lv_obj_set_style_bg_color(s_dg_sw[k], lv_color_hex(C_TRACK), LV_PART_MAIN);
            lv_obj_set_style_bg_color(s_dg_sw[k], lv_color_hex(C_ACCENT), LV_PART_INDICATOR | LV_STATE_CHECKED);
            lv_obj_set_style_opa(s_dg_sw[k], LV_OPA_40, LV_STATE_DISABLED);
            lv_obj_add_event_cb(s_dg_sw[k], dg_sw_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
            if (!o->max) continue;
            s_dg_level[k] = o->initial;
            s_dg_sl[k] = lv_slider_create(c);
            lv_obj_set_pos(s_dg_sl[k], X(26), Y(76));
            lv_obj_set_size(s_dg_sl[k], DG_CW - X(26) - L(150, 74), Y(16));
            lv_slider_set_range(s_dg_sl[k], 1, o->max);
            lv_slider_set_value(s_dg_sl[k], o->initial, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(s_dg_sl[k], lv_color_hex(C_TRACK), LV_PART_MAIN);
            lv_obj_set_style_bg_color(s_dg_sl[k], lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(s_dg_sl[k], lv_color_hex(C_TEXT), LV_PART_KNOB);
            lv_obj_set_style_pad_all(s_dg_sl[k], Y(10), LV_PART_KNOB);
            lv_obj_add_event_cb(s_dg_sl[k], dg_sl_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)k);
            lv_obj_add_event_cb(s_dg_sl[k], dg_sl_cb, LV_EVENT_RELEASED, (void *)(intptr_t)k);
            s_dg_val[k] = lbl(c, L(T_BODY, T_SMALL), C_TEXT, "");
            lv_obj_set_pos(s_dg_val[k], DG_CW - L(118, 56), Y(68));
            dg_level_text(k);
        }
        y += h + Y(12);
    }

    // The 3D probe test: power its receiver, press the stylus, watch it trip.
    if (L->probe_out >= 0 && L->probe_in >= 0) {
        y += Y(8);
        lv_obj_set_pos(lbl(b, T_CAPTION, C_MUTED, "3D PROBE TEST"), PAD, y);
        y += Y(28);
        lv_obj_t *c = dg_card(b, PAD, y, W_SCR - 2 * PAD, Y(130));
        char t[200];
        snprintf(t, sizeof(t), "Switch on %s, then press the probe's stylus. Its light should change from blue to "
                 "green, and this card shows Pressed.", L->out[L->probe_out].name);
        lv_obj_t *l = lbl(c, T_SMALL, C_SUBTLE, t);
        lv_obj_set_width(l, W_SCR - 2 * PAD - X(290));
        lv_obj_set_pos(l, X(18), Y(14));
        s_dg_probe = lbl(c, T_TITLE, C_MUTED, "");
        lv_obj_set_pos(s_dg_probe, W_SCR - 2 * PAD - X(250), Y(14));
        s_dg_probe_btn = button(c, W_SCR - 2 * PAD - X(250), Y(66), X(232), Y(50), "", dg_probe_cb);
        y += Y(130) + Y(12);
    }

    // Inputs, three to a row, each with a light.
    y += Y(8);
    lv_obj_set_pos(lbl(b, T_CAPTION, C_MUTED, "STATUS"), PAD, y);
    y += Y(28);
    for (int i = 0; i < L->n_in; i++) {
        lv_obj_t *c = dg_card(b, PAD + (i % 3) * (DG_IW + X(12)), y + (i / 3) * Y(62), DG_IW, Y(52));
        lv_obj_set_pos(lbl(c, T_SMALL, C_TEXT, L->in[i]), X(16), Y(13));
        s_dg_in[i] = dg_dot(c, DG_IW - X(16) - X(18), Y(17));
    }
    y += ((L->n_in + 2) / 3) * Y(62) + Y(8);

    if (L->n_read) {
        lv_obj_set_pos(lbl(b, T_CAPTION, C_MUTED, "TEMPERATURES"), PAD, y);
        y += Y(28);
        for (int i = 0; i < L->n_read; i++) {
            lv_obj_t *c = dg_card(b, PAD + (i % 3) * (DG_IW + X(12)), y + (i / 3) * Y(62), DG_IW, Y(52));
            lv_obj_set_pos(lbl(c, T_SMALL, C_TEXT, L->read[i]), X(16), Y(13));
            s_dg_read[i] = lbl(c, T_SMALL, C_TEXT, "");
            lv_obj_align(s_dg_read[i], LV_ALIGN_RIGHT_MID, -X(16), 0);
        }
        y += ((L->n_read + 2) / 3) * Y(62);
    }
    lv_obj_t *end = box(b, 0, y, 1, Y(16));   // room below the last row
    (void)end;
    lv_obj_add_flag(s_dg, LV_OBJ_FLAG_HIDDEN);
}

static void refresh_diagnostics(const panel_model_t *m)
{
    if (!s_dg || lv_obj_has_flag(s_dg, LV_OBJ_FLAG_HIDDEN)) return;
    // A program started (an app took over): leave, putting back what was changed.
    if (m->job_active) { close_diagnostics(NULL); return; }
    const md_layout_t *L = s_adapter->diag;
    md_state_t st;
    bool have = s_adapter->diag_read(&st) && st.age_ms < 3000;
    int64_t now = esp_timer_get_time();
    const char *why = NULL;

    for (int i = 0; i < L->n_out; i++) {
        if (L->out[i].momentary) {
            // Greyed while it may not fire; never greyed mid-press, so the release still sends off.
            const char *r = lv_obj_has_state(s_dg_sw[i], LV_STATE_PRESSED) ? NULL : s_adapter->diag_refusal(i);
            if (r) lv_obj_add_state(s_dg_sw[i], LV_STATE_DISABLED);
            else lv_obj_remove_state(s_dg_sw[i], LV_STATE_DISABLED);
            continue;
        }
        bool pending = s_dg_pending_us[i] && now - s_dg_pending_us[i] < 1500000;
        if (have && !pending) {
            if (st.out_on[i]) lv_obj_add_state(s_dg_sw[i], LV_STATE_CHECKED);
            else lv_obj_remove_state(s_dg_sw[i], LV_STATE_CHECKED);
            if (s_dg_sl[i] && st.out_on[i] && st.out_level[i] > 0 && !lv_slider_is_dragged(s_dg_sl[i])) {
                s_dg_level[i] = st.out_level[i] > L->out[i].max ? L->out[i].max : st.out_level[i];
                lv_slider_set_value(s_dg_sl[i], s_dg_level[i], LV_ANIM_OFF);
                dg_level_text(i);
            }
        }
        // An output that is off may go on only when the adapter allows it now.
        const char *r = lv_obj_has_state(s_dg_sw[i], LV_STATE_CHECKED) ? NULL : s_adapter->diag_refusal(i);
        if (r) lv_obj_add_state(s_dg_sw[i], LV_STATE_DISABLED);
        else lv_obj_remove_state(s_dg_sw[i], LV_STATE_DISABLED);
        if (r && !why) why = r;
    }
    for (int i = 0; i < L->n_in; i++)
        lv_obj_set_style_bg_color(s_dg_in[i], lv_color_hex(have && st.in_on[i] ? C_ACCENT : C_TRACK), 0);
    for (int i = 0; i < L->n_read; i++) {
        char b[16];
        if (have) snprintf(b, sizeof(b), "%d \xC2\xB0" "C", st.read[i]);
        else snprintf(b, sizeof(b), "\xE2\x80\x94");
        set_text(s_dg_read[i], b);
    }
    if (s_dg_probe) {
        bool pressed = have && st.in_on[L->probe_in];
        set_text(s_dg_probe, !have ? "" : pressed ? "Pressed" : "Not pressed");
        lv_obj_set_style_text_color(s_dg_probe, lv_color_hex(pressed ? C_GREEN : C_MUTED), 0);
        char t[48];
        bool on = lv_obj_has_state(s_dg_sw[L->probe_out], LV_STATE_CHECKED);
        snprintf(t, sizeof(t), "%s: %s", L->out[L->probe_out].name, on ? "switch off" : "switch on");
        button_text(s_dg_probe_btn, t);
    }

    if (s_dg_msg_us && now - s_dg_msg_us < 4000000) return;   // the last switch's result, for a few seconds
    char b[160];
    if (m->link != PM_LINK_UP) snprintf(b, sizeof(b), "No machine.");
    else if (!have) snprintf(b, sizeof(b), "Reading the machine\xE2\x80\xA6");
    else if (why) snprintf(b, sizeof(b), "Outputs can be switched off, not on: %s.", why);
    else snprintf(b, sizeof(b), "Reading the machine twice a second.");
    set_text(s_dg_msg, b);
    lv_obj_set_style_text_color(s_dg_msg, lv_color_hex(why || !have ? C_MUTED : C_GREEN), 0);
}

static void build_network(lv_obj_t *pg)
{
    s_n_info = text_block(pg, 0, 0, PG_W);
    lv_obj_set_pos(lbl(pg, T_CAPTION, C_MUTED, "THIS PANEL'S WI-FI"), 0, Y(104));
    const int w = (PG_W - X(12)) / 2;
    s_set_ssid = field(pg, 0, Y(132), w, "Network name", false);
    s_set_pass = field(pg, w + X(12), Y(132), w, "Password", true);
    button(pg, 0, Y(196), w, Y(52), "Save", save_wifi);
    button(pg, w + X(12), Y(196), w, Y(52), "Forget", forget_wifi);
    s_set_msg = text_block(pg, 0, Y(260), PG_W);
}

static void refresh_network(const panel_model_t *m)
{
    char wifi[80], b[300];
    if (!m->wifi_ssid[0]) snprintf(wifi, sizeof(wifi), "not configured");
    else if (m->wifi_up) snprintf(wifi, sizeof(wifi), "%s, %s", m->wifi_ssid, m->wifi_ip);
    else snprintf(wifi, sizeof(wifi), "%s, not connected", m->wifi_ssid);
    snprintf(b, sizeof(b), "Ethernet  %s\nWi-Fi  %s\nName  %s.local",
             m->eth_up && m->my_ip[0] ? m->my_ip : "no link", wifi, m->hostname);
#if CONFIG_FILLA_PANEL_WIFI_SETUP                 // Wi-Fi is all it has
    snprintf(b, sizeof(b), "Wi-Fi  %s\nName  %s.local", wifi, m->hostname);
#endif
    set_text(s_n_info, b);
}

// ── Machine: what is attached, pairing, the gamepad ──
static lv_obj_t *s_m_info, *s_m_gp, *s_m_gp_pair, *s_m_gp_forget, *s_m_msg, *s_m_choose;

static void pair_machine(lv_event_t *e)
{
    (void)e;
    if (panel_id_accept()) msg(s_m_msg, "Paired with the attached machine.", C_GREEN);
    else msg(s_m_msg, "No identified machine is attached.", C_WARN);
}

static void gp_pair_cb(lv_event_t *e)
{
    (void)e;
    char m[120];
    bool ok = gamepad_pair(m, sizeof(m));
    msg(s_m_msg, ok ? "Pairing for 60 s: put the gamepad in pairing mode." : m, ok ? C_GREEN : C_WARN);
}

static void gp_forget_cb(lv_event_t *e)
{
    (void)e;
    char m[120];
    bool ok = gamepad_forget(m, sizeof(m));
    msg(s_m_msg, ok ? "Gamepad forgotten." : m, ok ? C_GREEN : C_WARN);
}

static void build_machine(lv_obj_t *pg)
{
    s_m_info = text_block(pg, 0, 0, PG_W);
    s_m_choose = button(pg, 0, Y(128), PG_W, Y(52), "Choose a machine", open_choose);
    s_set_pair = button(pg, 0, Y(128), PG_W, Y(52), "Pair with this machine", pair_machine);
    lv_obj_set_pos(lbl(pg, T_CAPTION, C_MUTED, "GAMEPAD"), 0, Y(192));
    s_m_gp = text_block(pg, 0, Y(218), PG_W);
    const int w = (PG_W - X(12)) / 2;
    s_m_gp_pair = button(pg, 0, Y(254), L(w, PG_W), Y(52), "Pair gamepad", gp_pair_cb);
    s_m_gp_forget = button(pg, w + X(12), Y(254), L(w, PG_W), Y(52), "Forget gamepad", gp_forget_cb);
    s_m_msg = text_block(pg, 0, Y(314), PG_W);
}

static void refresh_machine(const panel_model_t *m)
{
    static const char *const pair[] = {"not identified", "paired", "paired (new)", "a DIFFERENT machine"};
    char b[400];
    snprintf(b, sizeof(b), "%s\n%s%s%s%s%s\nMachine Wi-Fi %s\nPairing: %s%s%s",
             m->machine_name[0] ? m->machine_name : "No machine attached",
             m->mach_model[0] ? m->mach_model : "", m->firmware[0] ? "  \xC2\xB7  fw " : "", m->firmware,
             m->mach_sn[0] ? "  \xC2\xB7  serial " : "", m->mach_sn,
             m->mach_wifi_ip[0] ? m->mach_wifi_ip : "unknown",
             pair[m->pair], m->paired_name[0] ? " with " : "", m->paired_name);
    set_text(s_m_info, b);
    // Another machine than the paired one is on USB: keep it, or choose.
    bool wrong = m->pair == PM_PAIR_MISMATCH;
    const int hw = (PG_W - X(12)) / 2;
    set_vis(s_set_pair, wrong);
    lv_obj_set_width(s_set_pair, L(hw, PG_W));
    lv_obj_set_width(s_m_choose, wrong ? L(hw, PG_W) : PG_W);
    lv_obj_set_x(s_m_choose, wrong ? hw + X(12) : 0);

    gamepad_info_t g;
    gamepad_info(&g);
    if (!g.supported) snprintf(b, sizeof(b), "Not available: %s", g.detail);
    else if (g.pairing) snprintf(b, sizeof(b), "Pairing, %d s left: put the gamepad in pairing mode.", g.pairing_left_s);
    else if (!g.paired) snprintf(b, sizeof(b), "None paired.");
    else if (g.connected && g.battery >= 0) snprintf(b, sizeof(b), "%s, connected, battery %d%%", g.name, g.battery);
    else snprintf(b, sizeof(b), "%s, %s", g.name, g.connected ? "connected" : "not connected");
    set_text(s_m_gp, b);
    set_vis(s_m_gp_pair, g.supported && !g.pairing);
    set_vis(s_m_gp_forget, g.paired);
}

// ── Printer: a Bluetooth label printer (lp.c) ──
static lv_obj_t *s_lp_info, *s_lp_pair, *s_lp_forget, *s_lp_test, *s_lp_msg, *s_up_info, *s_up_test, *s_up_width;

static void lp_pair_cb(lv_event_t *e)
{
    (void)e;
    char m[120];
    bool ok = lp_pair(m, sizeof(m));
    msg(s_lp_msg, m, ok ? C_GREEN : C_WARN);
}

static void lp_forget_cb(lv_event_t *e)
{
    (void)e;
    char m[120];
    bool ok = lp_forget(m, sizeof(m));
    msg(s_lp_msg, m, ok ? C_GREEN : C_WARN);
}

static void lp_test_cb(lv_event_t *e)
{
    (void)e;
    char m[120];
    bool ok = lp_test(m, sizeof(m));
    msg(s_lp_msg, m, ok ? C_GREEN : C_WARN);
}

static void up_test_cb(lv_event_t *e)
{
    (void)e;
    char m[120];
    bool ok = usb_printer_test(m, sizeof(m));
    msg(s_lp_msg, m, ok ? C_GREEN : C_WARN);
}
static void up_width_cb(lv_event_t *e) { (void)e; usb_printer_width(0); }

static void build_printer(lv_obj_t *pg)
{
    lv_obj_set_pos(lbl(pg, T_CAPTION, C_MUTED, "LABEL PRINTER"), 0, 0);
    s_lp_info = text_block(pg, 0, Y(26), PG_W);
    const int w = (PG_W - 2 * X(12)) / 3;
    s_lp_pair = button(pg, 0, Y(150), L(w, PG_W), Y(52), "Pair printer", lp_pair_cb);
    s_lp_test = button(pg, w + X(12), Y(150), w, Y(52), "Test label", lp_test_cb);
    s_lp_forget = button(pg, 2 * (w + X(12)), Y(150), w, Y(52), "Forget", lp_forget_cb);
    s_lp_msg = text_block(pg, 0, Y(210), PG_W);
    lv_obj_set_pos(lbl(pg, T_CAPTION, C_MUTED, "USB PORT"), 0, Y(240));
    s_up_info = text_block(pg, 0, Y(262), PG_W - w - X(12));
    s_up_test = button(pg, 2 * (w + X(12)), Y(240), w, Y(48), "Test label", up_test_cb);
    s_up_width = button(pg, 2 * (w + X(12)), Y(296), w, Y(48), "Label width", up_width_cb);
}

static void refresh_printer(void)
{
    lp_info_t p;
    lp_info(&p);
    char b[320];
    if (!p.paired && !p.searching)
        snprintf(b, sizeof(b), "None paired.\nPhomemo printers (M110, M120, M220, Q244), as NuVoxel Scan uses. "
                 "Labels printed to this panel on nuvoxel.com come out here.");
    else if (p.searching) snprintf(b, sizeof(b), "Looking for a label printer\xE2\x80\xA6");
    else {
        char bat[24] = "";
        if (p.battery >= 0) snprintf(bat, sizeof(bat), ", battery %d%%", p.battery);
        snprintf(b, sizeof(b), "%s  \xC2\xB7  %s\n%s%s%s%s%s", p.name, p.addr,
                 p.printing ? "Printing" : p.connected ? "Connected" : p.detail, bat,
                 p.connected && !p.paper ? "\nOut of labels" : "", p.connected && !p.cover ? "\nCover open" : "",
                 p.supported ? "" : "\nBluetooth is not up yet");
    }
    set_text(s_lp_info, b);
    set_vis(s_lp_pair, !p.searching);
    set_vis(s_lp_test, p.paired && !p.searching);
    set_vis(s_lp_forget, p.paired);

    usb_info_t u[USB_DEVS];
    int n = usb_port_list(u), at = 0;
    usb_printer_info_t up;
    usb_printer_info(&up);
    strcpy(b, "Nothing plugged in. A label printer or a barcode scanner works here.");
    for (int i = 0; i < n && at < (int)sizeof(b); i++) {
        static const char *const what[] = {"Unknown USB device", "Machine", "Label printer", "Barcode scanner", "Hub"};
        bool pr = u[i].kind == USB_PRINTER && up.connected;
        const char *name = pr ? up.name : u[i].name[0] ? u[i].name : u[i].maker;
        at += snprintf(b + at, sizeof(b) - (size_t)at, "%s%s%s%s", at ? "\n" : "", what[u[i].kind == USB_MAKERA && !u[i].working ? 0 : u[i].kind], name[0] ? ": " : "", name);
        if (at < (int)sizeof(b) && pr) at += snprintf(b + at, sizeof(b) - (size_t)at, ", %d mm. %s", (up.width_dots * 254 / up.dpi + 5) / 10, up.printing ? "Printing" : up.note);
        else if (at < (int)sizeof(b) && u[i].note[0]) at += snprintf(b + at, sizeof(b) - (size_t)at, ". %s", u[i].note);
    }
    set_text(s_up_info, b);
    set_vis(s_up_test, up.connected);
    set_vis(s_up_width, up.connected && strcmp(up.language, "ZPL"));      // a Zebra says how wide it is
}

// ── Diagnostics: reconnect to the machine, restart the panel ──
static lv_obj_t *s_g_info, *s_g_msg, *s_g_reconn, *s_g_restart;
static bool s_restart_armed;

static void reconnect_cb(lv_event_t *e)
{
    (void)e;
    char m[112];
    if (!s_adapter || !s_adapter->reconnect) { msg(s_g_msg, "This machine has no reconnect.", C_WARN); return; }
    bool ok = s_adapter->reconnect(m, sizeof(m));
    msg(s_g_msg, m, ok ? C_GREEN : C_WARN);
}

static void restart_cb(lv_event_t *e)
{
    (void)e;
    if (!s_restart_armed) {
        s_restart_armed = true;
        button_text(s_g_restart, "Tap again to restart");
        msg(s_g_msg, "The panel restarts. The machine is not touched.", C_SUBTLE);
        return;
    }
    s_restart_armed = false;
    button_text(s_g_restart, "Restart panel");
    ota_err_t err = {0};
    if (ota_restart("Restarting (from the Settings screen)", true, &err)) msg(s_g_msg, "Restarting\xE2\x80\xA6", C_GREEN);
    else msg(s_g_msg, err.msg, C_WARN);
}

static void build_diag(lv_obj_t *pg)
{
    s_g_info = text_block(pg, 0, 0, PG_W);
    const int w = (PG_W - X(12)) / 2;
    s_g_reconn = button(pg, 0, Y(180), w, Y(52), L("Reconnect to machine", "Reconnect"), reconnect_cb);
    s_g_restart = button(pg, w + X(12), Y(180), w, Y(52), "Restart panel", restart_cb);
    s_g_msg = text_block(pg, 0, Y(246), PG_W);
    if (s_adapter->diag) button(pg, 0, Y(300), L(w, PG_W), Y(52), "Machine diagnostics", open_diagnostics);
}

static void refresh_diag(const panel_model_t *m)
{
    crash_info_t c;
    crash_info(&c);
    int64_t up = esp_timer_get_time() / 1000000;
    char b[400];
    snprintf(b, sizeof(b), "Machine link  %s%s%s\nUp  %lldh %02lldm\nLast restart  %s%s\nFree memory  %u KB",
             m->link == PM_LINK_UP ? "up" : "down", m->link_desc[0] ? ", " : "", m->link_desc,
             up / 3600, (up / 60) % 60,
             c.reset ? c.reset : "unknown", c.have_dump ? ", crash stored (GET /api/v1/crash)" : "",
             (unsigned)(esp_get_free_heap_size() / 1024));
    set_text(s_g_info, b);
    set_vis(s_g_reconn, s_adapter && s_adapter->reconnect);
}

// ── Firmware: what runs, check and install, and the recent releases ──
// Install acts on the selected release: the latest when it is newer, or one
// picked from the list (an older one too). A release not signed by NuVoxel
// shows its label and needs a second tap.
#define FW_LIST 6
static lv_obj_t *s_f_info, *s_set_upd, *s_set_upd_install, *s_f_rel[FW_LIST];
static char s_f_tags[FW_LIST][40];
static bool s_upd_armed, s_f_picked;

static void check_update(lv_event_t *e)
{
    (void)e;
    s_upd_armed = s_f_picked = false;
    update_check_now();
    update_list_now();
    set_text(s_set_upd, "Checking for a new release\xE2\x80\xA6");
}

static void pick_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (!s_f_tags[i][0]) return;
    s_upd_armed = false;
    s_f_picked = true;
    update_pick(s_f_tags[i]);
    set_text(s_set_upd, "Reading that release\xE2\x80\xA6");
}

static void install_update(lv_event_t *e)
{
    (void)e;
    nv_release_t rel;
    char er[112];
    if (s_f_picked) { if (update_picked(&rel, er, sizeof(er)) != UPDATE_JOB_DONE) return; }
    else { update_info_t u; update_info(&u); if (!u.ok || !u.rel.newer) return; rel = u.rel; }
    bool nuvoxel = rel.signer == NV_SIGNER_NUVOXEL;
    if (!nuvoxel && !s_upd_armed) {
        char b[160];
        snprintf(b, sizeof(b), "%.60s, not NuVoxel: tap Install again to install it anyway", rel.label);
        set_text(s_set_upd, b);
        s_upd_armed = true;
        return;
    }
    s_upd_armed = false;
    nv_update_err_t err = {0};
    bool ok = s_f_picked ? update_install_picked(!nuvoxel, &err) : update_install(!nuvoxel, &err);
    if (ok) set_text(s_set_upd, "Downloading. The panel restarts into it once the machine is idle.");
    else set_text(s_set_upd, err.msg);
}

static void build_firmware(lv_obj_t *pg)
{
    s_f_info = text_block(pg, 0, 0, PG_W);
    s_set_upd = text_block(pg, 0, Y(30), PG_W);
    const int w = (PG_W - X(12)) / 2;
    button(pg, 0, Y(84), L(w, PG_W), Y(52), "Check for update", check_update);
    s_set_upd_install = button(pg, w + X(12), Y(84), L(w, PG_W), Y(52), "Install", install_update);
    lv_obj_add_flag(s_set_upd_install, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(lbl(pg, T_CAPTION, C_MUTED, "RECENT RELEASES: TAP ONE TO INSTALL IT"), 0, Y(150));
    for (int i = 0; i < FW_LIST; i++) {
        s_f_rel[i] = button(pg, (i % 2) * (w + X(12)), Y(178) + (i / 2) * Y(56), w, Y(48), "", pick_cb);
        lv_obj_remove_event_cb(s_f_rel[i], pick_cb);
        lv_obj_add_event_cb(s_f_rel[i], pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_flag(s_f_rel[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void refresh_firmware(void)
{
    char b[200];
    snprintf(b, sizeof(b), "Running %s  \xC2\xB7  %s, %s", esp_app_get_description()->version,
             ota_running_partition(), ota_image_state());
    set_text(s_f_info, b);

    // The release list.
    char tags[FW_LIST][40], er[112];
    int n = 0;
    update_job_t ls = update_list(tags, FW_LIST, &n, er, sizeof(er));
    for (int i = 0; i < FW_LIST; i++) {
        bool on = ls == UPDATE_JOB_DONE && i < n;
        set_vis(s_f_rel[i], on);
        if (on && strcmp(s_f_tags[i], tags[i])) {
            strlcpy(s_f_tags[i], tags[i], sizeof(s_f_tags[i]));
            const char *v = tags[i][0] == 'v' ? tags[i] + 1 : tags[i];
            bool cur = !strcmp(v, esp_app_get_description()->version);
            snprintf(b, sizeof(b), "%.39s%s", v, cur ? " (running)" : "");
            button_text(s_f_rel[i], b);
        }
        if (!on) s_f_tags[i][0] = 0;
    }

    // The selected release and Install.
    bool busy = nv_update_in_progress() || nv_update_restart_pending();
    nv_release_t rel = {0};
    bool can = false;
    const char *line = NULL;
    char lb[200];
    if (s_f_picked) {
        update_job_t ps = update_picked(&rel, er, sizeof(er));
        if (ps == UPDATE_JOB_DONE) {
            can = !busy;
            snprintf(lb, sizeof(lb), "%s (%s)%s", rel.version, rel.label,
                     rel.newer ? "" : nv_update_version_cmp(rel.version, nv_update_running_version()) == 0
                                     ? ": the version running now" : ": older than the running version");
            line = lb;
        } else if (ps == UPDATE_JOB_FAILED) {
            snprintf(lb, sizeof(lb), "Could not read that release: %s", er);
            line = lb;
        }
    } else {
        update_info_t u;
        update_info(&u);
        can = u.ok && u.rel.newer && !busy;
        rel = u.rel;
        if (!u.checked) line = "Not checked yet.";
        else if (!u.ok) { snprintf(lb, sizeof(lb), "Update check failed: %s", u.error); line = lb; }
        else if (u.rel.newer) { snprintf(lb, sizeof(lb), "%s is available (%s).", u.rel.version, u.rel.label); line = lb; }
        else { snprintf(lb, sizeof(lb), "Up to date. Latest release %s (%s).", u.rel.version, u.rel.label); line = lb; }
    }
    set_vis(s_set_upd_install, can);
    if (can) {
        snprintf(b, sizeof(b), "Install %s", rel.version);
        button_text(s_set_upd_install, b);
    }
    if (s_upd_armed || nv_update_in_progress()) return;     // keep the prompt or the progress
    if (nv_update_restart_pending()) line = "Update installed: restarts once the machine is idle.";
    if (line) set_text(s_set_upd, line);
}

// ── About ──
static lv_obj_t *s_a_info;

static void refresh_about(const panel_model_t *m)
{
    char b[500];
    snprintf(b, sizeof(b),
             "NuVoxel Panel %s\n"
             "Image %s\n"
             "%s.local\n"
             "HTTP API :%d, admin token %s%s%s\n\n"
             "Apache-2.0. Source, releases and licenses:\ngithub.com/nuvoxel/panel",
             esp_app_get_description()->version, CONFIG_FILLA_PANEL_IMAGE_ID, m->hostname,
             CONFIG_FILLA_PANEL_HTTP_PORT, netcfg_token_configured() ? "set" : "none (open)",
             m->fiq_code[0] ? "\nNuVoxel pairing code " : "", m->fiq_code);
    set_text(s_a_info, b);
}

// ── A machine linked on nuvoxel.com (machine_view.c): its status, nothing to press ──
static lv_obj_t *s_ln_state, *s_ln_pct, *s_ln_left, *s_ln_bar, *s_ln_job, *s_ln_msg, *s_ln_temp[2], *s_ln_card[2];

static uint32_t mv_color(mv_state_t s)
{
    switch (s) {
    case MV_RUNNING: case MV_DONE: return C_GREEN;
    case MV_BUSY:   return C_ACCENT;
    case MV_PAUSED: return C_WARN;
    case MV_ERROR:  return C_RED;
    case MV_IDLE:   return C_TEXT;
    default:        return C_MUTED;
    }
}

static void build_linked(void)
{
    lv_obj_t *p = s_scr[SCR_LINKED] = page();
    const int w = W_SCR - 2 * PAD;
    s_ln_state = lbl(p, T_HEAD, C_TEXT, "");
    one_line(s_ln_state, w);
    lv_obj_set_pos(s_ln_state, PAD, TOP);
    s_ln_pct = lbl(p, T_BIG, C_TEXT, "");
    lv_obj_set_pos(s_ln_pct, PAD, TOP + Y(70));
    s_ln_left = lbl(p, T_TITLE, C_SUBTLE, "");
    lv_obj_set_width(s_ln_left, w / 2);
    lv_obj_set_style_text_align(s_ln_left, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_ln_left, PAD + w - w / 2, TOP + Y(92));
    s_ln_bar = lv_bar_create(p);
    lv_obj_remove_style_all(s_ln_bar);
    lv_obj_set_pos(s_ln_bar, PAD, TOP + Y(190));
    lv_obj_set_size(s_ln_bar, w, Y(18));
    lv_obj_set_style_bg_color(s_ln_bar, lv_color_hex(C_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ln_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ln_bar, Y(9), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ln_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_ln_bar, Y(9), LV_PART_INDICATOR);
    s_ln_msg = lbl(p, T_TITLE, C_SUBTLE, "");
    lv_obj_set_width(s_ln_msg, w);
    lv_obj_set_pos(s_ln_msg, PAD, TOP + Y(90));
    s_ln_job = lbl(p, T_BODY, C_TEXT, "");
    one_line(s_ln_job, w);
    lv_obj_set_pos(s_ln_job, PAD, TOP + Y(222));
    const int cw = (w - X(20)) / 2;
    for (int i = 0; i < 2; i++) {
        lv_obj_t *c = s_ln_card[i] = card(p, PAD + i * (cw + X(20)), H_SCR - PAD - Y(110), cw, Y(110));
        lv_obj_set_pos(lbl(c, T_CAPTION, C_MUTED, i ? "BED" : "NOZZLE"), X(20), Y(14));
        s_ln_temp[i] = lbl(c, T_TITLE, C_TEXT, "");
        lv_obj_set_pos(s_ln_temp[i], X(20), Y(48));
    }
}

// The chosen linked machine's status; what it is called and its state for the bar.
static const char *refresh_linked(char *name, size_t nn, uint32_t *color, mv_state_t *is)
{
    static mv_machine_t v[MV_MAX];              // the LVGL task only
    mc_machine_t c;
    mc_get(&c);
    strlcpy(name, c.name, nn);
    int n = mv_list(v, MV_MAX), at = -1;
    for (int i = 0; i < n; i++) if (!strcmp(v[i].id, c.id)) at = i;
    char b[96], left[32] = "";
    const mv_status_t none = { .state = MV_WAITING, .percent = -1, .left_min = -1, .nozzle = MV_NO_TEMP, .bed = MV_NO_TEMP };
    const mv_status_t *s = at < 0 ? &none : &v[at].st;
    if (at >= 0) strlcpy(name, v[at].name, nn);
    const char *st = at < 0 ? "Not linked now" : mv_state_text(v[at].proto, s->state);
    *color = mv_color(s->state);
    if (is) *is = s->state;
    set_text(s_ln_state, st);
    lv_obj_set_style_text_color(s_ln_state, lv_color_hex(*color), 0);
    bool prog = s->percent >= 0;
    set_vis(s_ln_pct, prog); set_vis(s_ln_bar, prog); set_vis(s_ln_left, prog); set_vis(s_ln_msg, !prog);
    if (prog) {
        snprintf(b, sizeof(b), "%d%%", s->percent);
        set_text(s_ln_pct, b);
        lv_bar_set_value(s_ln_bar, s->percent, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(s_ln_bar, lv_color_hex(*color), LV_PART_INDICATOR);
        if (s->left_min >= 60) snprintf(left, sizeof(left), "%d h %d min left", s->left_min / 60, s->left_min % 60);
        else if (s->left_min > 0) snprintf(left, sizeof(left), "%d min left", s->left_min);
        else if (s->left_min == 0) snprintf(left, sizeof(left), "Almost done");
        if (s->layers > 0) snprintf(b, sizeof(b), "%s%sLayer %d of %d", left, left[0] ? "\n" : "", s->layer, s->layers);
        else strlcpy(b, left, sizeof(b));
        set_text(s_ln_left, b);
    }
    set_text(s_ln_msg, at < 0 ? "Link it to this Panel on nuvoxel.com, or choose another machine." : strcmp(s->message, st) ? s->message : "");
    set_text(s_ln_job, s->job);
    const float t[2] = { s->nozzle, s->bed }, g[2] = { s->nozzle_target, s->bed_target };
    for (int i = 0; i < 2; i++) {
        set_vis(s_ln_card[i], t[i] > MV_NO_TEMP);
        if (t[i] <= MV_NO_TEMP) continue;
        if (g[i] > 0) snprintf(b, sizeof(b), "%.0f / %.0f \xC2\xB0" "C", (double)t[i], (double)g[i]);
        else snprintf(b, sizeof(b), "%.0f \xC2\xB0" "C", (double)t[i]);
        set_text(s_ln_temp[i], b);
    }
    return st;
}

// ── Setting up a Panel that has only Wi-Fi: join it, then add it to an account ──
#if CONFIG_FILLA_PANEL_WIFI_SETUP
#if CONFIG_NUVOXEL_CYD_DEMO
static int s_demo_setup;                 // 1 no Wi-Fi yet, 2 not on an account yet
#endif
static lv_obj_t *s_su_head, *s_su_text, *s_su_code, *s_su_qr;

static void build_setup(void)
{
    lv_obj_t *p = s_scr[SCR_SETUP] = page();
    const int q = Y(230);
    s_su_head = lbl(p, T_HEAD, C_TEXT, "");
    lv_obj_set_pos(s_su_head, PAD, TOP);
    s_su_text = lbl(p, T_BODY, C_SUBTLE, "");
    lv_obj_set_pos(s_su_text, PAD, TOP + Y(74));
    s_su_code = lbl(p, T_HEAD, C_ACCENT, "");
    lv_obj_align(s_su_code, LV_ALIGN_BOTTOM_LEFT, PAD, -PAD);
    s_su_qr = lv_qrcode_create(p);
    lv_qrcode_set_size(s_su_qr, q);
    lv_qrcode_set_dark_color(s_su_qr, lv_color_hex(0x000000));
    lv_qrcode_set_light_color(s_su_qr, lv_color_hex(0xFFFFFF));
    lv_obj_set_style_border_color(s_su_qr, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_width(s_su_qr, 6, 0);
    lv_obj_align(s_su_qr, LV_ALIGN_TOP_RIGHT, -PAD, TOP + Y(80));
}

// True while there is something to set up.
static bool refresh_setup(const panel_model_t *m)
{
    const char *w = relay_wifi_state(), *head;
#if CONFIG_NUVOXEL_CYD_DEMO
    if (s_demo_setup) w = s_demo_setup == 1 ? "wrong_password" : "joined";
#endif
    bool joined = !strcmp(w, "joined");
    char b[320], q[128] = "";
    if (joined && m->fiq_code[0]) {
        head = "Wi-Fi is set up";
        snprintf(b, sizeof(b), "Joined %s. Add this Panel to your account: scan this, or go to nuvoxel.com/hardware/devices and type:", m->wifi_ssid);
        snprintf(q, sizeof(q), "https://nuvoxel.com/hardware/devices?pair=%s", m->fiq_code);
    } else if (!joined && (relay_wifi_setup_open()
#if CONFIG_NUVOXEL_CYD_DEMO
                           || s_demo_setup
#endif
               )) {
        head = "Set up Wi-Fi";
        const char *why = !strcmp(w, "wrong_password") ? "That password was not accepted. " : !strcmp(w, "not_found") ? "That network was not found. " : "";
        snprintf(b, sizeof(b), "%sScan this with your phone, or join its Wi-Fi:\n\n%s\n\nIf no page opens, go to 192.168.4.1", why, relay_wifi_setup_name());
        snprintf(q, sizeof(q), "WIFI:T:nopass;S:%s;;", relay_wifi_setup_name());
    } else return false;
    set_text(s_su_head, head);
    set_text(s_su_text, b);
    lv_obj_set_width(s_su_text, W_SCR - 2 * PAD - Y(230) - 12 - X(24));
    set_text(s_su_code, joined ? m->fiq_code : "");
    static char shown[128];
    if (strcmp(q, shown)) { strlcpy(shown, q, sizeof(shown)); lv_qrcode_update(s_su_qr, q, strlen(q)); }
    return true;
}
#endif

// ── Choosing the machine (Settings > Machine, or the first screen while there is none) ──
static lv_obj_t *s_pk, *s_pk_msg, *s_pk_list, *s_pk_row[MC_LIST_MAX + 1];
static mc_machine_t s_pk_m[MC_LIST_MAX];
static int s_pk_n;
static int64_t s_pk_msg_us;

static void close_choose(lv_event_t *e) { (void)e; set_vis(s_pk, false); }

static void choose_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < MC_LIST_MAX && i >= s_pk_n) return;
    if (gamepad_local()) gj_disarm("another machine was chosen");
    char m[120];
    bool ok = mc_set(i < MC_LIST_MAX ? &s_pk_m[i] : NULL, m, sizeof(m));
    msg(s_pk_msg, m, ok ? C_GREEN : C_WARN);
    s_pk_msg_us = esp_timer_get_time();
    s_seen_version = UINT32_MAX;
    if (ok) close_choose(NULL);
}

static void open_choose(lv_event_t *e)
{
    (void)e;
    s_pk_msg_us = 0;
    set_vis(s_set, false);
    set_vis(s_pk, true);
    s_seen_version = UINT32_MAX;
}

static void build_choose(void)
{
    s_pk = box(s_root, 0, BAR_H, W_SCR, H_SCR - BAR_H);
    lv_obj_set_style_bg_color(s_pk, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_pk, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_pk, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_pk, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_pk, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(lbl(s_pk, T_TITLE, C_TEXT, "Choose a machine"), PAD, Y(6));
    button(s_pk, W_SCR - PAD - X(140), 2, X(140), Y(48), "Close", close_choose);
    s_pk_msg = lbl(s_pk, T_SMALL, C_MUTED, "");
    lv_obj_set_width(s_pk_msg, W_SCR - 2 * PAD);
    lv_obj_set_pos(s_pk_msg, PAD, Y(58));
    s_pk_list = box(s_pk, 0, Y(58) + L(34, 32), W_SCR, H_SCR - BAR_H - Y(58) - L(34, 32));
    lv_obj_add_flag(s_pk_list, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(s_pk_list, LV_DIR_VER);
    for (int i = 0; i <= MC_LIST_MAX; i++) {
        lv_obj_t *b = s_pk_row[i] = button(s_pk_list, PAD, 0, W_SCR - 2 * PAD, L(60, 36), "", NULL);
        lv_obj_add_event_cb(b, choose_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *t = lv_obj_get_child(b, 0);
        one_line(t, W_SCR - 2 * PAD - X(40));
        lv_obj_align(t, LV_ALIGN_LEFT_MID, X(20), 0);
        lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
    }
    button_text(s_pk_row[MC_LIST_MAX], "None");
    lv_obj_add_flag(s_pk, LV_OBJ_FLAG_HIDDEN);
}

static void refresh_choose(void)
{
    if (lv_obj_has_flag(s_pk, LV_OBJ_FLAG_HIDDEN) || lv_obj_is_scrolling(s_pk_list)) return;
    // Not under a finger: a row must not become another machine as it is pressed.
    lv_indev_t *in = lv_indev_get_next(NULL);
    if (in && lv_indev_get_state(in) == LV_INDEV_STATE_PRESSED) return;
    mc_machine_t cur;
    mc_get(&cur);
    s_pk_n = mc_list(s_pk_m, MC_LIST_MAX);
    int y = 0;
    for (int i = 0; i <= MC_LIST_MAX; i++) {
        bool on = i == MC_LIST_MAX ? true : i < s_pk_n;
        set_vis(s_pk_row[i], on);
        if (!on) continue;
        lv_obj_set_y(s_pk_row[i], y);
        y += L(60, 36) + L(10, 5);
        bool is = i == MC_LIST_MAX ? cur.kind == MC_NONE : s_pk_m[i].kind == cur.kind && !strcmp(s_pk_m[i].id, cur.id);
        lv_obj_set_style_bg_opa(s_pk_row[i], is ? OPA_SURFACE_PRESS * 2 : OPA_SURFACE, 0);
        if (i == MC_LIST_MAX) continue;
        char b[96];
        snprintf(b, sizeof(b), "%s%s", s_pk_m[i].name, s_pk_m[i].kind == MC_NET
                 ? mc_through_panel(s_pk_m[i].id, NULL, 0) ? L("  \xC2\xB7  Makera, through another Panel", "  \xC2\xB7  by Panel")
                                                           : L("  \xC2\xB7  Makera, on the network", "  \xC2\xB7  Wi-Fi")
                 : s_pk_m[i].kind == MC_LINKED ? "  \xC2\xB7  status only" : "");
        button_text(s_pk_row[i], b);
    }
    if (s_pk_msg_us && esp_timer_get_time() - s_pk_msg_us < 6000000) return;
    msg(s_pk_msg, L("A Makera on the network, or a machine linked to this Panel on nuvoxel.com.",
                      "A Makera here, or a machine linked to this Panel on nuvoxel.com."), C_MUTED);
}

// ── the frame ──
static void close_settings(lv_event_t *e)
{
    (void)e;
    kb_show(NULL);
    lv_textarea_set_text(s_set_pass, "");
    s_restart_armed = s_upd_armed = false;
    button_text(s_g_restart, "Restart panel");
    set_vis(s_set, false);
}

static void build_settings(void)
{
    s_set = box(s_root, 0, BAR_H, W_SCR, H_SCR - BAR_H);
    lv_obj_set_style_bg_color(s_set, lv_color_hex(C_BG_TOP), 0);
    lv_obj_set_style_bg_grad_color(s_set, lv_color_hex(C_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(s_set, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_set, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_set, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(lbl(s_set, T_TITLE, C_TEXT, "Panel settings"), PAD, Y(6));
    button(s_set, W_SCR - PAD - X(140), 2, X(140), Y(48), "Close", close_settings);

    for (int i = 0; i < PG_N; i++) {
        s_tab[i] = button(s_set, RAIL_X, PG_Y + i * L(58, 26), RAIL_W, L(50, 24), PG_NAME[i], tab_cb);
        lv_obj_remove_event_cb(s_tab[i], tab_cb);
        lv_obj_add_event_cb(s_tab[i], tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_pg[i] = box(s_set, PG_X, PG_Y, PG_W, PG_H);
    }
    build_display(s_pg[PG_DISPLAY]);
    build_network(s_pg[PG_NETWORK]);
    build_machine(s_pg[PG_MACHINE]);
    rail();
    build_printer(s_pg[PG_PRINTER]);
    build_diag(s_pg[PG_DIAG]);
    build_firmware(s_pg[PG_FIRMWARE]);
    s_a_info = text_block(s_pg[PG_ABOUT], 0, 0, PG_W);
#if CONFIG_FILLA_PANEL_SCREEN_320
    // Too little room for fixed places: what is on a page follows on, and the page scrolls.
    for (int i = 0; i < PG_N; i++) {
        if (i == PG_DISPLAY) continue;
        lv_obj_t *pg = s_pg[i];
        lv_obj_set_flex_flow(pg, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(pg, X(12), 0);
        lv_obj_set_style_pad_row(pg, 6, 0);
        lv_obj_set_style_pad_bottom(pg, 8, 0);
        lv_obj_add_flag(pg, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_scroll_dir(pg, LV_DIR_VER);
        for (uint32_t k = 0; k < lv_obj_get_child_count(pg); k++) {
            lv_obj_t *c = lv_obj_get_child(pg, k);
            if (lv_obj_check_type(c, &lv_label_class)) lv_obj_set_width(c, PG_W);
            else lv_obj_set_height(c, 30);
        }
    }
#endif

    s_set_kb = lv_keyboard_create(s_set);
    lv_obj_set_size(s_set_kb, W_SCR, Y(214));
    lv_obj_align(s_set_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    // The keyboard's keys use LVGL's symbol glyphs (backspace, OK, arrows), which
    // Roboto lacks: its own Roboto instance falls back to Montserrat for them.
    lv_font_t *kbf = lv_tiny_ttf_create_data_ex(mmk_roboto_regular, mmk_roboto_regular_len, L(24, 14), LV_FONT_KERNING_NONE, 64);
    if (kbf) kbf->fallback = &L(lv_font_montserrat_24, lv_font_montserrat_14);
    lv_obj_set_style_text_font(s_set_kb, kbf ? kbf : T_BODY, LV_PART_ITEMS);
    lv_obj_add_event_cb(s_set_kb, kb_event, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_set_kb, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_set, LV_OBJ_FLAG_HIDDEN);
    build_wake();
}

static void open_settings(lv_event_t *e)
{
    (void)e;
    char ssid[33];
    netcfg_wifi_ssid(ssid, sizeof(ssid));
    lv_textarea_set_text(s_set_ssid, ssid);
    lv_textarea_set_text(s_set_pass, "");
    msg(s_set_msg, panel_wifi_available() ? "Changes apply at once. Refused while the machine is busy."
                                          : "This firmware has no panel Wi-Fi.", C_MUTED);
    msg(s_m_msg, "", C_SUBTLE);
    msg(s_g_msg, "", C_SUBTLE);
    prefs_t p;
    prefs_get(&p);
    lv_slider_set_value(s_d_slider, p.brightness, LV_ANIM_OFF);
    display_show(&p);
    rail();
    show_page(PG_DISPLAY);
    set_vis(s_set, true);
    bar_shown();
}

static void refresh_settings(const panel_model_t *m)
{
    idle_tick(m);
    if (lv_obj_has_flag(s_set, LV_OBJ_FLAG_HIDDEN)) return;
    switch (s_page) {
        case PG_NETWORK:  refresh_network(m); break;
        case PG_MACHINE:  refresh_machine(m); break;
#if CONFIG_FILLA_PANEL_SHELF
        case PG_SHELF:    shelf_ui_bays_refresh(); break;
#endif
        case PG_PRINTER:  refresh_printer(); break;
        case PG_DIAG:     refresh_diag(m); break;
        case PG_FIRMWARE: refresh_firmware(); break;
        case PG_ABOUT:    refresh_about(m); break;
        default: break;
    }
}

// Every touch, to the log (GET /api/v1/log): where it landed and what it hit.
static void touch_log_cb(lv_event_t *e)
{
    lv_indev_t *in = (lv_indev_t *)lv_event_get_user_data(e);
    lv_point_t pt;
    lv_indev_get_point(in, &pt);
    lv_obj_t *o = lv_indev_get_active_obj();
    ESP_LOGI("touch", "%s %d,%d on %s", lv_event_get_code(e) == LV_EVENT_PRESSED ? "down" : "up", (int)pt.x, (int)pt.y,
             o == s_sb ? "status bar" : o ? "a control" : "nothing");
}

// One of the pages that cover the main ones is open.
static bool over_pages(void)
{
    lv_obj_t *const o[] = {s_set, s_ct, s_dg, s_pk};
    for (size_t i = 0; i < sizeof(o) / sizeof(o[0]); i++) if (!lv_obj_has_flag(o[i], LV_OBJ_FLAG_HIDDEN)) return true;
    return false;
}

// The shelf's page has a bar of its own, with the way to the settings on it.
static void bar_shown(void)
{
    set_vis(s_sb, s_cur_scr != SCR_SHELF || over_pages());
}

#if CONFIG_FILLA_PANEL_SHELF
#define PEEK_MS 60000            // the other screen, asked for by hand, stays this long after the last touch
static void shelf_settings(void) { open_settings(NULL); }
static void to_machine(void) { s_main.peek = PEEK_MACHINE; s_seen_version = UINT32_MAX; }
static void to_shelf(lv_event_t *e) { (void)e; s_main.peek = PEEK_SHELF; s_seen_version = UINT32_MAX; }

// The shelf or the machine: what the owner chose, and what the machine is at (main_screen.h).
static bool shelf_home(bool need, bool busy)
{
    prefs_t p;
    prefs_get(&p);
    bool away = lv_display_get_inactive_time(NULL) >= PEEK_MS && !over_pages();
    if (!main_is_shelf(&s_main, (main_screen_t)p.main_screen, shelf_present(), need, busy, away)) return false;
    if (!s_scr[SCR_SHELF]) {
        s_scr[SCR_SHELF] = page();
        lv_obj_move_background(s_scr[SCR_SHELF]);           // under the settings and the overlays
        shelf_ui_build(s_scr[SCR_SHELF], shelf_settings, to_machine);
        shelf_ui_bays(s_pg[PG_SHELF], PG_W, PG_H);
    }
    return true;
}
#endif

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
// Bench builds only (sdkconfig.defaults.perf): "perf ui <what>" makes a machine up, on this screen
// and nowhere else, and touches what a finger would.
static int s_bench = -1;             // its pm_state_t
static void bench_machine(panel_model_t *m)
{
    if (s_bench < 0) return;
    m->link = PM_LINK_UP; m->have_status = true; m->status_age_ms = 0; m->state = (pm_state_t)s_bench;
    strcpy(m->machine_name, "Bench machine"); strcpy(m->link_desc, "USB bench");
    m->job_active = s_bench == PM_RUNNING; m->percent = 42; m->current = 1; m->to_load = s_bench == PM_CHANGE ? 2 : -1;
}
void ui_bench(const char *w)
{
    static const struct { const char *n; int s; } st[] = {{"off", -1}, {"idle", PM_IDLE}, {"run", PM_RUNNING}, {"change", PM_CHANGE}, {"alarm", PM_ALARM}};
    for (size_t i = 0; i < sizeof(st) / sizeof(st[0]); i++) if (!strcmp(w, st[i].n)) s_bench = st[i].s;
#if CONFIG_FILLA_PANEL_SHELF
    if (!strcmp(w, "main")) lv_obj_send_event(s_d_main, LV_EVENT_CLICKED, NULL);
    if (!strcmp(w, "machine") || !strcmp(w, "shelf")) lv_display_trigger_activity(NULL);
    if (!strcmp(w, "machine")) to_machine();
    if (!strcmp(w, "shelf")) to_shelf(NULL);
#endif
    if (!strcmp(w, "settings")) open_settings(NULL);
    if (!strcmp(w, "controls")) open_controls(NULL);
    if (!strcmp(w, "close")) { close_settings(NULL); set_vis(s_ct, false); }
    s_seen_version = UINT32_MAX;
    ESP_LOGI("bench", "%s: screen %d, main %d", w, (int)s_cur_scr, (int)s_main.peek);
}
#endif

static void refresh(lv_timer_t *timer)
{
    (void)timer;
    bar_shown();
    panel_model_t m;
    panel_model_snapshot(&m);
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    bench_machine(&m);
#endif
    // Ages and the demo's creeping values change every tick; redraw at least once a second.
    static uint32_t ticks;
    if (m.version == s_seen_version && (++ticks % 5)) return;
    s_seen_version = m.version;

    bool fresh = m.link == PM_LINK_UP && m.have_status && m.status_age_ms <= 5000;
    scr_t s;
    mc_machine_t mc;
    mc_get(&mc);
    if (mc.kind == MC_LINKED) s = SCR_LINKED;
    else if (!fresh) s = SCR_CONN;
    else if (m.state == PM_ALARM) s = SCR_ALARM;
    else if (m.state == PM_CHANGE) s = SCR_CHANGE;
    else if (m.state == PM_RUNNING || m.state == PM_HOLD || m.state == PM_PAUSED || m.state == PM_WAITING) s = SCR_RUN;
    else s = SCR_IDLE;

    uint32_t fg = C_TEXT, dotc = C_MUTED;
    const char *state;
    if (mc.kind == MC_NONE) state = "No machine";
    else if (m.link == PM_LINK_DOWN) state = "Not connected";
    else if (m.link == PM_LINK_CONNECTING) state = "Connecting";
    else if (!fresh) state = m.transfer_active ? "Transferring" : "No status";
    else state = pm_state_name(m.state);

#if CONFIG_FILLA_PANEL_WIFI_SETUP
    if (s == SCR_CONN || s == SCR_LINKED) if (refresh_setup(&m)) { s = SCR_SETUP; state = "Setup"; }
#endif
#if CONFIG_FILLA_PANEL_SHELF
    bool need = s == SCR_ALARM || s == SCR_CHANGE, busy = s == SCR_RUN;
    const char *ln_state = NULL;
    if (s == SCR_LINKED) {
        mv_state_t v;
        ln_state = refresh_linked(m.machine_name, sizeof(m.machine_name), &dotc, &v);
        need = v == MV_ERROR || v == MV_PAUSED;
        busy = v == MV_RUNNING || v == MV_BUSY;
    }
    if (shelf_home(need, busy)) {
        // Its button says how the machine is.
        bool has = mc.kind == MC_LINKED || mc_has_machine(&m);
        uint32_t c = ln_state ? dotc : s == SCR_ALARM ? C_RED : s == SCR_CHANGE ? C_WARN : s == SCR_RUN ? (m.state == PM_RUNNING ? C_GREEN : C_WARN) : C_SUBTLE;
        char t[40];
        if (s == SCR_RUN && m.job_active) snprintf(t, sizeof(t), "%s  %d%%", state, m.percent);
        else strlcpy(t, ln_state ? ln_state : state, sizeof(t));
        shelf_ui_machine(has ? m.machine_name : NULL, t, c);
        s = SCR_SHELF;
    }
    set_vis(s_sb_shelf, shelf_present() && s != SCR_SHELF && !over_pages());
#endif
    switch (s) {
    case SCR_SHELF: state = "Shelf"; dotc = C_MUTED; set_ground(UINT32_MAX); break;
    case SCR_SETUP: set_ground(UINT32_MAX); break;
    case SCR_LINKED: set_ground(UINT32_MAX); state = refresh_linked(m.machine_name, sizeof(m.machine_name), &dotc, NULL); break;
    case SCR_CHANGE: {
        uint32_t bg = item_color(m.kind, m.to_load);
        fg = text_on(bg);
        dotc = bg;
        state = m.kind == PM_CONSUMABLE_TOOL ? "Tool change" : "Filament change";
        set_ground(bg);
        refresh_change(&m, bg, fg);
        break;
    }
    case SCR_ALARM: dotc = C_RED;  set_ground(UINT32_MAX); refresh_alarm(&m); break;
    case SCR_RUN:   dotc = m.state == PM_RUNNING ? C_GREEN : C_WARN; set_ground(UINT32_MAX); refresh_run(&m); break;
    case SCR_IDLE:  dotc = m.state == PM_HOMING ? C_ACCENT : C_TEXT; set_ground(UINT32_MAX); refresh_idle(&m); break;
    default:        set_ground(UINT32_MAX); refresh_conn(&m); break;
    }
    update_status_bar(&m, state, dotc, fg);
    show(s);
    refresh_settings(&m);
    refresh_controls(&m);
    refresh_diagnostics(&m);
    refresh_choose();
    refresh_overlay(&m);
}

void ui_start(lv_display_t *disp, const machine_adapter_t *adapter)
{
    (void)disp;
    s_adapter = adapter;
    fonts_init();
    s_root = lv_screen_active();
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(s_root, 0, 0);
    lv_obj_remove_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
    set_ground(UINT32_MAX);

    build_conn();
    build_idle();
    build_run();
    build_change();
    build_alarm();
    build_linked();
#if CONFIG_FILLA_PANEL_WIFI_SETUP
    build_setup();
#endif
    build_settings();            // over the pages, under the status bar
    build_controls();            // likewise; opened from the settings
    build_diagnostics();         // likewise
    build_choose();              // likewise
    build_status_bar();          // drawn over every page
    build_overlay();             // update / restart covers every screen
    build_splash();              // last: over everything, gone after a few seconds

    refresh(NULL);
    lv_timer_create(refresh, 200, NULL);
#if CONFIG_FILLA_PANEL_SHELF
    shelf_ui_codes();
#endif
    lv_indev_t *in = lv_indev_get_next(NULL);
    if (in) {
        lv_indev_add_event_cb(in, touch_log_cb, LV_EVENT_PRESSED, in);
        lv_indev_add_event_cb(in, touch_log_cb, LV_EVENT_RELEASED, in);
    }
}

#if CONFIG_NUVOXEL_CYD_DEMO
// Bench only: open a settings page (0..), 10 the controls, 11 machine diagnostics, 12 the chooser, 13 typing a
// Wi-Fi password, 14 the rest of the machine page; -1 none.
void ui_demo_page(int p)
{
    close_settings(NULL); close_controls(NULL); close_choose(NULL); set_vis(s_dg, false);
    if (p >= 0 && p < PG_N) { open_settings(NULL); show_page(p); }
    if (p == 10) open_controls(NULL);
    if (p == 11) set_vis(s_dg, true);
    s_demo_setup = p == 15 ? 1 : p == 16 ? 2 : 0;
    if (p == 12) open_choose(NULL);
    if (p == 13) { open_settings(NULL); show_page(PG_NETWORK); kb_show(s_set_pass); }
    if (p == 14) { open_settings(NULL); show_page(PG_MACHINE); lv_obj_update_layout(s_set); lv_obj_scroll_to_y(s_pg[PG_MACHINE], 500, LV_ANIM_OFF); }
    s_seen_version = UINT32_MAX;
}
#endif

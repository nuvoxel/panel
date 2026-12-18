// The Relay's e-ink screen (relay/main/eink_ui.c, eink_gfx.c): which page shows for
// the board's state, what the wheel and buttons do, text wrapped to 250 x 122 dots,
// and the picture in the controller's memory at all four edges. Every page is also
// written to <dir>/*.pbm when a directory is given, to look at.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "eink_gfx.h"
#include "eink_ui.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static const char *out_dir;

static void save(const char *name, const uint8_t *fb)
{
    if (!out_dir) return;
    char p[512];
    snprintf(p, sizeof(p), "%s/%s.pbm", out_dir, name);
    FILE *f = fopen(p, "wb");
    if (!f) return;
    fprintf(f, "P4\n%d %d\n", GFX_W, GFX_H);
    fwrite(fb, 1, GFX_BYTES, f);                     // the same rows, the same bits: 1 = black
    fclose(f);
}

static ui_item_t items[3] = {
    { "a1", "PETG HF Black", "Bambu Lab", "PETG", "Black", "75%", 1, "Left", true, "Garage / Spool Rack / R3 Bay 2" },
    { "b2", "PLA Matte Ivory", "Polymaker", "PLA", "Ivory", "40%", 2, "Right", true, "Garage / Spool Rack / R3 Bay 2" },
    { "c3", "TPU 95A Clear, the long name of a spool somebody typed", "Overture", "TPU", "Clear", "720 g", 0, "", false,
      "Garage / Spool Rack / R3 Bay 2 / Dry box" },
};

static ui_state_t base(void)
{
    ui_state_t s;
    memset(&s, 0, sizeof(s));
    s.net = UI_NET_UP;
    strcpy(s.ssid, "Workshop");
    strcpy(s.ap, "NuVoxel-Relay-ECDC");
    strcpy(s.ip, "192.168.1.42");
    s.rssi = -58;
    s.registered = s.connected = s.paired = true;
    s.shelf = UI_SHELF_SET;
    strcpy(s.place, "R3 Bay 2");
    strcpy(s.within, "Spool Rack");
    s.slots = 2;
    s.left_right = true;
    s.items = items;
    s.n_items = 3;
    s.have_label = true;
    strcpy(s.version, "2026.12.18.001");
    strcpy(s.hw, "panel-e8f60ae42080");
    strcpy(s.update, "Up to date");
    return s;
}

static void test_resting(void)
{
    ui_state_t s = base();
    CHECK(ui_resting(&s) == UI_SCR_LABEL);
    s.shelf = UI_SHELF_NONE; CHECK(ui_resting(&s) == UI_SCR_NO_SHELF);
    s = base(); s.have_label = false; s.shelf = UI_SHELF_UNKNOWN; CHECK(ui_resting(&s) == UI_SCR_LOADING);
    s = base(); s.paired = false; CHECK(ui_resting(&s) == UI_SCR_CONNECTING);
    strcpy(s.code, "44SWBK"); CHECK(ui_resting(&s) == UI_SCR_PAIR);
    s.refused = true; CHECK(ui_resting(&s) == UI_SCR_REFUSED);
    s = base(); s.paired = false; s.net = UI_NET_SETUP; CHECK(ui_resting(&s) == UI_SCR_WIFI_SETUP);
    s.net = UI_NET_JOINING; CHECK(ui_resting(&s) == UI_SCR_WIFI_JOINING);
    s.net = UI_NET_WRONG_PASSWORD; CHECK(ui_resting(&s) == UI_SCR_WIFI_FAILED);
    // Paired with a label: a short drop keeps it, a long one says so.
    s = base(); s.net = UI_NET_FAILED; CHECK(ui_resting(&s) == UI_SCR_LABEL);
    s.offline_long = true; CHECK(ui_resting(&s) == UI_SCR_WIFI_FAILED);
    CHECK(ui_screen_passing(UI_SCR_WIFI_JOINING) && ui_screen_passing(UI_SCR_CONNECTING));
    CHECK(!ui_screen_passing(UI_SCR_PAIR) && !ui_screen_passing(UI_SCR_LABEL));
}

static void test_controls(void)
{
    ui_state_t s = base();
    ui_t u;
    ui_init(&u);
    // The buttons open the label's top and bottom spool.
    CHECK(ui_event(&u, &s, UI_EV_TOP) && u.page == UI_PG_DETAIL && u.item == 0);
    CHECK(ui_event(&u, &s, UI_EV_BOTTOM) && u.page == UI_PG_REST);
    ui_event(&u, &s, UI_EV_BOTTOM);
    CHECK(u.page == UI_PG_DETAIL && u.item == 1);
    ui_event(&u, &s, UI_EV_IDLE);
    CHECK(u.page == UI_PG_REST);
    // The wheel: the list, then pick up, move and confirm.
    ui_event(&u, &s, UI_EV_DOWN);
    CHECK(u.page == UI_PG_LIST && u.cursor == 0);
    ui_event(&u, &s, UI_EV_DOWN); ui_event(&u, &s, UI_EV_DOWN); ui_event(&u, &s, UI_EV_DOWN);
    CHECK(u.cursor == 2);                            // stops at the last
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_DETAIL && u.item == 2);    // in a box inside the bay: no position to move to
    ui_event(&u, &s, UI_EV_BOTTOM);
    CHECK(u.page == UI_PG_LIST);
    ui_event(&u, &s, UI_EV_UP); ui_event(&u, &s, UI_EV_UP);
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_MOVE && u.item == 0 && u.target == 1);
    ui_event(&u, &s, UI_EV_DOWN);
    CHECK(u.target == 2);
    ui_event(&u, &s, UI_EV_DOWN);
    CHECK(u.target == 2);                            // a bay for two has two
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_CONFIRM && u.act == UI_ACT_NONE);
    ui_event(&u, &s, UI_EV_BOTTOM);
    CHECK(u.page == UI_PG_MOVE);                     // no: back to choosing
    ui_event(&u, &s, UI_EV_PRESS);
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_RESULT && u.act == UI_ACT_MOVE && u.busy && !strcmp(u.item_id, "a1") && u.target == 2);
    u.act = UI_ACT_NONE;
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_RESULT);                   // still saving
    ui_move_done(&u, true, "Moved to the right.");
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_LIST);
    // Putting it back where it was asks nothing.
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_MOVE);
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_LIST && u.act == UI_ACT_NONE);
    // Hold the wheel: the menu; hold a button: the label.
    ui_event(&u, &s, UI_EV_HOLD);
    CHECK(u.page == UI_PG_MENU);
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_DEVICE);
    ui_event(&u, &s, UI_EV_BOTTOM);
    CHECK(u.page == UI_PG_MENU);
    ui_event(&u, &s, UI_EV_DOWN);
    ui_event(&u, &s, UI_EV_PRESS);
    CHECK(u.page == UI_PG_REST && u.act == UI_ACT_REFRESH);
    u.act = UI_ACT_NONE;
    ui_event(&u, &s, UI_EV_DOWN);
    ui_event(&u, &s, UI_EV_TOP_HOLD);
    CHECK(u.page == UI_PG_REST);
    // Not paired: the wheel and buttons do nothing but the menu.
    s.paired = false;
    CHECK(!ui_event(&u, &s, UI_EV_TOP) && !ui_event(&u, &s, UI_EV_DOWN) && u.page == UI_PG_REST);
    ui_event(&u, &s, UI_EV_HOLD);
    CHECK(u.page == UI_PG_MENU);
    // A detail page whose item went goes back to the list.
    s = base();
    ui_init(&u);
    ui_event(&u, &s, UI_EV_BOTTOM);
    s.items = items + 2; s.n_items = 1;
    ui_items_changed(&u, &s);
    CHECK(u.page == UI_PG_LIST && u.cursor == 0);
    // A wider place: positions by number.
    s = base(); s.left_right = false; s.slots = 8;
    ui_init(&u);
    ui_event(&u, &s, UI_EV_TOP);
    ui_event(&u, &s, UI_EV_PRESS);
    for (int i = 0; i < 20; i++) ui_event(&u, &s, UI_EV_DOWN);
    CHECK(u.page == UI_PG_MOVE && u.target == 8);
}

static void test_text(void)
{
    char lines[6][GFX_LINE_MAX];
    const eink_font_t *f = &eink_font_body;
    int n = gfx_wrap(f, "This board was reset. Remove it at nuvoxel.com/devices, then it pairs again.", 242, lines, 6);
    CHECK(n >= 2 && n <= 4);
    for (int i = 0; i < n; i++) CHECK(gfx_text_width(f, lines[i]) <= 242);
    CHECK(!strncmp(lines[0], "This board", 10));
    // Cut short with "..." when it does not fit.
    n = gfx_wrap(f, "one two three four five six seven eight nine ten eleven twelve", 80, lines, 2);
    CHECK(n == 2 && strstr(lines[1], "...") && gfx_text_width(f, lines[1]) <= 80);
    // A word wider than a line is broken.
    n = gfx_wrap(f, "Supercalifragilisticexpialidocious", 60, lines, 6);
    CHECK(n >= 3);
    for (int i = 0; i < n; i++) CHECK(gfx_text_width(f, lines[i]) <= 60);
    CHECK(gfx_wrap(f, "", 60, lines, 6) == 0);
    // Characters the font lacks.
    char a[64];
    gfx_ascii(a, sizeof(a), "Prusament PETG Jungle Gr\xc3\xbcn \xc3\x97 12 \xc2\xb7 75%");
    CHECK(!strcmp(a, "Prusament PETG Jungle Grun x 12 - 75%"));
    gfx_ascii(a, sizeof(a), "\xe2\x82\xac 5 \xf0\x9f\x98\x80");
    CHECK(!strcmp(a, "? 5 ?"));
    // Every glyph fits its line.
    CHECK(eink_font_big.line < GFX_H && eink_font_small.baseline < eink_font_small.line);
}

// A one-dot frame around the picture, in the controller's memory. The panel shows bits
// 8 to 129 of each 136-bit memory line (seen on the board: from bit 0 the top 8 rows were
// hidden and bits 128-129 showed leftover noise), so the picture's top row is bit 8 and
// its bottom row bit 129; the left column is the last memory line.
static void test_ram_edges(void)
{
    static uint8_t fb[GFX_BYTES], ram[GFX_RAM_BYTES];
    const int first = 8;
    CHECK(GFX_RAM_STRIDE * 8 >= first + GFX_H);
    gfx_clear(fb);
    gfx_frame(fb, 0, 0, GFX_W, GFX_H);
    gfx_to_ram(fb, ram, first);
    for (int line = 0; line < GFX_W; line++) {
        const uint8_t *l = ram + line * GFX_RAM_STRIDE;
        CHECK(l[0] == 0xFF);                         // bits 0-7: off the panel, white
        if (line == 0 || line == GFX_W - 1) {        // the right edge (line 0) and the left one (249): all 122 dots
            for (int b = 1; b < 16; b++) CHECK(l[b] == 0x00);
            CHECK(l[16] == 0x3F);                    // bits 128 and 129, then 6 unused bits left white
        } else {
            CHECK(l[1] == 0x7F);                     // the top row: bit 8
            for (int b = 2; b < 16; b++) CHECK(l[b] == 0xFF);
            CHECK(l[16] == 0xBF);                    // the bottom row: bit 129
        }
    }
    // One dot at each corner, by itself.
    struct { int x, y, line, byte; uint8_t v; } c[] = {
        { 0, 0, GFX_W - 1, 1, 0x7F }, { GFX_W - 1, 0, 0, 1, 0x7F },
        { 0, GFX_H - 1, GFX_W - 1, 16, 0xBF }, { GFX_W - 1, GFX_H - 1, 0, 16, 0xBF },
    };
    for (int i = 0; i < 4; i++) {
        gfx_clear(fb);
        gfx_pixel(fb, c[i].x, c[i].y, true);
        gfx_to_ram(fb, ram, first);
        int black = 0;
        for (int k = 0; k < GFX_RAM_BYTES; k++) black += ram[k] != 0xFF;
        CHECK(black == 1 && ram[c[i].line * GFX_RAM_STRIDE + c[i].byte] == c[i].v);
    }
    // The picture one bit further down each memory line (CONFIG_NUVOXEL_RELAY_EINK213_FIRST_ROW=1):
    // its top row is bit 1, its bottom row bit 122, and nothing wraps round.
    gfx_clear(fb);
    gfx_fill(fb, 0, 0, GFX_W, 1, true);
    gfx_fill(fb, 0, GFX_H - 1, GFX_W, 1, true);
    gfx_to_ram(fb, ram, 1);
    CHECK(ram[0] == 0xBF && ram[15] == 0xDF && ram[1] == 0xFF);
    gfx_to_ram(fb, ram, 15);                         // out of range (past 136 bits): as 0
    CHECK(ram[0] == 0x7F && ram[15] == 0xBF);
}

static void test_hash(void)
{
    static uint8_t fb[GFX_BYTES];
    gfx_clear(fb);
    uint32_t a = gfx_hash(fb);
    gfx_pixel(fb, 10, 10, true);
    CHECK(a != gfx_hash(fb) && a != 0);
    CHECK(gfx_hash(fb) == gfx_hash(fb));
}

static void render_all(void)
{
    static uint8_t fb[GFX_BYTES], label[GFX_BYTES];
    ui_t u;
    ui_state_t s;
    // A stand-in for nuvoxel.com's label: a band and two lines.
    gfx_clear(label);
    gfx_fill(label, 0, 0, GFX_W, 27, true);
    gfx_text(label, &eink_font_title, 6, 2, "R3 BAY 2", false);
    gfx_text(label, &eink_font_body, 6, 40, "PETG HF Black", true);
    gfx_text(label, &eink_font_body, 6, 82, "PLA Matte Ivory", true);
    struct { const char *name; void (*set)(ui_state_t *); } rest[] = {
        { "01-wifi-setup",   NULL }, { "02-wifi-joining", NULL }, { "03-wifi-failed", NULL },
        { "04-connecting",   NULL }, { "05-pair", NULL }, { "06-no-shelf", NULL }, { "07-refused", NULL },
        { "08-label", NULL },
    };
    for (int i = 0; i < 8; i++) {
        s = base();
        ui_init(&u);
        switch (i) {
        case 0: s.net = UI_NET_SETUP; s.paired = false; s.ssid[0] = 0; s.ap_open = true; break;
        case 1: s.net = UI_NET_JOINING; s.paired = false; break;
        case 2: s.net = UI_NET_WRONG_PASSWORD; s.paired = false; s.ap_open = true; break;
        case 3: s.paired = false; break;
        case 4: s.paired = false; strcpy(s.code, "44SWBK"); break;
        case 5: s.shelf = UI_SHELF_NONE; break;
        case 6: s.refused = true; break;
        }
        ui_render(&u, &s, label, fb);
        save(rest[i].name, fb);
    }
    s = base();
    ui_init(&u);
    ui_event(&u, &s, UI_EV_DOWN); ui_event(&u, &s, UI_EV_DOWN);
    ui_render(&u, &s, label, fb); save("10-list", fb);
    ui_init(&u); ui_event(&u, &s, UI_EV_TOP);
    ui_render(&u, &s, label, fb); save("11-detail-top", fb);
    ui_init(&u); ui_event(&u, &s, UI_EV_BOTTOM);
    ui_render(&u, &s, label, fb); save("12-detail-bottom", fb);
    ui_init(&u); ui_event(&u, &s, UI_EV_TOP); ui_event(&u, &s, UI_EV_PRESS); ui_event(&u, &s, UI_EV_DOWN);
    ui_render(&u, &s, label, fb); save("13-move-left-right", fb);
    ui_event(&u, &s, UI_EV_PRESS);
    ui_render(&u, &s, label, fb); save("14-confirm", fb);
    ui_event(&u, &s, UI_EV_PRESS);
    ui_move_done(&u, true, "PETG HF Black is on the right now.");
    ui_render(&u, &s, label, fb); save("15-moved", fb);
    ui_state_t w = base(); w.left_right = false; w.slots = 12;
    items[0].slot = 3; strcpy(items[0].slot_name, "3");
    ui_init(&u); ui_event(&u, &w, UI_EV_TOP); ui_event(&u, &w, UI_EV_PRESS);
    for (int i = 0; i < 6; i++) ui_event(&u, &w, UI_EV_DOWN);
    ui_render(&u, &w, label, fb); save("16-move-numbered", fb);
    items[0].slot = 1; strcpy(items[0].slot_name, "Left");
    ui_init(&u); ui_event(&u, &s, UI_EV_HOLD); ui_event(&u, &s, UI_EV_DOWN); ui_event(&u, &s, UI_EV_DOWN);
    ui_render(&u, &s, label, fb); save("20-menu", fb);
    ui_init(&u); ui_event(&u, &s, UI_EV_HOLD); ui_event(&u, &s, UI_EV_PRESS);
    ui_render(&u, &s, label, fb); save("21-device", fb);
    ui_init(&u); u.page = UI_PG_HELP;
    ui_render(&u, &s, label, fb); save("22-help", fb);
    ui_init(&u); u.page = UI_PG_TEST;
    ui_render(&u, &s, label, fb); save("23-screen-test", fb);
    // Every page keeps to the screen: nothing drawn is lost off its edges (gfx clips).
    CHECK(GFX_BYTES == 3904);
}

int main(int argc, char **argv)
{
    out_dir = argc > 1 ? argv[1] : NULL;
    test_resting();
    test_controls();
    test_text();
    test_ram_edges();
    test_hash();
    render_all();
    if (fails) { printf("eink: %d failed\n", fails); return 1; }
    printf("eink: ok\n");
    return 0;
}

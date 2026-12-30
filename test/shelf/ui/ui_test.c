// Draws the controller's screen (main/shelf/shelf_ui.c) with made-up shelves, to
// look at. Run ./render.sh; it writes one BMP per screen.
#include "../../../main/shelf/shelf_ui.c"
#include <stdio.h>
static shelf_view_t D; static shelf_net_t N = {"192.168.1.40", "", true}; static uint32_t s_ms;
uint32_t shelf_version(void) { return D.version; }
void shelf_view(shelf_view_t *o) { *o = D; }
void shelf_printers_ask(void) {}
int shelf_printers(shelf_printer_t *o)
{
    static const shelf_printer_t p[4] = {{"a", "Phomemo M120", "Garage", true}, {"b", "Zebra ZD620", "1.5 \u00d7 1 in \u00b7 Office \u00b7 192.168.1.50", true},
        {"c", "Zebra ZD620", "4 \u00d7 6 in \u00b7 Office \u00b7 192.168.1.51", true}, {"d", "Phomemo M220", "Shed", false}};
    memcpy(o, p, sizeof(p));
    return 4;
}
static code_t C; static uint32_t s_cv;
uint32_t usb_scanner_version(void) { return s_cv; }
void usb_scanner_last(code_t *o) { *o = C; }
void shelf_print(const shelf_slot_t *s, const char *p) { (void)s; (void)p; }
uint32_t shelf_print_version(void) { return 1; }
void shelf_print_said(char *o, int n) { snprintf(o, n, "Label printed"); }
bool shelf_do(shelf_cmd_t c, int s, int a) { (void)c; (void)s; (void)a; return true; }
bool shelf_name(int s, const char *n) { (void)s; (void)n; return true; }
void shelf_net(shelf_net_t *o) { *o = N; }
// A made-up logo: a red ring and dark bars for letters, on white. LOGO_FILE: a real one, as nuvoxel.com sends it.
static bool s_logos;
uint32_t shelf_logo(const char *brand, bool ask, uint32_t have, uint8_t *px)
{
    (void)ask;
    if (!s_logos || !brand[0]) return 0;
    if (!px || have == 1) return 1;
    FILE *f = getenv("LOGO_FILE") ? fopen(getenv("LOGO_FILE"), "rb") : NULL;
    if (f) { fread(px, 1, SHELF_LOGO_BYTES, f); fclose(f); return 1; }
    for (int y = 0; y < SHELF_LOGO_H; y++)
        for (int x = 0; x < SHELF_LOGO_W; x++) {
            int d = (x - 20) * (x - 20) + (y - 20) * (y - 20);
            uint16_t c = d < 17 * 17 && d > 9 * 9 ? 0xF800 : x >= 46 && x < 146 && y >= 8 && y < 32 && x % 17 < 11 ? 0x2104 : 0xFFFF;
            px[(y * SHELF_LOGO_W + x) * 2] = (uint8_t)c; px[(y * SHELF_LOGO_W + x) * 2 + 1] = (uint8_t)(c >> 8);
        }
    return 1;
}
static uint32_t ms(void) { return s_ms; }
static __attribute__((aligned(64))) uint8_t fb[W * H * 3];
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) { (void)a; (void)p; lv_display_flush_ready(d); }
static void shot(const char *dir, const char *name)
{
    D.version++;
    for (int i = 0; i < 40; i++) { s_ms += 20; lv_timer_handler(); }
    char f[300]; snprintf(f, sizeof(f), "%s/%s.bmp", dir, name);
    FILE *o = fopen(f, "wb");
    uint32_t sz = sizeof(fb), h[13] = {54 + sz, 0, 54, 40, W, (uint32_t)-H, 1 | 24 << 16, 0, sz, 0, 0, 0, 0};
    fwrite("BM", 1, 2, o); fwrite(h, 4, 13, o); fwrite(fb, 1, sz, o); fclose(o);
}
static int A = 4; static rack_map_t M;
static void fill(int bays)
{
    static const struct { const char *n, *m; uint32_t c; } K[] = {{"PLA Basic", "PLA", 0xFFFFFF}, {"PolyTerra Charcoal Black", "PLA", 0x26282A}, {"PETG HF Red", "PETG", 0xBC0900}, {"Prusament Galaxy Silver", "PLA", 0x9A9CA0}, {"PAHT-CF Black", "PAHT-CF", 0x111111}, {"Support for PLA/PETG", "PLA-S", 0x30A060}};
    uint32_t was = D.version;
    memset(&D, 0, sizeof(D)); D.version = was; D.power = true; D.bays = bays; D.across = A;
    uint32_t id[24]; for (int i = 0; i < bays; i++) id[i] = (uint32_t)i + 1;
    static rack_placed_t P; rack_place(&M, id, bays, A, &P); D.cols = P.cols; D.cells = P.cells; strcpy(D.rack, M.name);
    for (int i = 0; i < bays * 2; i++) { D.slot[i].cell = P.cell[i]; strcpy(D.slot[i].at, P.at[i]); }
    for (int i = 0; i < bays; i++) D.bay[i] = (shelf_bay_t){.online = true, .node = (uint8_t)(i + 1), .fw = 1, .flags = SP_S_NFC | SP_S_LOOP};
    for (int i = 0; i < bays * 2; i++) {
        shelf_slot_t *s = &D.slot[i];
        s->state = i % 5 == 4 ? SL_EMPTY : SL_FULL; s->sensor = true; s->mm = s->state == SL_FULL ? 42 : SP_MM_NONE;
        if (s->state != SL_FULL || i % 7 == 5) continue;
        s->tagged = s->looked_up = s->has_color = true; strcpy(s->uid, "A1B2C3D4"); strcpy(s->name, K[i % 6].n); strcpy(s->material, K[i % 6].m);
        s->info = (spool_info_t){.nozzle_min = 190, .nozzle_max = 230, .bed = 35, .dry = 55, .dry_hours = 8, .grams = 1000, .meters = 330, .diameter = 175, .code = "A00-W1", .made = "May 17, 2024"};
        if (i % 6 == 0) { strcpy(s->info.brand, "Bambu Lab"); strcpy(s->info.color, "Jade White"); }
        s->white_taught = true; s->r = K[i % 6].c >> 16; s->g = K[i % 6].c >> 8; s->b = K[i % 6].c;
    }
}
int main(int c, char **v)
{
    const char *dir = c > 1 ? v[1] : ".";
    lv_init(); lv_tick_set_cb(ms);
    lv_display_t *d = lv_display_create(W, H);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB888);
    lv_display_set_buffers(d, fb, NULL, sizeof(fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    shelf_ui_build(lv_screen_active(), NULL, NULL);
    shelf_ui_codes();
    lv_obj_t *bays = box(lv_layer_top(), 0, 0, W, H, C_BG, 0); shelf_ui_bays(box(bays, 100, 60, 572, 366, C_BG, 0), 572, 366); show(bays, false);
    memset(&D, 0, sizeof(D)); shot(dir, "1-no-power");
    D.power = true; strcpy(N.code, "K7M-Q2P"); shot(dir, "2-pairing"); s_pair_later = true; shot(dir, "2a-pairing-later"); s_pair_later = false; N.code[0] = 0;
    fill(1); shot(dir, "3-station");
    fill(2); D.slot[1].located = true; shot(dir, "4-two-bays");
    s_open = 1; D.slot[0].measured = true; D.slot[0].light[0] = 41234; D.slot[0].light[1] = 39871; D.slot[0].light[2] = 30122; D.slot[0].taught = true; shot(dir, "5-slot"); s_printed = true; shot(dir, "5b-printed"); s_printed = false; strcpy(s_last, "c"); show(s_pick, true); draw_pick(); shot(dir, "5c-pick"); show(s_pick, false); s_setup = true; shot(dir, "5a-set-up"); s_setup = false; s_open = 0;
    fill(2); D.slot[1] = (shelf_slot_t){.state = SL_FULL, .sensor = true, .mm = 40, .plain = true}; s_open = 2; shot(dir, "5b-no-tag"); s_open = 0;
    fill(1); N.cloud = false; N.ip[0] = 0; D.slot[0].state = SL_EMPTY; D.slot[0].tagged = false;
    D.slot[1] = (shelf_slot_t){.state = SL_FULL, .sensor = true, .taught = true, .mm = 140, .tagged = true, .uid = "EDF47536"}; shot(dir, "5c-offline");
    s_open = 2; shot(dir, "5d-offline-slot"); s_open = 0; N.cloud = true; strcpy(N.ip, "192.168.1.40");
    // With a logo; the second name is too long to leave it room. The words alone again when it is gone.
    s_logos = true; fill(1); strcpy(D.slot[1].info.brand, "Polymaker"); shot(dir, "13-logo-two-slots");
    strcpy(D.slot[1].name, "PolyTerra Matte Dual Color Shadow Black and Red"); shot(dir, "13a-logo-long-name");
    s_open = 1; shot(dir, "13b-logo-slot"); s_setup = true; shot(dir, "13c-logo-set-up"); s_setup = false; s_open = 0;
    fill(2); s_open = 1; shot(dir, "13d-logo-four-slots"); s_open = 0; shot(dir, "13e-small-cards");
    fill(1); s_logos = false; shot(dir, "13f-logo-gone");
    fill(9); D.bay[3].online = false; D.slot[6].state = D.slot[7].state = SL_OFFLINE; strcpy(D.note, "Programming bay board 4 on chain A"); shot(dir, "6-nine-bays");
    fill(6); shot(dir, "6a-six-bays"); fill(4); shot(dir, "6b-four-bays");
    fill(24); shot(dir, "7-24-bays"); show_slot(30, LV_ANIM_OFF); shot(dir, "7a-scrolled"); show_slot(47, LV_ANIM_OFF); shot(dir, "7b-end");
    A = 6; fill(6); shot(dir, "7c-6-across"); fill(24); shot(dir, "7d-6-across-48"); show_slot(29, LV_ANIM_OFF); shot(dir, "7e-moved"); A = 12; fill(24); shot(dir, "7f-12-across"); fill(4); shot(dir, "7h-first-4"); fill(3); shot(dir, "7i-first-3"); fill(12); shot(dir, "7j-chain-a"); A = 2; fill(2); shot(dir, "7g-2-across"); A = 4;
    fill(2); shelf_ui_machine("Makera_Z1P_000001", "Running  42%", 0x3DDC84); shot(dir, "11-machine"); strcpy(D.note, "Programming bay board 4 on chain A"); shot(dir, "11a-machine-note"); D.note[0] = 0; N.cloud = false; shot(dir, "11b-machine-offline"); N.cloud = true; shelf_ui_machine(NULL, "", 0);
    fill(2); strcpy(D.slot[0].label, "Top left"); D.slot[1] = (shelf_slot_t){.state = SL_EMPTY, .off = true, .sensor = true}; shot(dir, "8-named"); open_card(1, true); shot(dir, "8a-set-up"); keyboard(s_c_name, NULL); shot(dir, "8b-typing"); keyboard(NULL, NULL); s_open = 0;
    // In a rack nuvoxel.com describes, its lowest row A: boards 1 to 5 placed, 6 not yet.
    strcpy(M.name, "Spool Rack"); M.cols = 12; M.rows = 4;
    for (int i = 0; i < 5; i++) { rack_bay_t *r = &M.bay[M.n++]; r->board = (uint32_t)i + 1; r->col = i % 3 * 2; r->row = 3 - i / 3; for (int k = 0; k < 2; k++) snprintf(r->at[k], 8, "%c%d", 'A' + i / 3, r->col + k + 1); }
    fill(6); shot(dir, "12-rack"); D.slot[2].located = D.slot[3].located = true; show(bays, true); shelf_ui_bays_refresh(); shot(dir, "12a-rack-bays"); show(bays, false); memset(&M, 0, sizeof(M)); fill(2);
    D.bay[1].flags = SP_S_NFC; show(bays, true); shelf_ui_bays_refresh(); shot(dir, "9-bays"); show(bays, false);
    C = (code_t){.state = CODE_FOUND, .code = "6938936716785", .name = "PLA Basic", .brand = "Bambu Lab", .material = "PLA", .color = "Bambu Green", .has_color = true, .r = 0, .g = 0xAE, .b = 0x42, .have = 3, .where = "Garage \u00b7 Rack \u00b7 Shelf 2"};
    s_cv++; shot(dir, "10-scanned"); on_code_print(NULL); shot(dir, "10a-pick"); show(s_pick, false);
    C = (code_t){.state = CODE_FOUND, .code = "012345678905", .name = "Super Glue Gel", .brand = "Gorilla"}; s_cv++; shot(dir, "10b-other");
    C = (code_t){.state = CODE_UNKNOWN, .code = "012345678905"}; s_cv++; shot(dir, "10c-unknown");
    return 0;
}

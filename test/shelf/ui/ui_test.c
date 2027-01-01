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
bool shelf_present(void) { return true; }
bool shelf_put(const put_ask_t *a) { (void)a; return true; }
void shelf_put_ask(const char *i) { (void)i; }
uint32_t shelf_put_version(void) { return 0; }
void shelf_put_said(char *o, int n) { snprintf(o, n, "Put it in A3. Its light is on"); }
bool shelf_name(int s, const char *n) { (void)s; (void)n; return true; }
static lk_view_t LV; static uint32_t s_lkv;
uint32_t shelf_link_version(void) { return s_lkv; }
void shelf_link_view(lk_view_t *o) { *o = LV; }
bool shelf_link_pick(const char *i) { (void)i; return true; }
bool shelf_link_for(const char *k) { (void)k; return true; }
bool shelf_link_brand(const char *k) { (void)k; return true; }
bool shelf_link_color(const char *k) { (void)k; return true; }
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
        if (i % 7 == 1) { s->has_percent = true; s->percent = (uint8_t)(i * 9 % 101); } else s->left = (uint8_t[]){LEFT_PLENTY, LEFT_FULL, LEFT_LOW, LEFT_HALF, LEFT_NONE}[i % 5];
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
    // A spool being put away.
    fill(2); strcpy(D.put.name, "Bambu Lab PLA Basic Jade White"); D.put.step = PUT_GO; D.put.slot = 2; D.slot[1].front = FL_GO; shot(dir, "16-put-away");
    D.put.step = PUT_WRONG; D.put.wrong = 1; D.slot[0].front = FL_WRONG; shot(dir, "16a-wrong-slot");
    D.put.step = PUT_DONE; D.put.wrong = 0; D.slot[0].front = FL_OFF; D.slot[1].front = FL_RIGHT; shot(dir, "16b-there");
    D.put.step = PUT_NO_ROOM; D.put.slot = 0; D.slot[1].front = FL_OFF; shot(dir, "16c-no-room"); memset(&D.put, 0, sizeof(D.put));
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
    // How much is left.
    fill(2); D.slot[0].left = LEFT_FULL; D.slot[0].box = true; s_open = 1; shot(dir, "15-in-its-box"); D.slot[0].box = false; D.slot[0].left = LEFT_HALF; shot(dir, "15a-about-half"); D.slot[0].left = LEFT_NONE; D.slot[0].has_percent = true; D.slot[0].percent = 100; shot(dir, "15b-recorded"); s_open = 0;
    // Tags of one's own.
    fill(2); shelf_slot_t *n = &D.slot[1]; *n = (shelf_slot_t){.state = SL_FULL, .sensor = true, .taught = true, .white_taught = true, .mm = 40, .tagged = true, .looked_up = true, .use = TU_FREE, .uid = "04112233445566", .cell = n->cell}; strcpy(n->at, "A2");
    shot(dir, "14-new-tag"); s_open = 2; shot(dir, "14a-new-tag-slot");
    LV = (lk_view_t){.state = LK_ASKING, .slot = 2}; s_lkv++; shot(dir, "14b-asking");
    LV.state = LK_CHOICES; s_lkv++; shot(dir, "14c-no-choices");
    static const struct { const char *n, *w; uint32_t c; int p, why; } K2[] = {{"Bambu Lab PLA Basic Jade White", "R1 Bay 1", 0xFFFFFF, 64, WHY_HERE}, {"Polymaker PolyTerra PLA Charcoal Black", "Garage, Shelf 2", 0x26282A, 100, WHY_TAG}, {"Prusament PETG Prusa Orange", "", 0xFA6831, 35, WHY_COLOR}, {"eSUN PLA+ Cold White", "Dry box", 0xF0F4F8, -1, WHY_COLOR}, {"Hatchbox ABS with a very long name that does not fit on one line of it", "R2 Bay 11", 0x3050C0, 8, 0}};
    for (int i = 0; i < 24; i++) { spool_item_t *c = &LV.page.item[i]; int k = i % 5; *c = (spool_item_t){.has_color = i != 7, .r = K2[k].c >> 16, .g = K2[k].c >> 8, .b = K2[k].c, .percent = K2[k].p, .why = i < 5 ? K2[k].why : 0}; snprintf(c->name, sizeof(c->name), "%s", K2[k].n); strcpy(c->where, K2[k].w); }
    LV.page.n = 24; s_lkv++; shot(dir, "14d-choices"); lv_obj_scroll_to_y(s_l_list, 10000, LV_ANIM_OFF); shot(dir, "14e-choices-end");
    // All of them, by page, brand and color.
    item_page_t *pg = &LV.page; pg->paged = true; pg->total = 52; strcpy(pg->item[1].brand, "SUNLU"); strcpy(pg->item[1].name, "PLA+ 2.0"); strcpy(pg->item[1].color, "Coffee Brown"); pg->item[1].r = 0x4B; pg->item[1].g = 0x36; pg->item[1].b = 0x21; pg->item[1].why = WHY_COLOR;
    static const struct { const char *n; int c; } BR[] = {{"Bambu Lab", 21}, {"eSUN", 3}, {"Hatchbox", 2}, {"Polymaker", 8}, {"Prusament", 5}, {"SUNLU", 7}, {"A Very Long Brand Name In", 1}, {"No brand", 5}};
    static const struct { const char *n; uint32_t h; int c; } CO[] = {{"Black", 0x1A1A1A, 9}, {"Gray", 0x8E8E8E, 4}, {"White", 0xFFFFFF, 11}, {"Brown", 0x6D4C41, 2}, {"Red", 0xD32F2F, 5}, {"Orange", 0xF57C00, 3}, {"Yellow", 0xFFD600, 2}, {"Green", 0x43A047, 6}, {"Blue", 0x1E63C4, 128}, {"Purple", 0x7B3FA0, 1}, {"Pink", 0xF48FB1, 1}, {"No color", 0, 3}};
    pg->brands = 8; for (int i = 0; i < 8; i++) { item_filter_t *f = &pg->by_brand[i]; snprintf(f->key, 40, "b%d", i); snprintf(f->name, 24, "%s", BR[i].n); f->count = (uint16_t)BR[i].c; }
    pg->colors = 12; for (int i = 0; i < 12; i++) { item_filter_t *f = &pg->by_color[i]; snprintf(f->key, 40, "c%d", i); strcpy(f->name, CO[i].n); f->count = (uint16_t)CO[i].c; f->has_color = i < 11; f->r = CO[i].h >> 16; f->g = CO[i].h >> 8; f->b = CO[i].h; }
    s_lkv++; lv_obj_scroll_to_y(s_l_list, 0, LV_ANIM_OFF); shot(dir, "15-all-spools"); lv_obj_scroll_to_y(s_l_list, 10000, LV_ANIM_OFF); shot(dir, "15a-page-end"); pg->from = 24; s_lkv++; shot(dir, "15b-second-page"); lv_obj_scroll_to_y(s_l_list, 10000, LV_ANIM_OFF); shot(dir, "15c-second-page-end"); pg->from = 0;
    lv_obj_send_event(s_l_by[BY_BRAND], LV_EVENT_CLICKED, NULL); shot(dir, "15d-brands"); show(s_l_sheet, false); lv_obj_send_event(s_l_by[BY_COLOR], LV_EVENT_CLICKED, NULL); shot(dir, "15e-colors"); show(s_l_sheet, false);
    LV.busy = true; s_lkv++; shot(dir, "15f-getting"); LV.busy = false; strcpy(LV.why, "x"); s_lkv++; shot(dir, "15g-no-answer"); LV.why[0] = 0;
    item_page_t *all = malloc(sizeof(*all)); *all = *pg; strcpy(pg->brand, "b5"); strcpy(pg->color, "c3"); pg->item[0] = pg->item[1]; pg->n = pg->total = 1; s_lkv++; shot(dir, "15h-sunlu-brown"); pg->n = pg->total = 0; s_lkv++; shot(dir, "15i-none-left"); lv_obj_send_event(s_l_by[BY_BRAND], LV_EVENT_CLICKED, NULL); shot(dir, "15j-brand-chosen"); show(s_l_sheet, false);
    *pg = *all; pg->brands = BRANDS_MAX; for (int i = 8; i < BRANDS_MAX; i++) { pg->by_brand[i] = pg->by_brand[i % 8]; snprintf(pg->by_brand[i].key, 40, "b%d", i); } s_lkv++; lv_obj_send_event(s_l_by[BY_BRAND], LV_EVENT_CLICKED, NULL); shot(dir, "15k-48-brands"); show(s_l_sheet, false); free(all);
    LV.item = LV.page.item[0]; LV.other = LV.page.item[2]; LV.state = LK_LINKING; s_lkv++; shot(dir, "14f-saving"); LV.state = LK_ON_OTHER; s_lkv++; shot(dir, "14g-on-other");
    LV.state = LK_SIDE; s_lkv++; shot(dir, "14h-turn"); strcpy(LV.why, LK_CHANGING_ID); s_lkv++; shot(dir, "14i-turn-refused"); LV.state = LK_SURE; s_lkv++; shot(dir, "14j-sure"); LV.why[0] = 0; LV.state = LK_DONE; s_lkv++; shot(dir, "14k-done");
    strcpy(LV.more, "22"); s_lkv++; shot(dir, "14k1-another"); LV.more[0] = 0; strcpy(LV.why, "Writing on the tag stopped part way, so it reads as empty. The tag still finds this spool here."); LV.retry = true; s_lkv++; shot(dir, "14k2-not-written"); LV.retry = false; LV.why[0] = 0;
    LV.what = (tag_contents_t){.what = TC_CHOOSE, .n = 1, .choice = {{"prusa", "Prusa printers", "OpenPrintTag, for other printers and apps too"}}}; LV.state = LK_WRITE; s_lkv++; shot(dir, "14k3-write-one");
    LV.what = (tag_contents_t){.what = TC_CHOOSE, .n = 3, .choice = {{"openspool", "Snapmaker U1", "OpenSpool. The U1 needs the Extended Firmware"}, {"anycubic", "Anycubic ACE", ""}, {"elegoo", "Elegoo Canvas", "Other readers will call it an Elegoo spool"}}}; s_lkv++; shot(dir, "14k4-write-which");
    strcpy(LV.what.holds, "Anycubic PLA"); LV.state = LK_REPLACE; s_lkv++; shot(dir, "14k5-replace"); LV.state = LK_WRITING; s_lkv++; shot(dir, "14k6-writing"); LV.state = LK_FAILED; s_lkv++; shot(dir, "14l-failed");
    LV.state = LK_IDLE; s_lkv++; strcpy(n->name, "PLA Basic Jade White"); strcpy(n->material, "PLA"); strcpy(n->info.brand, "Bambu Lab"); strcpy(n->info.color, "Jade White"); n->has_color = true; n->r = n->g = n->b = 255; shot(dir, "14m-tag-without-link");
    n->use = TU_LINKED; strcpy(n->item, "x"); s_logos = true; shot(dir, "14n-linked"); ask_off(); shot(dir, "14o-take-off"); s_l_off = false; draw_link(); s_logos = false;
    n->name[0] = n->material[0] = n->item[0] = 0; memset(&n->info, 0, sizeof(n->info)); n->has_color = false; n->use = TU_CHANGING; shot(dir, "14p-changing-id"); n->use = TU_FREE; n->clash = CLASH_TWO_SPOOLS; shot(dir, "14q-two-spools"); s_open = 0; shot(dir, "14r-two-spools-shelf");
    fill(24); D.slot[1].use = TU_FREE; D.slot[1].name[0] = D.slot[1].material[0] = 0; shot(dir, "14s-new-tag-24-bays"); A = 12; fill(24); D.slot[1].use = TU_FREE; D.slot[1].name[0] = D.slot[1].material[0] = 0; shot(dir, "14t-new-tag-12-across"); A = 4;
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
    strcpy(C.item, "spool-1"); s_cv++; shot(dir, "10d-put-away"); s_c_put = true; draw_code(); shot(dir, "10e-put-away-asked"); s_c_put = false;
    C = (code_t){.state = CODE_FOUND, .code = "012345678905", .name = "Super Glue Gel", .brand = "Gorilla"}; s_cv++; shot(dir, "10b-other");
    C = (code_t){.state = CODE_UNKNOWN, .code = "012345678905"}; s_cv++; shot(dir, "10c-unknown");
    return 0;
}

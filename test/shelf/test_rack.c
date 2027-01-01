// A rack's slot names, and its layout on screens of several sizes (main/shelf/rack_layout.h).
#include <string.h>
#include "check.h"
#include "rack_layout.h"
#include "shelf_halo.h"
int g_fail, g_run;
static void t_halo(void)
{
    halo_rgb_t w = tape_color((halo_rgb_t){255, 255, 255}), br = tape_color((halo_rgb_t){54, 33, 17}), no = tape_color((halo_rgb_t){0, 0, 0}), pu = tape_color((halo_rgb_t){94, 67, 183});
    CHECK(w.r == 255 && w.g == 255 && w.b == 255); CHECK(br.r == 54 && br.g == 20 && br.b == 5); CHECK(!no.r && !no.g && !no.b); CHECK(pu.b == 183 && pu.r == 48 && pu.g == 25);

    static shelf_view_t v; static sh_state_t s; sh_out_t o;
    v.power = true; v.bays = 1; v.bay[0].online = true;
    v.slot[0].state = SL_FULL; v.slot[0].has_color = true; v.slot[0].r = 200; v.slot[1].state = SL_EMPTY;
    o = shelf_halo(&s, &v, false, 0); CHECK(o.p == HALO_SOLID && !o.sweep);                 // there at the start: not news
    v.slot[1].state = SL_FULL; o = shelf_halo(&s, &v, false, 100); CHECK(o.p == HALO_CHASE && !o.sweep);
    v.slot[1].has_color = true; v.slot[1].g = 99; o = shelf_halo(&s, &v, false, 2000); CHECK(o.p == HALO_SOLID && o.sweep && o.c.g == 99);
    o = shelf_halo(&s, &v, false, 2100); CHECK(!o.sweep);                                    // once
    v.slot[1].state = SL_EMPTY; v.slot[1].has_color = false; shelf_halo(&s, &v, false, 3000);
    v.slot[1].state = SL_FULL; o = shelf_halo(&s, &v, false, 4000); CHECK(o.p == HALO_CHASE);
    o = shelf_halo(&s, &v, false, 4000 + SH_READ_MS + 1); CHECK(o.p == HALO_SOLID);          // no tag
    v.slot[1].has_color = true; v.slot[1].g = 0; o = shelf_halo(&s, &v, false, 20000); CHECK(!o.sweep);
    v.bay[0].online = false; v.slot[0].state = v.slot[1].state = SL_OFFLINE; o = shelf_halo(&s, &v, false, 21000); CHECK(o.p == HALO_BREATHE && o.a.b == 0);
    v.working = true; CHECK(shelf_halo(&s, &v, false, 22000).p == HALO_CHASE); v.working = false;
    v.bay[0].online = true; v.slot[0].state = v.slot[1].state = SL_FULL; o = shelf_halo(&s, &v, false, 23000); CHECK(o.p == HALO_SOLID && !o.sweep);   // the same spools
    v.slot[0].located = true; o = shelf_halo(&s, &v, true, 24000); CHECK(o.p == HALO_BREATHE && o.a.b == 255); v.slot[0].located = false;
    o = shelf_halo(&s, &v, true, 25000); CHECK(o.p == HALO_BREATHE && o.a.g == 140);
    v.slot[0].state = SL_EMPTY; shelf_halo(&s, &v, false, 26000); v.slot[0].state = SL_FULL; v.slot[0].r = 5; o = shelf_halo(&s, &v, false, 27000); CHECK(o.sweep && o.c.r == 60);
}

int main(void)
{
    t_halo();
    static const int scr[][2] = {{800, 424}, {480, 744}, {1280, 744}, {800, 1224}, {1024, 544}};
    for (unsigned s = 0; s < sizeof(scr) / sizeof(scr[0]); s++)
        for (int across = 2; across <= RACK_ACROSS_MAX; across += 2)
            for (int n = 2; n <= 48; n += 2) {
                int aw = scr[s][0], ah = scr[s][1];
                rack_layout_t r = rack_layout(n, across, aw, ah);
                CHECK(r.cols == (n < across ? n : across));                            // as the rack is
                CHECK(r.rows * r.cols >= n && (r.rows - 1) * r.cols < n);
                CHECK(r.mini ? r.w >= RACK_MINI_W && r.h >= RACK_MINI_H && !r.scrolls : r.w >= RACK_NARROW_W && r.h >= RACK_MIN_H);                      // readable whatever the number
                bool wide = r.gap + r.cols * (r.w + r.gap) > (r.scrolls ? r.map_x : aw), high = r.rows * (r.h + r.gap) > ah;
                CHECK(r.scrolls || (!wide && !high));
                CHECK(r.w <= (r.scrolls ? r.map_x : aw) && r.h <= ah);
            }
    CHECK(rack_layout(0, 4, 800, 424).cols == 0);
    CHECK(!rack_layout(12, 4, 800, 424).scrolls);
    CHECK(rack_layout(16, 4, 800, 424).scrolls);
    CHECK(!rack_layout(48, 10, 1280, 744).scrolls);                                  // a larger screen holds more
    rack_layout_t r = rack_layout(48, 12, 800, 424); CHECK(r.mini && r.rows == 4);        // four shelves of six bays, all at once
    char t[8];
    CHECK(!strcmp(slot_name(1, 4, t), "A1")); CHECK(!strcmp(slot_name(4, 4, t), "A4"));
    CHECK(!strcmp(slot_name(5, 4, t), "B1")); CHECK(!strcmp(slot_name(48, 12, t), "D12"));
    CHECK(!strcmp(slot_name(48, 2, t), "X2")); CHECK(!strcmp(slot_name(3, 0, t), "A3"));

    // In a rack nuvoxel.com describes: 4 rows of 6 bays, its lowest row A.
    static rack_map_t m = {.cols = 12, .rows = 4, .name = "Spool Rack"};
    static rack_placed_t p;
    static uint32_t id[24];
    for (int i = 0; i < 24; i++) {
        id[i] = 100 + i;
        rack_bay_t *b = &m.bay[m.n++];
        *b = (rack_bay_t){.board = id[i], .col = i % 6 * 2, .row = 3 - i / 6};
        for (int k = 0; k < 2; k++) snprintf(b->at[k], 8, "%c%u", 'A' + i / 6, (unsigned char)(i % 6 * 2 + k + 1));
    }
    rack_place(&m, id, 24, 4, &p);
    CHECK(p.cols == 12 && p.cells == 48 && p.cell[0] == 36 && !strcmp(p.at[0], "A1") && p.cell[47] == 11 && !strcmp(p.at[47], "D12"));
    bool seen[96] = {0}; for (int i = 0; i < 48; i++) { CHECK(p.cell[i] < p.cells && !seen[p.cell[i]]); seen[p.cell[i]] = true; }
    rack_place(&m, id, 1, 4, &p); CHECK(p.cols == 2 && p.cells == 2 && p.cell[1] == 1 && !strcmp(p.at[1], "A2"));     // one bay so far
    uint32_t far[2] = {100, 100 + 6 + 2};                                                    // A1 and B5: the part between them
    rack_place(&m, far, 2, 4, &p); CHECK(p.cols == 6 && p.cells == 12 && p.cell[0] == 6 && p.cell[2] == 4 && !strcmp(p.at[2], "B5"));
    uint32_t mix[3] = {7, 100, 101};                                                         // the first is not placed yet
    rack_place(&m, mix, 3, 4, &p); CHECK(p.cols == 4 && p.cells == 8 && p.cell[2] == 0 && p.cell[0] == 4 && !strcmp(p.at[0], "New 1") && !strcmp(p.at[2], "A1"));
    uint32_t none[2] = {7, 8}; rack_place(&m, none, 2, 2, &p); CHECK(p.cols == 2 && p.cells == 4 && !strcmp(p.at[2], "B1"));
    m.bay[1].col = 1; rack_place(&m, id, 2, 4, &p); CHECK(p.cell[0] != p.cell[2] && !strcmp(p.at[2], "New 1"));      // two boards in one place
    m.cols = 0; rack_place(&m, id, 3, 4, &p); CHECK(p.cols == 4 && p.cells == 6 && p.cell[5] == 5 && !strcmp(p.at[5], "B2"));
    rack_place(&m, id, 0, 4, &p); CHECK(p.cells == 0);
    printf("rack: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

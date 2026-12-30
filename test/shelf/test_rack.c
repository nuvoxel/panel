// A rack's slot names, and its layout on screens of several sizes (main/shelf/rack_layout.h).
#include <string.h>
#include "check.h"
#include "rack_layout.h"
int g_fail, g_run;
int main(void)
{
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
    printf("rack: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

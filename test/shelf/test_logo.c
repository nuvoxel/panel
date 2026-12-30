// Which logos are kept and when one is asked for (main/shelf/logo_cache.h).
#include <string.h>
#include "check.h"
#include "logo_cache.h"
int g_fail, g_run;
int main(void)
{
    static logo_cache_t c;
    static uint8_t px[4];
    CHECK(!logo_use(&c, "", 0) && !logo_find(&c, ""));                     // a free place is not the brand ""
    CHECK(!logo_use(&c, "a name of twenty-four chars", 0));

    logo_t *l = logo_use(&c, "Inland", 100);
    CHECK(l && logo_due(l, 100) && !l->stamp);
    l->asked = true;
    CHECK(!logo_due(l, 100000));                                          // once at a time, however long it takes
    CHECK(logo_use(&c, "INLAND", 101) == l && !strcmp(l->brand, "Inland"));

    logo_answered(&c, l, LOGO_NO_ANSWER, 200);
    CHECK(!l->stamp && !logo_due(l, 259) && logo_due(l, 260));
    l->asked = true; logo_answered(&c, l, LOGO_HAS_NONE, 300);
    CHECK(!l->stamp && !logo_due(l, 3899) && logo_due(l, 3900));
    l->px = px;
    l->asked = true; logo_answered(&c, l, LOGO_GOT, 4000);
    uint32_t first = l->stamp;
    CHECK(first && !logo_due(l, 4000 + 86399) && logo_due(l, 4000 + 86400));
    l->asked = true; CHECK(l->stamp == first);                            // shown while asking again
    logo_answered(&c, l, LOGO_NO_ANSWER, 90500);
    CHECK(l->stamp == first && !logo_due(l, 90501));
    l->asked = true; logo_answered(&c, l, LOGO_GOT, 90600);
    CHECK(l->stamp && l->stamp != first);                                 // so the screen copies the new one
    l->asked = true; logo_answered(&c, l, LOGO_HAS_NONE, 90700);
    CHECK(!l->stamp && l->px == px);

    // Full: the one shown longest ago makes room, but never one that waits for its answer.
    memset(&c, 0, sizeof(c));
    char b[24];
    for (int i = 0; i < LOGO_KEPT; i++) { snprintf(b, sizeof(b), "b%d", i); logo_use(&c, b, 10 + i); }
    logo_t *b0 = logo_find(&c, "b0"), *b1 = logo_find(&c, "b1"), *b2 = logo_find(&c, "b2");
    logo_use(&c, "b0", 50);
    b1->asked = true; b2->px = px; logo_answered(&c, b2, LOGO_GOT, 12);
    CHECK(logo_use(&c, "new", 60) == b2 && !b2->stamp && b2->px == px && logo_due(b2, 60));   // its room, not its logo
    CHECK(!logo_find(&c, "b2") && logo_find(&c, "b0") == b0 && logo_find(&c, "b1") == b1);
    for (int i = 0; i < LOGO_KEPT; i++) c.e[i].asked = true;
    CHECK(!logo_use(&c, "newer", 70));

    CHECK(logo_answer(200, 8, 8) == LOGO_GOT);
    CHECK(logo_answer(200, 7, 8) == LOGO_NO_ANSWER && logo_answer(200, 9, 8) == LOGO_NO_ANSWER);
    CHECK(logo_answer(404, 20, 8) == LOGO_HAS_NONE);
    CHECK(logo_answer(0, 0, 8) == LOGO_NO_ANSWER && logo_answer(502, 8, 8) == LOGO_NO_ANSWER && logo_answer(401, 0, 8) == LOGO_NO_ANSWER);

    char p[LOGO_PATH];
    logo_path("Bambu Lab", 148, 40, p);
    CHECK(!strcmp(p, "/api/v1/brands/logo?w=148&h=40&name=Bambu%20Lab"));
    logo_path("A&B=\xC3\xA9/+", 148, 40, p);
    CHECK(!strcmp(p, "/api/v1/brands/logo?w=148&h=40&name=A%26B%3D%C3%A9%2F%2B"));
    logo_path("\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC", 320, 160, p);      // the longest there is, whole
    CHECK(strlen(p) == strlen("/api/v1/brands/logo?w=320&h=160&name=") + 21 * 3);
    printf("logo: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}

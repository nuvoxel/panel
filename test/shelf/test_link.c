// What nuvoxel.com says of tags and spools (tag_item.c), and the steps of putting one on the other
// (tag_link.c). How the shelf goes through them with real slots is in test_core.c.
#include "check.h"
#include "tag_link.h"
#include "shelf_proto.h"
#include "cJSON.h"
#include <string.h>
int g_fail, g_run;

static spool_item_t got[ITEM_PAGE];
static item_page_t P;
static bool page(const char *j) { cJSON *o = cJSON_Parse(j); bool ok = page_read(o, &P); cJSON_Delete(o); return ok; }
static int items(const char *j, int max) { cJSON *o = cJSON_Parse(j); int n = items_read(o, got, max); cJSON_Delete(o); return n; }
static bool one(const char *j, spool_item_t *i) { cJSON *o = cJSON_Parse(j); bool ok = item_read(o, i); cJSON_Delete(o); return ok; }
static int uids(const char *j, tag_uid_t *u, int max) { cJSON *o = cJSON_Parse(j); int n = uids_read(o, u, max); cJSON_Delete(o); return n; }
static tag_use_t use(const char *j) { cJSON *o = cJSON_Parse(j); tag_use_t t = tag_use(o); cJSON_Delete(o); return t; }

static void reading(void)
{
    spool_item_t i;
    // What is needed to say how much is left from the distance; a website from before that does not send it.
    CHECK(one("{\"id\":\"a\"}", &i) && !i.core && !i.net && !i.presumed);
    CHECK(one("{\"id\":\"a\",\"percent\":100,\"presumedFull\":true,\"coreMm\":79.9,\"netG\":1000,\"fullMm\":118.5}", &i) && i.full == 1185 && i.core == 799 && i.net == 1000 && i.presumed && i.percent == 100);
    CHECK(one("{\"id\":\"a\",\"percent\":50,\"measured\":true}", &i) && i.measured && !i.presumed && one("{\"id\":\"a\",\"measured\":1}", &i) && !i.measured && one("{\"id\":\"a\",\"presumedFull\":true,\"measured\":true}", &i) && !i.measured);
    CHECK(one("{\"id\":\"a\",\"presumedFull\":1,\"coreMm\":null,\"netG\":\"1000\"}", &i) && !i.core && !i.net && !i.presumed);
    CHECK(one("{\"id\":\"a\",\"coreMm\":1e9,\"netG\":-5}", &i) && !i.core && !i.net); CHECK(one("{\"id\":\"a\",\"coreMm\":3,\"netG\":1e9}", &i) && !i.core && !i.net);
    CHECK(one("{\"id\":\"0b1c-2\",\"name\":\"PLA Basic\",\"brand\":null,\"material\":\"PLA\",\"colorName\":\"Jade White\",\"colorHex\":\"#Ff8000\",\"percent\":63.6,\"where\":\"R1 Bay 1\",\"tags\":2,\"why\":\"here\"}", &i));
    CHECK(!strcmp(i.name, "PLA Basic") && !i.brand[0] && i.has_color && i.r == 255 && i.g == 128 && !i.b && i.percent == 64 && i.tags == 2 && i.why == WHY_HERE && !strcmp(i.where, "R1 Bay 1"));
    CHECK(one("{\"id\":\"a\",\"name\":7,\"colorHex\":\"#12345\",\"percent\":900,\"tags\":-3,\"where\":null,\"why\":\"x\"}", &i) && !strcmp(i.name, "Spool") && !i.has_color && i.percent == -1 && !i.tags && !i.why);
    CHECK(one("{\"id\":\"a\",\"colorHex\":\"#12345g\"}", &i) && !i.has_color);
    CHECK(!one("null", &i) && !one("{}", &i) && !one("{\"id\":\"\"}", &i) && !one("{\"id\":\"a\\\"b\"}", &i) && !one("{\"id\":\"0123456789012345678901234567890123456789\"}", &i));
    CHECK(items("{\"items\":[{\"id\":\"a\"},5,{\"id\":\"b\",\"why\":\"here\"},{\"x\":1},{\"id\":\"c\"}]}", 24) == 3 && !strcmp(got[0].id, "b") && !strcmp(got[1].id, "a") && !strcmp(got[2].id, "c"));
    CHECK(items("{\"items\":[{\"id\":\"a\"},{\"id\":\"b\"},{\"id\":\"c\"}]}", 2) == 2); CHECK(items("{\"items\":[]}", 24) == 0 && items("{\"items\":{}}", 24) == -1 && items("nonsense", 24) == -1);
    CHECK(use("{\"tagUse\":\"free\"}") == TU_FREE && use("{\"tagUse\":\"linked\"}") == TU_LINKED && use("{\"tagUse\":\"changing_id\"}") == TU_CHANGING);
    CHECK(use("{}") == TU_NONE && use("{\"tagUse\":null}") == TU_NONE && use("{\"tagUse\":\"new\"}") == TU_NONE && use("x") == TU_NONE);

    // A page, and the answer of a website that has none.
    CHECK(page("{\"v\":1,\"items\":[{\"id\":\"a\"}],\"total\":52,\"from\":48,\"brands\":[{\"key\":\"b-1\",\"name\":\"SUNLU\",\"count\":7},{\"key\":\"a&b\",\"name\":\"x\"},5,{\"key\":\"none\",\"name\":\"No brand\",\"count\":-1}],\"colors\":[{\"key\":\"brown\",\"name\":\"Brown\",\"hex\":\"#6D4C41\",\"count\":1e9},{\"key\":\"none\",\"name\":\"No color\",\"hex\":null,\"count\":1}]}"));
    CHECK(P.paged && P.n == 1 && P.total == 52 && P.from == 48 && P.brands == 2 && !strcmp(P.by_brand[0].key, "b-1") && P.by_brand[0].count == 7 && !P.by_brand[0].has_color && !strcmp(P.by_brand[1].name, "No brand") && !P.by_brand[1].count);
    CHECK(P.colors == 2 && P.by_color[0].has_color && P.by_color[0].r == 0x6D && P.by_color[0].count == 65535 && !P.by_color[1].has_color);
    CHECK(page("{\"v\":1,\"items\":[{\"id\":\"a\"},{\"id\":\"b\"}]}") && !P.paged && P.n == 2 && P.total == 2 && !P.brands && !P.colors);
    CHECK(!page("{\"total\":3}") && !P.n && !page("x") && page("{\"items\":[],\"total\":\"5\",\"brands\":7}") && !P.paged);
    { char j[8192] = "{\"items\":[],\"total\":1,\"brands\":["; for (int i = 0; i < 100; i++) sprintf(j + strlen(j), "%s{\"key\":\"k%d\",\"name\":\"n\"}", i ? "," : "", i); strcat(j, "]}"); CHECK(page(j) && P.brands == BRANDS_MAX); }

    tag_uid_t u[3];
    CHECK(uids("{\"v\":1,\"uids\":[\"A1F42536\",\"04a1b2c3d4e5f6\",\"E004010012345678\",\"11223344\"]}", u, 3) == 3 && u[0].len == 4 && u[0].b[0] == 0xA1 && u[1].len == 7 && u[1].b[1] == 0xA1 && u[2].len == 8 && u[2].b[7] == 0x78);
    CHECK(!uids("{\"v\":1}", u, 3) && !uids("{\"uids\":[\"A1F42536\"]}", u, 3) && !uids("{\"v\":1,\"uids\":[\"A1F4253\",\"A1:F4:25\",\"\",{},\"E00401001234567800\"]}", u, 3) && !uids("7", u, 3));

    char t[6];
    text_copy(t, sizeof(t), "abcd\303\251"); CHECK(!strcmp(t, "abcd")); text_copy(t, sizeof(t), "abc\303\251"); CHECK(!strcmp(t, "abc\303\251")); text_copy(t, sizeof(t), "a\nb"); CHECK(!strcmp(t, "a b")); text_copy(t, sizeof(t), NULL); CHECK(!t[0]);
    CHECK(text_fits("PLA", "pla basic") && text_fits("Bambu Lab", "Bambu") && text_fits("", "PLA") && text_fits("PLA-CF", "PLA")); CHECK(!text_fits("PET", "PETG") && !text_fits("PLA", "PETG"));

    // A tag from another filament: nothing it says counts. From another color of it: only the color does not.
    spool_item_t on = {.brand = "Polymaker", .material = "PETG", .color = "Teal"};
    spool_info_t f = {.nozzle_min = 190, .bed = 35, .brand = "Bambu Lab", .color = "Jade White", .code = "A00", .made = "May 1, 2024"}, was = f;
    item_info(&on, "PLA", &f); CHECK(!f.nozzle_min && !f.bed && !strcmp(f.brand, "Polymaker") && !strcmp(f.color, "Teal") && !f.code[0] && !f.made[0]);
    on = (spool_item_t){.brand = "Bambu Lab", .material = "PLA", .color = "Red"}; f = was; item_info(&on, "PLA Basic", &f); CHECK(f.nozzle_min == 190 && f.bed == 35 && !strcmp(f.color, "Red") && !f.code[0]);
    on.color[0] = 0; f = was; item_info(&on, "PLA", &f); CHECK(!memcmp(&f, &was, sizeof(f)));
}

static lk_t L;
static lk_see_t S;
static lk_answer_t A;
static uint32_t T = 1000;
static bool next(int what) { lk_act_t a; memset(&A, 0, sizeof(A)); if (!lk_next(&L, &a) || (int)a.what != what) return false; A.to = a; return true; }
static void see(const char *uid, int u, const char *item)
{
    S.here = true; S.n = 1;
    S.in = (lk_tag_t){.use = (uint8_t)u, .known = true};
    strcpy(S.in.uid, uid); strcpy(S.in.is.id, item);
    S.tag[0] = S.in;
}
static void wait(uint32_t ms) { for (uint32_t t = 0; t < ms; t += 500) { T += 500; lk_tick(&L, &S, T); } }
static bool what(const char *j) { cJSON *o = cJSON_Parse(j); bool ok = contents_read(o, &A.contents); cJSON_Delete(o); return ok; }
#define ONE "{\"do\":\"choose\",\"chip\":\"iso15693\",\"choices\":[{\"for\":\"prusa\",\"name\":\"Prusa printers\",\"note\":\"OpenPrintTag\"}],\"holds\":null}"
#define THREE "{\"do\":\"choose\",\"chip\":\"ntag\",\"choices\":[{\"for\":\"openspool\",\"name\":\"Snapmaker U1\"},{\"for\":\"anycubic\",\"name\":\"Anycubic ACE\"},{\"for\":\"elegoo\",\"name\":\"Elegoo Canvas\"}]}"
#define BYTES "{\"do\":\"write\",\"chip\":\"iso15693\",\"write\":{\"format\":\"open_print_tag\",\"first\":0,\"last\":1,\"hex\":\"E140280103000000\"},\"say\":\"Written for Prusa printers.\"}"
static void just_linked(const char *uid, const char *chip)   // the tag is on spool "a", and what it can be for is asked
{
    see(uid, TU_FREE, ""); lk_link(&L, 1, uid, "a", false, T); CHECK(next(LKA_LINK));
    A.has_item = true; strcpy(A.item.id, "a"); strcpy(A.item.material, "PLA"); lk_answer(&L, &A, T); see(uid, TU_LINKED, "a");
    CHECK(L.v.state == LK_LINKING && next(LKA_CONTENTS) && !A.to.use[0] && !A.to.replace && !strcmp(A.to.uid, uid) && !strcmp(A.to.item, "a"));
    strcpy(A.chip, chip);
}
static void linked(void)                                    // the first tag is on spool "a", and another is wanted
{
    see("11", TU_FREE, ""); lk_link(&L, 1, "11", "a", false, T); CHECK(next(LKA_LINK) && !A.to.move && !strcmp(A.to.item, "a"));
    A.has_item = true; strcpy(A.item.id, "a"); strcpy(A.item.material, "PLA"); lk_answer(&L, &A, T); see("11", TU_LINKED, "a");
    CHECK(next(LKA_CONTENTS)); A.said = LA_NOT_YET; lk_answer(&L, &A, T); CHECK(L.v.state == LK_DONE && !L.v.why[0] && !L.v.second); lk_yes(&L, T); CHECK(L.v.state == LK_SIDE);
}

static void steps(void)
{
    // No choices is an answer too. Without one, the reason; it goes by itself.
    see("11", TU_FREE, ""); lk_offer(&L, 1, "11", T); CHECK(next(LKA_CHOICES)); CHECK(!next(LKA_CHOICES)); lk_answer(&L, &(lk_answer_t){.to = {.what = LKA_CHOICES, .seq = L.seq}}, T); CHECK(L.v.state == LK_CHOICES && !L.v.page.n);
    lk_no(&L, T); CHECK(L.v.state == LK_IDLE);
    static const lk_said_t bad[] = {LA_NOT_YET, LA_NO_ANSWER, LA_CHANGING, LA_NO_ITEM};
    for (int i = 0; i < 4; i++) { lk_link(&L, 1, "11", "a", false, T); CHECK(next(LKA_LINK)); A.said = bad[i]; lk_answer(&L, &A, T); CHECK(L.v.state == LK_FAILED && L.v.why[0]); wait(LK_SAID_MS + 1000); CHECK(L.v.state == LK_IDLE); }
    lk_offer(&L, 1, "11", T); CHECK(next(LKA_CHOICES)); wait(LK_WAIT_MS + 1000); CHECK(L.v.state == LK_IDLE);
    // An answer to an earlier question is not taken for this one's.
    lk_offer(&L, 1, "11", T); CHECK(next(LKA_CHOICES)); lk_answer_t old = A; lk_offer(&L, 2, "22", T); lk_answer(&L, &old, T); CHECK(L.v.state == LK_ASKING); lk_no(&L, T); CHECK(!next(LKA_CHOICES));

    // It stays open about two minutes, longer only for a tag being looked up.
    linked(); wait(LK_SIDE_MS - 1000); CHECK(L.v.state == LK_SIDE); wait(1500); CHECK(L.v.state == LK_IDLE);
    linked(); wait(LK_SIDE_MS - 5000); see("22", TU_FREE, ""); S.tag[0].known = false; wait(10000); CHECK(L.v.state == LK_SIDE); S.tag[0].known = true; wait(500); CHECK(L.v.state == LK_LINKING && next(LKA_LINK) && !strcmp(A.to.uid, "22") && !strcmp(A.to.item, "a"));
    A.has_item = true; A.item = L.v.item; lk_answer(&L, &A, T); CHECK(next(LKA_CONTENTS) && !strcmp(A.to.uid, "22")); A.said = LA_NOT_YET; lk_answer(&L, &A, T); CHECK(L.v.state == LK_DONE && L.v.second); wait(LK_DONE_MS + 1000); CHECK(L.v.state == LK_IDLE);
    // Lifted out a moment: nothing. For long: over.
    linked(); S.here = false; wait(LK_AWAY_MS - 1000); CHECK(L.v.state == LK_SIDE); S.here = true; wait(1000); S.here = false; wait(LK_AWAY_MS - 1000); CHECK(L.v.state == LK_SIDE); wait(3000); CHECK(L.v.state == LK_IDLE);
    // Its own tag from before, on the other side.
    linked(); see("22", TU_LINKED, "a"); wait(500); CHECK(L.v.state == LK_DONE && !next(LKA_LINK)); lk_no(&L, T);
    // One ID in two slots is never linked, nor one whose use is not known.
    linked(); see("22", TU_FREE, ""); S.tag[0].twice = true; wait(5000); CHECK(L.v.state == LK_SIDE && !next(LKA_LINK)); see("22", TU_NONE, ""); wait(5000); CHECK(L.v.state == LK_SIDE); lk_no(&L, T);
    // A tag that says it is another filament: asked first.
    linked(); see("22", TU_FREE, ""); strcpy(S.tag[0].is.material, "PETG"); wait(500); CHECK(L.v.state == LK_SURE && !next(LKA_LINK)); lk_no(&L, T); wait(5000); CHECK(L.v.state == LK_SIDE); lk_no(&L, T);
    linked(); wait(500); lk_yes(&L, T); CHECK(L.v.state == LK_SIDE); see("22", TU_FREE, ""); strcpy(S.tag[0].is.material, "PETG"); wait(500); lk_yes(&L, T); CHECK(next(LKA_LINK) && !A.to.move);
    // The first tag turns out to be on another: moved only when told to.
    see("11", TU_FREE, ""); lk_link(&L, 1, "11", "a", false, T); CHECK(next(LKA_LINK)); A.said = LA_ON_OTHER; A.has_item = true; strcpy(A.item.name, "B"); lk_answer(&L, &A, T); CHECK(L.v.state == LK_ON_OTHER && !strcmp(L.v.other.name, "B") && !next(LKA_LINK));
    lk_yes(&L, T); CHECK(next(LKA_LINK) && A.to.move && !strcmp(A.to.item, "a"));
    // Two spools in the slot while the list is open.
    see("11", TU_FREE, ""); lk_offer(&L, 1, "11", T); S.clash = 1; wait(500); CHECK(L.v.state == LK_FAILED); S.clash = 0; lk_no(&L, T); lk_no(&L, T); lk_yes(&L, T); lk_pick(&L, "a", T); CHECK(L.v.state == LK_IDLE);
}

static void writing(void)
{
    // What is not as it should be is never written.
    CHECK(what(BYTES) && A.contents.what == TC_WRITE && A.contents.len == 8 && !A.contents.first && A.contents.last == 1 && A.contents.data[1] == 0x40);
    CHECK(!what("{}") && !what("7") && !what("{\"do\":\"burn\"}") && !what("{\"do\":\"write\"}") && !what("{\"do\":\"write\",\"write\":{\"first\":4,\"last\":4,\"hex\":\"E1402\"}}") && !what("{\"do\":\"write\",\"write\":{\"first\":4,\"last\":4,\"hex\":\"E140280G\"}}") && !what("{\"do\":\"write\",\"write\":{\"first\":-1,\"last\":4,\"hex\":\"E1402801\"}}") && !what("{\"do\":\"write\",\"write\":{\"last\":4,\"hex\":\"E1402801\"}}"));
    { char j[900] = "{\"do\":\"write\",\"write\":{\"first\":4,\"last\":4,\"hex\":\""; for (int i = 0; i < 81; i++) strcat(j, "00000000"); strcat(j, "\"}}"); CHECK(!what(j)); }
    CHECK(what("{\"do\":\"choose\",\"chip\":\"ntag\",\"choices\":[{\"for\":\"a&b\",\"name\":\"x\"},{\"for\":\"c\"},9]}") && A.contents.what == TC_NOTHING);

    // One it can be for: offered as that. No is no, and the link stands.
    just_linked("11", "iso15693"); CHECK(what(ONE)); lk_answer(&L, &A, T); CHECK(L.v.state == LK_WRITE && L.v.what.n == 1 && !next(LKA_CONTENTS)); lk_no(&L, T); CHECK(L.v.state == LK_DONE && !L.v.why[0] && !next(LKA_WRITE));
    just_linked("11", "iso15693"); CHECK(what(ONE)); lk_answer(&L, &A, T); lk_yes(&L, T); CHECK(L.v.state == LK_WRITING && next(LKA_CONTENTS) && !strcmp(A.to.use, "prusa") && !A.to.replace);
    strcpy(A.chip, "iso15693"); CHECK(what(BYTES)); lk_answer(&L, &A, T); CHECK(next(LKA_WRITE) && !A.to.replace && !strcmp(A.to.uid, "11") && L.v.what.len == 8 && !next(LKA_WRITE));
    lk_wrote(&L, "22", SP_W_OK, T); lk_wrote(&L, "11", SP_W_TAKEN, T); CHECK(L.v.state == LK_WRITING); lk_wrote(&L, "11", SP_W_OK, T); CHECK(L.v.state == LK_DONE && !strcmp(L.v.why, "Written for Prusa printers.") && !L.v.retry);
    // Several: only one of those shown.
    just_linked("11", "ntag"); CHECK(what(THREE)); lk_answer(&L, &A, T); CHECK(L.v.state == LK_WRITE && L.v.what.n == 3); lk_yes(&L, T); lk_use(&L, "prusa", T); CHECK(L.v.state == LK_WRITE && !next(LKA_CONTENTS)); lk_use(&L, "anycubic", T); CHECK(next(LKA_CONTENTS) && !strcmp(A.to.use, "anycubic"));
    // Meant for another chip than is there, or for none: not offered, and not written either.
    static const char *const chip[] = {"ntag", ""};
    for (int i = 0; i < 2; i++) {
        just_linked("11", chip[i]); CHECK(what(ONE)); lk_answer(&L, &A, T); CHECK(L.v.state == LK_DONE && !L.v.why[0]);
        just_linked("11", "iso15693"); CHECK(what(ONE)); lk_answer(&L, &A, T); lk_yes(&L, T); CHECK(next(LKA_CONTENTS)); strcpy(A.chip, chip[i]); CHECK(what(BYTES)); lk_answer(&L, &A, T); CHECK(!next(LKA_WRITE) && L.v.state == LK_DONE && L.v.why[0]);
    }
    // Something on it: asked first, whether nuvoxel.com knew it at once or only then. No leaves it.
    for (int i = 0; i < 2; i++) for (int yes = 0; yes < 2; yes++) {
        just_linked("11", "iso15693"); CHECK(what(ONE)); if (i) strcpy(A.contents.holds, "An Anycubic spool"); lk_answer(&L, &A, T); lk_yes(&L, T);
        if (!i) { CHECK(next(LKA_CONTENTS) && !A.to.replace); strcpy(A.chip, "iso15693"); CHECK(what("{\"do\":\"ask\",\"say\":\"It holds a link.\"}")); lk_answer(&L, &A, T); CHECK(!strcmp(L.v.why, "It holds a link.")); }
        CHECK(L.v.state == LK_REPLACE && !next(LKA_CONTENTS) && !next(LKA_WRITE));
        if (!yes) { lk_no(&L, T); CHECK(L.v.state == LK_DONE && !next(LKA_CONTENTS)); continue; }
        lk_yes(&L, T); CHECK(next(LKA_CONTENTS) && A.to.replace && !strcmp(A.to.use, "prusa")); strcpy(A.chip, "iso15693"); CHECK(what(BYTES)); lk_answer(&L, &A, T); CHECK(next(LKA_WRITE) && A.to.replace);
    }
    // It did not work: said, with the link still there, and again only where that helps.
    for (int r = -1; r <= SP_W_PART; r++) {
        if (r == SP_W_OK || r == SP_W_TAKEN) continue;
        just_linked("11", "iso15693"); CHECK(what(ONE)); lk_answer(&L, &A, T); lk_yes(&L, T); CHECK(next(LKA_CONTENTS)); strcpy(A.chip, "iso15693"); CHECK(what(BYTES)); lk_answer(&L, &A, T); CHECK(next(LKA_WRITE));
        lk_wrote(&L, "11", r, T); CHECK(L.v.state == LK_DONE && strstr(L.v.why, "still finds this spool") && L.v.retry == (r < 0 || r == SP_W_GONE || r == SP_W_PART || r == SP_W_REFUSED));
        lk_yes(&L, T); if (L.v.state == LK_WRITING) CHECK(next(LKA_CONTENTS) && !strcmp(A.to.use, "prusa") && A.to.replace == (r == SP_W_PART)); else CHECK(L.v.state == LK_SIDE);
    }
    just_linked("11", "iso15693"); CHECK(what(ONE)); lk_answer(&L, &A, T); lk_yes(&L, T); CHECK(next(LKA_CONTENTS)); wait(LK_WRITE_MS + 1000); CHECK(L.v.state == LK_DONE && L.v.retry); lk_wrote(&L, "11", SP_W_OK, T); CHECK(L.v.retry);
    just_linked("11", "iso15693"); CHECK(what(ONE)); lk_answer(&L, &A, T); lk_yes(&L, T); CHECK(next(LKA_CONTENTS)); A.said = LA_NO_ANSWER; lk_answer(&L, &A, T); CHECK(L.v.state == LK_DONE && L.v.retry && L.v.why[0]);
    just_linked("11", "iso15693"); CHECK(what("{\"do\":\"nothing\",\"why\":\"missing\",\"say\":\"Its material is not known.\"}")); lk_answer(&L, &A, T); CHECK(L.v.state == LK_DONE && !strcmp(L.v.why, "Its material is not known.") && !L.v.retry);
    // No answer to what it can be for: done, as without.
    just_linked("11", "iso15693"); wait(LK_MORE_MS + 1000); CHECK(L.v.state == LK_DONE && !L.v.why[0]); lk_answer(&L, &A, T); CHECK(L.v.state == LK_DONE); wait(LK_DONE_MS + 1000); CHECK(L.v.state == LK_IDLE);

    // Another tag that can only be on this spool: offered, and added only on yes.
    for (int yes = 0; yes < 2; yes++) {
        just_linked("11", ""); A.said = LA_NOT_YET; lk_answer(&L, &A, T); S.has_also = true; S.also = (lk_tag_t){.known = true, .use = TU_FREE, .uid = "22"}; wait(500); CHECK(L.v.state == LK_DONE && !strcmp(L.v.more, "22") && !next(LKA_LINK));
        if (yes) { lk_yes(&L, T); CHECK(next(LKA_LINK) && !strcmp(A.to.uid, "22") && !strcmp(A.to.item, "a") && !A.to.move); } else { wait(LK_DONE_MS + 1000); CHECK(L.v.state == LK_IDLE && !next(LKA_LINK)); }
    }
    just_linked("11", ""); A.said = LA_NOT_YET; lk_answer(&L, &A, T);
    S.also.use = TU_LINKED; wait(500); CHECK(!L.v.more[0]); S.also.use = TU_FREE; S.also.twice = true; wait(500); CHECK(!L.v.more[0]); S.also.twice = false; strcpy(S.also.is.material, "PETG"); wait(500); CHECK(!L.v.more[0]); S.also.known = false; S.also.is.material[0] = 0; wait(500); CHECK(!L.v.more[0]);
    lk_no(&L, T); memset(&S, 0, sizeof(S));
}

static void offered(bool paged)
{
    see("11", TU_FREE, ""); lk_offer(&L, 1, "11", T); CHECK(next(LKA_CHOICES) && !A.to.from && !A.to.brand[0] && !A.to.color[0]);
    A.page.paged = paged; A.page.n = 1; A.page.total = 60; strcpy(A.page.item[0].id, "a"); lk_answer(&L, &A, T); CHECK(L.v.state == LK_CHOICES && !L.v.busy);
}
static void narrowing(void)
{
    // A website without pages is never asked for one.
    offered(false); lk_brand(&L, "b-1", T); lk_page(&L, 24, T); CHECK(!L.v.busy && !next(LKA_CHOICES)); lk_no(&L, T);
    // The list stays until the next one is here, and a filter starts from the first again.
    offered(true); lk_page(&L, 24, T); CHECK(L.v.busy && L.v.state == LK_CHOICES && L.v.page.n == 1 && next(LKA_CHOICES) && A.to.from == 24);
    lk_brand(&L, "b-1", T); CHECK(!next(LKA_CHOICES) && L.v.busy);      // one at a time
    lk_page(&L, 24, T); A.to.seq = L.seq; A.to.what = LKA_CHOICES; A.to.from = 24; A.page.paged = true; A.page.from = 24; A.page.total = 60; A.page.n = 2; strcpy(A.page.item[1].id, "z"); lk_answer(&L, &A, T); CHECK(!L.v.busy && L.v.page.from == 24 && L.v.page.n == 2);
    lk_brand(&L, "b-1", T); CHECK(next(LKA_CHOICES) && !A.to.from && !strcmp(A.to.brand, "b-1") && !A.to.color[0] && !strcmp(A.to.uid, "11")); A.page.paged = true; A.page.n = 1; strcpy(A.page.item[0].id, "a"); lk_answer(&L, &A, T); CHECK(!strcmp(L.v.page.brand, "b-1"));
    lk_color(&L, "brown", T); CHECK(next(LKA_CHOICES) && !strcmp(A.to.brand, "b-1") && !strcmp(A.to.color, "brown"));
    // No answer: what was there is still there, with the filters it has, and can be picked.
    A.said = LA_NO_ANSWER; lk_answer(&L, &A, T); CHECK(L.v.state == LK_CHOICES && !L.v.busy && L.v.why[0] && L.v.page.n == 1 && !strcmp(L.v.page.brand, "b-1") && !L.v.page.color[0]);
    lk_color(&L, "brown", T); CHECK(!L.v.why[0] && next(LKA_CHOICES)); wait(LK_WAIT_MS + 1000); CHECK(L.v.state == LK_CHOICES && !L.v.busy && L.v.why[0]); lk_answer(&L, &A, T); CHECK(!L.v.page.color[0]);
    lk_brand(&L, "a&b", T); CHECK(!L.v.busy && !next(LKA_CHOICES)); lk_page(&L, -1, T); CHECK(!L.v.busy);
    lk_brand(&L, "", T); CHECK(next(LKA_CHOICES) && !A.to.brand[0]); lk_answer_t late = A; lk_pick(&L, "a", T); CHECK(L.v.state == LK_LINKING && !L.v.busy && next(LKA_LINK)); lk_answer(&L, &late, T); CHECK(L.v.state == LK_LINKING); lk_no(&L, T);
    // Looking through the pages keeps it open.
    offered(true); wait(LK_IDLE_MS - 1000); lk_page(&L, 24, T); CHECK(next(LKA_CHOICES)); A.page.paged = true; lk_answer(&L, &A, T); wait(LK_IDLE_MS - 1000); CHECK(L.v.state == LK_CHOICES); wait(2000); CHECK(L.v.state == LK_IDLE);
}

int main(void) {
    { uint8_t r = 0, g = 0, b = 0; clear_color("Black", &r, &g, &b); clear_color("", &r, &g, &b); clear_color("Clear Black", &r, &g, &b); CHECK(!r && !g && !b);
      clear_color("Clear", &r, &g, &b); CHECK(r > 200 && b > 200); r = 9; g = b = 0; clear_color("Clear", &r, &g, &b); CHECK(r == 9 && !b); }
 reading(); steps(); writing(); narrowing(); printf("link: %d checks, %d failed\n", g_run, g_fail); return g_fail != 0; }

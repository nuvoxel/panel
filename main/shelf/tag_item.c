// See tag_item.h.
#include "tag_item.h"
#include "cJSON.h"
#include <string.h>
#include <strings.h>

void text_copy(char *out, size_t size, const char *in)
{
    size_t n = in ? strlen(in) : 0;
    if (n >= size) for (n = size - 1; n && ((unsigned char)in[n] & 0xC0) == 0x80; n--) {}
    if (n) memcpy(out, in, n);
    out[n] = 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)out[i] < ' ') out[i] = ' ';
}

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool word(char c) { return (c >= '0' && c <= '9') || (low(c) >= 'a' && low(c) <= 'z'); }
static bool has(const char *a, const char *b)               // b's words, as they are, in a
{
    size_t n = strlen(b);
    for (const char *p = a; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && low(p[i]) == low(b[i])) i++;
        if (i == n && (p == a || !word(p[-1])) && !word(p[n])) return true;
    }
    return false;
}
bool text_fits(const char *a, const char *b) { return !a[0] || !b[0] || has(a, b) || has(b, a); }

bool item_id_ok(const char *id)
{
    size_t n = id ? strlen(id) : 0;
    if (!n || n >= sizeof(((spool_item_t *)0)->id)) return false;
    for (size_t i = 0; i < n; i++) if (!word(id[i]) && id[i] != '-') return false;
    return true;
}

static const char *str(const cJSON *o, const char *k) { return cJSON_GetStringValue(cJSON_GetObjectItem(o, k)); }
static int nibble(char c) { c = low(c); return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

tag_use_t tag_use(const cJSON *o)
{
    const char *s = str(o, "tagUse");
    return !s ? TU_NONE : !strcmp(s, "free") ? TU_FREE : !strcmp(s, "linked") ? TU_LINKED : !strcmp(s, "changing_id") ? TU_CHANGING : TU_NONE;
}
const char *tag_use_word(int use) { return use == TU_FREE ? "free" : use == TU_LINKED ? "linked" : use == TU_CHANGING ? "changing_id" : NULL; }

static bool hex_color(const char *h, uint8_t *r, uint8_t *g, uint8_t *b)
{
    uint8_t c[3];
    if (h && *h == '#') h++;
    if (!h || strlen(h) < 6) return false;
    for (int k = 0; k < 3; k++) {
        int a = nibble(h[k * 2]), e = nibble(h[k * 2 + 1]);
        if (a < 0 || e < 0) return false;
        c[k] = (uint8_t)(a << 4 | e);
    }
    *r = c[0]; *g = c[1]; *b = c[2];
    return true;
}

bool item_read(const cJSON *o, spool_item_t *i)
{
    memset(i, 0, sizeof(*i));
    i->percent = -1;
    if (!cJSON_IsObject(o) || !item_id_ok(str(o, "id"))) return false;
    text_copy(i->id, sizeof(i->id), str(o, "id"));
    text_copy(i->brand, sizeof(i->brand), str(o, "brand"));
    text_copy(i->material, sizeof(i->material), str(o, "material"));
    text_copy(i->color, sizeof(i->color), str(o, "colorName"));
    text_copy(i->where, sizeof(i->where), str(o, "where"));
    text_copy(i->name, sizeof(i->name), str(o, "name"));
    if (!i->name[0]) text_copy(i->name, sizeof(i->name), i->material[0] ? i->material : "Spool");
    i->has_color = hex_color(str(o, "colorHex"), &i->r, &i->g, &i->b);
    const cJSON *p = cJSON_GetObjectItem(o, "percent"), *t = cJSON_GetObjectItem(o, "tags");
    if (cJSON_IsNumber(p) && p->valuedouble >= 0 && p->valuedouble <= 100) i->percent = (int8_t)(p->valuedouble + 0.5);
    const cJSON *c = cJSON_GetObjectItem(o, "coreMm"), *g = cJSON_GetObjectItem(o, "netG");       // not from an older website
    if (cJSON_IsNumber(c) && c->valuedouble >= 20 && c->valuedouble <= 200) i->core = (uint16_t)(c->valuedouble * 10 + 0.5);
    if (cJSON_IsNumber(g) && g->valuedouble >= 1 && g->valuedouble <= 20000) i->net = (uint16_t)(g->valuedouble + 0.5);
    const cJSON *w0 = cJSON_GetObjectItem(o, "fullMm");
    if (cJSON_IsNumber(w0) && w0->valuedouble >= 50 && w0->valuedouble <= 200) i->full = (uint16_t)(w0->valuedouble * 10 + 0.5);
    i->presumed = cJSON_IsTrue(cJSON_GetObjectItem(o, "presumedFull"));
    i->measured = !i->presumed && cJSON_IsTrue(cJSON_GetObjectItem(o, "measured"));       // not from an older website
    if (cJSON_IsNumber(t) && t->valuedouble > 0) i->tags = t->valuedouble < 255 ? (uint8_t)t->valuedouble : 255;
    const char *w = str(o, "why");
    i->why = !w ? WHY_NONE : !strcmp(w, "here") ? WHY_HERE : !strcmp(w, "tag") ? WHY_TAG : !strcmp(w, "color") ? WHY_COLOR : WHY_NONE;
    return true;
}

int items_read(const cJSON *o, spool_item_t *out, int max)
{
    const cJSON *a = cJSON_GetObjectItem(o, "items"), *e;
    int n = 0;
    if (!cJSON_IsArray(a)) return -1;
    for (int here = 1; here >= 0; here--)                    // the one recorded in this slot first, whatever the order
        cJSON_ArrayForEach(e, a) {
            if (n == max) return n;
            if (item_read(e, &out[n]) && (out[n].why == WHY_HERE) == here) n++;
        }
    return n;
}

static uint16_t count_of(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    return !cJSON_IsNumber(v) || !(v->valuedouble > 0) ? 0 : v->valuedouble < 65535 ? (uint16_t)v->valuedouble : 65535;
}
static int filters_read(const cJSON *a, item_filter_t *out, int max)
{
    const cJSON *e;
    int n = 0;
    if (!cJSON_IsArray(a)) return 0;
    cJSON_ArrayForEach(e, a) {
        if (n == max) break;
        item_filter_t *f = &out[n];
        memset(f, 0, sizeof(*f));
        if (!item_id_ok(str(e, "key")) || !str(e, "name")) continue;
        text_copy(f->key, sizeof(f->key), str(e, "key"));
        text_copy(f->name, sizeof(f->name), str(e, "name"));
        f->has_color = hex_color(str(e, "hex"), &f->r, &f->g, &f->b);
        f->count = count_of(e, "count");
        n++;
    }
    return n;
}
bool page_read(const cJSON *o, item_page_t *p)
{
    memset(p, 0, sizeof(*p));
    if ((p->n = items_read(o, p->item, ITEM_PAGE)) < 0) { p->n = 0; return false; }
    p->paged = cJSON_IsNumber(cJSON_GetObjectItem(o, "total"));
    if (!p->paged) { p->total = (uint16_t)p->n; return true; }
    p->total = count_of(o, "total");
    p->from = count_of(o, "from");
    p->brands = filters_read(cJSON_GetObjectItem(o, "brands"), p->by_brand, BRANDS_MAX);
    p->colors = filters_read(cJSON_GetObjectItem(o, "colors"), p->by_color, COLORS_MAX);
    return true;
}

int uids_read(const cJSON *o, tag_uid_t *out, int max)
{
    const cJSON *v = cJSON_GetObjectItem(o, "v"), *a = cJSON_GetObjectItem(o, "uids"), *e;
    int n = 0;
    if (!cJSON_IsNumber(v) || v->valueint != 1 || !cJSON_IsArray(a)) return 0;
    cJSON_ArrayForEach(e, a) {
        const char *s = cJSON_GetStringValue(e);
        size_t l = s ? strlen(s) : 0;
        if (n == max) break;
        if (l < 8 || l > 16 || l % 2) continue;
        tag_uid_t u = {.len = (uint8_t)(l / 2)};
        bool good = true;
        for (size_t i = 0; i < l && good; i++) {
            int h = nibble(s[i]);
            good = h >= 0;
            u.b[i / 2] = (uint8_t)(u.b[i / 2] << 4 | (h & 15));
        }
        if (good) out[n++] = u;
    }
    return n;
}

void item_info(const spool_item_t *i, const char *material, spool_info_t *f)
{
    if (!text_fits(f->brand, i->brand) || !text_fits(material, i->material)) memset(f, 0, sizeof(*f));
    if (!text_fits(f->color, i->color)) {                    // a tag from another color of the same filament
        memset(f->color, 0, sizeof(f->color));
        memset(f->code, 0, sizeof(f->code));
        memset(f->made, 0, sizeof(f->made));
    }
    if (!f->brand[0]) text_copy(f->brand, sizeof(f->brand), i->brand);
    if (!f->color[0]) text_copy(f->color, sizeof(f->color), i->color);
}

void clear_color(const char *name, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (*r || *g || *b || (strcasecmp(name, "clear") && strcasecmp(name, "transparent"))) return;
    *r = 222; *g = 232; *b = 236;
}

bool contents_read(const cJSON *o, tag_contents_t *out)
{
    const char *what = str(o, "do"), *chip = str(o, "chip");
    memset(out, 0, sizeof(*out));
    if (!what) return false;
    text_copy(out->say, sizeof(out->say), str(o, "say"));
    text_copy(out->holds, sizeof(out->holds), str(o, "holds"));
    text_copy(out->chip, sizeof(out->chip), chip);
    if (!strcmp(what, "nothing")) return true;
    if (!strcmp(what, "ask")) { out->what = TC_ASK; return true; }
    if (!strcmp(what, "choose")) {
        const cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(o, "choices")) {
            const char *key = str(c, "for"), *name = str(c, "name");
            if (out->n == CHOICES_MAX) break;
            if (!item_id_ok(key) || strlen(key) >= sizeof(out->choice[0].key) || !name || !*name) continue;
            text_copy(out->choice[out->n].key, sizeof(out->choice[0].key), key);
            text_copy(out->choice[out->n].name, sizeof(out->choice[0].name), name);
            text_copy(out->choice[out->n].note, sizeof(out->choice[0].note), str(c, "note"));
            out->n++;
        }
        if (out->n) out->what = TC_CHOOSE;
        return true;
    }
    if (strcmp(what, "write")) return false;
    const cJSON *w = cJSON_GetObjectItem(o, "write"), *first = cJSON_GetObjectItem(w, "first"), *last = cJSON_GetObjectItem(w, "last");
    const char *hex = str(w, "hex");
    size_t n = hex ? strlen(hex) : 0;
    if (!n || n % 8 || n / 2 > CONTENTS_MAX || !cJSON_IsNumber(first) || !cJSON_IsNumber(last) || first->valueint < 0 || first->valueint > 255 || last->valueint < 0 || last->valueint > 255) return false;
    for (size_t i = 0; i < n / 2; i++) {
        int a = nibble(hex[i * 2]), b = nibble(hex[i * 2 + 1]);
        if (a < 0 || b < 0) return false;
        out->data[i] = (uint8_t)(a << 4 | b);
    }
    out->len = (int)(n / 2);
    out->first = (uint8_t)first->valueint;
    out->last = (uint8_t)last->valueint;
    out->what = TC_WRITE;
    return true;
}

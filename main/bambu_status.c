// NuVoxel Panel — a Bambu Lab printer's state (see bambu_status.h).
#include "bambu_status.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
// PSRAM when the board has it, else internal RAM: a Relay has none.
#define BS_MALLOC(n)     heap_caps_malloc_prefer((n), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#define BS_REALLOC(p, n) heap_caps_realloc_prefer((p), (n), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
#else
#define BS_MALLOC(n)     malloc(n)
#define BS_REALLOC(p, n) realloc((p), (n))
#endif

static void str(const cJSON *o, const char *k, char *out, size_t n)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsString(v)) snprintf(out, n, "%s", v->valuestring);
}

static bool num(const cJSON *o, const char *k, double *out)
{
    const cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsNumber(v)) { *out = v->valuedouble; return true; }
    if (cJSON_IsString(v) && v->valuestring[0]) { *out = atof(v->valuestring); return true; }  // "-45dBm", "0.4"
    return false;
}

#define NUM(o, k, dst, T) do { double _d; if (num(o, k, &_d)) dst = (T)_d; } while (0)

// Newer printers (H2D) report temperatures under device.*.info as one integer:
// current in the low 16 bits, target in the high 16.
static bool packed(const cJSON *info, float *cur, float *target)
{
    const cJSON *t = cJSON_GetObjectItem(info, "temp");
    if (!cJSON_IsNumber(t)) return false;
    long v = (long)t->valuedouble;
    *cur = (float)(v & 0xFFFF);
    *target = (float)((v >> 16) & 0xFFFF);
    return true;
}

// One tray entry, merged into what is known: a report may send only what
// changed ({"id":"0","remain":99}). An entry with nothing but its id (and
// state) is an empty tray, as is an empty tray_type.
static void merge_tray(bs_tray_t *o, const cJSON *t)
{
    bool only_id = true;
    const cJSON *f;
    cJSON_ArrayForEach(f, t) if (strcmp(f->string, "id") && strcmp(f->string, "state")) { only_id = false; break; }
    const cJSON *type = cJSON_GetObjectItem(t, "tray_type");
    if (only_id || (cJSON_IsString(type) && !type->valuestring[0])) {
        memset(o, 0, sizeof(*o));
        return;
    }
    if (cJSON_IsString(type)) {
        if (!o->present) { memset(o, 0, sizeof(*o)); o->humidity = -1; }
        o->present = true;
        snprintf(o->type, sizeof(o->type), "%s", type->valuestring);
    }
    if (!o->present) return;   // a change to a tray not seen yet: wait for the full report
    const cJSON *c = cJSON_GetObjectItem(t, "tray_color");
    if (cJSON_IsString(c)) o->color = strtoul(c->valuestring, NULL, 16);
    NUM(t, "remain", o->remain, int);
    NUM(t, "humidity", o->humidity, int);
    NUM(t, "nozzle_temp_min", o->temp_min, float);
    NUM(t, "nozzle_temp_max", o->temp_max, float);
    // A spool without a tag reports all zeros: that is no identity.
    str(t, "tray_uuid", o->uuid, sizeof(o->uuid));
    if (strspn(o->uuid, "0") == strlen(o->uuid)) o->uuid[0] = 0;
    str(t, "tag_uid", o->tag_uid, sizeof(o->tag_uid));
    if (strspn(o->tag_uid, "0") == strlen(o->tag_uid)) o->tag_uid[0] = 0;
    str(t, "tray_info_idx", o->filament_id, sizeof(o->filament_id));
    str(t, "tray_id_name", o->variant_id, sizeof(o->variant_id));
    str(t, "tray_sub_brands", o->sub_brand, sizeof(o->sub_brand));
    NUM(t, "tray_weight", o->weight_g, int);
    NUM(t, "tray_diameter", o->diameter_mm, float);
    NUM(t, "bed_temp", o->bed_temp, int);
    NUM(t, "drying_temp", o->dry_temp, int);
    NUM(t, "drying_time", o->dry_hours, int);
    const cJSON *cols = cJSON_GetObjectItem(t, "cols");
    if (cJSON_IsArray(cols)) {
        o->ncols = 0;
        const cJSON *ci;
        cJSON_ArrayForEach(ci, cols) {
            if (o->ncols < 4 && cJSON_IsString(ci)) o->cols[o->ncols++] = strtoul(ci->valuestring, NULL, 16);
        }
    }
}

static int id_of(const cJSON *o, int fallback)
{
    double d;
    return num(o, "id", &d) ? (int)d : fallback;
}

static int count_bits(const char *hex)
{
    int n = 0;
    for (unsigned long v = strtoul(hex, NULL, 16); v; v &= v - 1) n++;
    return n;
}

// print.ams.ams, found in the text but not parsed: each unit is parsed when it is
// merged, one at a time. ids are read first, as matching units needs them all.
typedef struct { const char *v, *ve; } span_t;
#define BS_LIST_MAX (BS_UNITS * 4)
typedef struct {
    int n;                    // units in the list (only the first BS_LIST_MAX are read)
    span_t el[BS_LIST_MAX];
    int id[BS_LIST_MAX];
} unit_list_t;
static cJSON *unit_tree(const span_t *el);   // below

// Whether a unit list is every unit the printer has, so that a unit missing
// from it was taken away. A full report says which units exist
// (ams_exist_bits); a list with as many units as that is the whole list.
// Anything else is a partial update, merged into what is known.
static bool complete_list(const cJSON *bits, const unit_list_t *list)
{
    return cJSON_IsString(bits) && count_bits(bits->valuestring) == list->n;
}

static int find_unit(const bambu_status_t *s, int id, int from)
{
    for (int i = from; i < BS_UNITS; i++) if (s->units[i].present && s->units[i].id == id) return i;
    return -1;
}

static void swap_units(bambu_status_t *s, int a, int b)
{
    if (a == b) return;
    bs_unit_t u = s->units[a]; s->units[a] = s->units[b]; s->units[b] = u;
    for (int k = 0; k < 4; k++) {
        bs_tray_t t = s->trays[a * 4 + k];
        s->trays[a * 4 + k] = s->trays[b * 4 + k];
        s->trays[b * 4 + k] = t;
        char uid[sizeof(s->raw_uid[0])];
        memcpy(uid, s->raw_uid[a * 4 + k], sizeof(uid));
        memcpy(s->raw_uid[a * 4 + k], s->raw_uid[b * 4 + k], sizeof(uid));
        memcpy(s->raw_uid[b * 4 + k], uid, sizeof(uid));
    }
}

static void clear_unit(bambu_status_t *s, int i)
{
    memset(&s->units[i], 0, sizeof(s->units[i]));
    memset(&s->trays[i * 4], 0, 4 * sizeof(s->trays[0]));
    memset(s->raw_uid[i * 4], 0, 4 * sizeof(s->raw_uid[0]));
}

static bool listed(const unit_list_t *list, int from, int id)
{
    for (int i = from; i < list->n && i < BS_LIST_MAX; i++)
        if (list->id[i] == id) return true;
    return false;
}

// Units are matched by the printer's id, not their place in the list, and keep
// their index (slot = index * 4 + tray) from one report to the next. A complete
// list puts each unit at its place in the list, as the first full report did,
// and drops the units it leaves out; a partial one changes only the units in it.
static void merge_units(bambu_status_t *s, const unit_list_t *list, bool complete)
{
    int n = list->n;
    if (complete) {
        for (int u = 0; u < n && u < BS_UNITS; u++) {
            int id = list->id[u];
            int j = find_unit(s, id, u);
            if (j < 0) {
                // New here: take a place whose unit the rest of the list does not need.
                for (j = u; j < BS_UNITS; j++)
                    if (!s->units[j].present || !listed(list, u + 1, s->units[j].id)) break;
                if (j >= BS_UNITS) j = u;
                swap_units(s, u, j);
                clear_unit(s, u);
            } else {
                swap_units(s, u, j);
            }
        }
        for (int u = n; u < BS_UNITS; u++) clear_unit(s, u);
    }
    for (int i = 0; i < n && i < BS_LIST_MAX; i++) {
        int id = list->id[i];
        int u = complete ? i : find_unit(s, id, 0);
        if (u < 0) for (u = 0; u < BS_UNITS && s->units[u].present; u++) {}
        if (u >= BS_UNITS) continue;
        cJSON *unit = unit_tree(&list->el[i]);
        bs_unit_t *un = &s->units[u];
        if (!un->present) {
            clear_unit(s, u);
            un->present = true;
            un->humidity_level = un->humidity_pct = -1;
            un->temp = -1000;
        }
        un->id = id;
        NUM(unit, "humidity", un->humidity_level, int);
        NUM(unit, "humidity_raw", un->humidity_pct, int);
        NUM(unit, "temp", un->temp, float);
        str(unit, "info", un->info, sizeof(un->info));
        NUM(unit, "dry_time", un->dry_left_min, int);
        const cJSON *dry = cJSON_GetObjectItem(unit, "dry_setting");
        NUM(dry, "dry_temperature", un->dry_temp, int);
        NUM(dry, "dry_duration", un->dry_hours, int);
        str(dry, "dry_filament", un->dry_filament, sizeof(un->dry_filament));
        const cJSON *trays = cJSON_GetObjectItem(unit, "tray");
        int k = 0;
        const cJSON *t;
        cJSON_ArrayForEach(t, (cJSON_IsArray(trays) ? trays : NULL)) {
            int tid = id_of(t, k++);
            if (tid < 0 || tid > 3) continue;
            merge_tray(&s->trays[u * 4 + tid], t);
            // Kept apart: a slot with no type set has no tray above, but may have a tag.
            char *uid = s->raw_uid[u * 4 + tid];
            if (cJSON_IsString(cJSON_GetObjectItem(t, "tag_uid"))) {
                str(t, "tag_uid", uid, sizeof(s->raw_uid[0]));
                if (strspn(uid, "0") == strlen(uid)) uid[0] = 0;
            } else if (!s->trays[u * 4 + tid].present) {
                uid[0] = 0;
            }
            if (tid + 1 > un->trays) un->trays = tid + 1;
        }
        cJSON_Delete(unit);
    }
    s->ams_count = s->tray_count = 0;
    for (int u = 0; u < BS_UNITS; u++) if (s->units[u].present) s->ams_count = u + 1;
    for (int i = 0; i < BS_TRAYS; i++) if (s->trays[i].present) s->tray_count = i + 1;
}

int bambu_tray_bit(int unit_id, int tray)
{
    if (tray < 0 || tray > 3) return -1;
    if (unit_id >= 0 && unit_id <= 3) return unit_id * 4 + tray;
    if (unit_id >= 128 && unit_id < 136 && tray == 0) return 16 + unit_id - 128;
    if (unit_id >= 16 && unit_id < 32) return 24 + tray;
    return -1;
}

static void merge_reads(bambu_status_t *s, bool exist, unsigned long long v_exist, bool reading, unsigned long long v_reading,
                        bool done, unsigned long long v_done)
{
    unsigned long long was_exist = s->tray_exist, was_reading = s->tray_reading, was_done = s->tray_done;
    bool knew_exist = s->exist_known, knew_reading = s->reading_known, knew_done = s->done_known;
    if (exist) { s->tray_exist = v_exist; s->exist_known = true; }
    if (reading) { s->tray_reading = v_reading; s->reading_known = true; }
    if (done) { s->tray_done = v_done; s->done_known = true; }
    if (!s->exist_known) return;
    // Empty, just filled or being read: what was read before says nothing now.
    unsigned long long stale = ~s->tray_exist | s->tray_reading;
    if (knew_exist) stale |= s->tray_exist & ~was_exist;
    // Finished: reading went off, or "done" came on.
    unsigned long long ended = 0;
    if (knew_reading) ended |= was_reading & ~s->tray_reading;
    if (knew_done) ended |= s->tray_done & ~was_done;
    ended &= s->tray_exist & s->tray_done & ~s->tray_reading;
    s->read_since = (s->read_since & ~stale) | ended;
    s->read_since_known |= stale | ended;
}

void bambu_status_gap(bambu_status_t *s)
{
    s->read_since = s->read_since_known = 0;
    s->exist_known = s->reading_known = s->done_known = s->bbl_known = false;
    s->tray_exist = s->tray_reading = s->tray_done = s->tray_bbl = 0;
}

const char *bambu_reread_block(const bambu_status_t *s, int unit_id, int tray)
{
    if (!s->valid || !s->gcode_state[0]) return "The printer has not reported yet";
    if (strcmp(s->gcode_state, "IDLE") && strcmp(s->gcode_state, "FINISH") && strcmp(s->gcode_state, "FAILED"))
        return "The printer is busy";
    const bs_unit_t *un = NULL;
    for (int i = 0; i < BS_UNITS; i++) if (s->units[i].present && s->units[i].id == unit_id) un = &s->units[i];
    int bit = bambu_tray_bit(unit_id, tray);
    if (!un || bit < 0 || tray >= un->trays) return "The printer has no such slot";
    if (un->dry_left_min > 0) return "The AMS is drying";
    if (s->exist_known && !(s->tray_exist >> bit & 1)) return "The slot is empty";
    if (s->reading_known && (s->tray_reading >> bit & 1)) return "It is being read now";
    // Bits 8-11 of the unit's info word: the extruder it feeds (14: not set up yet).
    unsigned ext = (unsigned)(strtoull(un->info, NULL, 16) >> 8) & 0xF;
    unsigned feeds = s->extruders > 1 && un->info[0] && ext < BS_NOZZLES ? 1u << ext : ~0u;
    if (s->tool_known & s->tool_filled & feeds) return "Filament is loaded in the toolhead: unload it first";
    return NULL;
}

static void merge_ext(bambu_status_t *s, const cJSON *t)
{
    int i = id_of(t, BS_EXT_ID0) - BS_EXT_ID0;
    if (i < 0 || i >= BS_EXT) return;
    merge_tray(&s->ext[i], t);
}

// device.nozzle: the mounted nozzles by extruder id. nozzle_type and
// nozzle_diameter above describe one at most, and on an H2D may be wrong.
static void merge_nozzles(bambu_status_t *s, const cJSON *nozzle)
{
    const cJSON *n;
    const cJSON *list = cJSON_GetObjectItem(nozzle, "info");
    int i = 0;
    cJSON_ArrayForEach(n, (cJSON_IsArray(list) ? list : NULL)) {
        int id = id_of(n, i++);
        if (id < 0 || id >= BS_NOZZLES) continue;
        s->nozzles[id].present = true;
        str(n, "type", s->nozzles[id].type, sizeof(s->nozzles[id].type));
        NUM(n, "diameter", s->nozzles[id].diameter, float);
    }
    double exist;   // one bit per id: a nozzle taken off loses its bit
    if (num(nozzle, "exist", &exist))
        for (int id = 0; id < BS_NOZZLES; id++)
            if (!((unsigned long)exist & (1ul << id))) memset(&s->nozzles[id], 0, sizeof(s->nozzles[id]));
}

// ── Reading the report without a tree of all of it ─────────────────────────
// A full report from an H2D with four AMS is 10-17 KB of text, and a cJSON tree of
// it several times that, in hundreds of small blocks: too much next to two TLS
// sessions in a Relay's internal RAM. So the text is walked to find the members of
// "print" the merge reads, and only those are parsed, one at a time, keeping only
// the keys it reads (an AMS tray reports twice as many).

static const char *skip_ws(const char *p, const char *e)
{
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

// p at a '"': past the closing one, or NULL.
static const char *skip_str(const char *p, const char *e)
{
    for (p++; p < e; p++) {
        if (*p == '\\') { p++; continue; }
        if (*p == '"') return p + 1;
    }
    return NULL;
}

// Past one value (string, object, array or bare word), or NULL if it is cut short
// or its brackets do not match. Not a full check: what is parsed is checked by cJSON.
static const char *skip_val(const char *p, const char *e)
{
    p = skip_ws(p, e);
    if (p >= e) return NULL;
    if (*p == '"') return skip_str(p, e);
    if (*p == '{' || *p == '[') {
        char stack[32];
        int depth = 0;
        while (p < e) {
            char c = *p;
            if (c == '"') { if (!(p = skip_str(p, e))) return NULL; continue; }
            if (c == '{' || c == '[') {
                if (depth == (int)sizeof(stack)) return NULL;
                stack[depth++] = c == '{' ? '}' : ']';
            } else if (c == '}' || c == ']') {
                if (!depth || stack[--depth] != c) return NULL;
                if (!depth) return p + 1;
            }
            p++;
        }
        return NULL;
    }
    const char *s = p;
    while (p < e && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    return p > s ? p : NULL;
}

// One member of the object at [o, e) (o at its '{'): calls fn for each. Stops and
// returns false on anything that is not an object.
typedef bool (*member_fn)(const char *key, size_t klen, const char *v, const char *ve, void *ctx);
static bool members(const char *o, const char *e, member_fn fn, void *ctx)
{
    const char *p = skip_ws(o, e);
    if (p >= e || *p != '{') return false;
    p = skip_ws(p + 1, e);
    if (p < e && *p == '}') return true;
    for (;;) {
        if (p >= e || *p != '"') return false;
        const char *k = p + 1, *ke = skip_str(p, e);
        if (!ke) return false;
        p = skip_ws(ke, e);
        if (p >= e || *p != ':') return false;
        const char *v = skip_ws(p + 1, e), *ve = skip_val(v, e);
        if (!ve) return false;
        if (!fn(k, (size_t)(ke - 1 - k), v, ve, ctx)) return true;
        p = skip_ws(ve, e);
        if (p < e && *p == ',') { p = skip_ws(p + 1, e); continue; }
        return p < e && *p == '}';
    }
}

// Keys as cJSON_GetObjectItem matches them: case aside.
static bool key_is(const char *k, size_t klen, const char *name)
{
    size_t n = strlen(name);
    if (n != klen) return false;
    for (size_t i = 0; i < n; i++) {
        char a = k[i], b = name[i];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}


// The elements of the array at [a, e) (a at its '['): fn for each, with no key.
static bool elements(const char *a, const char *e, member_fn fn, void *ctx)
{
    const char *p = skip_ws(a, e);
    if (p >= e || *p != '[') return false;
    p = skip_ws(p + 1, e);
    if (p < e && *p == ']') return true;
    for (;;) {
        const char *v = p, *ve = skip_val(v, e);
        if (!ve) return false;
        if (!fn(NULL, 0, v, ve, ctx)) return true;
        p = skip_ws(ve, e);
        if (p < e && *p == ',') { p = skip_ws(p + 1, e); continue; }
        return p < e && *p == ']';
    }
}

// Which keys of an object to keep, and the shape of each (NULL: all of it). An
// array takes its elements' shape. With mark_rest, an object that had other keys
// gets "_rest": true, so that "nothing but its id" still reads the same.
typedef struct shape shape_t;
typedef struct { const char *key; const shape_t *sub; } field_t;
struct shape { const field_t *fields; bool mark_rest; };

static cJSON *parse_shaped(const char *v, const char *ve, const shape_t *sh);

typedef struct { const shape_t *sh; cJSON *out; bool rest; } shaped_t;

static bool add_shaped(const char *k, size_t klen, const char *v, const char *ve, void *ctx)
{
    shaped_t *c = ctx;
    if (!k) {                                   // an array's element
        cJSON *el = parse_shaped(v, ve, c->sh);
        if (el) cJSON_AddItemToArray(c->out, el);
        return true;
    }
    for (const field_t *f = c->sh->fields; f->key; f++) {
        if (!key_is(k, klen, f->key)) continue;
        if (!cJSON_GetObjectItem(c->out, f->key)) {   // the first one counts
            cJSON *val = parse_shaped(v, ve, f->sub);
            if (val) cJSON_AddItemToObject(c->out, f->key, val);
        }
        return true;
    }
    c->rest = true;
    return true;
}

static cJSON *parse_shaped(const char *v, const char *ve, const shape_t *sh)
{
    if (!sh || (*v != '{' && *v != '[')) return cJSON_ParseWithLength(v, (size_t)(ve - v));
    shaped_t c = { sh, *v == '{' ? cJSON_CreateObject() : cJSON_CreateArray(), false };
    if (!c.out) return NULL;
    bool ok = *v == '{' ? members(v, ve, add_shaped, &c) : elements(v, ve, add_shaped, &c);
    if (ok && c.rest && sh->mark_rest) cJSON_AddTrueToObject(c.out, "_rest");
    if (!ok) { cJSON_Delete(c.out); return NULL; }
    return c.out;
}

// What merge_tray, merge_units and the device block read, and no more.
#define F(k) { k, NULL }
static const field_t k_tray_fields[] = {
    F("id"), F("state"), F("tray_type"), F("tray_color"), F("remain"), F("humidity"), F("nozzle_temp_min"),
    F("nozzle_temp_max"), F("tray_uuid"), F("tag_uid"), F("tray_info_idx"), F("tray_id_name"), F("tray_sub_brands"),
    F("tray_weight"), F("tray_diameter"), F("bed_temp"), F("drying_temp"), F("drying_time"), F("cols"), F(NULL),
};
static const shape_t k_tray = { k_tray_fields, true };
static const field_t k_unit_fields[] = {
    F("id"), F("humidity"), F("humidity_raw"), F("temp"), F("info"), F("dry_time"), F("dry_setting"),
    {"tray", &k_tray}, F(NULL),
};
static const shape_t k_unit = { k_unit_fields, false };

static cJSON *unit_tree(const span_t *el) { return parse_shaped(el->v, el->ve, &k_unit); }
static const field_t k_device_fields[] = { F("extruder"), F("nozzle"), F("bed"), F("ctc"), F(NULL) };
static const shape_t k_device = { k_device_fields, false };
#undef F

typedef struct { const char *name; const shape_t *sh; cJSON *out; } one_t;

static bool find_one(const char *k, size_t klen, const char *v, const char *ve, void *ctx)
{
    one_t *o = ctx;
    if (!key_is(k, klen, o->name)) return true;
    o->out = parse_shaped(v, ve, o->sh);
    return false;
}

// obj.<name>, parsed alone in the given shape (cJSON_Delete it), or NULL.
static cJSON *member(const span_t *obj, const char *name, const shape_t *sh)
{
    one_t o = { name, sh, NULL };
    members(obj->v, obj->ve, find_one, &o);
    return o.out;
}

typedef struct { const char *name; span_t *out; } span_find_t;

static bool find_span_fn(const char *k, size_t klen, const char *v, const char *ve, void *ctx)
{
    span_find_t *f = ctx;
    if (!key_is(k, klen, f->name)) return true;
    f->out->v = v; f->out->ve = ve;
    return false;
}

// Where obj.<name> is in the text, not parsed.
static bool find_span(const span_t *obj, const char *name, span_t *out)
{
    out->v = out->ve = NULL;
    span_find_t f = { name, out };
    return members(obj->v, obj->ve, find_span_fn, &f) && out->v;
}

static const field_t k_id_fields[] = { { "id", NULL }, { NULL, NULL } };
static const shape_t k_id = { k_id_fields, false };

static bool add_unit(const char *k, size_t klen, const char *v, const char *ve, void *ctx)
{
    (void)k; (void)klen;
    unit_list_t *l = ctx;
    if (l->n < BS_LIST_MAX) {
        cJSON *o = parse_shaped(v, ve, &k_id);
        l->el[l->n] = (span_t){ v, ve };
        l->id[l->n] = id_of(o, l->n);
        cJSON_Delete(o);
    }
    l->n++;
    return true;
}

static bool unit_list(const span_t *arr, unit_list_t *l)
{
    l->n = 0;
    return elements(arr->v, arr->ve, add_unit, l);
}

// The plain values the merge reads from print. Kept small: each costs a node.
static const char *const k_scalars[] = {
    "gcode_state", "mc_percent", "mc_remaining_time", "layer_num", "total_layer_num", "subtask_name",
    "nozzle_temper", "nozzle_target_temper", "bed_temper", "bed_target_temper", "chamber_temper",
    "cooling_fan_speed", "big_fan1_speed", "big_fan2_speed", "nozzle_type", "nozzle_diameter",
    "wifi_signal", "print_error", "hw_switch_state",
};

static bool add_scalar(const char *k, size_t klen, const char *v, const char *ve, void *ctx)
{
    cJSON *o = ctx;
    if (*v == '{' || *v == '[') return true;
    for (size_t i = 0; i < sizeof(k_scalars) / sizeof(k_scalars[0]); i++) {
        if (!key_is(k, klen, k_scalars[i])) continue;
        if (cJSON_GetObjectItem(o, k_scalars[i])) break;           // the first one counts
        cJSON *val = cJSON_ParseWithLength(v, (size_t)(ve - v));
        if (val) cJSON_AddItemToObject(o, k_scalars[i], val);
        break;
    }
    return true;
}

// print.ams.<name>: a hex word with a bit per slot.
static bool tray_bits(const span_t *ams, const char *name, unsigned long long *out)
{
    cJSON *v = member(ams, name, NULL);
    bool ok = cJSON_IsString(v) && v->valuestring[0];
    if (ok) *out = strtoull(v->valuestring, NULL, 16);
    cJSON_Delete(v);
    return ok;
}

static void ams_flag(const span_t *ams, const char *name, unsigned char *out)
{
    cJSON *v = member(ams, name, NULL);
    if (cJSON_IsBool(v)) *out = cJSON_IsTrue(v) ? 2 : 1;
    cJSON_Delete(v);
}

bool bambu_status_merge(bambu_status_t *s, const char *json, size_t len)
{
    if (!json) return false;
    const char *e = json + len;
    // The whole message must hold together, as it did when it was parsed whole.
    const char *end = skip_val(json, e);
    if (!end || skip_ws(end, e) != e) return false;
    span_t doc = { json, e }, print;
    if (!find_span(&doc, "print", &print) || *print.v != '{') return false;
    cJSON *p = cJSON_CreateObject();
    if (!p || !members(print.v, print.ve, add_scalar, p)) { cJSON_Delete(p); return false; }

    str(p, "gcode_state", s->gcode_state, sizeof(s->gcode_state));
    NUM(p, "mc_percent", s->percent, int);
    NUM(p, "mc_remaining_time", s->remaining_min, int);
    NUM(p, "layer_num", s->layer, int);
    NUM(p, "total_layer_num", s->total_layers, int);
    str(p, "subtask_name", s->subtask, sizeof(s->subtask));
    NUM(p, "nozzle_temper", s->nozzle, float);
    NUM(p, "nozzle_target_temper", s->nozzle_target, float);
    NUM(p, "bed_temper", s->bed, float);
    NUM(p, "bed_target_temper", s->bed_target, float);
    NUM(p, "chamber_temper", s->chamber, float);
    NUM(p, "cooling_fan_speed", s->part_fan, int);
    NUM(p, "big_fan1_speed", s->aux_fan, int);
    NUM(p, "big_fan2_speed", s->chamber_fan, int);
    str(p, "nozzle_type", s->nozzle_type, sizeof(s->nozzle_type));
    NUM(p, "nozzle_diameter", s->nozzle_diameter, float);
    NUM(p, "wifi_signal", s->wifi_dbm, int);
    NUM(p, "print_error", s->print_error, long);
    double sw;   // filament at the toolhead's sensor, on printers without device.extruder
    if (num(p, "hw_switch_state", &sw)) {
        s->tool_known |= 1;
        s->tool_filled = (s->tool_filled & ~1u) | (sw != 0 ? 1u : 0);
    }
    cJSON_Delete(p);

    // H2D and later: device.extruder.info[] (the first is the active or right
    // nozzle), device.bed.info, device.ctc.info (the chamber). After the plain
    // values, wherever it stands in the text: its packed temperatures win.
    cJSON *dev = member(&print, "device", &k_device);
    if (cJSON_IsObject(dev)) {
        const cJSON *ex = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "extruder"), "info");
        if (cJSON_IsArray(ex) && cJSON_GetArraySize(ex) > 0) packed(cJSON_GetArrayItem(ex, 0), &s->nozzle, &s->nozzle_target);
        if (cJSON_IsArray(ex) && cJSON_GetArraySize(ex) > s->extruders) s->extruders = cJSON_GetArraySize(ex);
        const cJSON *x;
        int xi = 0;
        cJSON_ArrayForEach(x, (cJSON_IsArray(ex) ? ex : NULL)) {   // bit 1 of its info: filament in it
            int id = id_of(x, xi++);
            const cJSON *word = cJSON_GetObjectItem(x, "info");
            if (id < 0 || id >= BS_NOZZLES || !cJSON_IsNumber(word)) continue;
            s->tool_known |= 1u << id;
            s->tool_filled = (s->tool_filled & ~(1u << id)) | (((unsigned)word->valuedouble >> 1 & 1) << id);
        }
        merge_nozzles(s, cJSON_GetObjectItem(dev, "nozzle"));
        const cJSON *bed = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "bed"), "info");
        if (cJSON_IsObject(bed)) packed(bed, &s->bed, &s->bed_target);
        const cJSON *ctc = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "ctc"), "info");
        float unused;
        if (cJSON_IsObject(ctc)) packed(ctc, &s->chamber, &unused);
    }
    cJSON_Delete(dev);

    span_t ams_obj, ams;
    bool has_ams = find_span(&print, "ams", &ams_obj) && *ams_obj.v == '{';
    if (has_ams) {
        unsigned long long ex = 0, rd = 0, dn = 0, bbl;
        bool has_ex = tray_bits(&ams_obj, "tray_exist_bits", &ex), has_rd = tray_bits(&ams_obj, "tray_reading_bits", &rd);
        bool has_dn = tray_bits(&ams_obj, "tray_read_done_bits", &dn);
        merge_reads(s, has_ex, ex, has_rd, rd, has_dn, dn);
        if (tray_bits(&ams_obj, "tray_is_bbl_bits", &bbl)) { s->tray_bbl = bbl; s->bbl_known = true; }
        ams_flag(&ams_obj, "insert_flag", &s->on_insert);
        ams_flag(&ams_obj, "power_on_flag", &s->on_startup);
    }
    if (has_ams && find_span(&ams_obj, "ams", &ams) && *ams.v == '[') {
        unit_list_t list;
        if (unit_list(&ams, &list)) {
            cJSON *bits = member(&ams_obj, "ams_exist_bits", NULL);
            merge_units(s, &list, complete_list(bits, &list));
            cJSON_Delete(bits);
        }
    }

    // The external spool: vt_tray (one) on most printers, vir_slot[] on an H2D,
    // whose two external spools are 254 and 255 (and whose vt_tray repeats 255).
    cJSON *vt = member(&print, "vt_tray", &k_tray);
    if (cJSON_IsObject(vt)) merge_ext(s, vt);
    cJSON_Delete(vt);
    cJSON *vir = member(&print, "vir_slot", &k_tray);
    const cJSON *v;
    cJSON_ArrayForEach(v, (cJSON_IsArray(vir) ? vir : NULL)) if (cJSON_IsObject(v)) merge_ext(s, v);
    cJSON_Delete(vir);

    s->valid = true;
    return true;
}

// ── A report arriving in pieces ───────────────────────────────────────────

bambu_rx_result_t bambu_rx_feed(bambu_rx_t *rx, const char *data, size_t data_len, size_t offset, size_t total,
                                size_t max, const char **msg, size_t *msg_len)
{
    *msg = NULL;
    *msg_len = 0;
    if (offset == 0) {
        rx->len = 0;
        rx->skip = false;
        // All of it in one piece: read where it is, nothing copied.
        if (data_len == total) { *msg = data; *msg_len = total; return BRX_DONE; }
        if (total + 1 > max) { rx->skip = true; return BRX_TOO_BIG; }
        if (total + 1 > rx->cap) {
            free(rx->buf);
            rx->buf = BS_MALLOC(total + 1);      // as big as this message, no bigger
            rx->cap = rx->buf ? total + 1 : 0;
            if (!rx->buf) { rx->skip = true; return BRX_NO_MEMORY; }
        }
    } else if (rx->skip || !rx->buf || offset != rx->len) {
        rx->skip = true;
        return BRX_SKIPPED;
    }
    if (rx->len + data_len > rx->cap - 1 || rx->len + data_len > total) { rx->skip = true; return BRX_SKIPPED; }
    memcpy(rx->buf + rx->len, data, data_len);
    rx->len += data_len;
    if (rx->len < total) return BRX_MORE;
    rx->buf[rx->len] = 0;
    *msg = rx->buf;
    *msg_len = rx->len;
    return BRX_DONE;
}

void bambu_rx_release(bambu_rx_t *rx)
{
    free(rx->buf);
    rx->buf = NULL;
    rx->cap = rx->len = 0;
}

// ── The relay JSON, written into one growing buffer (PSRAM if there is any) ──

typedef struct { char *p; size_t n, cap; bool bad; } jb_t;

static void jb_raw(jb_t *b, const char *fmt, ...)
{
    if (b->bad) return;
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        int w = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
        va_end(ap);
        if (w < 0) { b->bad = true; return; }
        if ((size_t)w < b->cap - b->n) { b->n += (size_t)w; return; }
        size_t cap = b->cap * 2 + (size_t)w;
        char *q = BS_REALLOC(b->p, cap);
        if (!q) { b->bad = true; return; }
        b->p = q; b->cap = cap;
    }
}

// A JSON string: quotes, backslashes and control characters escaped.
static void jb_str(jb_t *b, const char *s)
{
    jb_raw(b, "\"");
    for (; *s && !b->bad; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') jb_raw(b, "\\%c", c);
        else if (c < 0x20) jb_raw(b, "\\u%04x", c);
        else jb_raw(b, "%c", c);
    }
    jb_raw(b, "\"");
}

static void jb_key_str(jb_t *b, const char *k, const char *v) { jb_raw(b, ",\"%s\":", k); jb_str(b, v); }
static void jb_key_num(jb_t *b, const char *k, double v) { jb_raw(b, ",\"%s\":%.10g", k, v); }

// One tray object, if the tray holds a spool. Returns whether nothing was written
// yet (for the commas).
static bool jb_tray(jb_t *b, const bs_tray_t *t, int slot, bool first)
{
    if (!t->present) return first;
    jb_raw(b, "%s{\"slot\":%d,\"type\":", first ? "" : ",", slot);
    jb_str(b, t->type);
    jb_key_num(b, "color", (double)t->color);
    jb_key_num(b, "remain", t->remain);
    if (t->humidity >= 0) jb_key_num(b, "humidity", t->humidity);
    jb_key_num(b, "nozzleTempMin", t->temp_min);
    jb_key_num(b, "nozzleTempMax", t->temp_max);
    if (t->uuid[0]) jb_key_str(b, "uuid", t->uuid);
    if (t->tag_uid[0]) jb_key_str(b, "tagUid", t->tag_uid);
    if (t->filament_id[0]) jb_key_str(b, "filamentId", t->filament_id);
    if (t->variant_id[0]) jb_key_str(b, "variantId", t->variant_id);
    if (t->sub_brand[0]) jb_key_str(b, "subBrand", t->sub_brand);
    if (t->weight_g > 0) jb_key_num(b, "weightG", t->weight_g);
    if (t->diameter_mm > 0) jb_key_num(b, "diameterMm", t->diameter_mm);
    if (t->bed_temp > 0) jb_key_num(b, "bedTemp", t->bed_temp);
    if (t->dry_temp > 0) jb_key_num(b, "dryingTemp", t->dry_temp);
    if (t->dry_hours > 0) jb_key_num(b, "dryingHours", t->dry_hours);
    if (t->ncols > 1) {
        jb_raw(b, ",\"colors\":[");
        for (int c = 0; c < t->ncols; c++) jb_raw(b, "%s%.10g", c ? "," : "", (double)t->cols[c]);
        jb_raw(b, "]");
    }
    jb_raw(b, "}");
    return false;
}

static void jb_flag(jb_t *b, const char *k, bool known, unsigned long long bits, int bit)
{
    if (known) jb_raw(b, ",\"%s\":%s", k, bits >> bit & 1 ? "true" : "false");
}

// A unit's "reads": what the AMS says about reading each slot's tag. A flag the
// printer has not sent is left out.
static void jb_reads(jb_t *b, const bambu_status_t *s, int u)
{
    const bs_unit_t *un = &s->units[u];
    bool any = s->exist_known || s->reading_known || s->done_known || s->bbl_known;
    for (int k = 0; k < un->trays && k < 4; k++) any = any || s->raw_uid[u * 4 + k][0];
    if (!any) return;
    jb_raw(b, ",\"reads\":[");
    for (int k = 0; k < un->trays && k < 4; k++) {
        int bit = bambu_tray_bit(un->id, k);
        jb_raw(b, "%s{\"tray\":%d", k ? "," : "", k);
        if (bit >= 0) {
            jb_flag(b, "loaded", s->exist_known, s->tray_exist, bit);
            jb_flag(b, "reading", s->reading_known, s->tray_reading, bit);
            jb_flag(b, "done", s->done_known, s->tray_done, bit);
            jb_flag(b, "bambu", s->bbl_known, s->tray_bbl, bit);
            jb_flag(b, "sinceFilled", s->read_since_known >> bit & 1, s->read_since, bit);
        }
        if (s->raw_uid[u * 4 + k][0]) jb_key_str(b, "tagUid", s->raw_uid[u * 4 + k]);
        jb_raw(b, "}");
    }
    jb_raw(b, "]");
}

char *bambu_status_json(const bambu_status_t *s)
{
    jb_t b = { .p = BS_MALLOC(2048), .cap = 2048 };
    if (!b.p) return NULL;
    b.p[0] = 0;
    jb_raw(&b, "{\"gcodeState\":");
    jb_str(&b, s->gcode_state);
    jb_key_num(&b, "printPercent", s->percent);
    jb_key_num(&b, "remainingTime", s->remaining_min);
    jb_key_num(&b, "currentLayer", s->layer);
    jb_key_num(&b, "totalLayers", s->total_layers);
    jb_key_str(&b, "subtaskName", s->subtask);
    jb_key_num(&b, "nozzleTemp", s->nozzle);
    jb_key_num(&b, "nozzleTarget", s->nozzle_target);
    jb_key_num(&b, "bedTemp", s->bed);
    jb_key_num(&b, "bedTarget", s->bed_target);
    jb_key_num(&b, "chamberTemp", s->chamber);
    jb_key_num(&b, "partFanSpeed", s->part_fan);
    jb_key_num(&b, "auxFanSpeed", s->aux_fan);
    jb_key_num(&b, "chamberFanSpeed", s->chamber_fan);
    jb_key_str(&b, "nozzleType", s->nozzle_type);
    jb_key_num(&b, "nozzleDiameter", s->nozzle_diameter);
    // Every mounted nozzle, for printers that report them one by one. The two
    // keys above stay for web versions that read only those.
    jb_raw(&b, ",\"nozzles\":[");
    bool first = true;
    for (int i = 0; i < BS_NOZZLES; i++) {
        const bs_nozzle_t *n = &s->nozzles[i];
        if (!n->present) continue;
        jb_raw(&b, "%s{\"extruder\":%d", first ? "" : ",", i);
        first = false;
        if (s->extruders > 1) jb_key_str(&b, "position", i == 0 ? "right" : "left");
        jb_key_str(&b, "type", n->type);
        jb_key_num(&b, "diameter", n->diameter);
        jb_raw(&b, "}");
    }
    jb_raw(&b, "]");
    jb_key_num(&b, "wifiSignal", s->wifi_dbm);
    jb_key_num(&b, "printError", (double)s->print_error);
    jb_key_num(&b, "amsCount", s->ams_count);

    jb_raw(&b, ",\"amsUnits\":[");
    first = true;
    for (int u = 0; u < s->ams_count && u < BS_UNITS; u++) {
        const bs_unit_t *un = &s->units[u];
        if (!un->present) continue;
        jb_raw(&b, "%s{\"index\":%d,\"id\":%d,\"trays\":%d", first ? "" : ",", u, un->id, un->trays);
        first = false;
        if (un->humidity_level >= 0) jb_key_num(&b, "humidityLevel", un->humidity_level);
        if (un->humidity_pct >= 0) jb_key_num(&b, "humidity", un->humidity_pct);
        if (un->temp > -999) jb_key_num(&b, "temp", un->temp);
        if (un->info[0]) jb_key_str(&b, "info", un->info);
        if (un->dry_left_min > 0) {
            jb_raw(&b, ",\"drying\":{\"minutesLeft\":%d", un->dry_left_min);
            if (un->dry_temp > 0) jb_key_num(&b, "temp", un->dry_temp);
            if (un->dry_hours > 0) jb_key_num(&b, "hours", un->dry_hours);
            if (un->dry_filament[0]) jb_key_str(&b, "filament", un->dry_filament);
            jb_raw(&b, "}");
        }
        jb_reads(&b, s, u);
        jb_raw(&b, "}");
    }
    jb_raw(&b, "]");
    // The AMS's own settings: whether it reads a spool put in, and all of them at startup.
    if (s->on_insert) jb_raw(&b, ",\"readsOnInsert\":%s", s->on_insert == 2 ? "true" : "false");
    if (s->on_startup) jb_raw(&b, ",\"readsOnStartup\":%s", s->on_startup == 2 ? "true" : "false");

    jb_raw(&b, ",\"trays\":[");
    first = true;
    for (int i = 0; i < s->tray_count; i++) first = jb_tray(&b, &s->trays[i], i, first);
    // The external spools, as trays numbered with the printer's ids (254, 255).
    jb_raw(&b, "],\"externalTrays\":[");
    first = true;
    for (int i = 0; i < BS_EXT; i++) first = jb_tray(&b, &s->ext[i], BS_EXT_ID0 + i, first);
    jb_raw(&b, "]}");
    if (b.bad) { free(b.p); return NULL; }
    return b.p;
}

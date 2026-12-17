// NuVoxel Panel — a Bambu Lab printer's state (see bambu_status.h).
#include "bambu_status.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#define BS_MALLOC(n)     heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#define BS_REALLOC(p, n) heap_caps_realloc((p), (n), MALLOC_CAP_SPIRAM)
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

// Whether a unit list is every unit the printer has, so that a unit missing
// from it was taken away. A full report says which units exist
// (ams_exist_bits); a list with as many units as that is the whole list.
// Anything else is a partial update, merged into what is known.
static bool complete_list(const cJSON *ams_obj, const cJSON *list)
{
    const cJSON *bits = cJSON_GetObjectItem(ams_obj, "ams_exist_bits");
    return cJSON_IsString(bits) && count_bits(bits->valuestring) == cJSON_GetArraySize(list);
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
    }
}

static void clear_unit(bambu_status_t *s, int i)
{
    memset(&s->units[i], 0, sizeof(s->units[i]));
    memset(&s->trays[i * 4], 0, 4 * sizeof(s->trays[0]));
}

static bool listed(const cJSON *list, int from, int id)
{
    for (int i = from; i < cJSON_GetArraySize(list); i++)
        if (id_of(cJSON_GetArrayItem(list, i), i) == id) return true;
    return false;
}

// Units are matched by the printer's id, not their place in the list, and keep
// their index (slot = index * 4 + tray) from one report to the next. A complete
// list puts each unit at its place in the list, as the first full report did,
// and drops the units it leaves out; a partial one changes only the units in it.
static void merge_units(bambu_status_t *s, const cJSON *list, bool complete)
{
    int n = cJSON_GetArraySize(list);
    if (complete) {
        for (int u = 0; u < n && u < BS_UNITS; u++) {
            int id = id_of(cJSON_GetArrayItem(list, u), u);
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
    for (int i = 0; i < n; i++) {
        const cJSON *unit = cJSON_GetArrayItem(list, i);
        int id = id_of(unit, i);
        int u = complete ? i : find_unit(s, id, 0);
        if (u < 0) for (u = 0; u < BS_UNITS && s->units[u].present; u++) {}
        if (u >= BS_UNITS) continue;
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
            if (tid + 1 > un->trays) un->trays = tid + 1;
        }
    }
    s->ams_count = s->tray_count = 0;
    for (int u = 0; u < BS_UNITS; u++) if (s->units[u].present) s->ams_count = u + 1;
    for (int i = 0; i < BS_TRAYS; i++) if (s->trays[i].present) s->tray_count = i + 1;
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

bool bambu_status_merge(bambu_status_t *s, const char *json, size_t len)
{
    cJSON *doc = cJSON_ParseWithLength(json, len);
    const cJSON *p = cJSON_GetObjectItem(doc, "print");
    if (!cJSON_IsObject(p)) { cJSON_Delete(doc); return false; }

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

    // H2D and later: device.extruder.info[] (the first is the active or right
    // nozzle), device.bed.info, device.ctc.info (the chamber).
    const cJSON *dev = cJSON_GetObjectItem(p, "device");
    if (cJSON_IsObject(dev)) {
        const cJSON *ex = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "extruder"), "info");
        if (cJSON_IsArray(ex) && cJSON_GetArraySize(ex) > 0) packed(cJSON_GetArrayItem(ex, 0), &s->nozzle, &s->nozzle_target);
        if (cJSON_IsArray(ex) && cJSON_GetArraySize(ex) > s->extruders) s->extruders = cJSON_GetArraySize(ex);
        merge_nozzles(s, cJSON_GetObjectItem(dev, "nozzle"));
        const cJSON *bed = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "bed"), "info");
        if (cJSON_IsObject(bed)) packed(bed, &s->bed, &s->bed_target);
        const cJSON *ctc = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "ctc"), "info");
        float unused;
        if (cJSON_IsObject(ctc)) packed(ctc, &s->chamber, &unused);
    }

    const cJSON *ams_obj = cJSON_GetObjectItem(p, "ams");
    const cJSON *ams = cJSON_GetObjectItem(ams_obj, "ams");
    if (cJSON_IsArray(ams)) merge_units(s, ams, complete_list(ams_obj, ams));

    // The external spool: vt_tray (one) on most printers, vir_slot[] on an H2D,
    // whose two external spools are 254 and 255 (and whose vt_tray repeats 255).
    const cJSON *vt = cJSON_GetObjectItem(p, "vt_tray");
    if (cJSON_IsObject(vt)) merge_ext(s, vt);
    const cJSON *vir = cJSON_GetObjectItem(p, "vir_slot");
    const cJSON *v;
    cJSON_ArrayForEach(v, (cJSON_IsArray(vir) ? vir : NULL)) if (cJSON_IsObject(v)) merge_ext(s, v);

    s->valid = true;
    cJSON_Delete(doc);
    return true;
}

// ── The relay JSON, written into one growing PSRAM buffer ─────────────────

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
        jb_raw(&b, "}");
    }
    jb_raw(&b, "]");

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

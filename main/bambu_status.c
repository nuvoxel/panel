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
        const cJSON *bed = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "bed"), "info");
        if (cJSON_IsObject(bed)) packed(bed, &s->bed, &s->bed_target);
        const cJSON *ctc = cJSON_GetObjectItem(cJSON_GetObjectItem(dev, "ctc"), "info");
        float unused;
        if (cJSON_IsObject(ctc)) packed(ctc, &s->chamber, &unused);
    }

    const cJSON *ams = cJSON_GetObjectItem(cJSON_GetObjectItem(p, "ams"), "ams");
    if (cJSON_IsArray(ams)) {
        s->ams_count = cJSON_GetArraySize(ams);
        s->tray_count = 0;
        memset(s->trays, 0, sizeof(s->trays));
        memset(s->units, 0, sizeof(s->units));
        for (int u = 0; u < s->ams_count && u < BS_UNITS; u++) {
            const cJSON *unit = cJSON_GetArrayItem(ams, u);
            bs_unit_t *un = &s->units[u];
            un->present = true;
            un->id = u;
            un->humidity_level = un->humidity_pct = -1;
            un->temp = -1000;
            NUM(unit, "id", un->id, int);
            NUM(unit, "humidity", un->humidity_level, int);
            NUM(unit, "humidity_raw", un->humidity_pct, int);
            NUM(unit, "temp", un->temp, float);
            str(unit, "info", un->info, sizeof(un->info));
            const cJSON *trays = cJSON_GetObjectItem(unit, "tray");
            int n = cJSON_IsArray(trays) ? cJSON_GetArraySize(trays) : 0;
            un->trays = n < 4 ? n : 4;
            for (int k = 0; k < n && k < 4; k++) {
                const cJSON *t = cJSON_GetArrayItem(trays, k);
                bs_tray_t *o = &s->trays[u * 4 + k];
                const cJSON *type = cJSON_GetObjectItem(t, "tray_type");
                o->present = cJSON_IsString(type) && type->valuestring[0];
                o->humidity = -1;
                if (!o->present) continue;
                snprintf(o->type, sizeof(o->type), "%s", type->valuestring);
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
                int nc = cJSON_IsArray(cols) ? cJSON_GetArraySize(cols) : 0;
                for (int i = 0; i < nc && o->ncols < 4; i++) {
                    const cJSON *ci = cJSON_GetArrayItem(cols, i);
                    if (cJSON_IsString(ci)) o->cols[o->ncols++] = strtoul(ci->valuestring, NULL, 16);
                }
                if (u * 4 + k + 1 > s->tray_count) s->tray_count = u * 4 + k + 1;
            }
        }
    }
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
    jb_key_num(&b, "wifiSignal", s->wifi_dbm);
    jb_key_num(&b, "printError", (double)s->print_error);
    jb_key_num(&b, "amsCount", s->ams_count);

    jb_raw(&b, ",\"amsUnits\":[");
    bool first = true;
    for (int u = 0; u < s->ams_count && u < BS_UNITS; u++) {
        const bs_unit_t *un = &s->units[u];
        if (!un->present) continue;
        jb_raw(&b, "%s{\"index\":%d,\"id\":%d,\"trays\":%d", first ? "" : ",", u, un->id, un->trays);
        first = false;
        if (un->humidity_level >= 0) jb_key_num(&b, "humidityLevel", un->humidity_level);
        if (un->humidity_pct >= 0) jb_key_num(&b, "humidity", un->humidity_pct);
        if (un->temp > -999) jb_key_num(&b, "temp", un->temp);
        if (un->info[0]) jb_key_str(&b, "info", un->info);
        jb_raw(&b, "}");
    }
    jb_raw(&b, "]");

    jb_raw(&b, ",\"trays\":[");
    first = true;
    for (int i = 0; i < s->tray_count; i++) {
        const bs_tray_t *t = &s->trays[i];
        if (!t->present) continue;
        jb_raw(&b, "%s{\"slot\":%d,\"type\":", first ? "" : ",", i);
        first = false;
        jb_str(&b, t->type);
        jb_key_num(&b, "color", (double)t->color);
        jb_key_num(&b, "remain", t->remain);
        if (t->humidity >= 0) jb_key_num(&b, "humidity", t->humidity);
        jb_key_num(&b, "nozzleTempMin", t->temp_min);
        jb_key_num(&b, "nozzleTempMax", t->temp_max);
        if (t->uuid[0]) jb_key_str(&b, "uuid", t->uuid);
        if (t->tag_uid[0]) jb_key_str(&b, "tagUid", t->tag_uid);
        if (t->filament_id[0]) jb_key_str(&b, "filamentId", t->filament_id);
        if (t->variant_id[0]) jb_key_str(&b, "variantId", t->variant_id);
        if (t->sub_brand[0]) jb_key_str(&b, "subBrand", t->sub_brand);
        if (t->weight_g > 0) jb_key_num(&b, "weightG", t->weight_g);
        if (t->diameter_mm > 0) jb_key_num(&b, "diameterMm", t->diameter_mm);
        if (t->bed_temp > 0) jb_key_num(&b, "bedTemp", t->bed_temp);
        if (t->dry_temp > 0) jb_key_num(&b, "dryingTemp", t->dry_temp);
        if (t->dry_hours > 0) jb_key_num(&b, "dryingHours", t->dry_hours);
        if (t->ncols > 1) {
            jb_raw(&b, ",\"colors\":[");
            for (int c = 0; c < t->ncols; c++) jb_raw(&b, "%s%.10g", c ? "," : "", (double)t->cols[c]);
            jb_raw(&b, "]");
        }
        jb_raw(&b, "}");
    }
    jb_raw(&b, "]}");
    if (b.bad) { free(b.p); return NULL; }
    return b.p;
}

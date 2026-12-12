// NuVoxel Panel — a Bambu Lab printer's state (see bambu_status.h).
#include "bambu_status.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
        for (int u = 0; u < s->ams_count && u < 4; u++) {
            const cJSON *trays = cJSON_GetObjectItem(cJSON_GetArrayItem(ams, u), "tray");
            int n = cJSON_IsArray(trays) ? cJSON_GetArraySize(trays) : 0;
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
                if (u * 4 + k + 1 > s->tray_count) s->tray_count = u * 4 + k + 1;
            }
        }
    }
    s->valid = true;
    cJSON_Delete(doc);
    return true;
}

char *bambu_status_json(const bambu_status_t *s)
{
    cJSON *o = cJSON_CreateObject();
    if (!o) return NULL;
    cJSON_AddStringToObject(o, "gcodeState", s->gcode_state);
    cJSON_AddNumberToObject(o, "printPercent", s->percent);
    cJSON_AddNumberToObject(o, "remainingTime", s->remaining_min);
    cJSON_AddNumberToObject(o, "currentLayer", s->layer);
    cJSON_AddNumberToObject(o, "totalLayers", s->total_layers);
    cJSON_AddStringToObject(o, "subtaskName", s->subtask);
    cJSON_AddNumberToObject(o, "nozzleTemp", s->nozzle);
    cJSON_AddNumberToObject(o, "nozzleTarget", s->nozzle_target);
    cJSON_AddNumberToObject(o, "bedTemp", s->bed);
    cJSON_AddNumberToObject(o, "bedTarget", s->bed_target);
    cJSON_AddNumberToObject(o, "chamberTemp", s->chamber);
    cJSON_AddNumberToObject(o, "partFanSpeed", s->part_fan);
    cJSON_AddNumberToObject(o, "auxFanSpeed", s->aux_fan);
    cJSON_AddNumberToObject(o, "chamberFanSpeed", s->chamber_fan);
    cJSON_AddStringToObject(o, "nozzleType", s->nozzle_type);
    cJSON_AddNumberToObject(o, "nozzleDiameter", s->nozzle_diameter);
    cJSON_AddNumberToObject(o, "wifiSignal", s->wifi_dbm);
    cJSON_AddNumberToObject(o, "printError", (double)s->print_error);
    cJSON_AddNumberToObject(o, "amsCount", s->ams_count);
    cJSON *tr = cJSON_AddArrayToObject(o, "trays");
    for (int i = 0; i < s->tray_count; i++) {
        const bs_tray_t *t = &s->trays[i];
        if (!t->present) continue;
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "slot", i);
        cJSON_AddStringToObject(j, "type", t->type);
        cJSON_AddNumberToObject(j, "color", (double)t->color);
        cJSON_AddNumberToObject(j, "remain", t->remain);
        if (t->humidity >= 0) cJSON_AddNumberToObject(j, "humidity", t->humidity);
        cJSON_AddNumberToObject(j, "nozzleTempMin", t->temp_min);
        cJSON_AddNumberToObject(j, "nozzleTempMax", t->temp_max);
        cJSON_AddItemToArray(tr, j);
    }
    char *js = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return js;
}

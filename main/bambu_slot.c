// NuVoxel Panel — setting a Bambu AMS slot's filament (see bambu_slot.h).
#include "bambu_slot.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool short_text(const cJSON *v, size_t max, bool may_be_empty)
{
    if (!cJSON_IsString(v)) return false;
    size_t n = strlen(v->valuestring);
    if (n > max || (!n && !may_be_empty)) return false;
    for (const char *p = v->valuestring; *p; p++)
        if (!isalnum((unsigned char)*p) && !strchr("-_+. ", *p)) return false;
    return true;
}

static bool int_in(const cJSON *v, int lo, int hi)
{
    return cJSON_IsNumber(v) && v->valuedouble == (double)v->valueint && v->valueint >= lo && v->valueint <= hi;
}

char *bambu_slot_request(const cJSON *cmd, const char *seq, char *err, size_t err_len)
{
#define FAIL(...) do { snprintf(err, err_len, __VA_ARGS__); return NULL; } while (0)
    const cJSON *c = cJSON_GetObjectItem(cmd, "command");
    if (!cJSON_IsString(c) || strcmp(c->valuestring, "ams_filament_setting")) FAIL("not a slot setting");
    const cJSON *ams = cJSON_GetObjectItem(cmd, "amsId"), *slot = cJSON_GetObjectItem(cmd, "slotId");
    // AMS units 0-3 and AMS HTs from 128; external holders are set on the printer.
    if (!int_in(ams, 0, 253) || (ams->valueint > 3 && ams->valueint < 128)) FAIL("amsId out of range");
    if (!int_in(slot, 0, 3)) FAIL("slotId out of range");
    const cJSON *idx = cJSON_GetObjectItem(cmd, "trayInfoIdx"), *set = cJSON_GetObjectItem(cmd, "settingId");
    const cJSON *col = cJSON_GetObjectItem(cmd, "trayColor"), *type = cJSON_GetObjectItem(cmd, "trayType");
    const cJSON *tmin = cJSON_GetObjectItem(cmd, "nozzleTempMin"), *tmax = cJSON_GetObjectItem(cmd, "nozzleTempMax");
    if (!short_text(idx, 16, false)) FAIL("trayInfoIdx");
    if (!short_text(set, 24, true)) FAIL("settingId");
    if (!short_text(type, 24, false)) FAIL("trayType");
    if (!cJSON_IsString(col) || strlen(col->valuestring) != 8) FAIL("trayColor");
    for (const char *p = col->valuestring; *p; p++) if (!isxdigit((unsigned char)*p)) FAIL("trayColor");
    if (!int_in(tmin, 0, 400) || !int_in(tmax, 0, 400) || tmin->valueint > tmax->valueint) FAIL("nozzle temperatures");

    cJSON *o = cJSON_CreateObject(), *p = cJSON_AddObjectToObject(o, "print");
    cJSON_AddStringToObject(p, "sequence_id", seq);
    cJSON_AddStringToObject(p, "command", "ams_filament_setting");
    cJSON_AddNumberToObject(p, "ams_id", ams->valueint);
    cJSON_AddNumberToObject(p, "slot_id", slot->valueint);
    cJSON_AddNumberToObject(p, "tray_id", slot->valueint);   // as Bambu Studio sends it for an AMS slot
    cJSON_AddStringToObject(p, "tray_info_idx", idx->valuestring);
    cJSON_AddStringToObject(p, "setting_id", set->valuestring);
    char color[9];
    for (int i = 0; i < 8; i++) color[i] = (char)toupper((unsigned char)col->valuestring[i]);
    color[8] = 0;
    cJSON_AddStringToObject(p, "tray_color", color);
    cJSON_AddNumberToObject(p, "nozzle_temp_min", tmin->valueint);
    cJSON_AddNumberToObject(p, "nozzle_temp_max", tmax->valueint);
    cJSON_AddStringToObject(p, "tray_type", type->valuestring);
    char *js = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!js) FAIL("out of memory");
    return js;
#undef FAIL
}

int bambu_slot_reply(const char *msg, size_t len, const char *seq, char *reason, size_t reason_len, long *err_code)
{
    // Most reports are status: skip the parse unless it names the command.
    if (!msg || !len || !seq) return 0;
    bool named = false;
    static const char needle[] = "ams_filament_setting";
    for (size_t i = 0; i + sizeof(needle) - 1 <= len && !named; i++) named = !memcmp(msg + i, needle, sizeof(needle) - 1);
    if (!named) return 0;
    cJSON *doc = cJSON_ParseWithLength(msg, len);
    const cJSON *p = cJSON_GetObjectItem(doc, "print");
    const cJSON *c = cJSON_GetObjectItem(p, "command"), *s = cJSON_GetObjectItem(p, "sequence_id");
    int r = 0;
    bool ours = cJSON_IsString(c) && !strcmp(c->valuestring, "ams_filament_setting") &&
                ((cJSON_IsString(s) && !strcmp(s->valuestring, seq)) || (cJSON_IsNumber(s) && atol(seq) == (long)s->valuedouble));
    if (ours) {
        const cJSON *res = cJSON_GetObjectItem(p, "result"), *why = cJSON_GetObjectItem(p, "reason");
        const cJSON *code = cJSON_GetObjectItem(p, "err_code");
        bool ok = cJSON_IsString(res) && (!strcasecmp(res->valuestring, "success") || !strcasecmp(res->valuestring, "ok"));
        // An answer that carries no result echoes the setting back: taken.
        if (!cJSON_IsString(res) && !cJSON_IsNumber(code)) ok = true;
        r = ok ? 1 : -1;
        if (reason && reason_len) snprintf(reason, reason_len, "%s", cJSON_IsString(why) ? why->valuestring : "");
        if (err_code) *err_code = cJSON_IsNumber(code) ? (long)code->valuedouble : 0;
    }
    cJSON_Delete(doc);
    return r;
}

char *bambu_slot_result(const char *request_id, const char *status, const char *reason, long err_code)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "requestId", request_id ? request_id : "");
    cJSON_AddStringToObject(o, "status", status);
    if (reason && reason[0]) cJSON_AddStringToObject(o, "reason", reason);
    if (err_code) cJSON_AddNumberToObject(o, "errCode", (double)err_code);
    char *js = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return js;
}

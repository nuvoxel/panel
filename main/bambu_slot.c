// NuVoxel Panel — setting a Bambu AMS slot's filament, and reading its tag again (see bambu_slot.h).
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

#define SET_CMD  "ams_filament_setting"
#define READ_CMD "ams_get_rfid"

static bool is_cmd(const cJSON *c, const char *name) { return cJSON_IsString(c) && !strcmp(c->valuestring, name); }

bool bambu_slot_is_reread(const cJSON *cmd, int *ams_id, int *slot_id)
{
    if (!is_cmd(cJSON_GetObjectItem(cmd, "command"), READ_CMD)) return false;
    const cJSON *a = cJSON_GetObjectItem(cmd, "amsId"), *t = cJSON_GetObjectItem(cmd, "slotId");
    *ams_id = cJSON_IsNumber(a) ? a->valueint : -1;
    *slot_id = cJSON_IsNumber(t) ? t->valueint : -1;
    return true;
}

char *bambu_slot_request(const cJSON *cmd, const char *seq, char *err, size_t err_len)
{
#define FAIL(...) do { snprintf(err, err_len, __VA_ARGS__); return NULL; } while (0)
    const cJSON *c = cJSON_GetObjectItem(cmd, "command");
    bool reread = is_cmd(c, READ_CMD);
    if (!reread && !is_cmd(c, SET_CMD)) FAIL("not a slot setting");
    const cJSON *ams = cJSON_GetObjectItem(cmd, "amsId"), *slot = cJSON_GetObjectItem(cmd, "slotId");
    // AMS units 0-3 and AMS HTs from 128; external holders are set on the printer.
    // An A2L's built-in one (16-31) can be read again.
    bool builtin = reread && cJSON_IsNumber(ams) && ams->valueint >= 16 && ams->valueint < 32;
    if (!int_in(ams, 0, 253) || (ams->valueint > 3 && ams->valueint < 128 && !builtin)) FAIL("amsId out of range");
    if (!int_in(slot, 0, 3)) FAIL("slotId out of range");
    if (reread) {
        cJSON *o = cJSON_CreateObject(), *p = cJSON_AddObjectToObject(o, "print");
        cJSON_AddStringToObject(p, "sequence_id", seq);
        cJSON_AddStringToObject(p, "command", READ_CMD);
        cJSON_AddNumberToObject(p, "ams_id", ams->valueint);
        cJSON_AddNumberToObject(p, "slot_id", slot->valueint);
        cJSON_AddNumberToObject(p, "mode", 0);   // as Bambu Studio sends it for an AMS slot
        char *js = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        if (!js) FAIL("out of memory");
        return js;
    }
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
    cJSON_AddStringToObject(p, "command", SET_CMD);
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
    for (size_t i = 0; i < len && !named; i++) {
        if (msg[i] != 'a') continue;
        size_t left = len - i;
        named = (left >= sizeof(SET_CMD) - 1 && !memcmp(msg + i, SET_CMD, sizeof(SET_CMD) - 1)) ||
                (left >= sizeof(READ_CMD) - 1 && !memcmp(msg + i, READ_CMD, sizeof(READ_CMD) - 1));
    }
    if (!named) return 0;
    cJSON *doc = cJSON_ParseWithLength(msg, len);
    const cJSON *p = cJSON_GetObjectItem(doc, "print");
    const cJSON *c = cJSON_GetObjectItem(p, "command"), *s = cJSON_GetObjectItem(p, "sequence_id");
    int r = 0;
    bool ours = (is_cmd(c, SET_CMD) || is_cmd(c, READ_CMD)) &&
                ((cJSON_IsString(s) && !strcmp(s->valuestring, seq)) || (cJSON_IsNumber(s) && atol(seq) == (long)s->valuedouble));
    if (ours) {
        const cJSON *res = cJSON_GetObjectItem(p, "result"), *why = cJSON_GetObjectItem(p, "reason");
        const cJSON *code = cJSON_GetObjectItem(p, "err_code");
        bool ok = cJSON_IsString(res) && (!strcasecmp(res->valuestring, "success") || !strcasecmp(res->valuestring, "ok"));
        // An answer that carries no result echoes the command back: taken.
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

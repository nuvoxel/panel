// NuVoxel Panel — FlashForge answers (see flashforge_status.h).
#include "flashforge_status.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"

// An answer is about 2 KB, three levels deep, with under 100 values. cJSON goes a
// thousand levels down, which the gateway's stack does not have, and spends some 50 bytes
// on every value, so an answer beyond these is not parsed at all.
#define MAX_DEPTH   8
#define MAX_VALUES  300
#define MAX_ITEMS   16      // nozzles, or slots of a material station
#define MAX_TEXT    64
#define MAX_NAME    200     // a file's name; nuvoxel.com keeps as much

static const char *const KEPT[] = {
    "status", "errorCode", "model", "pid", "firmwareVersion", "measure",
    "printFileName", "printProgress", "printLayer", "targetPrintLayer", "printDuration", "estimatedTime",
    "nozzleCnt", "nozzleModel", "rightTemp", "rightTargetTemp", "leftTemp", "leftTargetTemp",
    "platTemp", "platTargetTemp", "chamberTemp", "chamberTargetTemp",
    "coolingFanSpeed", "chamberFanSpeed", "printSpeedAdjust", "zAxisCompensation",
    "rightFilamentType", "leftFilamentType", "hasMatlStation", "doorStatus", "lightStatus", NULL,
};
static const char *const KEPT_LISTS[] = { "nozzleTemps", "nozzleTargetTemps", NULL };
static const char *const KEPT_STATION[] = { "slotCnt", "currentSlot", "currentLoadSlot", "stateAction", "stateStep", NULL };
static const char *const KEPT_SLOT[] = { "slotId", "hasFilament", "materialName", "materialColor", NULL };

bool ff_request(const char *serial, const char *check_code, char *out, size_t cap)
{
    cJSON *o = cJSON_CreateObject();
    bool ok = o && cJSON_AddStringToObject(o, "serialNumber", serial) && cJSON_AddStringToObject(o, "checkCode", check_code) &&
              cap <= 0x7fffffff && cJSON_PrintPreallocated(o, out, (int)cap, false);
    cJSON_Delete(o);
    return ok;
}

// Whether the text is small enough to parse, brackets inside strings not counted.
static bool parseable(const char *s, size_t n)
{
    int depth = 0, values = 1;
    bool str = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (str) {
            if (c == '\\') i++;
            else if (c == '"') str = false;
        } else if (c == '"') str = true;
        else if (c == '{' || c == '[') { if (++depth > MAX_DEPTH || ++values > MAX_VALUES) return false; }
        else if (c == '}' || c == ']') depth--;
        else if (c == ',' && ++values > MAX_VALUES) return false;
    }
    return true;
}

// Cut in place, and not inside a character.
static void cut(char *s, size_t max)
{
    if (strlen(s) <= max) return;
    while (max > 0 && ((unsigned char)s[max] & 0xC0) == 0x80) max--;
    s[max] = 0;
}

static bool scalar(const cJSON *v)
{
    return cJSON_IsString(v) || cJSON_IsBool(v) || (cJSON_IsNumber(v) && isfinite(v->valuedouble));
}

// Move the named plain values across. One of another type is left behind: it costs the
// field, not the report.
static void take(cJSON *from, cJSON *to, const char *const *keys)
{
    for (; *keys; keys++) {
        if (!scalar(cJSON_GetObjectItemCaseSensitive(from, *keys))) continue;
        cJSON *v = cJSON_DetachItemFromObjectCaseSensitive(from, *keys);
        if (cJSON_IsString(v)) cut(v->valuestring, !strcmp(*keys, "printFileName") ? MAX_NAME : MAX_TEXT);
        if (!cJSON_AddItemToObject(to, *keys, v)) cJSON_Delete(v);
    }
}

static void take_lists(cJSON *from, cJSON *to)
{
    for (const char *const *k = KEPT_LISTS; *k; k++) {
        const cJSON *l = cJSON_GetObjectItemCaseSensitive(from, *k), *v;
        bool ok = cJSON_IsArray(l) && cJSON_GetArraySize(l) <= MAX_ITEMS;
        cJSON_ArrayForEach(v, l) {
            if (!scalar(v)) ok = false;
            else if (cJSON_IsString(v)) cut(v->valuestring, MAX_TEXT);
        }
        if (!ok) continue;
        cJSON *d = cJSON_DetachItemFromObjectCaseSensitive(from, *k);
        if (!cJSON_AddItemToObject(to, *k, d)) cJSON_Delete(d);
    }
}

static void take_station(cJSON *from, cJSON *to)
{
    cJSON *st = cJSON_GetObjectItemCaseSensitive(from, "matlStationInfo"), *slot;
    if (!cJSON_IsObject(st)) return;
    cJSON *out = cJSON_AddObjectToObject(to, "matlStationInfo");
    if (!out) return;
    take(st, out, KEPT_STATION);
    cJSON *list = cJSON_AddArrayToObject(out, "slotInfos");
    int n = 0;
    cJSON_ArrayForEach(slot, cJSON_GetObjectItemCaseSensitive(st, "slotInfos")) {
        if (n == MAX_ITEMS) break;
        if (!cJSON_IsObject(slot)) continue;
        cJSON *s = cJSON_CreateObject();
        if (!s) break;
        take(slot, s, KEPT_SLOT);
        if (!cJSON_AddItemToArray(list, s)) { cJSON_Delete(s); break; }
        n++;
    }
}

// The printer's code: a number, one written as a (padded) string, or a boolean.
static bool code_of(const cJSON *o, int *code)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "code");
    if (!v) v = cJSON_GetObjectItemCaseSensitive(o, "err");
    if (cJSON_IsNumber(v) && isfinite(v->valuedouble)) { *code = v->valueint; return true; }
    if (cJSON_IsBool(v)) { *code = cJSON_IsTrue(v); return true; }
    if (!cJSON_IsString(v)) return false;
    char *end;
    long n = strtol(v->valuestring, &end, 10);
    if (end == v->valuestring || n < -100000 || n > 100000) return false;
    while (*end == ' ') end++;
    if (*end) return false;
    *code = (int)n;
    return true;
}

ff_answer_t ff_status_json(const char *body, size_t len, const char *check_code, char *out, size_t cap)
{
    if (!parseable(body, len)) return FF_UNREADABLE;
    cJSON *o = cJSON_ParseWithLength(body, len);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return FF_UNREADABLE; }
    int code = 0;
    bool coded = code_of(o, &code), refused = coded && code != 0;
    // Some firmware gives the fields without the "detail" around them.
    cJSON *d = cJSON_GetObjectItemCaseSensitive(o, "detail");
    if (!cJSON_IsObject(d)) d = o;
    const cJSON *word = cJSON_GetObjectItemCaseSensitive(d, "status");
    if (!refused && (!cJSON_IsString(word) || !word->valuestring[0])) { cJSON_Delete(o); return FF_UNREADABLE; }

    cJSON *r = cJSON_CreateObject(), *f = cJSON_AddObjectToObject(r, "flashforge");
    if (coded) cJSON_AddNumberToObject(f, "code", code);
    // nuvoxel.com tells a wrong serial number from a wrong check code by the message.
    cJSON *msg = cJSON_GetObjectItemCaseSensitive(o, "message");
    if (cJSON_IsString(msg) && !(check_code && check_code[0] && strstr(msg->valuestring, check_code))) {
        cut(msg->valuestring, MAX_TEXT);
        cJSON_AddStringToObject(f, "message", msg->valuestring);
    }
    bool ok = f != NULL;
    if (!refused) {
        cJSON *k = cJSON_AddObjectToObject(f, "detail");
        if (k) {
            take(d, k, KEPT);
            take_lists(d, k);
            take_station(d, k);
        }
        // Without its status word it is no status: out of memory on the way.
        ok = ok && cJSON_GetObjectItemCaseSensitive(k, "status");
    }
    cJSON_Delete(o);
    ok = ok && cap <= 0x7fffffff && cJSON_PrintPreallocated(r, out, (int)cap, false);
    cJSON_Delete(r);
    return !ok ? FF_UNREADABLE : refused ? FF_REFUSED : FF_STATUS;
}

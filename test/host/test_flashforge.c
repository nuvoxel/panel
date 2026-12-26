// Host checks of flashforge_status.c, and of what machine_view.c shows of it. The two
// answers in data/flashforge are the ones nuvoxel.com's flashforge plugin is tested with
// (published examples with made-up names and codes, not captured here); the other states
// are those with fields changed.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "flashforge_status.h"
#include "machine_view.h"

#define CODE "check-me"
static char out[6144];

static cJSON *load(const char *dir, const char *name)
{
    char path[512], *b = calloc(1, 16384);
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    assert(f && b);
    assert(fread(b, 1, 16383, f) > 0);
    fclose(f);
    cJSON *o = cJSON_Parse(b), *a = cJSON_DetachItemFromObject(o, "answer");
    assert(a);
    cJSON_Delete(o);
    free(b);
    return a;
}

// The answer with `patch`'s fields put over its detail (null removes one), through the parser.
static ff_answer_t with(const cJSON *answer, const char *patch, mv_status_t *s)
{
    cJSON *a = cJSON_Duplicate(answer, true), *d = cJSON_GetObjectItem(a, "detail"), *p = cJSON_Parse(patch), *v;
    assert(p);
    while ((v = p->child)) {
        char k[40];
        snprintf(k, sizeof(k), "%s", v->string);
        cJSON_DetachItemViaPointer(p, v);
        cJSON_DeleteItemFromObjectCaseSensitive(d, k);
        if (cJSON_IsNull(v)) cJSON_Delete(v); else cJSON_AddItemToObject(d, k, v);
    }
    char *t = cJSON_PrintUnformatted(a);
    ff_answer_t r = ff_status_json(t, strlen(t), CODE, out, sizeof(out));
    if (r != FF_UNREADABLE) assert(mv_parse("flashforge", out, s));
    free(t); cJSON_Delete(p); cJSON_Delete(a);
    return r;
}
static ff_answer_t text(const char *t) { return ff_status_json(t, strlen(t), CODE, out, sizeof(out)); }

int main(int argc, char **argv)
{
    assert(argc == 2);
    cJSON *m5 = load(argv[1], "detail-5m.json"), *c5 = load(argv[1], "detail-creator-5-pro.json");
    mv_status_t s;

    // The request, with its strings escaped.
    char req[512], tiny[16];
    assert(ff_request("SN1", "a\"b", req, sizeof(req)) && !strcmp(req, "{\"serialNumber\":\"SN1\",\"checkCode\":\"a\\\"b\"}"));
    assert(!ff_request("SN1", "abc", tiny, sizeof(tiny)));

    // Printing.
    assert(with(m5, "{}", &s) == FF_STATUS);
    assert(strstr(out, "{\"flashforge\":{\"code\":0,\"message\":\"Success\",\"detail\":{\"status\":\"printing\"") == out);
    assert(strstr(out, "\"printProgress\":0.45") && strstr(out, "\"estimatedTime\":3600") && strstr(out, "\"rightFilamentType\":\"PLA\""));
    assert(s.state == MV_RUNNING && s.percent == 45 && s.layer == 50 && s.layers == 100 && s.left_min == 60);
    assert(!strcmp(s.job, "Benchy.gcode") && s.nozzle == 209 && s.nozzle_target == 210 && s.bed == 58 && s.bed_target == 60);
    // What stays on the device.
    static const char *const never[] = { "RegisterCode", "FAKE-", "ipAddr", "macAddr", "192.0.2", "00:00:5E", "Url", "http:", "CustomPrinterName", "Office" };
    for (size_t i = 0; i < sizeof(never) / sizeof(*never); i++) assert(!strstr(out, never[i]));

    // Idle, on a tool changer with a material station.
    assert(with(c5, "{}", &s) == FF_STATUS);
    for (size_t i = 0; i < sizeof(never) / sizeof(*never); i++) assert(!strstr(out, never[i]));
    assert(strstr(out, "\"nozzleTemps\":[28,29,29,29]"));
    assert(strstr(out, "{\"slotId\":2,\"hasFilament\":true,\"materialName\":\"ABS\",\"materialColor\":\"#8C8C89\"}"));
    assert(s.state == MV_IDLE && s.nozzle == 28 && s.percent == -1 && !s.job[0]);
    assert(with(c5, "{\"status\":\"printing\",\"nozzleTargetTemps\":[0,0,250,0],\"nozzleTemps\":[28,29,248,29],\"printDuration\":60,"
                    "\"estimatedTime\":60,\"printLayer\":3,\"targetPrintLayer\":90,\"printProgress\":0.03,\"printFileName\":\"x\"}", &s) == FF_STATUS);
    assert(s.state == MV_RUNNING && s.nozzle == 248 && s.nozzle_target == 250 && s.left_min == -1 && s.layer == 3);

    // Warming up, paused, finished, canceled, an error, a runout, a word nobody knows.
    assert(with(m5, "{\"printDuration\":0,\"printLayer\":0,\"printProgress\":0}", &s) == FF_STATUS && s.state == MV_BUSY && s.percent == -1);
    assert(with(m5, "{\"status\":\"pause\"}", &s) == FF_STATUS && s.state == MV_PAUSED && s.percent == 45 && s.left_min == -1);
    assert(with(m5, "{\"status\":\"completed\",\"printProgress\":1,\"printLayer\":100}", &s) == FF_STATUS && s.state == MV_DONE && s.percent == 100);
    assert(with(m5, "{\"status\":\"cancel\"}", &s) == FF_STATUS && s.state == MV_IDLE);
    assert(with(m5, "{\"status\":\"error\",\"errorCode\":\"E0088\"}", &s) == FF_STATUS && s.state == MV_ERROR && !strcmp(s.message, "Error E0088"));
    assert(strstr(out, "\"errorCode\":\"E0088\""));
    assert(with(m5, "{\"status\":\"pause\",\"errorCode\":\"E0088\"}", &s) == FF_STATUS && s.state == MV_ERROR);
    assert(with(m5, "{\"status\":\"ready\",\"errorCode\":\"E0000\"}", &s) == FF_STATUS && s.state == MV_IDLE && !s.message[0]);
    assert(with(m5, "{\"status\":\"dancing\"}", &s) == FF_STATUS && s.state == MV_BUSY);

    // Refusals: the code and the printer's words go up, and nothing beside them.
    assert(text("{\"code\":1,\"message\":\"Access code is different\"}") == FF_REFUSED);
    assert(!strcmp(out, "{\"flashforge\":{\"code\":1,\"message\":\"Access code is different\"}}"));
    assert(mv_parse("flashforge", out, &s) && s.state == MV_OFFLINE && strstr(s.message, "check code"));
    assert(text("{\"code\":\" 1 \",\"message\":\"SN is different\",\"detail\":{\"ipAddr\":\"192.0.2.1\"}}") == FF_REFUSED);
    assert(!strcmp(out, "{\"flashforge\":{\"code\":1,\"message\":\"SN is different\"}}"));
    assert(mv_parse("flashforge", out, &s) && strstr(s.message, "serial number"));
    assert(text("{\"err\":-2,\"message\":\"Lan mode error\"}") == FF_REFUSED && strstr(out, "\"code\":-2"));
    assert(mv_parse("flashforge", out, &s) && strstr(s.message, "LAN-only"));
    assert(text("{\"code\":true}") == FF_REFUSED && !strcmp(out, "{\"flashforge\":{\"code\":1}}"));
    // A message that repeats the check code does not carry it out.
    assert(text("{\"code\":1,\"message\":\"wrong: " CODE "\"}") == FF_REFUSED && !strstr(out, CODE));

    // Fields with no "detail" around them.
    assert(text("{\"status\":\"ready\",\"platTemp\":\" 27 \",\"macAddr\":\"x\"}") == FF_STATUS);
    assert(!strcmp(out, "{\"flashforge\":{\"detail\":{\"status\":\"ready\",\"platTemp\":\" 27 \"}}}"));
    assert(mv_parse("flashforge", out, &s) && s.bed == 27);

    // Wrong types cost the field, not the report.
    assert(with(m5, "{\"printLayer\":{\"a\":1},\"platTemp\":[1],\"printFileName\":7,\"nozzleTemps\":[[1]],\"nozzleTargetTemps\":\"x\","
                    "\"matlStationInfo\":{\"slotCnt\":[],\"slotInfos\":[1,null,{\"slotId\":{},\"materialName\":\"PLA\"}]}}", &s) == FF_STATUS);
    assert(!strstr(out, "printLayer") && !strstr(out, "platTemp") && !strstr(out, "nozzleT"));
    assert(strstr(out, "\"matlStationInfo\":{\"slotInfos\":[{\"materialName\":\"PLA\"}]}"));
    assert(s.state == MV_RUNNING && s.bed == MV_NO_TEMP && !s.job[0]);
    assert(with(m5, "{\"matlStationInfo\":\"none\"}", &s) == FF_STATUS && !strstr(out, "matl"));
    // The rubbish a job starts with, and no chamber sensor.
    assert(with(m5, "{\"printProgress\":1e30,\"printLayer\":-5,\"rightTemp\":1e30,\"platTemp\":-108}", &s) == FF_STATUS);
    assert(s.state == MV_RUNNING && s.percent == -1 && s.layers == 0 && s.nozzle == MV_NO_TEMP && s.bed == MV_NO_TEMP);

    // Not a status.
    static const char *const bad[] = { "", "null", "[]", "nope", "<html>404</html>", "{}", "{\"code\":0,\"message\":\"Success\"}",
        "{\"code\":0,\"detail\":[]}", "{\"code\":0,\"detail\":{\"status\":3}}", "{\"code\":0,\"detail\":{\"status\":\"\"}}" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) assert(text(bad[i]) == FF_UNREADABLE);

    // Truncated anywhere, in a buffer with nothing after it: never a status, never overrun.
    char *whole = cJSON_PrintUnformatted(c5);
    size_t n = strlen(whole);
    for (size_t i = 0; i < n; i++) {
        char *part = malloc(i ? i : 1);
        memcpy(part, whole, i);
        assert(ff_status_json(part, i, CODE, out, sizeof(out)) == FF_UNREADABLE);
        free(part);
    }
    // Written over the answer it came from, as the gateway does; and with no room.
    char *same = malloc(6144);
    memcpy(same, whole, n);
    assert(ff_status_json(same, n, CODE, same, 6144) == FF_STATUS && strstr(same, "Creator 5 Pro") && strlen(same) < n);
    assert(ff_status_json(whole, n, CODE, same, 200) == FF_UNREADABLE);
    free(same); free(whole);

    // Oversized: too deep, too many values, names too long (cut between characters).
    char *big = malloc(20000);
    strcpy(big, "{\"status\":\"ready\",\"x\":");
    n = strlen(big);
    memset(big + n, '[', 5000); memset(big + n + 5000, ']', 5000); strcpy(big + n + 10000, "}");
    assert(text(big) == FF_UNREADABLE);
    for (size_t i = 0; i < 3000; i++) memcpy(big + n + 1 + 2 * i, "1,", 2);
    strcpy(big + n + 6000, "1]}");
    assert(text(big) == FF_UNREADABLE);
    strcpy(big, "{\"status\":\"printing\",\"printFileName\":\"[[[[[[[[[[,,");
    for (int i = 0; i < 400; i++) strcat(big, "\xE2\x82\xAC");
    strcat(big, "\"}");
    assert(text(big) == FF_STATUS);
    cJSON *o = cJSON_Parse(out);
    const char *name = cJSON_GetObjectItem(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "flashforge"), "detail"), "printFileName")->valuestring;
    assert(strlen(name) == 198 && (strlen(name) - 12) % 3 == 0);
    cJSON_Delete(o); free(big);
    cJSON_Delete(m5); cJSON_Delete(c5);
    puts("flashforge all ok");
    return 0;
}

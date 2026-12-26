// NuVoxel Panel — the machines this device reports for. See machine_view.h.
#include "machine_view.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"

static void put(char *out, size_t cap, const cJSON *v)
{
    if (!cJSON_IsString(v) || !v->valuestring) return;
    snprintf(out, cap, "%s", v->valuestring);
    // A cut in the middle of a character would show as a box: drop the piece.
    size_t n = strlen(out);
    if (n + 1 < cap) return;
    size_t i = n;
    while (i > 0 && ((unsigned char)out[i - 1] & 0xC0) == 0x80) i--;
    if (i > 0 && ((unsigned char)out[i - 1] & 0x80)) {
        unsigned char c = (unsigned char)out[i - 1];
        size_t want = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        if (n - (i - 1) < want) out[i - 1] = 0;
    }
}

static const cJSON *at(const cJSON *o, const char *k) { return cJSON_GetObjectItemCaseSensitive(o, k); }
static double num(const cJSON *o, const char *k, double def)
{
    const cJSON *v = at(o, k);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}
static int pct(double v) { return v < 0 ? -1 : v > 100 ? 100 : (int)(v + 0.5); }

typedef struct { const char *word; mv_state_t s; } word_t;
static mv_state_t word(const cJSON *v, const word_t *w, mv_state_t other)
{
    if (!cJSON_IsString(v) || !v->valuestring[0]) return MV_OFFLINE;
    for (; w->word; w++) if (!strcasecmp(v->valuestring, w->word)) return w->s;
    return other;
}

static void bambu(const cJSON *o, mv_status_t *s)
{
    static const word_t w[] = {
        {"IDLE", MV_IDLE}, {"PREPARE", MV_BUSY}, {"SLICING", MV_BUSY}, {"INIT", MV_BUSY}, {"RUNNING", MV_RUNNING},
        {"PAUSE", MV_PAUSED}, {"FINISH", MV_DONE}, {"FAILED", MV_ERROR}, {0},
    };
    s->state = word(at(o, "gcodeState"), w, MV_IDLE);
    if (s->state == MV_OFFLINE) return;
    s->nozzle = num(o, "nozzleTemp", MV_NO_TEMP); s->nozzle_target = num(o, "nozzleTarget", MV_NO_TEMP);
    s->bed = num(o, "bedTemp", MV_NO_TEMP);       s->bed_target = num(o, "bedTarget", MV_NO_TEMP);
    if (s->state == MV_IDLE) return;
    put(s->job, sizeof(s->job), at(o, "subtaskName"));
    s->percent = pct(num(o, "printPercent", -1));
    if (s->state == MV_RUNNING || s->state == MV_PAUSED) s->left_min = (int)num(o, "remainingTime", -1);
    s->layer = (int)num(o, "currentLayer", 0);
    s->layers = (int)num(o, "totalLayers", 0);
}

static void prusa(const cJSON *o, mv_status_t *s)
{
    static const word_t w[] = {
        {"IDLE", MV_IDLE}, {"READY", MV_IDLE}, {"BUSY", MV_BUSY}, {"PRINTING", MV_RUNNING}, {"PAUSED", MV_PAUSED},
        {"FINISHED", MV_DONE}, {"STOPPED", MV_IDLE}, {"ERROR", MV_ERROR}, {"ATTENTION", MV_ERROR}, {0},
    };
    const cJSON *p = at(o, "printer"), *j = at(o, "job");
    s->state = word(at(p, "state"), w, MV_IDLE);
    if (s->state == MV_OFFLINE) return;
    s->nozzle = num(p, "temp_nozzle", MV_NO_TEMP); s->nozzle_target = num(p, "target_nozzle", MV_NO_TEMP);
    s->bed = num(p, "temp_bed", MV_NO_TEMP);       s->bed_target = num(p, "target_bed", MV_NO_TEMP);
    if (!cJSON_IsObject(j)) return;
    put(s->job, sizeof(s->job), at(j, "name"));
    s->percent = pct(num(j, "progress", -1));
    double left = num(j, "time_remaining", -1);
    if (left >= 0 && (s->state == MV_RUNNING || s->state == MV_PAUSED)) s->left_min = (int)((left + 59) / 60);
}

// A laser (ruida) and a label printer (zebra) report in our own words.
static void ours(const cJSON *o, mv_status_t *s)
{
    static const word_t w[] = {
        {"idle", MV_IDLE}, {"run", MV_RUNNING}, {"printing", MV_RUNNING}, {"pause", MV_PAUSED}, {"paused", MV_PAUSED},
        {"error", MV_ERROR}, {"offline", MV_OFFLINE}, {0},
    };
    s->state = word(at(o, "state"), w, MV_IDLE);
    const cJSON *j = at(o, "job");
    put(s->job, sizeof(s->job), at(j, "name"));
    s->percent = pct(num(j, "progress", -1));
}

// Elegoo's numbers, as nuvoxel.com's sdcp plugin reads them.
static void sdcp(const cJSON *o, mv_status_t *s)
{
    const cJSON *st = at(o, "sdcp");
    if (!cJSON_IsObject(st)) { s->state = MV_OFFLINE; return; }
    const cJSON *info = at(st, "PrintInfo"), *cur = at(st, "CurrentStatus"), *v;
    bool fdm = at(st, "TempOfNozzle") || at(st, "TempOfHotbed"), printing = false, busy = false;
    if (cJSON_IsNumber(cur)) { printing = cur->valueint == 1; busy = cur->valueint >= 2 && cur->valueint <= 4; }
    cJSON_ArrayForEach(v, cur) {
        if (cJSON_IsNumber(v) && v->valueint == 1) printing = true;
        if (cJSON_IsNumber(v) && v->valueint >= 2 && v->valueint <= 4) busy = true;
    }
    int p = (int)num(info, "Status", -1);
    bool paused = p == 5 || (fdm ? p == 10 : p == 6);
    s->state = printing ? (paused ? MV_PAUSED : MV_RUNNING) : busy ? MV_BUSY : !fdm && p == 9 ? MV_DONE : MV_IDLE;
    if (fdm) {
        s->nozzle = num(st, "TempOfNozzle", MV_NO_TEMP); s->nozzle_target = num(st, "TempTargetNozzle", MV_NO_TEMP);
        s->bed = num(st, "TempOfHotbed", MV_NO_TEMP);    s->bed_target = num(st, "TempTargetHotbed", MV_NO_TEMP);
    }
    if (s->state == MV_IDLE || s->state == MV_BUSY) return;
    put(s->job, sizeof(s->job), at(info, "Filename"));
    s->layer = (int)num(info, "CurrentLayer", 0);
    s->layers = (int)num(info, "TotalLayer", 0);
    double own = num(info, "Progress", -1), t = num(info, "CurrentTicks", -1), all = num(info, "TotalTicks", -1);
    s->percent = s->state == MV_DONE ? 100 : own >= 0 ? pct(own) : s->layers > 0 ? pct(100.0 * s->layer / s->layers) : -1;
    // Resin printers count in milliseconds, the Centauri Carbon in seconds.
    if (s->state != MV_DONE && all > 0 && t >= 0 && t <= all) s->left_min = (int)((all - t) / (fdm ? 60 : 60000) + 0.5);
}

// A number, or one written as a string, as some FlashForge firmware sends them.
static double ff_num(const cJSON *v, double def)
{
    if (cJSON_IsNumber(v)) return v->valuedouble;
    if (!cJSON_IsString(v)) return def;
    char *end;
    double n = strtod(v->valuestring, &end);
    while (*end == ' ') end++;
    return end == v->valuestring || *end || !(n > -1e9 && n < 1e9) ? def : n;
}
static float ff_temp(const cJSON *v)
{
    double n = ff_num(v, MV_NO_TEMP);
    return n > -50 && n < 600 ? (float)n : MV_NO_TEMP;   // -108: no sensor
}

// FlashForge's words and numbers, as nuvoxel.com's flashforge plugin reads them.
static void flashforge(const cJSON *o, mv_status_t *s)
{
    static const word_t w[] = {
        {"ready", MV_IDLE}, {"cancel", MV_IDLE}, {"printing", MV_RUNNING}, {"pause", MV_PAUSED}, {"paused", MV_PAUSED},
        {"pausing", MV_PAUSED}, {"completed", MV_DONE}, {"error", MV_ERROR}, {0},
    };
    const cJSON *f = at(o, "flashforge"), *d = at(f, "detail");
    s->state = MV_OFFLINE;
    int code = (int)num(f, "code", 0);
    if (code) {
        const cJSON *m = at(f, "message");
        const char *said = cJSON_IsString(m) ? m->valuestring : "";
        snprintf(s->message, sizeof(s->message), "%s",
                 code == -2 ? "LAN-only mode is off on the printer"
                 : code != 1 ? "The printer answered with an error"
                 : strstr(said, "ccess code") ? "The printer refused the check code"
                 : strstr(said, "SN") ? "The printer refused the serial number"
                 : "The printer refused the serial number or check code");
        return;
    }
    s->state = word(at(d, "status"), w, MV_BUSY);
    if (s->state == MV_OFFLINE) return;
    const cJSON *t = at(d, "nozzleTemps"), *g = at(d, "nozzleTargetTemps");
    if (cJSON_GetArraySize(t) > 0) {
        // A tool changer: the nozzle that is being heated the most.
        int hot = 0;
        for (int i = 1; i < cJSON_GetArraySize(t); i++)
            if (ff_num(cJSON_GetArrayItem(g, i), 0) > ff_num(cJSON_GetArrayItem(g, hot), 0)) hot = i;
        s->nozzle = ff_temp(cJSON_GetArrayItem(t, hot)); s->nozzle_target = ff_temp(cJSON_GetArrayItem(g, hot));
    } else {
        s->nozzle = ff_temp(at(d, "rightTemp"));   s->nozzle_target = ff_temp(at(d, "rightTargetTemp"));
    }
    s->bed = ff_temp(at(d, "platTemp"));           s->bed_target = ff_temp(at(d, "platTargetTemp"));
    // A clog or a runout pauses the job, with only the code to say why.
    const cJSON *err = at(d, "errorCode");
    const char *e = cJSON_IsString(err) ? err->valuestring : "";
    if (e[strspn(e, "E0 ")] && (s->state == MV_IDLE || s->state == MV_PAUSED || s->state == MV_ERROR)) {
        s->state = MV_ERROR;
        snprintf(s->message, sizeof(s->message), "Error %.20s", e);
    }
    if (s->state == MV_IDLE) return;
    put(s->job, sizeof(s->job), at(d, "printFileName"));
    if (s->state == MV_BUSY) return;
    double done = ff_num(at(d, "printProgress"), -1), layer = ff_num(at(d, "printLayer"), 0);
    double layers = ff_num(at(d, "targetPrintLayer"), 0), left = ff_num(at(d, "estimatedTime"), 0);
    // "printing" with nothing done yet is the warm-up.
    if (s->state == MV_RUNNING && ff_num(at(d, "printDuration"), -1) == 0 && layer == 0) { s->state = MV_BUSY; return; }
    // As a job starts a Creator 5 Pro sends rubbish for these: one that is impossible
    // discredits the rest.
    if (done > 1 || layer < 0 || layer > 100000 || layers < 0 || layers > 100000 || left < 0 || left > 30 * 86400.0) return;
    if (done >= 0) s->percent = pct(done * 100);
    // For its first seconds a job says it is on its last layer.
    if (layers >= 1 && !(layer >= layers && done < 0.5)) { s->layers = (int)layers; s->layer = (int)(layer < layers ? layer : layers); }
    // Not the time left on a tool changer.
    if (s->state == MV_RUNNING && !t && left > 0) s->left_min = (int)((left + 59) / 60);
}

bool mv_parse(const char *proto, const char *json, mv_status_t *s)
{
    memset(s, 0, sizeof(*s));
    s->percent = s->left_min = -1;
    s->nozzle = s->nozzle_target = s->bed = s->bed_target = MV_NO_TEMP;
    cJSON *o = cJSON_Parse(json);
    if (!cJSON_IsObject(o)) { cJSON_Delete(o); return false; }
    if (!strcmp(proto, "bambu")) bambu(o, s);
    else if (!strcmp(proto, "prusalink")) prusa(o, s);
    else if (!strcmp(proto, "sdcp")) sdcp(o, s);
    else if (!strcmp(proto, "flashforge")) flashforge(o, s);
    else ours(o, s);
    put(s->message, sizeof(s->message), at(o, "message"));
    cJSON_Delete(o);
    return true;
}

const char *mv_state_text(const char *proto, mv_state_t s)
{
    switch (s) {
    case MV_OFFLINE: return "Offline";
    case MV_IDLE:    return "Idle";
    case MV_BUSY:    return "Preparing";
    case MV_RUNNING: return !strcmp(proto, "ruida") ? "Running" : "Printing";
    case MV_PAUSED:  return "Paused";
    case MV_DONE:    return "Finished";
    case MV_ERROR:   return "Needs attention";
    default:         return "Connecting";
    }
}

#if defined(ESP_PLATFORM)
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

static mv_machine_t s_m[MV_MAX];
static int64_t      s_at[MV_MAX];      // when each was last read
static int          s_n;
static uint32_t     s_version = 1;
static StaticSemaphore_t s_mx_mem;
static SemaphoreHandle_t s_mx;

__attribute__((constructor)) static void init(void) { s_mx = xSemaphoreCreateMutexStatic(&s_mx_mem); }
static void lock(void)   { xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }

static int find(const char *id)
{
    for (int i = 0; i < s_n; i++) if (!strcmp(s_m[i].id, id)) return i;
    return -1;
}

static const char *kind(const char *p)
{
    return !strcmp(p, "bambu") ? "Bambu Lab printer" : !strcmp(p, "prusalink") ? "Prusa printer"
         : !strcmp(p, "sdcp") ? "Elegoo printer" : !strcmp(p, "flashforge") ? "FlashForge printer" : !strcmp(p, "ruida") ? "Laser"
         : !strcmp(p, "zebra") ? "Label printer" : "Machine";
}

void mv_set(const char *id, const char *proto, const char *name)
{
    lock();
    int i = find(id);
    if (i < 0 && s_n < MV_MAX) {
        i = s_n++;
        memset(&s_m[i], 0, sizeof(s_m[i]));
        s_at[i] = 0;
        strlcpy(s_m[i].id, id, sizeof(s_m[i].id));
    }
    if (i >= 0) {
        if (strcmp(s_m[i].proto, proto)) {
            strlcpy(s_m[i].proto, proto, sizeof(s_m[i].proto));
            memset(&s_m[i].st, 0, sizeof(s_m[i].st));
            s_m[i].st.percent = s_m[i].st.left_min = -1;
            s_m[i].st.nozzle = s_m[i].st.nozzle_target = s_m[i].st.bed = s_m[i].st.bed_target = MV_NO_TEMP;
        }
        strlcpy(s_m[i].name, name && name[0] ? name : kind(proto), sizeof(s_m[i].name));
        s_version++;
    }
    unlock();
}

void mv_remove(const char *id)
{
    lock();
    int i = find(id);
    if (i >= 0) {
        s_n--;
        memmove(&s_m[i], &s_m[i + 1], (s_n - i) * sizeof(s_m[0]));
        memmove(&s_at[i], &s_at[i + 1], (s_n - i) * sizeof(s_at[0]));
        s_version++;
    }
    unlock();
}

void mv_report(const char *channel, const char *json)
{
    if (strncmp(channel, "machine/", 8) || strchr(channel + 8, '/')) return;
    char proto[12];
    lock();
    int i = find(channel + 8);
    // With nuvoxel.com away the gateway offers the same status over and over.
    int64_t now = esp_timer_get_time();
    bool take = i >= 0 && (!s_at[i] || now - s_at[i] >= 1000000);
    if (take) { s_at[i] = now; strlcpy(proto, s_m[i].proto, sizeof(proto)); }
    unlock();
    mv_status_t st;
    if (!take || !mv_parse(proto, json, &st)) return;
    lock();
    i = find(channel + 8);
    if (i >= 0 && memcmp(&s_m[i].st, &st, sizeof(st))) { s_m[i].st = st; s_version++; }
    unlock();
}

int mv_list(mv_machine_t *out, int max)
{
    lock();
    int n = s_n < max ? s_n : max;
    memcpy(out, s_m, n * sizeof(*out));
    unlock();
    return n;
}

uint32_t mv_version(void) { return s_version; }
#endif

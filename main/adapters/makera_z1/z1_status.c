// FillaPanel Makera Z1 adapter — Z1 status report parser. See z1_status.h.
#include "z1_status.h"
#include <string.h>
#include <stdlib.h>

static z1_state_t state_of(const char *w)
{
    static const struct { const char *w; z1_state_t s; } map[] = {
        {"Idle", Z1_ST_IDLE}, {"Run", Z1_ST_RUN}, {"Hold", Z1_ST_HOLD},
        {"Pause", Z1_ST_PAUSE}, {"Tool", Z1_ST_TOOL}, {"Wait", Z1_ST_WAIT},
        {"Home", Z1_ST_HOME}, {"Alarm", Z1_ST_ALARM}, {"Sleep", Z1_ST_SLEEP},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (strncmp(w, map[i].w, strlen(map[i].w)) == 0) return map[i].s;   // "Hold:0" etc.
    return Z1_ST_UNKNOWN;
}

const char *z1_state_name(z1_state_t s)
{
    switch (s) {
    case Z1_ST_IDLE:  return "Idle";
    case Z1_ST_RUN:   return "Running";
    case Z1_ST_HOLD:  return "Feed hold";
    case Z1_ST_PAUSE: return "Paused";
    case Z1_ST_TOOL:  return "Tool change";
    case Z1_ST_WAIT:  return "Waiting";
    case Z1_ST_HOME:  return "Homing";
    case Z1_ST_ALARM: return "Alarm";
    case Z1_ST_SLEEP: return "Asleep";
    default:          return "Unknown";
    }
}

// Halt codes as documented by Makera/community tools (bitcue status.py lists the
// same set). TODO(hw): confirm against the user's firmware version.
const char *z1_halt_text(int c)
{
    switch (c) {
    case 1:  return "Stopped by hand";
    case 2:  return "Homing failed";
    case 3:  return "Probe failed";
    case 4:  return "Tool length check failed";
    case 9:  return "Spindle temperature error";
    case 10: return "Soft limit reached";
    case 11: return "Cover opened while running";
    case 12: return "Probe not detected";
    case 13: return "Emergency stop pressed";
    case 14: return "Electronics temperature error";
    case 15: return "Machine not homed";
    case 21: return "Hard limit reached";
    case 22: return "X motor error";
    case 23: return "Y motor error";
    case 24: return "Z motor error";
    case 25: return "Spindle stalled";
    case 26: return "Storage read error";
    case 41: return "Spindle alarm";
    default: return NULL;
    }
}

// Parse up to `max` comma-separated numbers. Returns how many were read.
static int nums(const char *s, const char *end, float *v, int max)
{
    int n = 0;
    while (s < end && n < max) {
        char *e;
        float f = strtof(s, &e);
        if (e == s) break;
        v[n++] = f;
        s = e;
        while (s < end && (*s == ',' || *s == ' ')) s++;
    }
    return n;
}

bool z1_status_parse(const char *text, size_t len, z1_status_t *o)
{
    const char *lt = memchr(text, '<', len);
    if (!lt) return false;
    const char *gt = NULL;
    for (const char *q = text + len; q > lt; q--) if (q[-1] == '>') { gt = q - 1; break; }
    if (!gt) return false;

    memset(o, 0, sizeof(*o));
    o->tool = -1; o->target_tool = -1; o->model = -1; o->inch = -1;

    // Copy to a NUL-terminated buffer so strtof can't run past the report.
    char buf[384];
    size_t n = (size_t)(gt - lt - 1);
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    memcpy(buf, lt + 1, n);
    buf[n] = 0;

    char *save = NULL;
    char *f = strtok_r(buf, "|", &save);
    if (!f || !*f) return false;
    strncpy(o->state_word, f, sizeof(o->state_word) - 1);
    o->state = state_of(f);

    while ((f = strtok_r(NULL, "|", &save))) {
        char *colon = strchr(f, ':');
        if (!colon) continue;
        *colon = 0;
        const char *k = f, *vs = colon + 1, *ve = vs + strlen(vs);
        float v[6] = {0};
        int c = nums(vs, ve, v, 6);
        if (!strcmp(k, "MPos") && c >= 3) { o->has_mpos = true; memcpy(o->mpos, v, sizeof(float) * (c > 5 ? 5 : c)); }
        else if (!strcmp(k, "WPos") && c >= 3) { o->has_wpos = true; memcpy(o->wpos, v, sizeof(float) * (c > 5 ? 5 : c)); }
        else if (!strcmp(k, "F") && c >= 1) o->feed = v[0];
        else if (!strcmp(k, "S") && c >= 1) o->spindle = v[0];
        else if (!strcmp(k, "T") && c >= 1) {
            o->has_tool = true;
            o->tool = (int)v[0];
            if (c >= 2) o->tlo = v[1];
            if (c >= 3) o->target_tool = (int)v[2];
        } else if (!strcmp(k, "P") && c >= 3) {
            o->playing = true;
            o->line = (uint32_t)v[0]; o->percent = (int)v[1]; o->elapsed_s = (uint32_t)v[2];
        } else if (!strcmp(k, "L") && c >= 4) {
            o->has_laser = true;
            o->laser_mode = v[0] != 0; o->laser_on = v[1] != 0;
            o->laser_power = v[3]; o->laser_scale = c >= 5 ? v[4] : 100.0f;
        } else if (!strcmp(k, "H") && c >= 1) o->halt = (int)v[0];
        else if (!strcmp(k, "C") && c >= 1) {
            o->model = (int)v[0];
            // Unit mode only from a whole C field, as OpenSpindle reads it (status.ts).
            if (c == 4 && (v[2] == 0 || v[2] == 1)) o->inch = (int)v[2];
        }
    }
    return true;
}

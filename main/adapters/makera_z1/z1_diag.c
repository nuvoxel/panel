// NuVoxel Panel, Makera Z1 adapter: parse the "diagnose" reply. See z1_diag.h.
#include "z1_diag.h"
#include <stdlib.h>
#include <string.h>

static int ints(const char *s, int *v, int max)
{
    int n = 0;
    while (*s && n < max) {
        char *e;
        long x = strtol(s, &e, 10);
        if (e == s) break;
        v[n++] = (int)x;
        s = e;
        while (*s == ',' || *s == ' ') s++;
    }
    return n;
}

bool z1_diag_parse(const char *text, size_t len, z1_diag_t *o)
{
    const char *open = memchr(text, '{', len);
    if (!open) return false;
    const char *close = NULL;
    for (const char *q = text + len; q > open; q--) if (q[-1] == '}') { close = q - 1; break; }
    if (!close) return false;

    char buf[256];
    size_t n = (size_t)(close - open - 1);
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    memcpy(buf, open + 1, n);
    buf[n] = 0;
    memset(o, 0, sizeof(*o));

    char *save = NULL;
    for (char *f = strtok_r(buf, "|", &save); f; f = strtok_r(NULL, "|", &save)) {
        char *colon = strchr(f, ':');
        if (!colon) continue;
        *colon = 0;
        int v[8] = {0};
        int c = ints(colon + 1, v, 8);
        if (c < 1) continue;
        if (!strcmp(f, "S")) {
            o->has_s = true;
            o->spindle_on = v[0]; o->spindle_rpm = c > 1 ? v[1] : 0;
            if (c >= 6) { o->spindle_temp = v[4]; o->power_temp = v[5]; }
        } else if (!strcmp(f, "L")) {
            o->laser_on = v[0]; o->laser_power = c > 1 ? v[1] : 0;
        } else if (!strcmp(f, "V")) {
            o->power_fan_on = v[0]; o->power_fan = c > 1 ? v[1] : 0;
            if (c >= 6) {
                o->has_v_ext = true;
                o->beep_on = v[2]; o->ext_in = v[3]; o->ext_out_on = v[4]; o->ext_out = v[5];
            }
        } else if (!strcmp(f, "F")) {
            o->spindle_fan_on = v[0]; o->spindle_fan = c > 1 ? v[1] : 0;
        } else if (!strcmp(f, "G")) o->light_on = v[0];
        else if (!strcmp(f, "T")) o->probe_laser_on = v[0];
        else if (!strcmp(f, "C")) o->charger_on = v[0];
        else if (!strcmp(f, "E")) {
            // Limit switches, an unused slot, the cover; a 4th axis appends its
            // home switch and motor alarm to the same field.
            if (c >= 6) {
                o->has_e = true;
                o->x_limit = v[0]; o->y_limit = v[1]; o->z_limit = v[2]; o->a_limit = v[3]; o->cover = v[5];
            }
            if (c >= 8) { o->has_a = true; o->a_limit = o->a_limit || v[6]; }
        } else if (!strcmp(f, "P")) {
            o->has_p = true;
            o->probe = v[0]; o->calibrate = c > 1 ? v[1] : 0;
        } else if (!strcmp(f, "I")) {
            o->has_i = true;
            o->estop = v[0];
        }
    }
    return o->has_s || o->has_e || o->has_p;
}

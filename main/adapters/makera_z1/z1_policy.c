// See z1_policy.h. Ported from didlawowo/openspindle tools/pi-panel/policy.py (MIT).
#include "z1_policy.h"
#include "z1_frame.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool z1p_program_busy(const z1p_state_t *s)
{
    if (s->program_running) return true;
    return s->pilot_connected && s->last_transfer_age_ms >= 0 && s->last_transfer_age_ms < Z1P_TRANSFER_QUIET_MS;
}

bool z1p_pilot_active(const z1p_state_t *s)
{
    return s->pilot_connected && s->last_pilot_command_age_ms >= 0 && s->last_pilot_command_age_ms < Z1P_PILOT_QUIET_MS;
}

bool z1p_at_rest(const z1p_state_t *s)
{
    return s->status_age_ms >= 0 && s->status_age_ms < Z1P_STATUS_FRESH_MS &&
           (s->machine_state == Z1_ST_IDLE || s->machine_state == Z1_ST_ALARM);
}

bool z1p_manual_allowed(const z1p_state_t *s)
{
    return s->machine_linked && !z1p_program_busy(s) && !z1p_pilot_active(s) && z1p_at_rest(s);
}

const char *z1p_manual_refusal(const z1p_state_t *s)
{
    if (!s->machine_linked) return "No machine";
    if (z1p_program_busy(s)) return "A program is being sent or played";
    if (z1p_pilot_active(s)) return "The app has just sent a command";
    if (!z1p_at_rest(s)) return "The machine is not at rest";
    return NULL;
}

const char *z1p_jog_refusal(const z1p_state_t *s)
{
    const char *why = z1p_manual_refusal(s);
    if (why) return why;
    if (s->machine_state != Z1_ST_IDLE) return "Jog needs Idle: unlock first";
    if (s->inch != 0) return "The machine is in inches or its units are unknown";
    return NULL;
}

const char *z1p_diag_refusal(const z1p_state_t *s, z1p_out_kind_t kind)
{
    const char *why = z1p_manual_refusal(s);
    if (why || kind == Z1P_OUT_PLAIN) return why;
    if (kind == Z1P_OUT_LASER_TEST) {
        if (s->tool != Z1_TOOL_LASER) return "The laser module is not in the spindle";
        if (!s->laser_mode) return "Laser mode is off: switch to it in the app";
        if (s->machine_state != Z1_ST_IDLE) return "The laser needs Idle: unlock first";
        return NULL;
    }
    if (s->machine_state != Z1_ST_IDLE) return "The spindle needs Idle: unlock first";
    if (s->tool == Z1_TOOL_PROBE) return "The probe is in the spindle";
    if (s->tool == Z1_TOOL_3D_PROBE) return "The 3D probe is in the spindle";
    if (s->tool == Z1_TOOL_LASER) return "The laser module is in the spindle";
    return NULL;
}

static size_t trimmed(const uint8_t *p, size_t n, const uint8_t **start)
{
    while (n && isspace(*p)) { p++; n--; }
    while (n && isspace(p[n - 1])) n--;
    *start = p;
    return n;
}

static bool text_is(const uint8_t *p, size_t n, const char *word)
{
    const uint8_t *t;
    size_t k = trimmed(p, n, &t);
    return k == strlen(word) && !memcmp(t, word, k);
}

bool z1p_is_pilot_query(uint8_t type, const uint8_t *p, size_t n)
{
    if (type == Z1F_CTRL_SINGLE && n == 1 && p[0] == '?') return true;
    return type == Z1F_CTRL_MULTI && text_is(p, n, "diagnose");
}

// Digits with at most `max_int` before the point and 1..4 after it (optional point).
static const char *number(const char *c, int max_int, bool allow_empty_int)
{
    int ni = 0, nf = 0;
    while (isdigit((unsigned char)*c)) { c++; ni++; }
    if (ni > max_int) return NULL;
    if (*c == '.') {
        c++;
        while (isdigit((unsigned char)*c)) { c++; nf++; }
        if (nf < 1 || nf > 4) return NULL;
    }
    if (ni == 0 && (!allow_empty_int || nf == 0)) return NULL;
    return c;
}

// "M801 S40": the word, one space, S and a whole number in [lo, hi].
static bool word_with_s(const char *text, const char *word, int lo, int hi)
{
    size_t w = strlen(word);
    if (strncmp(text, word, w) || strncmp(text + w, " S", 2)) return false;
    const char *d = text + w + 2;
    if (!*d || strlen(d) > 5) return false;
    for (const char *c = d; *c; c++) if (!isdigit((unsigned char)*c)) return false;
    int v = atoi(d);
    return v >= lo && v <= hi;
}

static bool is_any(const char *text, const char *const *words)
{
    for (; *words; words++) if (!strcmp(text, *words)) return true;
    return false;
}

static const char *const k_diag_off[] = {"M5", "M802", "M812", "M822", "M832", "M852", "M332.4", "M324", NULL};
static const char *const k_diag_on[] = {"M821", "M831", "M331.4", NULL};

// NULL if text is a diagnostics command allowed now, a reason if it is one but not
// now, "" if it is not a diagnostics command at all.
static const char *diag_verdict(const char *text, const z1p_state_t *s)
{
    if (!strcmp(text, "diagnose")) return NULL;
    if (is_any(text, k_diag_off)) return z1p_program_busy(s) ? "a program is being sent or played" : NULL;
    if (!strcmp(text, "M323")) return z1p_diag_refusal(s, Z1P_OUT_LASER_TEST);
    bool spindle = word_with_s(text, "M3", 1, Z1P_SPINDLE_MAX_RPM);
    if (spindle || is_any(text, k_diag_on) || word_with_s(text, "M801", 1, 100) ||
        word_with_s(text, "M811", 1, 100) || word_with_s(text, "M851", 1, 100)) {
        const char *why = z1p_diag_refusal(s, spindle ? Z1P_OUT_SPINDLE : Z1P_OUT_PLAIN);
        return why ? why : NULL;
    }
    return "";
}

bool z1p_valid_jog(const char *text)
{
    // ^\$J ([XYZ])(-?\d{1,2}(?:\.\d{1,4})?) F(\d(?:\.\d{1,4})?|\.\d{1,4})$
    if (strncmp(text, "$J ", 3)) return false;
    const char *c = text + 3;
    if (*c != 'X' && *c != 'Y' && *c != 'Z') return false;
    const char *d0 = ++c;
    if (*c == '-') c++;
    c = number(c, 2, false);
    if (!c || strncmp(c, " F", 2)) return false;
    float dist = fabsf(strtof(d0, NULL));
    const char *s0 = c + 2;
    c = number(s0, 1, true);
    if (!c || *c) return false;
    float scale = strtof(s0, NULL);
    return dist >= Z1P_JOG_MIN_MM - 1e-6f && dist <= Z1P_JOG_MAX_MM + 1e-6f &&
           scale >= Z1P_JOG_MIN_SCALE - 1e-6f && scale <= Z1P_JOG_MAX_SCALE + 1e-6f;
}

static void fmt4(char *out, size_t len, float v)
{
    snprintf(out, len, "%.4f", v);
    char *e = out + strlen(out) - 1;
    while (e > out && *e == '0') *e-- = 0;
    if (*e == '.') *e = 0;
}

bool z1p_jog_command(char axis, float mm, float scale, char *out, size_t len)
{
    char d[16], f[16];
    fmt4(d, sizeof(d), mm);
    fmt4(f, sizeof(f), scale);
    snprintf(out, len, "$J %c%s F%s", axis, d, f);
    return z1p_valid_jog(out);
}

const char *z1p_screen_frame_verdict(uint8_t type, const uint8_t *p, size_t n, const z1p_state_t *s)
{
    if (!s->machine_linked) return "no machine";
    if (type == Z1F_CTRL_SINGLE) {
        if (n == 1 && (p[0] == 0x18 || p[0] == '?')) return NULL;
        return "control frame not allowed";
    }
    if (type != Z1F_CTRL_MULTI) return "frame type not allowed";
    char text[48];
    const uint8_t *t;
    size_t k = trimmed(p, n, &t);
    if (k >= sizeof(text)) return "command not allowed";
    memcpy(text, t, k);
    text[k] = 0;
    const char *diag = diag_verdict(text, s);
    if (!diag || *diag) return diag;
    bool jog = z1p_valid_jog(text);
    if (!jog && strcmp(text, "$X") && strcmp(text, "reset")) return "command not allowed";
    if (z1p_program_busy(s)) return "a program is being sent or played";
    if (z1p_pilot_active(s)) return "the app has just sent a command";
    if (!z1p_at_rest(s)) return "the machine is not at rest";
    if (jog && s->machine_state != Z1_ST_IDLE) return "jog needs Idle";
    if (jog && s->inch != 0) return "the controller's unit mode is inches or unknown";
    return NULL;
}

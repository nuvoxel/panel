// FillaPanel — streaming G-code tool-change scanner. See gcode_scan.h.
#include "gcode_scan.h"
#include "esp_attr.h"
#include <string.h>
#include <ctype.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t s_mx;
static EXT_RAM_BSS_ATTR gscan_file_t s_files[GSCAN_MAX_FILES];
static int          s_next_slot;

// The file currently being transferred.
static EXT_RAM_BSS_ATTR gscan_file_t s_cur;
static bool         s_active;
static uint32_t     s_last_seq;
static char         s_line[161];         // +1: always NUL-terminated before scanning
static size_t       s_line_len;
static int          s_pending_t = -1;    // last T word seen (applies to the next M6)

static void lock(void)   { if (!s_mx) s_mx = xSemaphoreCreateMutex(); xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }

static void normalize(const char *in, char *out, size_t cap)
{
    // Apps name the same file "/sd/gcodes/a.nc", "gcodes/a.nc" or with quotes.
    while (*in == ' ' || *in == '"') in++;
    if (!strncmp(in, "/sd/", 4)) in += 4;
    while (*in == '/') in++;
    size_t n = 0;
    while (*in && *in != '"' && *in != '\r' && *in != '\n' && n + 1 < cap) out[n++] = *in++;
    while (n && out[n - 1] == ' ') n--;
    out[n] = 0;
}

static void scan_line(const char *s, size_t n)
{
    s_cur.lines++;
    bool m6 = false;
    int t = -1;
    for (size_t i = 0; i < n; i++) {
        char c = (char)toupper((unsigned char)s[i]);
        if (c == ';' || c == '(') break;                 // comment: stop (good enough for CAM output)
        if ((c == 'M' || c == 'T') && i + 1 < n && isdigit((unsigned char)s[i + 1])) {
            int v = atoi(s + i + 1);
            if (c == 'M' && v == 6) m6 = true;
            if (c == 'T') t = v;
        }
    }
    if (t >= 0) s_pending_t = t;
    if (m6) {
        int tool = t >= 0 ? t : s_pending_t;
        if (s_cur.n_changes < GSCAN_MAX_CHANGES) {
            s_cur.changes[s_cur.n_changes].tool = tool;
            s_cur.changes[s_cur.n_changes].line = s_cur.lines;
            s_cur.n_changes++;
        }
    } else if (t >= 0 && s_cur.n_changes == 0 && s_cur.first_tool < 0) {
        s_cur.first_tool = t;
    }
}

void gscan_begin(const char *path)
{
    lock();
    memset(&s_cur, 0, sizeof(s_cur));
    s_cur.first_tool = -1;
    normalize(path, s_cur.path, sizeof(s_cur.path));
    s_active = true;
    s_last_seq = 0;
    s_line_len = 0;
    s_pending_t = -1;
    unlock();
}

void gscan_data(uint32_t seq, const uint8_t *p, size_t n)
{
    lock();
    // Blocks arrive in order 1,2,3...; a resend repeats the last seq. Anything
    // else (a seek after an error) makes the scan unreliable: abandon it.
    if (!s_active || seq == s_last_seq) { unlock(); return; }
    if (seq != s_last_seq + 1) { s_active = false; unlock(); return; }
    s_last_seq = seq;
    for (size_t i = 0; i < n; i++) {
        char c = (char)p[i];
        if (c == '\n') { s_line[s_line_len] = 0; scan_line(s_line, s_line_len); s_line_len = 0; }
        else if (s_line_len + 1 < sizeof(s_line)) s_line[s_line_len++] = c;
    }
    unlock();
}

void gscan_end(bool ok)
{
    lock();
    if (s_active && ok) {
        if (s_line_len) { s_line[s_line_len] = 0; scan_line(s_line, s_line_len); }
        s_cur.complete = true;
        // Replace an older scan of the same path, else take the next slot.
        int slot = -1;
        for (int i = 0; i < GSCAN_MAX_FILES; i++) if (!strcmp(s_files[i].path, s_cur.path)) slot = i;
        if (slot < 0) { slot = s_next_slot; s_next_slot = (s_next_slot + 1) % GSCAN_MAX_FILES; }
        s_files[slot] = s_cur;
    }
    s_active = false;
    unlock();
}

bool gscan_find(const char *path, gscan_file_t *out)
{
    char key[GSCAN_PATH_MAX];
    normalize(path, key, sizeof(key));
    lock();
    bool hit = false;
    for (int i = 0; i < GSCAN_MAX_FILES && !hit; i++)
        if (s_files[i].complete && !strcmp(s_files[i].path, key)) { *out = s_files[i]; hit = true; }
    unlock();
    return hit;
}

int gscan_next_tool(const gscan_file_t *f, uint32_t line, uint32_t *at_line)
{
    for (int i = 0; i < f->n_changes; i++)
        if (f->changes[i].line >= line) { if (at_line) *at_line = f->changes[i].line; return f->changes[i].tool; }
    return -1;
}

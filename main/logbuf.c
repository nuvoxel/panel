// FillaPanel — a ring buffer of recent log text, fed by esp_log_set_vprintf.
// Color escape codes are dropped so the text reads cleanly in a browser or terminal.
#include "logbuf.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "sdkconfig.h"

#define LOGBUF_SIZE (CONFIG_FILLA_PANEL_LOGBUF_KB * 1024)

static char *s_buf;
static uint64_t s_head;              // total bytes ever written; next write goes at s_head % size
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static vprintf_like_t s_prev;
static bool s_in_esc;

static void append(const char *p, size_t n)
{
    taskENTER_CRITICAL(&s_mux);
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (s_in_esc) { if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) s_in_esc = false; continue; }
        if (c == '\x1b') { s_in_esc = true; continue; }
        if (c == '\r') continue;
        s_buf[s_head % LOGBUF_SIZE] = c;
        s_head++;
    }
    taskEXIT_CRITICAL(&s_mux);
}

static int hook(const char *fmt, va_list ap)
{
    char line[256];
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(line, sizeof(line), fmt, copy);
    va_end(copy);
    if (n > 0) append(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
    return s_prev ? s_prev(fmt, ap) : vprintf(fmt, ap);
}

void logbuf_init(void)
{
    if (s_buf) return;
    s_buf = heap_caps_malloc(LOGBUF_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf) s_buf = malloc(LOGBUF_SIZE);
    if (!s_buf) return;
    s_prev = esp_log_set_vprintf(hook);
}

size_t logbuf_read(uint64_t since, char *out, size_t cap, uint64_t *first, uint64_t *next)
{
    size_t n = 0;
    taskENTER_CRITICAL(&s_mux);
    uint64_t head = s_head;
    uint64_t oldest = head > LOGBUF_SIZE ? head - LOGBUF_SIZE : 0;
    uint64_t from = since < oldest ? oldest : since;
    if (from > head) from = head;
    taskEXIT_CRITICAL(&s_mux);
    // Copy outside the critical section in chunks; a writer may overrun the oldest
    // bytes meanwhile, which costs at most some garbled text at the very start.
    while (s_buf && from + n < head && n < cap) {
        size_t pos = (from + n) % LOGBUF_SIZE;
        size_t run = LOGBUF_SIZE - pos;
        if (run > head - from - n) run = head - from - n;
        if (run > cap - n) run = cap - n;
        memcpy(out + n, s_buf + pos, run);
        n += run;
    }
    if (first) *first = oldest;
    if (next) *next = from + n;
    return n;
}

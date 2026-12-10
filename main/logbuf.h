// FillaPanel — keeps the panel's recent log in RAM so it can be read over HTTP
// (GET /api/v1/log). Everything ESP_LOG prints still goes to the serial console too.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Install the log hook. Call first thing in app_main.
void logbuf_init(void);

// Copy log text starting at byte offset `since` (a value from an earlier call's
// `*next`, or 0) into `out`. Returns the bytes copied. `*first` is the oldest offset
// still held (if since < first, the text in between was overwritten); `*next` is
// where the following call should start.
size_t logbuf_read(uint64_t since, char *out, size_t cap, uint64_t *first, uint64_t *next);

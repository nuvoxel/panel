// FillaPanel — where the panel's RAM goes (GET /api/v1/mem).
//
// Internal RAM is the scarce kind on the ESP32-P4: DMA descriptors, task control
// blocks, FreeRTOS queues and ISR-reachable state must live there, and running out
// of it stops TLS. This reports every task's stack (size, peak use, and whether it
// is internal or PSRAM), each heap capability, and the free memory at named points
// of boot so a regression shows where it came from.
//
// With CONFIG_FILLA_PANEL_MEM_TRACE (off in releases) it also records every live
// heap allocation with its callers, served as text by GET /api/v1/mem/trace for
// tools/memtrace.py to symbolize against the ELF.
#pragma once
#include "esp_err.h"
#include "esp_http_server.h"
#include "cJSON.h"

// Start allocation tracing (no-op without CONFIG_FILLA_PANEL_MEM_TRACE). Call first in app_main.
void memstat_trace_start(void);

// Record free internal / DMA / PSRAM memory now, under `stage` (a string literal).
void memstat_mark(const char *stage);

// The report: {"heap": {...}, "marks": [...], "tasks": [...]}.
cJSON *memstat_json(void);

// GET /api/v1/mem/trace: one line per live allocation ("addr size caps callers...").
esp_err_t memstat_trace_send(httpd_req_t *req);

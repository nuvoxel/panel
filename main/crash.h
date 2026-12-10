// NuVoxel Panel — why the panel last restarted, and the last crash.
//
// esp_reset_reason() covers the boot just before this one (power on, a restart we
// asked for, a panic, a watchdog, a brownout). A panic or watchdog also leaves a
// core dump (ELF) in the `coredump` partition, kept until it is cleared, so a
// crash can be read after the fact: a short summary here, the whole dump over the
// HTTP API (GET /api/v1/crash, decode with `idf.py coredump-info -c <file>`).
// Panels whose partition table predates the coredump partition get the restart
// reason only, until they are flashed over USB once.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"

typedef struct {
    const char *reset;        // "power_on", "software", "panic", "task_wdt", ... (static)
    bool        dump_supported; // the coredump partition exists
    bool        have_dump;    // a valid core dump is stored
    size_t      dump_size;
    char        task[16];     // crashing task
    uint32_t    pc, ra, mcause, mtval;
    char        reason[96];   // panic reason text, when the dump has one
    char        elf_sha[17];  // first 16 hex of the crashing app's ELF sha256
} crash_info_t;

void crash_init(void);                    // once at boot: read and log
void crash_info(crash_info_t *out);
cJSON *crash_json(void);                  // for /info
bool crash_dump_location(size_t *addr, size_t *size);
bool crash_clear(void);

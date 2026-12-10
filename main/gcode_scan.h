// FillaPanel — learn a job's tool sequence passively, from file bytes that already
// cross the bridge (an app's upload, or its read-back/download before Run).
//
// Same idea as JourneyOnLabs/bitcue (capture.py + gcode.py), written fresh in C:
// nothing is ever requested from the Z1 for this. If the bytes never cross the
// bridge (file uploaded earlier, or over Wi-Fi), the next tool is "unknown"
// until the Z1 reports it at the stop (status T: target).
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define GSCAN_MAX_CHANGES 48
#define GSCAN_MAX_FILES   4
#define GSCAN_PATH_MAX    96

typedef struct {
    int      tool;
    uint32_t line;          // 1-based line of the M6
} gscan_change_t;

typedef struct {
    char           path[GSCAN_PATH_MAX];
    int            first_tool;           // tool active at start, if a T word precedes any M6 (-1)
    int            n_changes;
    gscan_change_t changes[GSCAN_MAX_CHANGES];
    uint32_t       lines;
    bool           complete;
} gscan_file_t;

// Transfer taps (called from the bridge with frame payloads).
void gscan_begin(const char *path);                 // FILE_START "upload|download <path>"
void gscan_data(uint32_t seq, const uint8_t *p, size_t n);   // FILE_DATA (seq-checked)
void gscan_end(bool ok);                            // FILE_END / FILE_CAN

// Look up a scanned file by path (as the app named it in "play <path>").
bool gscan_find(const char *path, gscan_file_t *out);

// Next tool change at or after `line`, or -1.
int gscan_next_tool(const gscan_file_t *f, uint32_t line, uint32_t *at_line);

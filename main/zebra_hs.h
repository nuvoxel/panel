// NuVoxel Panel — a Zebra printer's ~HS host status reply. Pure: test/host checks it.
#pragma once
#include <stdbool.h>

typedef struct {
    bool paper_out, paused, buffer_full, temp_under, temp_over, head_open, ribbon_out;
    int  label_length, formats, labels_remaining, print_mode;
} zebra_hs_t;

// Three STX..ETX strings of comma-separated fields (ZPL programming guide, ~HS).
bool zebra_hs_parse(const char *reply, zebra_hs_t *out);

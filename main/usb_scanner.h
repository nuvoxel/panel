// NuVoxel Panel — a USB barcode scanner, and what nuvoxel.com knows of the code it read.
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {
    enum { CODE_NONE = 0, CODE_LOOKING, CODE_FOUND, CODE_UNKNOWN, CODE_NO_ANSWER } state;
    char    code[129];
    char    name[64], brand[32], material[24], color[32];
    bool    has_color;
    uint8_t r, g, b;
    int     have;                // how many of these the owner has
    char    where[96];           // and where; with CODE_NO_ANSWER, why
    char    item[40];            // one of them that is not on the shelf now, to put away; "" none
} code_t;
uint32_t usb_scanner_version(void);              // changes with each scan and each answer
void     usb_scanner_last(code_t *out);
void     usb_scanner_code(const char *code);     // as if it was scanned (console)

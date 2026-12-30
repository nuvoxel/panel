// NuVoxel Panel — what a USB device is, from what it says about itself, and the parts of
// talking to one that need no USB: a printer's language, a scanner's keystrokes. Plain C, so
// test/host/test_usb_kind.c runs it on a computer.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { USB_UNKNOWN = 0, USB_MAKERA, USB_PRINTER, USB_SCANNER, USB_HUB } usb_kind_t;

typedef struct {
    usb_kind_t kind;
    uint8_t  intf, alt;
    uint8_t  cls;                    // the first interface's class, to say what an unknown one is
    uint8_t  ep_in, ep_out;          // 0: none
    uint16_t mps_in, mps_out;
} usb_pick_t;

// cfg: the whole configuration descriptor. A USB_MAKERA is only a candidate: its ids are
// Espressif's example ids, so it counts once it has answered as one (z1_bridge.c).
void usb_kind_pick(const uint8_t *cfg, size_t len, uint16_t vid, uint16_t pid, uint8_t dev_class, usb_pick_t *out);
const char *usb_kind_key(usb_kind_t k);          // "label_printer": for nuvoxel.com
const char *usb_class_name(uint8_t cls);         // "storage", for a device nothing here drives

// ── label printers ──
typedef enum { UP_NONE = 0, UP_ZPL, UP_TSPL, UP_ESCPOS } up_lang_t;
// id: the IEEE 1284 device id, "MFG:Zebra;CMD:ZPL;MDL:ZD620;"
up_lang_t up_language(const char *id, uint16_t vid);
bool up_id_field(const char *id, const char *key, const char *alt, char *out, size_t n);   // "MDL" or "MODEL"
const char *up_lang_name(up_lang_t l);
// What goes before and after a bitmap of rows x row_bytes (1 = black), for TSPL and ESC/POS.
size_t up_head(up_lang_t l, int row_bytes, int rows, int dpi, char *out, size_t n);
size_t up_tail(up_lang_t l, char *out, size_t n);

// ── barcode scanners (keyboards that type a code very fast) ──
#define SCAN_MAX 128
typedef struct { uint8_t prev[6]; char code[SCAN_MAX + 1]; int n; bool slow, over; int64_t last_ms; } scan_t;
// One boot keyboard report. True: out holds a whole code. A person typing never makes one.
bool scan_report(scan_t *s, const uint8_t *r, size_t len, int64_t now_ms, char out[SCAN_MAX + 1]);
// For scanners that send no Enter: true when the typing stopped a moment ago.
bool scan_idle(scan_t *s, int64_t now_ms, char out[SCAN_MAX + 1]);

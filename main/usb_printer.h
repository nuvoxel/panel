// NuVoxel Panel — a label printer on the USB port: ZPL (Zebra and many others), TSPL (TSC,
// most shipping label printers) or ESC/POS. Labels come from nuvoxel.com, drawn for it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
typedef struct {
    bool connected, printing;
    char name[40], maker[40], serial[40], id[12], language[8];
    int  width_dots, dpi;
    char note[96];                                   // how the last label went, or what is wrong
} usb_printer_info_t;
void usb_printer_info(usb_printer_info_t *out);
void usb_printer_job(const char *job_id);            // print/job from nuvoxel.com
bool usb_printer_test(char *msg, size_t n);
void usb_printer_width(int dots);                    // for one that cannot say how wide it prints; 0: the next size

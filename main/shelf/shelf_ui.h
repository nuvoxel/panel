// The shelf's screen (shelf_ui.c), a page of the Panel's (../ui.c). All under the LVGL lock.
#pragma once
#include "lvgl.h"
#include "shelf.h"
void shelf_ui_build(lv_obj_t *page, void (*settings)(void), void (*machine)(void));   // open the Panel's settings; its machine's screen
void shelf_ui_machine(const char *name, const char *state, uint32_t color);           // on the button for it; name NULL: no machine
void shelf_ui_bays(lv_obj_t *page, int w, int h);               // the page of them about the bays
void shelf_ui_bays_refresh(void);
void shelf_ui_codes(void);                                      // a card for each barcode scanned (usb_scanner.h), over any page
// The line at the top right, and the pairing code ("" when paired).
typedef struct { char ip[16], code[12]; bool cloud, trying; } shelf_net_t;   // trying: not connected yet, but not for long
void shelf_net(shelf_net_t *out);     // shelf_api.c

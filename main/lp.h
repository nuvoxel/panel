// NuVoxel Panel — a Bluetooth LE label printer (the Phomemo family NuVoxel Scan
// uses: M110/M120/M220, Q244, "Mr.in"), paired from Settings > Printer. Labels the
// owner prints to this panel on nuvoxel.com arrive as print/job; the panel fetches
// the render (GET /api/v1/label/render, 384 dots at 203 dpi, 1-bit rows) and sends
// it as ESC/POS raster over the printer's 0xFF02 characteristic, as Scan does.
//
// The Bluetooth host belongs to gp_ble.c (the gamepad's transport); the printer is a
// second connection on it. While the printer searches or connects, the gamepad's
// background reconnect waits; pairing a gamepad goes first.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool supported;       // Bluetooth is up
    bool paired, connected, searching, printing;
    char name[32];
    char addr[18];
    int  battery;         // %, -1 unknown
    bool paper, cover;    // paper loaded, cover closed (as last reported)
    char detail[96];
} lp_info_t;

void lp_start(void);
void lp_info(lp_info_t *out);
bool lp_pair(char *msg, size_t n);      // search 10 s, keep the strongest printer found
bool lp_forget(char *msg, size_t n);
void lp_print_job(const char *job_id);  // print/job from nuvoxel.com
bool lp_test(char *msg, size_t n);      // a test pattern, no network

// ── for gp_ble.c, on the NimBLE host task ───────────────────────────────────
bool lp_wants_bt(void);                  // a printer is paired, or pairing was asked
bool lp_needs_radio(void);               // searching or connecting: hold scans and connects
void lp_on_sync(uint8_t own_addr_type);
void lp_on_reset(void);
void lp_tick(bool radio_free);           // every 200 ms

// FillaPanel — the Bluetooth gamepad and its remote link to Spinnvill.
//
//   gp_ble.c      Bluetooth LE central (NimBLE on the P4, controller on the ws43's C6
//                 over esp_hosted): pairs and bonds one HID-over-GATT game controller,
//                 reads its reports, battery and signal. The TRANSPORT.
//   gp_hid.c      Report Map parser + W3C standard gamepad mapping (pure, host-tested).
//   gamepad.c     this: the pad as it is now, the pairing window, the pad's identity
//                 in NVS, and the task that sends the pad to Spinnvill.
//   rgp.c         the remote gamepad protocol v1 (Spinnvill docs/remote-gamepad.md),
//                 pure, host-tested against Spinnvill's own receiver.
//
// Two owners, one at a time. Armed on the panel (Machine controls, Gamepad jog), the
// panel jogs the machine itself with Spinnvill's Step-mode rules (ui.c, gj_tick) and
// Spinnvill is sent no pad. Otherwise the pad goes to the Spinnvill it was linked to
// (PUT /api/v1/gamepad/spinnvill), whose gamepad rules (arming in its Jog card, LB held
// for every move, B halts) decide.
//
// Fail-safe: the pad counts as connected only while the Bluetooth link is up, the
// HID reports are subscribed, and the link answered within GAMEPAD_LINK_ALIVE_MS;
// otherwise every reader sees connected=false with centered sticks and no buttons,
// and Spinnvill gets that at once.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "rgp.h"

#define GAMEPAD_PAIR_WINDOW_S   60
#define GAMEPAD_LINK_ALIVE_MS  750     // the transport's heartbeat (RSSI read) must be newer

typedef struct {
    bool supported;                 // Bluetooth is up, or not yet tried (see checked)
    bool checked;                   // the C6's Bluetooth has really been tried: it synced, or failed
    char detail[120];               // why not, or what it is doing (extension)
    bool pairing;
    int  pairing_left_s;
    bool paired;                    // a pad is bonded
    char name[65];
    char address[18];               // "a4:c1:38:00:00:01"
    bool connected;                 // connected now, reports flowing
    int  battery;                   // 0-100, -1 unknown
    int  rssi;                      // dBm, RGP_RSSI_NONE unknown
    // Spinnvill
    bool target;                    // a destination is configured
    char host[16];
    int  port;
    bool linked, armed;
} gamepad_info_t;

void gamepad_start(void);                           // after the network is up
void gamepad_info(gamepad_info_t *out);
void gamepad_pad(rgp_pad_t *out);                   // the pad as it is now (fail-safe applied)

// POST /gamepad/pair, DELETE /gamepad. False with a reason when Bluetooth is not up.
bool gamepad_pair(char *msg, size_t n);
bool gamepad_forget(char *msg, size_t n);
// The panel itself jogs the machine with the pad (Machine controls, Arm; never kept
// across a restart). Meanwhile Spinnvill is sent the pad as disconnected, centered
// and with no buttons, as when its link drops: one owner at a time.
void gamepad_set_local(bool on);
bool gamepad_local(void);
// PUT / DELETE /gamepad/spinnvill changed the destination: reconnect (bye first).
void gamepad_target_changed(void);

// ── for the transport (gp_ble.c) ─────────────────────────────────────────────
void gamepad_tp_supported(bool up, const char *detail);
void gamepad_tp_detail(const char *detail);
void gamepad_tp_checked(void);                      // the host synced with the C6: support is proven
void gamepad_tp_paired(const char *name, const char *address);   // NULL name: forgotten
void gamepad_tp_connected(bool on);                 // HID ready / link lost
void gamepad_tp_report(const float axes[4], uint32_t buttons);
void gamepad_tp_battery(int pct);
void gamepad_tp_alive(int rssi);                    // the link answered just now
void gamepad_tp_pairing_done(void);                 // a pad paired: close the window
bool gamepad_tp_pairing(void);                      // the window is open

// The transport: gp_ble.c, or a stub when built without Bluetooth.
void gp_ble_start(void);
void gp_ble_set_pairing(bool on);
void gp_ble_forget(void);

// FillaPanel — the machine-adapter interface.
//
// The panel itself (screen, halo, Filla IQ reporting, Ethernet) knows nothing
// about any particular machine. An adapter connects to one kind of machine,
// fills in panel_model from what it observes, and optionally offers the few
// operator actions that kind of machine can safely take from a panel.
//
// Exactly one adapter is compiled in (menuconfig → FillaPanel → Machine).
//
//   makera_z1  adapters/makera_z1/  Makera Z1 / Z1 Pro. Transparent pass-through
//              bridge (TCP :2222 on Ethernet <-> Z1 USB, or <-> Z1 Wi-Fi) with a
//              passive parser. See docs/FILLA-PANEL-MAKERA-Z1.md.
//
// Possible later adapters (notes only, nothing built — docs/FILLA-PANEL.md §9):
// Bambu (local MQTT report, as FillaScan already relays), Klipper (Moonraker
// websocket), GRBL (serial pass-through like the Z1's).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "panel_model.h"

typedef struct {
    const char      *id;             // "makera-z1" — also panel_model.adapter
    const char      *display_name;   // "Makera Z1"
    const char      *fiq_protocol;   // Filla IQ machine_protocol this reports as (see fiq_report.c)
    pm_consumable_t  consumable;     // what gets swapped at a change

    // What a tool number is on this machine (probe, laser, none, a bit). NULL: the
    // panel's default (negative none, 0 probe, else a bit). The Makera Z1's T0 probe,
    // T8888 laser module and -1 empty spindle live in its adapter, not in the screens.
    pm_tool_kind_t (*tool_kind)(int id);

    // Start the adapter's tasks. Called once, after the display and before
    // Ethernet has an address (an adapter must cope with the network arriving later).
    void (*start)(void);

    // Optional operator actions. NULL = not offered on the screen.
    // Each must refuse (return false, send nothing) unless it is safe right now.
    bool (*feed_hold)(void);
    // Drop the link to the machine and open it again (Settings > Diagnostics).
    // Refuses, with a reason in msg, while a job runs or an app is moving a file.
    bool (*reconnect)(char *msg, size_t n);

    // Optional machine controls on the screen: Stop, jog, unlock, reset. NULL = none.
    // Each returns NULL once the command is sent, else why it was not (operator words).
    // Stop goes whenever the machine is linked; the others only when the adapter's
    // policy says the screen may move the machine now (see the Z1's z1_policy.h).
    // manual_refusal: why jog (jog=true) or unlock/reset are greyed now, or NULL.
    const char *(*manual_refusal)(bool jog);
    const char *(*stop)(void);
    const char *(*jog)(char axis, float mm, float speed_scale);
    const char *(*unlock)(void);
    const char *(*reset)(void);

    // Firmware updates and restarts (ota.c) ask these before touching anything.
    // True while an app is moving a file or job through the panel right now.
    bool (*transfer_active)(void);
    // Called once just before the panel restarts: close any app's connection
    // cleanly and stop accepting new ones. Must send NOTHING to the machine.
    void (*prepare_restart)(void);
} machine_adapter_t;

// The compiled-in adapter.
extern const machine_adapter_t g_machine_adapter;

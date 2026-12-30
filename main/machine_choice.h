// NuVoxel Panel — which machine this Panel is for: the one on its USB port, one found on the
// network, or one linked to it on nuvoxel.com. Chosen on the screen (Settings > Machine) and
// kept in NVS ("fp_choice"). The Panel connects to the chosen machine and to no other.
//
// With nothing chosen yet, a Panel with a USB port for a machine uses that port, as it always
// has; one without (cyd/) connects to nothing. A machine on the network is known by the name
// it announces, never by an address alone: addresses move, and the Panel can move the machine.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "panel_model.h"

typedef enum { MC_NONE = 0, MC_USB, MC_NET, MC_LINKED } mc_kind_t;

typedef struct {
    mc_kind_t kind;
    char id[40];             // MC_NET: the name it announces; MC_LINKED: its id (machine_view.h)
    char name[40];           // to show
    char ip[16];             // MC_NET in a list: where it is now
} mc_machine_t;

#define MC_LIST_MAX 16

void mc_init(void);          // after nvs_flash_init
void mc_get(mc_machine_t *out);
bool mc_is(mc_kind_t kind);
// This Panel is on a machine: one chosen on the network, or one that is, or ever was, on its
// USB port. A Panel nobody plugged into a machine (a shelf, a bridge) has none, and says so.
bool mc_has_machine(const panel_model_t *m);
// Choose (m NULL: none) and reconnect. Refused, with a reason, while the current machine
// runs a program or an app is connected through the Panel.
bool mc_set(const mc_machine_t *m, char *msg, size_t n);

// Makera_Z1P_000123_panel: that machine, announced by the Panel it is connected to. Choosing
// it makes this Panel one of that Panel's apps, the way to reach a machine that is on USB.
// Writes the machine's own name; false (and the name as it is) when it is the machine itself.
bool mc_through_panel(const char *id, char *name, size_t n);
bool mc_is_through_panel(void);

// A machine announced itself on the network. True when it is the chosen one.
bool mc_heard(const char *name, const char *ip);
// What can be chosen now: USB (where there is a port), machines heard in the last minute, then
// the linked ones. Returns how many.
int mc_list(mc_machine_t *out, int max);

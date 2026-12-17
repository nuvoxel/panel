// FillaPanel — identity: which machine this panel belongs to, and what the panel
// calls itself because of it.
//
// A panel is "the FillaPanel attached to machine X, which is on Wi-Fi at Y". The
// adapter reports what it can learn about the attached machine (read-only); this
// module decides whether that is the machine the panel was paired with, persists
// the pairing in NVS (namespace "fp_pair"), and derives the panel's hostname from
// it ("fillapanel-z1p-000123"). It is machine-independent: an adapter only calls
// the panel_id_* setters below.
//
// Matching, strongest key first: the link's serial number (USB iSerialNumber), then
// the machine's name. A different machine never silently replaces the pairing: the
// model shows PM_PAIR_MISMATCH and the pairing changes only when someone accepts
// it (touch screen, POST /pair, or the serial console).
#pragma once
#include <stdbool.h>
#include <stddef.h>

void panel_id_init(void);            // load NVS; call after panel_model_init()

// The adapter's view of the attached machine. Any argument may be NULL/"" for
// "unknown"; values persist until the machine detaches.
void panel_id_attached(bool attached, const char *serial);
void panel_id_set_model(const char *model);
void panel_id_set_firmware(const char *fw);
void panel_id_set_sn(const char *sn);       // the machine's own serial number ("Z1P000000K000000")

// A machine announced itself on the LAN (e.g. Makera's UDP :3333 beacon).
// Returns true if this beacon is believed to be the ATTACHED machine (its name and
// Wi-Fi address are then adopted). Rules: same name as the attached machine; or,
// while the attached machine's name is unknown, the paired name, or the only
// machine heard in the last minute.
bool panel_id_beacon(const char *name, const char *ip);

// Manual identity (POST /pair, console): sets the attached machine's name and/or
// Wi-Fi address, for networks where the beacon cannot reach the panel.
void panel_id_set_manual(const char *name, const char *wifi_ip);

bool panel_id_accept(void);          // pair with the machine attached now (clears a mismatch)
void panel_id_forget(void);          // drop the stored pairing
// Another machine was chosen (machine_choice.c): pair with it by name (NULL: with whatever
// is attached next) and forget what was learned of the one attached until now.
void panel_id_choose(const char *name, const char *wifi_ip);

// "fillapanel-z1p-000123" (or the hostname override from netcfg, or
// "fillapanel-<mac>" before any machine is known). Always valid.
void panel_id_hostname(char *buf, size_t n);

// Called (from whichever task caused it) whenever the hostname changes, so the
// network side can re-apply it to its interfaces and mDNS. Must not call panel_id_*.
void panel_id_on_hostname(void (*cb)(const char *hostname));

// Recompute the hostname etc. (after netcfg_set_hostname()).
void panel_id_refresh(void);

// Whether the machine's name is known (attached, paired or configured), rather than
// the placeholder "Machine" in panel_model_t.machine_name.
bool panel_id_name_known(void);

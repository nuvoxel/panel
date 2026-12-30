// NuVoxel Panel Makera Z1 adapter — the link to the chosen machine: USB or TCP. See link.h.
#include "link.h"
#include "machine_choice.h"
#include "sdkconfig.h"

static const link_ops_t *const k_links[] = {
#if CONFIG_FILLA_PANEL_Z1_LINK_USB
    &link_usb,
#endif
#if CONFIG_FILLA_PANEL_Z1_LINK_TCP
    &link_tcp,
#endif
};
#define N ((int)(sizeof(k_links) / sizeof(*k_links)))

// Each opens only while it is the chosen one, so at most one is up.
static const link_ops_t *up(void)
{
    for (int i = 0; i < N; i++) if (k_links[i]->is_up()) return k_links[i];
    return NULL;
}

void link_start(link_rx_cb_t rx, link_state_cb_t state) { for (int i = 0; i < N; i++) k_links[i]->start(rx, state); }
bool link_is_up(void) { return up() != NULL; }
void link_reconnect(void) { for (int i = 0; i < N; i++) k_links[i]->reconnect(); }
void link_machine_changed(void) { link_reconnect(); }
const char *link_serial(void) { const link_ops_t *l = up(); return l ? l->serial() : ""; }

int link_write(const uint8_t *data, size_t n, TickType_t timeout)
{
    const link_ops_t *l = up();
    return l ? l->write(data, n, timeout) : -1;
}

#if !CONFIG_FILLA_PANEL_Z1_LINK_USB
bool link_usb_open(void) { return false; }
void link_usb_proven(void) {}
#endif
#if !CONFIG_FILLA_PANEL_Z1_LINK_TCP
void link_tcp_set_target(const char *ip, uint16_t port) { (void)ip; (void)port; }
#endif

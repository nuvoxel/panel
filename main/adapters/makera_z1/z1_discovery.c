// FillaPanel Makera Z1 adapter — UDP :3333 listener + announcer. See z1_discovery.h.
#include "z1_discovery.h"
#include "psram_task.h"
#include "link.h"
#include "machine_choice.h"
#include "panel_model.h"
#include "z1_adapter.h"
#include "eth.h"
#include "panel_id.h"
#include "panel_wifi.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "disc";
#define DISC_PORT 3333

static int  s_sock = -1;

static void listen_task(void *arg)
{
    (void)arg;
    char buf[192];
    for (;;) {
        struct sockaddr_in from; socklen_t fl = sizeof(from);
        int r = recvfrom(s_sock, buf, sizeof(buf) - 1, 0, (struct sockaddr *)&from, &fl);
        if (r <= 0) { vTaskDelay(pdMS_TO_TICKS(100)); continue; }
        buf[r] = 0;
        char *f[8] = {0}; int nf = 0; char *save = NULL;
        for (char *t = strtok_r(buf, ",\r\n", &save); t && nf < 8; t = strtok_r(NULL, ",\r\n", &save)) f[nf++] = t;
        if (nf < 4) continue;
        panel_model_t m; panel_model_snapshot(&m);
        if ((m.my_ip[0] && !strcmp(f[1], m.my_ip)) || (m.wifi_ip[0] && !strcmp(f[1], m.wifi_ip))) continue;
        bool chosen = mc_heard(f[0], f[1]);
        char name[40];
        // A Panel announcing its machine says nothing of ours, unless it is the way to ours.
        if (!mc_through_panel(f[0], name, sizeof(name)) || chosen)
            panel_id_beacon(name, f[1]);         // whether it is the attached one: panel_id.c decides
        if (chosen) link_tcp_set_target(f[1], (uint16_t)atoi(f[2]));
    }
}

// One announcement per interface with an address, to that subnet's broadcast, in
// exactly the Z1's own five-field form:
//   "<Z1 name>_panel,<panel ip>,<bridge port>,<busy>,<Z1 state>"
//   e.g. "Makera_Z1P_000123_panel,192.168.1.52,2222,0,Idle"
// busy = an app holds the bridge; state = the Z1's state word ("Unknown" when stale).
// Makera apps list it as a machine; Spinnvill reads the "_panel" suffix as a route
// to the machine named before it (its parser takes 4 or 5 fields only, so nothing
// more goes here: the rest is in GET http://<panel ip>/api/v1/info).
// Until the machine's name is known (USB carries no name; see FILLA-PANEL-MAKERA-Z1.md)
// the panel's hostname stands in ("fillapanel-a1b2c3_panel"), so apps still find the
// bridge; set the name with POST /api/v1/machine/pair or the console's "pair name".
static void announce_on(esp_netif_t *n, const panel_model_t *m)
{
    esp_netif_ip_info_t ip;
    if (!n || esp_netif_get_ip_info(n, &ip) != ESP_OK || !ip.ip.addr) return;
    char me[16];
    snprintf(me, sizeof(me), IPSTR, IP2STR(&ip.ip));
    bool fresh = m->have_status && m->status_age_ms <= 5000;
    char msg[128];
    snprintf(msg, sizeof(msg), "%s%s,%s,%d,%d,%s",
             panel_id_name_known() ? m->machine_name : m->hostname, CONFIG_FILLA_PANEL_Z1_NAME_SUFFIX, me, CONFIG_FILLA_PANEL_Z1_LISTEN_PORT,
             m->client ? 1 : 0, fresh && m->state_word[0] ? m->state_word : "Unknown");
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(DISC_PORT) };
    to.sin_addr.s_addr = (ip.ip.addr & ip.netmask.addr) | ~ip.netmask.addr;   // subnet broadcast
    sendto(s_sock, msg, strlen(msg), 0, (struct sockaddr *)&to, sizeof(to));
}

static void announce_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
#if CONFIG_FILLA_PANEL_Z1_ANNOUNCE
        panel_model_t m; panel_model_snapshot(&m);
        if (m.link != PM_LINK_UP) continue;      // never advertise a bridge to nothing
        if (m.sys == PM_SYS_RESTARTING) continue;
        if (mc_is_through_panel()) continue;     // that Panel announces it already
        announce_on(eth_netif(), &m);
        announce_on(panel_wifi_netif(), &m);
#endif
    }
}

void z1_discovery_start(void)
{
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int one = 1;
    setsockopt(s_sock, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    setsockopt(s_sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(DISC_PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(s_sock, (struct sockaddr *)&a, sizeof(a)) != 0) ESP_LOGW(TAG, "bind :%d failed", DISC_PORT);
    psram_task(listen_task, "disc_rx", 4096, NULL, 3, NULL);
    psram_task(announce_task, "disc_tx", 4096, NULL, 3, NULL);
}

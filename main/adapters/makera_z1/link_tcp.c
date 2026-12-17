// FillaPanel Makera Z1 adapter — TCP link to the Z1's own Wi-Fi address (LAN relay mode).
//
// The same arrangement JourneyOnLabs/bitcue uses with a Raspberry Pi (relay proven
// on a real Z1 Pro per its README): the bridge holds the Z1's one app connection
// on :2222 and serves apps on its own wired address. The protocol is untouched,
// so uploads keep their 8192-byte Wi-Fi blocks and every Makera app works.
//
// Target: the machine chosen on the Panel (machine_choice.h), where discovery.c last heard
// it announce itself on UDP :3333. Nothing is tried until it has been heard: a saved address
// may be another machine's by now. One connection, reconnect with backoff. Opening a TCP
// connection is not known to disturb a running job (apps reconnect routinely),
// but nothing is ever sent on connect.
#include "sdkconfig.h"
#include "psram_task.h"
#if CONFIG_FILLA_PANEL_Z1_LINK_TCP

#include "link.h"
#include "machine_choice.h"
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "panel_model.h"
#include "z1_adapter.h"

static const char *TAG = "link_tcp";

static link_rx_cb_t    s_rx;
static link_state_cb_t s_state;
static volatile int    s_sock = -1;
static char            s_ip[16] = "";
static uint16_t        s_port = 2222;

static bool tcp_is_up(void) { return s_sock >= 0; }

static const char *tcp_serial(void) { return ""; }

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

void link_tcp_set_target(const char *ip, uint16_t port)
{
    if (!ip) return;
    taskENTER_CRITICAL(&s_mux);
    bool moved = strcmp(ip, s_ip) || port != s_port;
    if (moved) { strlcpy(s_ip, ip, sizeof(s_ip)); s_port = port; }
    taskEXIT_CRITICAL(&s_mux);
    if (!moved) return;
    ESP_LOGI(TAG, "Z1 announced at %s:%u", ip, port);
    int s = s_sock;
    if (s >= 0) shutdown(s, SHUT_RDWR);
}

static int tcp_write(const uint8_t *data, size_t n, TickType_t timeout)
{
    (void)timeout;   // SO_SNDTIMEO set at connect
    int s = s_sock;
    size_t off = 0;
    while (off < n) {
        if (s < 0) return -1;
        int w = send(s, data + off, n - off, 0);
        if (w <= 0) return -1;
        off += (size_t)w;
    }
    return (int)n;
}

static void tcp_reconnect(void)
{
    taskENTER_CRITICAL(&s_mux);
    s_ip[0] = 0;                          // until the chosen machine is heard (again)
    taskEXIT_CRITICAL(&s_mux);
    int s = s_sock;
    if (s >= 0) shutdown(s, SHUT_RDWR);   // recv() returns, the task reconnects
}

static void link_task(void *arg)
{
    (void)arg;
    static uint8_t buf[2048];
    int backoff_ms = 1000;
    for (;;) {
        if (!mc_is(MC_NET) || link_is_up()) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
        char ip[16], desc[40];
        taskENTER_CRITICAL(&s_mux);
        strlcpy(ip, s_ip, sizeof(ip));
        uint16_t port = s_port;
        taskEXIT_CRITICAL(&s_mux);
        if (!ip[0]) {
            panel_model_set_link(PM_LINK_CONNECTING, "Waiting to hear it on the network");
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        snprintf(desc, sizeof(desc), "TCP %s:%u", ip, port);
        panel_model_set_link(PM_LINK_CONNECTING, desc);

        int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(port) };
        inet_aton(ip, &a.sin_addr);
        int one = 1;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        struct timeval tv = { .tv_sec = 10 };
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(s, (struct sockaddr *)&a, sizeof(a)) != 0) {
            close(s);
            vTaskDelay(pdMS_TO_TICKS(backoff_ms));
            if (backoff_ms < 10000) backoff_ms *= 2;
            continue;
        }
        backoff_ms = 1000;
        if (!mc_is(MC_NET) || strcmp(ip, s_ip)) { close(s); continue; }   // changed meanwhile
        s_sock = s;
        panel_model_set_link(PM_LINK_UP, desc);
        ESP_LOGI(TAG, "connected to Z1 %s", desc);
        if (s_state) s_state(true);
        for (;;) {
            int r = recv(s, buf, sizeof(buf), 0);
            if (r <= 0) break;
            if (s_rx) s_rx(buf, (size_t)r);
        }
        s_sock = -1;
        close(s);
        if (s_state) s_state(false);
        panel_model_set_link(PM_LINK_DOWN, "TCP: Z1 connection lost");
        ESP_LOGW(TAG, "Z1 connection closed");
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void tcp_start(link_rx_cb_t rx, link_state_cb_t state)
{
    s_rx = rx; s_state = state;
    psram_task(link_task, "link_tcp", 4096, NULL, 5, NULL);
}

const link_ops_t link_tcp = { tcp_start, tcp_is_up, tcp_reconnect, tcp_write, tcp_serial };

#endif // CONFIG_FILLA_PANEL_Z1_LINK_TCP

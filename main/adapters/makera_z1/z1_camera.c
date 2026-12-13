// NuVoxel Panel, Makera Z1 adapter: the camera relay.
//
// Makera's apps show the Z1's camera from a WebSocket on port 82 of the address they
// are connected to. Through the panel that address is the panel's, so the panel
// passes :82 through, byte for byte, to the Z1's own Wi-Fi address (the camera is
// Wi-Fi only: docs/FILLA-PANEL-MAKERA-Z1.md §1.2). Nothing here reads or changes
// what goes by, and nothing reaches the machine's controller.
#include "sdkconfig.h"
#include "psram_task.h"
#include "z1_camera.h"
#include "panel_model.h"
#include <string.h>
#include <stdlib.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#if CONFIG_FILLA_PANEL_Z1_CAMERA_RELAY
static const char *TAG = "z1cam";
#define PORT     CONFIG_FILLA_PANEL_Z1_CAMERA_PORT
#define MAX_PIPES 3

static volatile int s_pipes;

static void nodelay(int s)
{
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    struct timeval tv = { .tv_sec = 30 };    // a stalled side ends the pipe
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

// Connect to the Z1's camera, giving up after 3 s.
static int dial(const char *ip)
{
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(PORT) };
    if (inet_pton(AF_INET, ip, &a.sin_addr) != 1) return -1;
    int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s < 0) return -1;
    int fl = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, fl | O_NONBLOCK);
    int r = connect(s, (struct sockaddr *)&a, sizeof(a));
    if (r && errno == EINPROGRESS) {
        fd_set w; FD_ZERO(&w); FD_SET(s, &w);
        struct timeval tv = { .tv_sec = 3 };
        int err = 0; socklen_t el = sizeof(err);
        r = (select(s + 1, NULL, &w, NULL, &tv) == 1 && !getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) && !err) ? 0 : -1;
    }
    if (r) { close(s); return -1; }
    fcntl(s, F_SETFL, fl);
    return s;
}

static bool send_all(int s, const uint8_t *p, int n)
{
    while (n > 0) {
        int k = send(s, p, n, 0);
        if (k <= 0) return false;
        p += k; n -= k;
    }
    return true;
}

static void pipe_task(void *arg)
{
    int a = (int)(intptr_t)arg, b = -1;
    panel_model_t *m = malloc(sizeof(*m));
    char ip[16] = "";
    if (m) { panel_model_snapshot(m); strlcpy(ip, m->mach_wifi_ip, sizeof(ip)); free(m); }
    if (!ip[0]) ESP_LOGW(TAG, "camera: the Z1's Wi-Fi address is not known");
    else if ((b = dial(ip)) < 0) ESP_LOGW(TAG, "camera: cannot reach %s:%d", ip, PORT);
    uint8_t *buf = b >= 0 ? malloc(4096) : NULL;
    if (buf) {
        nodelay(a); nodelay(b);
        ESP_LOGI(TAG, "camera relayed to %s:%d", ip, PORT);
        for (;;) {
            fd_set r; FD_ZERO(&r); FD_SET(a, &r); FD_SET(b, &r);
            struct timeval tv = { .tv_sec = 60 };
            if (select((a > b ? a : b) + 1, &r, NULL, NULL, &tv) <= 0) break;   // a minute of nothing ends it
            int from = FD_ISSET(a, &r) ? a : b, to = from == a ? b : a;
            int n = recv(from, buf, 4096, 0);
            if (n <= 0 || !send_all(to, buf, n)) break;
        }
        free(buf);
        ESP_LOGI(TAG, "camera relay closed");
    }
    if (b >= 0) close(b);
    close(a);
    s_pipes--;
    vTaskDelete(NULL);
}

static void listen_task(void *arg)
{
    (void)arg;
    int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 2)) {
        ESP_LOGE(TAG, "cannot listen on :%d", PORT);
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "relaying the camera on :%d", PORT);
    for (;;) {
        int s = accept(ls, NULL, NULL);
        if (s < 0) continue;
        if (s_pipes >= MAX_PIPES || psram_task(pipe_task, "z1cam", 4096, (void *)(intptr_t)s, 4, NULL) != pdPASS) {
            close(s);
            continue;
        }
        s_pipes++;
    }
}

void z1_camera_start(void) { psram_task(listen_task, "z1cam_srv", 4096, NULL, 4, NULL); }
#else
void z1_camera_start(void) {}
#endif

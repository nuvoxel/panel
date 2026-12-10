// Remote gamepad interop driver: rgp.c over a real UDP socket with a scripted pad,
// for rgp-spinnvill.sh. Usage: rgp_udp <port> <key hex> <panel id>
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include "rgp.h"
#include "hmac_host.h"

static int fd; static struct sockaddr_in to;
static void snd(void *c, const uint8_t *b, size_t n) { (void)c; sendto(fd, b, n, 0, (struct sockaddr *)&to, sizeof to); }
static uint64_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

int main(int argc, char **argv)
{
    if (argc < 4) return 2;
    uint8_t key[16];
    if (!rgp_hex_key(argv[2], key)) return 2;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    fcntl(fd, F_SETFL, O_NONBLOCK);
    to.sin_family = AF_INET; to.sin_port = htons((uint16_t)atoi(argv[1])); to.sin_addr.s_addr = htonl(0x7F000001);
    rgp_t r; rgp_init(&r, snd, hmac_sha256_host, NULL);
    uint64_t t0 = ms();
    rgp_start(&r, argv[3], key, "0123456789abcdef", t0);
    rgp_pad_t pad = { .connected = false, .battery = -1, .rssi = RGP_RSSI_NONE };
    strcpy(pad.name, "Xbox Wireless Controller");
    int phase = -1;
    for (;;) {
        uint64_t now = ms(), el = now - t0;
        // script: 0-0.5 s no pad; 0.5-1.5 s pad centered; 1.5-2.5 s LB + left stick right;
        // 2.5 s pad lost; 3.0 s pad back; 3.5 s bye.
        int ph = el < 500 ? 0 : el < 1500 ? 1 : el < 2500 ? 2 : el < 3000 ? 3 : el < 3500 ? 4 : 5;
        if (ph != phase) {
            phase = ph;
            pad.connected = ph == 1 || ph == 2 || ph == 4;
            pad.battery = pad.connected ? 80 : -1; pad.rssi = pad.connected ? -61 : RGP_RSSI_NONE;
            pad.buttons = ph == 2 ? 1u << 4 : 0;
            pad.axes[0] = ph == 2 ? 0.75f : 0;
            printf("panel phase %d (linked=%d armed=%d sessions=%u tx=%u rx=%u bad=%u)\n", ph,
                   rgp_linked(&r, now), rgp_armed(&r, now), r.n_sessions, r.n_tx, r.n_rx, r.n_rx_bad);
            fflush(stdout);
            if (ph == 5) { rgp_stop(&r, now); break; }
        }
        uint8_t b[1500]; ssize_t n;
        while ((n = recv(fd, b, sizeof b, 0)) > 0) rgp_rx(&r, b, (size_t)n, ms());
        rgp_tick(&r, &pad, RGP_RSSI_NONE, ms());
        usleep(5000);
    }
    printf("panel done: sessions=%u tx=%u rx=%u bad=%u\n", r.n_sessions, r.n_tx, r.n_rx, r.n_rx_bad);
    return r.n_sessions == 1 && r.n_rx_bad == 0 ? 0 : 1;
}

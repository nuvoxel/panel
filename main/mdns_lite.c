// FillaPanel — minimal mDNS responder. See mdns_lite.h. Written for this panel
// (RFC 6762 subset: A records for one host name, multicast answers, announcements).
#include "mdns_lite.h"
#include "psram_task.h"
#include "eth.h"
#include "panel_wifi.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "lwip/sockets.h"
#include "lwip/inet.h"

static const char *TAG = "mdns";
#define MDNS_PORT 5353
#define MDNS_GROUP "224.0.0.251"

static int  s_sock = -1;
static char s_host[40];
static SemaphoreHandle_t s_mx;
static volatile bool s_announce;

static bool netif_ip(esp_netif_t *n, esp_netif_ip_info_t *ip)
{
    return n && esp_netif_get_ip_info(n, ip) == ESP_OK && ip->ip.addr;
}

// Encode "<host>.local" as DNS labels. Returns bytes written.
static int put_name(uint8_t *p, const char *host)
{
    int o = 0;
    size_t hl = strlen(host);
    p[o++] = (uint8_t)hl; memcpy(p + o, host, hl); o += (int)hl;
    p[o++] = 5; memcpy(p + o, "local", 5); o += 5;
    p[o++] = 0;
    return o;
}

static void send_answer(uint32_t addr_be, uint32_t if_addr_be)
{
    uint8_t b[128];
    char host[40];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(host, s_host, sizeof(host));
    xSemaphoreGive(s_mx);
    if (!host[0]) return;
    memset(b, 0, 12);
    b[2] = 0x84;                    // response, authoritative
    b[7] = 1;                       // ANCOUNT 1
    int o = 12 + put_name(b + 12, host);
    b[o++] = 0; b[o++] = 1;         // type A
    b[o++] = 0x80; b[o++] = 1;      // class IN, cache-flush
    b[o++] = 0; b[o++] = 0; b[o++] = 0x00; b[o++] = 120;   // TTL 120 s
    b[o++] = 0; b[o++] = 4;
    memcpy(b + o, &addr_be, 4); o += 4;
    struct in_addr ifa = { .s_addr = if_addr_be };
    setsockopt(s_sock, IPPROTO_IP, IP_MULTICAST_IF, &ifa, sizeof(ifa));
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(MDNS_PORT) };
    to.sin_addr.s_addr = inet_addr(MDNS_GROUP);
    sendto(s_sock, b, o, 0, (struct sockaddr *)&to, sizeof(to));
}

// Answer on every interface that has an address, each with its own address.
static void answer_all(void)
{
    esp_netif_ip_info_t ip;
    if (netif_ip(eth_netif(), &ip)) send_answer(ip.ip.addr, ip.ip.addr);
    if (netif_ip(panel_wifi_netif(), &ip)) send_answer(ip.ip.addr, ip.ip.addr);
}

// Answer on the interface whose subnet holds `from`, else on all.
static void answer_for(uint32_t from_be)
{
    esp_netif_t *ns[2] = { eth_netif(), panel_wifi_netif() };
    for (int i = 0; i < 2; i++) {
        esp_netif_ip_info_t ip;
        if (netif_ip(ns[i], &ip) && (from_be & ip.netmask.addr) == (ip.ip.addr & ip.netmask.addr)) {
            send_answer(ip.ip.addr, ip.ip.addr);
            return;
        }
    }
    answer_all();
}

// Does the query ask for our A record? Handles uncompressed question names (what
// resolvers send in queries).
static bool wants_us(const uint8_t *b, int n)
{
    if (n < 12 || (b[2] & 0x80)) return false;            // responses are not questions
    int qd = (b[4] << 8) | b[5];
    char host[40];
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(host, s_host, sizeof(host));
    xSemaphoreGive(s_mx);
    int o = 12;
    for (int q = 0; q < qd && o < n; q++) {
        char name[80]; int nl = 0;
        while (o < n && b[o]) {
            if (b[o] & 0xC0) { o = n; break; }                 // compressed: not supported, skip
            int l = b[o++];
            if (o + l > n || nl + l + 1 >= (int)sizeof(name)) { o = n; break; }
            if (nl) name[nl++] = '.';
            memcpy(name + nl, b + o, l); nl += l; o += l;
        }
        if (o + 5 > n) return false;
        name[nl] = 0;
        o++;                                                 // terminating zero
        int type = (b[o] << 8) | b[o + 1];
        o += 4;
        char want[56];
        snprintf(want, sizeof(want), "%s.local", host);
        if ((type == 1 || type == 255) && !strcasecmp(name, want)) return true;
    }
    return false;
}

static void mdns_task(void *arg)
{
    (void)arg;
    uint8_t b[512];
    int announced_for = 0;
    for (;;) {
        if (s_announce) {
            s_announce = false;
            announced_for = 2;                                // RFC 6762 §8.3: at least twice
        }
        if (announced_for) { answer_all(); announced_for--; }
        struct sockaddr_in from; socklen_t fl = sizeof(from);
        int r = recvfrom(s_sock, b, sizeof(b), 0, (struct sockaddr *)&from, &fl);
        if (r > 0 && wants_us(b, r)) answer_for(from.sin_addr.s_addr);
    }
}

void mdns_lite_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    int one = 1;
    setsockopt(s_sock, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(MDNS_PORT), .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(s_sock, (struct sockaddr *)&a, sizeof(a)) != 0) { ESP_LOGW(TAG, "bind :5353 failed"); return; }
    uint8_t ttl = 255;
    setsockopt(s_sock, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    struct timeval tv = { .tv_sec = 1 };
    setsockopt(s_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    psram_task(mdns_task, "mdns", 4096, NULL, 3, NULL);
}

void mdns_lite_announce(void)
{
    if (s_sock < 0) return;
    // (Re)join the group on every interface with an address; harmless if already joined.
    esp_netif_t *ns[2] = { eth_netif(), panel_wifi_netif() };
    for (int i = 0; i < 2; i++) {
        esp_netif_ip_info_t ip;
        if (!netif_ip(ns[i], &ip)) continue;
        struct ip_mreq mr = { .imr_multiaddr.s_addr = inet_addr(MDNS_GROUP), .imr_interface.s_addr = ip.ip.addr };
        setsockopt(s_sock, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mr, sizeof(mr));
    }
    s_announce = true;
}

void mdns_lite_set_hostname(const char *host)
{
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_host, host, sizeof(s_host));
    xSemaphoreGive(s_mx);
    ESP_LOGI(TAG, "%s.local", host);
    mdns_lite_announce();
}

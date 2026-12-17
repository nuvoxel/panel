// NuVoxel Panel — an Elegoo SDCP printer on the network (see gw_sdcp.h).
#include "gw_sdcp.h"
#include "sdcp_proto.h"
#include "fiq_report.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_log.h"
#include "mbedtls/base64.h"

static const char *TAG = "gw_sdcp";

#define RX_CAP          4096          // a status is about 1 KB; a longer frame is skipped
#define DISCOVERY_PORT  3000
#define DISCOVERY_MAX   2048
#define RETRY_FIRST_US  10000000LL    // a printer that did not answer: once more after 10 s,
#define RETRY_US        30000000LL    // then every 30 s
#define PING_US         20000000LL    // the printer closes a socket silent for 60 s
#define ASK_US          60000000LL    // the status, should the printer not push it
#define ATTRS_US        600000000LL   // the name and firmware, every 10 min
#define FIRST_STATUS_US 10000000LL    // connected and no status for this long: say so
#define SILENT_US       90000000LL    // nothing from the printer for this long: reconnect
#define REPORT_MIN_US   5000000LL     // at most every 5 s while it changes
#define REPORT_MAX_US   30000000LL    // and every 30 s when it does not

struct gw_sdcp {
    char    id[40], ip[16];
    int     port;
    int     fd;                      // -1 when not connected
    int     fails;                   // connects that failed in a row
    int64_t next_try_us, open_us, rx_us, ping_us, ask_us, attrs_us, sent_us;
    char    mainboard[40];           // the printer's id, which every request names
    char   *status, *attrs;          // the latest of each, as JSON (sdcp_proto.h)
    bool    dirty;
    uint8_t *rx;
    size_t  rx_len;
    uint64_t skip;                   // bytes of a frame too long to keep, still to drop
};

static bool addr_of(const char *ip, int port, struct sockaddr_in *a)
{
    memset(a, 0, sizeof(*a));
    a->sin_family = AF_INET;
    a->sin_port = htons(port);
    return inet_pton(AF_INET, ip, &a->sin_addr) == 1;
}

static bool send_all(int fd, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n) {
        int k = send(fd, b, n, 0);
        if (k <= 0) return false;
        b += k; n -= (size_t)k;
    }
    return true;
}

static void drop(gw_sdcp_t *s, const char *why)
{
    if (s->fd >= 0) {
        close(s->fd);
        ESP_LOGW(TAG, "%s: disconnected (%s)", s->ip, why);
    }
    s->fd = -1;
    s->rx_len = 0;
    s->skip = 0;
    s->dirty = true;
    s->next_try_us = esp_timer_get_time() + RETRY_FIRST_US;
}

static bool send_frame(gw_sdcp_t *s, uint8_t opcode, const void *payload, size_t len)
{
    uint8_t f[352], mask[4];
    esp_fill_random(mask, sizeof(mask));
    size_t n = ws_frame(f, sizeof(f), opcode, payload, len, mask);
    if (!n || !send_all(s->fd, f, n)) { drop(s, "sending failed"); return false; }
    return true;
}

static void ask(gw_sdcp_t *s, int cmd)
{
    if (s->fd < 0 || !s->mainboard[0]) return;
    uint8_t r[16];
    char rid[33], js[320];
    esp_fill_random(r, sizeof(r));
    for (int i = 0; i < 16; i++) snprintf(rid + 2 * i, 3, "%02x", r[i]);
    int n = sdcp_request(js, sizeof(js), cmd, s->mainboard, rid, (long)time(NULL));
    if (n) send_frame(s, WS_TEXT, js, (size_t)n);
}

static void take(gw_sdcp_t *s, const char *msg, size_t len)
{
    bool had_id = s->mainboard[0];
    if (sdcp_take(msg, len, &s->status, &s->attrs, s->mainboard, sizeof(s->mainboard))) s->dirty = true;
    if (!had_id && s->mainboard[0]) ESP_LOGI(TAG, "%s: mainboard %s", s->ip, s->mainboard);
}

// Ask the printer who it is: "M99999" to its UDP port 3000, answered with its
// MainboardID (and, on older firmware, its status). Waits up to a second.
static void discover(gw_sdcp_t *s)
{
    struct sockaddr_in a;
    if (!addr_of(s->ip, DISCOVERY_PORT, &a)) return;
    int u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (u < 0) return;
    struct timeval tv = { .tv_sec = 1 };
    setsockopt(u, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    // Its own buffer: s->rx may already hold the start of a frame.
    char *buf = malloc(DISCOVERY_MAX);
    if (buf && sendto(u, "M99999", 6, 0, (struct sockaddr *)&a, sizeof(a)) == 6) {
        int k = recv(u, buf, DISCOVERY_MAX, 0);
        if (k > 0) take(s, buf, (size_t)k);
    }
    free(buf);
    close(u);
}

// Connect and upgrade to a WebSocket. Waits: 3 s for the connection, 2 s for the answer.
static bool open_ws(gw_sdcp_t *s)
{
    struct sockaddr_in a;
    if (!addr_of(s->ip, s->port, &a)) return false;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return false;
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int r = connect(fd, (struct sockaddr *)&a, sizeof(a));
    if (r && errno == EINPROGRESS) {
        fd_set w; FD_ZERO(&w); FD_SET(fd, &w);
        struct timeval tv = { .tv_sec = 3 };
        int err = 0; socklen_t el = sizeof(err);
        r = (select(fd + 1, NULL, &w, NULL, &tv) == 1 && !getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) && !err) ? 0 : -1;
    }
    if (r) { close(fd); return false; }
    fcntl(fd, F_SETFL, fl);
    struct timeval tv = { .tv_sec = 3 };
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    uint8_t rnd[16];
    unsigned char key[32];
    size_t klen = 0;
    char req[256];
    esp_fill_random(rnd, sizeof(rnd));
    if (mbedtls_base64_encode(key, sizeof(key), &klen, rnd, sizeof(rnd))) { close(fd); return false; }
    key[klen] = 0;
    int n = ws_upgrade_req(req, sizeof(req), s->ip, s->port, "/websocket", (const char *)key);
    if (!n || !send_all(fd, req, (size_t)n)) { close(fd); return false; }

    // The answer's headers; whatever follows them is the first frame.
    size_t got = 0;
    char *end = NULL;
    int64_t until = esp_timer_get_time() + 2000000;
    while (!end && got < RX_CAP - 1 && esp_timer_get_time() < until) {
        fd_set rd; FD_ZERO(&rd); FD_SET(fd, &rd);
        struct timeval w = { .tv_usec = 200000 };
        if (select(fd + 1, &rd, NULL, NULL, &w) <= 0) continue;
        int k = recv(fd, s->rx + got, RX_CAP - 1 - got, 0);
        if (k <= 0) break;
        got += (size_t)k;
        s->rx[got] = 0;
        end = strstr((char *)s->rx, "\r\n\r\n");
    }
    if (!end || !ws_upgrade_ok((char *)s->rx)) { close(fd); return false; }
    size_t head = (size_t)(end + 4 - (char *)s->rx);
    s->rx_len = got - head;
    memmove(s->rx, s->rx + head, s->rx_len);
    s->fd = fd;
    return true;
}

static void connect_now(gw_sdcp_t *s)
{
    int64_t now = esp_timer_get_time();
    if (!open_ws(s)) {
        s->fails++;
        s->next_try_us = now + (s->fails < 2 ? RETRY_FIRST_US : RETRY_US);
        s->dirty = true;
        if (s->fails == 2) ESP_LOGW(TAG, "%s: no answer on port %d", s->ip, s->port);
        return;
    }
    // Only now that it answers: a printer that is off would cost a second here too.
    if (!s->mainboard[0]) discover(s);
    ESP_LOGI(TAG, "%s: connected for machine %s", s->ip, s->id);
    s->fails = 0;
    s->open_us = s->rx_us = s->ping_us = s->ask_us = s->attrs_us = esp_timer_get_time();
    ask(s, SDCP_CMD_ATTRS);
    ask(s, SDCP_CMD_STATUS);
}

// Whole frames out of what has arrived.
static void frames(gw_sdcp_t *s)
{
    for (;;) {
        ws_head_t h;
        int hl = ws_frame_head(s->rx, s->rx_len, &h);
        if (!hl) return;
        if (h.len > RX_CAP - 16) {
            // Too long to keep (a file list, say): drop it as it arrives.
            uint64_t all = (uint64_t)hl + h.len;
            if (all > s->rx_len) { s->skip = all - s->rx_len; s->rx_len = 0; return; }
            memmove(s->rx, s->rx + all, s->rx_len - (size_t)all);
            s->rx_len -= (size_t)all;
            continue;
        }
        size_t all = (size_t)hl + (size_t)h.len;
        if (s->rx_len < all) return;
        uint8_t *p = s->rx + hl;
        if (h.masked) for (size_t i = 0; i < h.len; i++) p[i] ^= h.mask[i & 3];
        if (h.opcode == WS_CLOSE) { drop(s, "the printer closed it"); return; }
        if (h.opcode == WS_PING) { if (!send_frame(s, WS_PONG, p, h.len > 125 ? 125 : (size_t)h.len)) return; }
        else if (h.opcode == WS_TEXT && h.fin) take(s, (const char *)p, (size_t)h.len);
        memmove(s->rx, s->rx + all, s->rx_len - all);
        s->rx_len -= all;
    }
}

static void read_some(gw_sdcp_t *s)
{
    // What came in the same packet as the upgrade's answer is already here.
    if (s->rx_len && !s->skip) frames(s);
    for (int i = 0; i < 8 && s->fd >= 0; i++) {
        if (s->rx_len >= RX_CAP) { drop(s, "a frame did not parse"); return; }
        int k = recv(s->fd, s->rx + s->rx_len, RX_CAP - s->rx_len, MSG_DONTWAIT);
        if (k == 0) { drop(s, "the printer closed it"); return; }
        if (k < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) drop(s, "the connection broke");
            return;
        }
        s->rx_us = esp_timer_get_time();
        size_t n = (size_t)k;
        if (s->skip) {
            size_t d = s->skip < n ? (size_t)s->skip : n;
            s->skip -= d;
            n -= d;
            memmove(s->rx + s->rx_len, s->rx + s->rx_len + d, n);
        }
        s->rx_len += n;
        frames(s);
    }
}

gw_sdcp_t *gw_sdcp_start(const char *machine_id, const char *ip, int port)
{
    gw_sdcp_t *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->rx = malloc(RX_CAP);
    if (!s->rx) { free(s); return NULL; }
    snprintf(s->id, sizeof(s->id), "%s", machine_id);
    snprintf(s->ip, sizeof(s->ip), "%s", ip);
    s->port = port;
    s->fd = -1;
    s->dirty = true;
    return s;
}

void gw_sdcp_stop(gw_sdcp_t *s)
{
    if (!s) return;
    if (s->fd >= 0) close(s->fd);
    free(s->rx);
    free(s->status);
    free(s->attrs);
    free(s);
}

void gw_sdcp_tick(gw_sdcp_t *s)
{
    if (!s) return;
    int64_t now = esp_timer_get_time();
    if (s->fd < 0 && now >= s->next_try_us) connect_now(s);
    if (s->fd >= 0) read_some(s);
    now = esp_timer_get_time();
    if (s->fd >= 0 && now - s->rx_us > SILENT_US) drop(s, "the printer went silent");
    if (s->fd >= 0 && now - s->ping_us > PING_US) { s->ping_us = now; send_frame(s, WS_TEXT, "ping", 4); }
    if (s->fd >= 0 && now - s->ask_us > ASK_US) { s->ask_us = now; ask(s, SDCP_CMD_STATUS); }
    if (s->fd >= 0 && now - s->attrs_us > ATTRS_US) { s->attrs_us = now; ask(s, SDCP_CMD_ATTRS); }

    bool due = (s->dirty && now - s->sent_us >= REPORT_MIN_US) || now - s->sent_us >= REPORT_MAX_US;
    if (!due) return;
    char ch[64];
    snprintf(ch, sizeof(ch), "machine/%s", s->id);
    char *js = NULL;
    if (s->fd < 0) {
        // A dropped socket or one failed connect may be a printer that is busy:
        // say offline once it has not answered twice.
        if (s->fails < 2) return;
        js = strdup("{\"state\":\"offline\",\"message\":\"The panel cannot reach the printer\"}");
    } else if (!s->status) {
        // Just connected: the status is on its way.
        if (now - s->open_us < FIRST_STATUS_US) return;
        js = strdup("{\"state\":\"offline\",\"message\":\"Waiting for the printer's first status\"}");
    } else {
        js = sdcp_relay_json(s->status, s->attrs);
    }
    if (js && fiq_report_publish(ch, js, 0, false)) { s->dirty = false; s->sent_us = now; }
    free(js);
}

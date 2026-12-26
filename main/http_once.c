// NuVoxel Panel — one bounded HTTP POST (see http_once.h).
#include "http_once.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include "esp_timer.h"

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

// The end of the line at p (its CR or LF), or NULL when it is not all there.
static const char *eol(const char *p, const char *end, const char **next)
{
    const char *n = memchr(p, '\n', (size_t)(end - p));
    if (!n) return NULL;
    *next = n + 1;
    return n > p && n[-1] == '\r' ? n - 1 : n;
}

// A chunked body, checked to its end and then joined. 1 done, 0 more to come, -1 bad.
static int chunks(char *b, const char *end, size_t *len)
{
    for (int join = 0; join < 2; join++) {
        const char *p = b, *next;
        char *w = b;
        for (;;) {
            const char *e = eol(p, end, &next);
            if (!e) return end - p > 32 ? -1 : 0;
            size_t n = 0;
            int digits = 0;
            for (; p < e; p++, digits++) {
                int c = *p | 0x20, v = *p >= '0' && *p <= '9' ? *p - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                if (v < 0) break;
                if (digits == 6) return -1;
                n = n * 16 + (size_t)v;
            }
            if (!digits || (p < e && *p != ';' && *p != ' ')) return -1;
            p = next;
            if (!n) break;
            if ((size_t)(end - p) < n) return 0;
            if (join) { memmove(w, p, n); w += n; }
            p += n;
            e = eol(p, end, &next);
            if (!e) return end - p > 1 ? -1 : 0;
            if (e != p) return -1;
            p = next;
        }
        *len = (size_t)(w - b);
    }
    return 1;
}

int http_once_parse(char *buf, size_t n, int eof, char **body, size_t *len)
{
    const char *end = buf + n, *p = buf, *next, *e;
    int more = eof ? HTTP_ONCE_BAD : 0;
    for (;;) {
        if (!(e = eol(p, end, &next))) return more;
        if (e - p < 12 || memcmp(p, "HTTP/1.", 7) || p[8] != ' ') return HTTP_ONCE_BAD;
        int st = 0;
        for (int i = 9; i < 12; i++) {
            if (p[i] < '0' || p[i] > '9') return HTTP_ONCE_BAD;
            st = st * 10 + p[i] - '0';
        }
        if (st < 100) return HTTP_ONCE_BAD;
        long want = -1;
        bool chunked = false;
        for (p = next; (e = eol(p, end, &next)) && e != p; p = next) {
            size_t l = (size_t)(e - p);
            if (l >= 15 && !strncasecmp(p, "Content-Length:", 15)) {
                const char *v = p + 15;
                while (v < e && *v == ' ') v++;
                if (v == e) return HTTP_ONCE_BAD;
                for (want = 0; v < e && *v >= '0' && *v <= '9'; v++)
                    if ((want = want * 10 + *v - '0') > 1000000) return HTTP_ONCE_BAD;
                while (v < e && *v == ' ') v++;
                if (v != e) return HTTP_ONCE_BAD;
            } else if (l >= 18 && !strncasecmp(p, "Transfer-Encoding:", 18)) {
                const char *v = p + 18;
                while (v < e && *v == ' ') v++;
                if (e - v < 7 || strncasecmp(v, "chunked", 7)) return HTTP_ONCE_BAD;
                chunked = true;
            }
        }
        if (!e) return more;
        p = next;
        if (st < 200) continue;                    // "100 Continue": the answer is behind it
        *body = buf + (p - buf);
        size_t have = (size_t)(end - p);
        if (chunked) {
            int r = chunks(*body, end, len);
            return r > 0 ? st : r < 0 ? HTTP_ONCE_BAD : more;
        }
        if (want >= 0) {
            if (have < (size_t)want) return more;
            *len = (size_t)want;
            return st;
        }
        *len = have;                               // no length given: it ends with the connection
        return eof ? st : 0;
    }
}

// Wait for the socket, up to `until`.
static bool ready(int fd, bool write, int64_t until)
{
    int64_t left = until - esp_timer_get_time();
    if (left <= 0) return false;
    fd_set s;
    FD_ZERO(&s);
    FD_SET(fd, &s);
    struct timeval tv = { .tv_sec = left / 1000000, .tv_usec = left % 1000000 };
    return select(fd + 1, write ? NULL : &s, write ? &s : NULL, NULL, &tv) == 1;
}

static bool send_until(int fd, const char *p, size_t n, int64_t until)
{
    while (n) {
        if (!ready(fd, true, until)) return false;
        ssize_t k = send(fd, p, n, MSG_NOSIGNAL);
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (k <= 0) return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static int exchange(int fd, const struct sockaddr_in *a, const char *head, size_t hn, const char *json,
                    int64_t until, char *buf, size_t cap, char **body, size_t *len)
{
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return HTTP_ONCE_NO_ANSWER;
    if (connect(fd, (const struct sockaddr *)a, sizeof(*a))) {
        int err = 0;
        socklen_t el = sizeof(err);
        if (errno != EINPROGRESS || !ready(fd, true, until) ||
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) || err) return HTTP_ONCE_NO_ANSWER;
    }
    if (!send_until(fd, head, hn, until) || !send_until(fd, json, strlen(json), until)) return HTTP_ONCE_NO_ANSWER;
    size_t got = 0;
    for (;;) {
        if (got == cap) return HTTP_ONCE_BAD;
        if (!ready(fd, false, until)) return HTTP_ONCE_NO_ANSWER;
        ssize_t k = recv(fd, buf + got, cap - got, 0);
        if (k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        if (k < 0 || (k == 0 && !got)) return HTTP_ONCE_NO_ANSWER;
        got += (size_t)k;
        int st = http_once_parse(buf, got, k == 0, body, len);
        if (st) return st;
    }
}

int http_once_post(const char *ip, int port, const char *path, const char *json, int ms,
                   char *buf, size_t cap, char **body, size_t *len)
{
    int64_t until = esp_timer_get_time() + ms * 1000LL;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "POST %s HTTP/1.1\r\nHost: %s:%d\r\nContent-Type: application/json\r\nAccept: application/json\r\n"
                     "Content-Length: %u\r\nConnection: close\r\n\r\n", path, ip, port, (unsigned)strlen(json));
    if (n <= 0 || n >= (int)sizeof(head) || inet_pton(AF_INET, ip, &a.sin_addr) != 1) return HTTP_ONCE_NO_ANSWER;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd < 0) return HTTP_ONCE_NO_ANSWER;
    int st = exchange(fd, &a, head, (size_t)n, json, until, buf, cap, body, len);
    close(fd);
    return st;
}

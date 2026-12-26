// Host checks of http_once.c: the parser on whole and cut answers, and the exchange with a
// local server that answers well, slowly, for ever, or not at all.
#include <arpa/inet.h>
#include <assert.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "esp_timer.h"
#include "http_once.h"

static char *body;
static size_t len;

static int parse(const char *t, int eof)
{
    static char *b;
    free(b);
    size_t n = strlen(t);
    b = malloc(n ? n : 1);          // exactly as long: an overrun shows under a sanitizer
    memcpy(b, t, n);
    return http_once_parse(b, n, eof, &body, &len);
}
static int is(const char *want) { return len == strlen(want) && !memcmp(body, want, len); }

enum { GOOD, CHUNKED, SILENT, DRIP, DRIP_HEAD, FLOOD, HANGUP, CUT, REDIRECT };
typedef struct { int mode, fd, port, hits; char req[1024]; pthread_t t; } srv_t;

static void say(int c, const char *s) { if (send(c, s, strlen(s), 0) < 0) return; }

static void *serve(void *arg)
{
    srv_t *s = arg;
    int c = accept(s->fd, NULL, NULL);
    if (c < 0) return NULL;
    s->hits++;
    size_t n = 0;
    ssize_t k;
    while (!strstr(s->req, "}") && (k = recv(c, s->req + n, sizeof(s->req) - 1 - n, 0)) > 0) n += (size_t)k;
    switch (s->mode) {
    case GOOD: say(c, "HTTP/1.1 200 OK\r\nContent-Length: 8\r\n\r\n{\"a\""); usleep(50000); say(c, ":12}"); break;
    case CHUNKED: say(c, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\n{\"a\""); usleep(50000); say(c, "\r\n4\r\n:12}\r\n0\r\n\r\n"); break;
    case SILENT: usleep(900000); break;
    case DRIP: say(c, "HTTP/1.1 200 OK\r\n\r\n"); for (int i = 0; i < 20; i++) { say(c, "1"); usleep(50000); } break;
    case DRIP_HEAD: for (int i = 0; i < 20; i++) { say(c, !i ? "HTTP/1.1 200 OK\r\nX: " : "1"); usleep(50000); } break;
    case FLOOD: say(c, "HTTP/1.1 200 OK\r\n\r\n"); for (int i = 0; i < 5000; i++) if (send(c, "xxxxxxxxxxxxxxxx", 16, 0) < 0) break; break;
    case HANGUP: break;
    case CUT: say(c, "HTTP/1.1 200 OK\r\nContent-Length: 50\r\n\r\n{\"a\""); break;
    case REDIRECT: say(c, "HTTP/1.1 302 Found\r\nLocation: http://127.0.0.1:1/\r\nContent-Length: 0\r\n\r\n"); break;
    }
    close(c);
    return NULL;
}

static int ask(srv_t *s, int mode, int ms, char *buf, size_t cap, int *took)
{
    memset(s, 0, sizeof(*s));
    s->mode = mode;
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof(a);
    s->fd = socket(AF_INET, SOCK_STREAM, 0);
    assert(s->fd >= 0 && !bind(s->fd, (struct sockaddr *)&a, sizeof(a)) && !listen(s->fd, 1));
    assert(!getsockname(s->fd, (struct sockaddr *)&a, &al));
    s->port = ntohs(a.sin_port);
    assert(!pthread_create(&s->t, NULL, serve, s));
    int64_t t = esp_timer_get_time();
    int st = http_once_post("127.0.0.1", s->port, "/detail", "{\"x\":1}", ms, buf, cap, &body, &len);
    *took = (int)((esp_timer_get_time() - t) / 1000);
    pthread_join(s->t, NULL);
    close(s->fd);
    return st;
}

int main(void)
{
    signal(SIGPIPE, SIG_IGN);
    // Every cut of an answer is "more to come", or bad once the other end has closed.
    static const char *const whole[] = {
        "HTTP/1.1 200 OK\r\nServer: x\r\ncontent-length:  8 \r\n\r\n{\"a\":12}",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n4\r\n{\"a\"\r\n4;x=y\r\n:12}\r\n0\r\n",
        "HTTP/1.1 100 Continue\r\n\r\nHTTP/1.0 200 OK\r\nContent-Length: 8\r\n\r\n{\"a\":12}",
    };
    for (size_t i = 0; i < sizeof(whole) / sizeof(*whole); i++) {
        char t[256];
        strcpy(t, whole[i]);
        assert(parse(t, 0) == 200 && is("{\"a\":12}"));
        for (size_t n = strlen(t) - 1; n > 0; n--) {
            t[n] = 0;
            assert(parse(t, 0) == 0 && parse(t, 1) == HTTP_ONCE_BAD);
        }
    }
    // No length: the body ends with the connection.
    assert(parse("HTTP/1.0 200 OK\n\nabc", 0) == 0 && parse("HTTP/1.0 200 OK\n\nabc", 1) == 200 && is("abc"));
    assert(parse("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n", 0) == 404 && len == 0);
    static const char *const bad[] = {
        "SSH-2.0-dropbear\r\n", "HTTP/1.1 abc\r\n\r\n", "HTTP/1.1 099 x\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: -1\r\n\r\n", "HTTP/1.1 200 OK\r\nContent-Length: 99999999999999999999\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length:\r\n\r\n", "HTTP/1.1 200 OK\r\nTransfer-Encoding: gzip\r\n\r\n",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nzz\r\n", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\nfffffffff\r\n",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nabcd\r\n0\r\n",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) assert(parse(bad[i], 0) == HTTP_ONCE_BAD);

    static srv_t s;
    char buf[2048];
    int ms;
    assert(ask(&s, GOOD, 2000, buf, sizeof(buf), &ms) == 200 && is("{\"a\":12}"));
    assert(!strncmp(s.req, "POST /detail HTTP/1.1\r\n", 23) && strstr(s.req, "\r\nContent-Type: application/json\r\n"));
    assert(strstr(s.req, "\r\nContent-Length: 7\r\n") && strstr(s.req, "\r\n\r\n{\"x\":1}"));
    assert(ask(&s, CHUNKED, 2000, buf, sizeof(buf), &ms) == 200 && is("{\"a\":12}"));
    // The limit is for the whole exchange, however the bytes come.
    assert(ask(&s, SILENT, 300, buf, sizeof(buf), &ms) == HTTP_ONCE_NO_ANSWER && ms >= 290 && ms < 700);
    assert(ask(&s, DRIP, 300, buf, sizeof(buf), &ms) == HTTP_ONCE_NO_ANSWER && ms >= 290 && ms < 700);
    assert(ask(&s, DRIP_HEAD, 300, buf, sizeof(buf), &ms) == HTTP_ONCE_NO_ANSWER && ms >= 290 && ms < 700);
    assert(ask(&s, FLOOD, 2000, buf, sizeof(buf), &ms) == HTTP_ONCE_BAD && ms < 1000);
    assert(ask(&s, HANGUP, 2000, buf, sizeof(buf), &ms) == HTTP_ONCE_NO_ANSWER && ms < 1000);
    assert(ask(&s, CUT, 2000, buf, sizeof(buf), &ms) == HTTP_ONCE_BAD && ms < 1000);
    assert(ask(&s, REDIRECT, 2000, buf, sizeof(buf), &ms) == 302 && s.hits == 1);
    // Nobody there, and not an address.
    assert(http_once_post("127.0.0.1", s.port, "/detail", "{}", 500, buf, sizeof(buf), &body, &len) == HTTP_ONCE_NO_ANSWER);
    assert(http_once_post("printer.local", 80, "/detail", "{}", 500, buf, sizeof(buf), &body, &len) == HTTP_ONCE_NO_ANSWER);
    puts("http once: all ok");
    return 0;
}

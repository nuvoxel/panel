// NuVoxel Panel — one small HTTP POST to a device on the owner's network, bounded as a
// whole: in bytes (headers included) and in time. esp_http_client's timeout is for each
// read, so a device that sends a byte now and then could hold the gateway's one task, and
// every other machine's poll with it. It follows no redirect and opens no second
// connection. Plain sockets: test/host runs it against a local server.
#pragma once
#include <stddef.h>

#define HTTP_ONCE_NO_ANSWER 0     // not reached, or no whole answer in time
#define HTTP_ONCE_BAD      -1     // not HTTP, cut short, or longer than the buffer

// POST `json` to http://<ip>:<port><path>, all within `ms`. The HTTP status, or one of
// the above. On a status, *body and *len are the answer's body, inside `buf`.
int http_once_post(const char *ip, int port, const char *path, const char *json, int ms,
                   char *buf, size_t cap, char **body, size_t *len);

// Pure: a whole answer in buf[0..n)? `eof`: the other end has closed. 0: more to come;
// otherwise the status or HTTP_ONCE_BAD. A chunked body is put together in place, once
// all of it is there.
int http_once_parse(char *buf, size_t n, int eof, char **body, size_t *len);

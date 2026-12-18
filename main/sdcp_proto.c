// NuVoxel Panel — SDCP and its WebSocket framing (see sdcp_proto.h).
#include "sdcp_proto.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"

// ── WebSocket ────────────────────────────────────────────────────────────────
int ws_frame_head(const uint8_t *buf, size_t n, ws_head_t *h)
{
    if (n < 2) return 0;
    int at = 2;
    uint64_t len = buf[1] & 0x7F;
    if (len == 126) {
        if (n < 4) return 0;
        len = ((uint64_t)buf[2] << 8) | buf[3];
        at = 4;
    } else if (len == 127) {
        if (n < 10) return 0;
        len = 0;
        for (int i = 0; i < 8; i++) len = (len << 8) | buf[2 + i];
        at = 10;
    }
    bool masked = buf[1] & 0x80;
    if (masked && n < (size_t)at + 4) return 0;
    h->fin = buf[0] & 0x80;
    h->opcode = buf[0] & 0x0F;
    h->masked = masked;
    memset(h->mask, 0, 4);
    if (masked) { memcpy(h->mask, buf + at, 4); at += 4; }
    h->len = len;
    return at;
}

size_t ws_frame(uint8_t *out, size_t cap, uint8_t opcode, const void *payload, size_t len, const uint8_t mask[4])
{
    if (len > 0xFFFF) return 0;
    size_t head = len < 126 ? 2 : 4;
    if (cap < head + 4 + len) return 0;
    out[0] = 0x80 | (opcode & 0x0F);
    if (len < 126) out[1] = 0x80 | (uint8_t)len;
    else { out[1] = 0x80 | 126; out[2] = (uint8_t)(len >> 8); out[3] = (uint8_t)len; }
    memcpy(out + head, mask, 4);
    const uint8_t *p = payload;
    for (size_t i = 0; i < len; i++) out[head + 4 + i] = p[i] ^ mask[i & 3];
    return head + 4 + len;
}

int ws_upgrade_req(char *out, size_t cap, const char *host, int port, const char *path, const char *key)
{
    int n = snprintf(out, cap,
                     "GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                     path, host, port, key);
    return n > 0 && (size_t)n < cap ? n : 0;
}

bool ws_upgrade_ok(const char *resp)
{
    return !strncmp(resp, "HTTP/1.1 101", 12) || !strncmp(resp, "HTTP/1.0 101", 12);
}

// ── SDCP ─────────────────────────────────────────────────────────────────────
// A MainboardID goes into a topic and a JSON string as it is: hex digits on every
// printer seen, letters and digits allowed.
static bool id_ok(const char *s)
{
    size_t n = strlen(s);
    if (n < 4 || n > 39) return false;
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)s[i])) return false;
    return true;
}

static void take_id(const cJSON *o, char *mainboard, size_t mcap)
{
    const cJSON *id = cJSON_GetObjectItem(o, "MainboardID");
    if (cJSON_IsString(id) && id_ok(id->valuestring) && strlen(id->valuestring) < mcap) strcpy(mainboard, id->valuestring);
}

static void replace(char **slot, char *js)
{
    if (!js) return;
    free(*slot);
    *slot = js;
}

// The status as sent, or only the two things every printer has when it is very long.
static char *status_json(const cJSON *st)
{
    char *js = cJSON_PrintUnformatted(st);
    if (!js || strlen(js) <= SDCP_STATUS_MAX) return js;
    free(js);
    cJSON *cut = cJSON_CreateObject();
    const cJSON *cur = cJSON_GetObjectItem(st, "CurrentStatus"), *info = cJSON_GetObjectItem(st, "PrintInfo");
    if (cur) cJSON_AddItemToObject(cut, "CurrentStatus", cJSON_Duplicate(cur, true));
    if (info) cJSON_AddItemToObject(cut, "PrintInfo", cJSON_Duplicate(info, true));
    js = cJSON_PrintUnformatted(cut);
    cJSON_Delete(cut);
    if (js && strlen(js) > SDCP_STATUS_MAX) { free(js); js = NULL; }
    return js;
}

// What says which printer it is, and the film's rated life; the rest of the attributes (stream counts, part
// states, time-lapse positions) stays on the printer.
static char *attrs_json(const cJSON *a)
{
    static const char *const keep[] = { "Name", "MachineName", "BrandName", "ProtocolVersion",
                                        "FirmwareVersion", "MainboardID", "Resolution", "XYZsize" };
    cJSON *r = cJSON_CreateObject();
    for (size_t i = 0; i < sizeof(keep) / sizeof(keep[0]); i++) {
        const cJSON *v = cJSON_GetObjectItem(a, keep[i]);
        if (cJSON_IsString(v) && strlen(v->valuestring) <= 64) cJSON_AddStringToObject(r, keep[i], v->valuestring);
    }
    // And the release film's rated life in layers, a number: nuvoxel.com warns when
    // the film is due against it (the owner's own limit wins).
    static const char *const keep_num[] = { "ReleaseFilmMax" };
    for (size_t i = 0; i < sizeof(keep_num) / sizeof(keep_num[0]); i++) {
        const cJSON *v = cJSON_GetObjectItem(a, keep_num[i]);
        if (cJSON_IsNumber(v)) cJSON_AddNumberToObject(r, keep_num[i], v->valuedouble);
    }
    char *js = r->child ? cJSON_PrintUnformatted(r) : NULL;
    cJSON_Delete(r);
    return js;
}

int sdcp_take(const char *msg, size_t len, char **status, char **attrs, char *mainboard, size_t mcap)
{
    cJSON *root = cJSON_ParseWithLength(msg, len);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return 0; }
    int got = 0;
    const cJSON *data = cJSON_GetObjectItem(root, "Data");
    const cJSON *in[2] = { root, cJSON_IsObject(data) ? data : NULL };
    for (int i = 0; i < 2; i++) {
        if (!in[i]) continue;
        take_id(in[i], mainboard, mcap);
        const cJSON *st = cJSON_GetObjectItem(in[i], "Status"), *at = cJSON_GetObjectItem(in[i], "Attributes");
        if (cJSON_IsObject(st)) {
            char *js = status_json(st);
            if (js) { replace(status, js); got |= SDCP_HAS_STATUS; }
        }
        if (cJSON_IsObject(at)) {
            take_id(at, mainboard, mcap);
            char *js = attrs_json(at);
            if (js) { replace(attrs, js); got |= SDCP_HAS_ATTRS; }
        }
    }
    // The answer to M99999 has the attributes loose in Data.
    if (!(got & SDCP_HAS_ATTRS) && in[1] && cJSON_IsString(cJSON_GetObjectItem(in[1], "MachineName"))) {
        char *js = attrs_json(in[1]);
        if (js) { replace(attrs, js); got |= SDCP_HAS_ATTRS; }
    }
    cJSON_Delete(root);
    return got;
}

int sdcp_request(char *out, size_t cap, int cmd, const char *mainboard, const char *req_id, long timestamp)
{
    if (!id_ok(mainboard) || strlen(req_id) != 32) return 0;
    for (int i = 0; i < 32; i++) if (!isxdigit((unsigned char)req_id[i])) return 0;
    // Id is a UUID naming the sender; the request's own id, hyphenated, serves.
    int n = snprintf(out, cap,
                     "{\"Id\":\"%.8s-%.4s-%.4s-%.4s-%.12s\",\"Data\":{\"Cmd\":%d,\"Data\":{},\"RequestID\":\"%s\","
                     "\"MainboardID\":\"%s\",\"TimeStamp\":%ld,\"From\":0},\"Topic\":\"sdcp/request/%s\"}",
                     req_id, req_id + 8, req_id + 12, req_id + 16, req_id + 20, cmd, req_id, mainboard, timestamp, mainboard);
    return n > 0 && (size_t)n < cap ? n : 0;
}

char *sdcp_relay_json(const char *status, const char *attrs)
{
    if (!status && !attrs) return NULL;
    size_t cap = (status ? strlen(status) : 0) + (attrs ? strlen(attrs) : 0) + 24;
    char *js = malloc(cap);
    if (!js) return NULL;
    if (status && attrs) snprintf(js, cap, "{\"sdcp\":%s,\"attrs\":%s}", status, attrs);
    else if (status) snprintf(js, cap, "{\"sdcp\":%s}", status);
    else snprintf(js, cap, "{\"attrs\":%s}", attrs);
    return js;
}

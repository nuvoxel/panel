// FillaPanel — remote gamepad protocol, panel side. See rgp.h.
#include "rgp.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "cJSON.h"

#define HELLO_EVERY_MS   500     // until a welcome arrives
#define ACK_TIMEOUT_MS  1000     // no ack for this long: hello again
#define MIN_GAP_MS        10     // states on a change, at most this often
#define TAG_LEN           64

void rgp_init(rgp_t *r, rgp_send_fn send, rgp_hmac_fn hmac, void *ctx)
{
    memset(r, 0, sizeof(*r));
    r->send = send; r->hmac = hmac; r->ctx = ctx;
    r->period_ms = 20;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool rgp_hex_key(const char *hex, uint8_t key[16])
{
    if (!hex || strlen(hex) != 32) return false;
    for (int i = 0; i < 16; i++) {
        int a = hexval(hex[2 * i]), b = hexval(hex[2 * i + 1]);
        if (a < 0 || b < 0) return false;
        key[i] = (uint8_t)(a << 4 | b);
    }
    return true;
}

size_t rgp_seal(const rgp_t *r, const char *body, size_t n, uint8_t *out, size_t cap)
{
    if (TAG_LEN + n > cap || TAG_LEN + n > RGP_MAX_DATAGRAM) return 0;
    uint8_t mac[32];
    r->hmac(r->key, sizeof(r->key), (const uint8_t *)body, n, mac);
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) { out[2 * i] = (uint8_t)hx[mac[i] >> 4]; out[2 * i + 1] = (uint8_t)hx[mac[i] & 15]; }
    memcpy(out + TAG_LEN, body, n);
    return TAG_LEN + n;
}

static void tx(rgp_t *r, const char *body, int n)
{
    if (n <= 0) return;
    uint8_t dg[RGP_MAX_DATAGRAM];
    size_t k = rgp_seal(r, body, (size_t)n, dg, sizeof(dg));
    if (!k) return;
    r->send(r->ctx, dg, k);
    r->n_tx++;
}

static void send_hello(rgp_t *r, uint64_t now)
{
    char b[200];
    int n = snprintf(b, sizeof(b), "{\"v\":1,\"type\":\"hello\",\"panel\":\"%s\",\"boot\":\"%s\",\"t\":%llu}",
                     r->panel, r->boot, (unsigned long long)now);
    tx(r, b, n);
    r->hello_ms = now; r->hello_sent = true;
}

static void send_bye(rgp_t *r, uint64_t now)
{
    if (now < r->last_t) now = r->last_t;
    char b[240];
    int n = snprintf(b, sizeof(b), "{\"v\":1,\"type\":\"bye\",\"panel\":\"%s\",\"boot\":\"%s\",\"session\":\"%s\",\"seq\":%lu,\"t\":%llu}",
                     r->panel, r->boot, r->session, (unsigned long)(r->seq + 1), (unsigned long long)now);
    tx(r, b, n);
    r->seq++;
    r->last_t = now;
}

static float clamp1(float v)
{
    if (!(v == v)) return 0;              // NaN
    return v < -1 ? -1 : v > 1 ? 1 : v;
}

// JSON string body: printable ASCII only (others become '?'), quotes and backslashes escaped.
static int json_name(char *o, size_t cap, const char *s)
{
    size_t k = 0;
    for (int i = 0; s[i] && i < 64 && k + 3 < cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') { o[k++] = '\\'; o[k++] = (char)c; }
        else o[k++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    o[k] = 0;
    return (int)k;
}

static void dbm(char *o, size_t n, int v)
{
    if (v == RGP_RSSI_NONE || v < -127 || v > 0) snprintf(o, n, "null");
    else snprintf(o, n, "%d", v);
}

static void send_state(rgp_t *r, const rgp_pad_t *pad, int wifi_rssi, uint64_t now)
{
    if (now < r->last_t) now = r->last_t;
    rgp_pad_t p = *pad;
    if (!p.connected) {                     // a pad that is not there reads as released
        memset(p.axes, 0, sizeof(p.axes));
        p.buttons = 0;
    }
    char name[140], bat[8], wr[8], pr[8], b[RGP_MAX_DATAGRAM - TAG_LEN];
    json_name(name, sizeof(name), p.name);
    if (p.battery >= 0 && p.battery <= 100) snprintf(bat, sizeof(bat), "%d", p.battery); else snprintf(bat, sizeof(bat), "null");
    dbm(wr, sizeof(wr), wifi_rssi);
    dbm(pr, sizeof(pr), p.connected ? p.rssi : RGP_RSSI_NONE);
    float a[4];
    for (int i = 0; i < 4; i++) { a[i] = clamp1(p.axes[i]); if (fabsf(a[i]) < 0.00005f) a[i] = 0; }
    int n = snprintf(b, sizeof(b),
        "{\"v\":1,\"type\":\"state\",\"panel\":\"%s\",\"boot\":\"%s\",\"session\":\"%s\",\"seq\":%lu,\"t\":%llu,"
        "\"pad\":{\"connected\":%s,\"name\":\"%s\",\"battery\":%s,\"axes\":[%.4f,%.4f,%.4f,%.4f],\"buttons\":%lu},"
        "\"link\":{\"wifiRssi\":%s,\"padRssi\":%s}}",
        r->panel, r->boot, r->session, (unsigned long)(r->seq + 1), (unsigned long long)now,
        p.connected ? "true" : "false", name, bat, (double)a[0], (double)a[1], (double)a[2], (double)a[3],
        (unsigned long)(p.buttons & 0x1FFFF), wr, pr);
    if (n <= 0 || n >= (int)sizeof(b)) return;
    tx(r, b, n);
    r->seq++;
    r->last_t = now;
    r->state_ms = now;
    r->sent = p;
    r->sent_any = true;
}

static bool pad_changed(const rgp_pad_t *a, const rgp_pad_t *b)
{
    if (a->connected != b->connected || a->buttons != b->buttons || a->battery != b->battery) return true;
    if (strcmp(a->name, b->name)) return true;
    for (int i = 0; i < 4; i++) if (fabsf(a->axes[i] - b->axes[i]) >= 0.0001f) return true;
    return false;
}

void rgp_start(rgp_t *r, const char *panel, const uint8_t key[16], const char *boot, uint64_t now)
{
    rgp_stop(r, now);
    memcpy(r->key, key, 16);
    snprintf(r->panel, sizeof(r->panel), "%s", panel);
    snprintf(r->boot, sizeof(r->boot), "%s", boot);
    r->session[0] = 0;
    r->phase = RGP_HELLO;
    r->hello_sent = false;
    r->armed = false;
}

void rgp_stop(rgp_t *r, uint64_t now)
{
    if (r->phase == RGP_SESSION) send_bye(r, now);
    r->phase = RGP_OFF;
    r->armed = false;
    r->session[0] = 0;
}

static void to_hello(rgp_t *r, uint64_t now)
{
    r->phase = RGP_HELLO;
    r->armed = false;
    r->session[0] = 0;
    send_hello(r, now);
}

void rgp_tick(rgp_t *r, const rgp_pad_t *pad, int wifi_rssi, uint64_t now)
{
    switch (r->phase) {
    case RGP_OFF:
        return;
    case RGP_HELLO:
        if (!r->hello_sent || now - r->hello_ms >= HELLO_EVERY_MS) send_hello(r, now);
        return;
    case RGP_SESSION:
        if (now - r->ack_ms >= ACK_TIMEOUT_MS) { to_hello(r, now); return; }
        if (!r->sent_any || now - r->state_ms >= r->period_ms ||
            (pad_changed(pad, &r->sent) && now - r->state_ms >= MIN_GAP_MS) ||
            (r->sent.connected && !pad->connected))          // pad lost: at once
            send_state(r, pad, wifi_rssi, now);
        return;
    }
}

static bool tag_ok(const rgp_t *r, const uint8_t *dg, size_t n)
{
    if (n <= TAG_LEN || n > RGP_MAX_DATAGRAM) return false;
    uint8_t mac[32];
    r->hmac(r->key, sizeof(r->key), dg + TAG_LEN, n - TAG_LEN, mac);
    static const char hx[] = "0123456789abcdef";
    uint8_t diff = 0;
    for (int i = 0; i < 32; i++) {
        diff |= (uint8_t)(dg[2 * i] ^ (uint8_t)hx[mac[i] >> 4]);
        diff |= (uint8_t)(dg[2 * i + 1] ^ (uint8_t)hx[mac[i] & 15]);
    }
    return diff == 0;
}

static const char *str(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static bool is_nonce(const char *s)
{
    if (!s || strlen(s) != 16) return false;
    for (int i = 0; i < 16; i++) if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

void rgp_rx(rgp_t *r, const uint8_t *dg, size_t n, uint64_t now)
{
    if (r->phase == RGP_OFF) return;
    if (!tag_ok(r, dg, n)) { r->n_rx_bad++; return; }
    cJSON *o = cJSON_ParseWithLength((const char *)dg + TAG_LEN, n - TAG_LEN);
    if (!o) { r->n_rx_bad++; return; }
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, "v");
    const char *type = str(o, "type"), *panel = str(o, "panel");
    if (!cJSON_IsNumber(v) || v->valuedouble != 1 || !type || !panel || strcmp(panel, r->panel)) {
        r->n_rx_bad++;
        cJSON_Delete(o);
        return;
    }
    r->n_rx++;
    const char *boot = str(o, "boot"), *session = str(o, "session");
    if (!strcmp(type, "welcome")) {
        // Ignore a welcome for another boot. The latest welcome is the live session
        // (a second hello replaces the first one's session on Spinnvill's side).
        const cJSON *pm = cJSON_GetObjectItemCaseSensitive(o, "periodMs");
        if (boot && !strcmp(boot, r->boot) && is_nonce(session) && strcmp(session, r->session)) {
            snprintf(r->session, sizeof(r->session), "%s", session);
            r->phase = RGP_SESSION;
            r->seq = 0;
            r->last_t = 0;
            r->ack_ms = now;                 // the ack clock starts at the welcome
            r->sent_any = false;
            r->armed = false;
            r->n_sessions++;
            uint32_t p = cJSON_IsNumber(pm) ? (uint32_t)pm->valuedouble : 20;
            r->period_ms = p < MIN_GAP_MS ? MIN_GAP_MS : p > 20 ? 20 : p;
        }
    } else if (!strcmp(type, "ack")) {
        const cJSON *armed = cJSON_GetObjectItemCaseSensitive(o, "armed");
        if (r->phase == RGP_SESSION && session && !strcmp(session, r->session)) {
            r->ack_ms = now;
            r->armed = cJSON_IsTrue(armed);
        }
    } else if (!strcmp(type, "rehello")) {
        if (boot && !strcmp(boot, r->boot)) to_hello(r, now);
    }
    cJSON_Delete(o);
}

bool rgp_linked(const rgp_t *r, uint64_t now)
{
    return r->phase == RGP_SESSION && now - r->ack_ms < ACK_TIMEOUT_MS && r->sent_any;
}

bool rgp_armed(const rgp_t *r, uint64_t now) { return rgp_linked(r, now) && r->armed; }

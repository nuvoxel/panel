// FillaPanel host checks: the HID report map parser + standard gamepad mapping
// (gp_hid.c) and the remote gamepad protocol core (rgp.c), with a fake clock.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>
#include <math.h>
#include "gp_hid.h"
#include "rgp.h"
#include "cJSON.h"
#include "hmac_host.h"

// ── HID ───────────────────────────────────────────────────────────────────────
// An Xbox Wireless Controller's BLE Report Map, input part (report 1), as the
// community drivers (xpadneo, Bluepad32) document it: X/Y and Z/Rz 16-bit sticks,
// 10-bit Brake/Accelerator triggers, a 4-bit hat (1-8, 0 = released), 15 buttons,
// then the Share key on the Consumer page; report 2 carries the Home (AC Home) key.
static const uint8_t xbox_map[] = {
    0x05,0x01, 0x09,0x05, 0xA1,0x01, 0x85,0x01,
    0x09,0x01, 0xA1,0x00, 0x09,0x30, 0x09,0x31, 0x15,0x00, 0x27,0xFF,0xFF,0x00,0x00, 0x95,0x02, 0x75,0x10, 0x81,0x02, 0xC0,
    0x09,0x01, 0xA1,0x00, 0x09,0x32, 0x09,0x35, 0x15,0x00, 0x27,0xFF,0xFF,0x00,0x00, 0x95,0x02, 0x75,0x10, 0x81,0x02, 0xC0,
    0x05,0x02, 0x09,0xC5, 0x15,0x00, 0x26,0xFF,0x03, 0x95,0x01, 0x75,0x0A, 0x81,0x02, 0x15,0x00, 0x25,0x00, 0x75,0x06, 0x95,0x01, 0x81,0x03,
    0x05,0x02, 0x09,0xC4, 0x15,0x00, 0x26,0xFF,0x03, 0x95,0x01, 0x75,0x0A, 0x81,0x02, 0x15,0x00, 0x25,0x00, 0x75,0x06, 0x95,0x01, 0x81,0x03,
    0x05,0x01, 0x09,0x39, 0x15,0x01, 0x25,0x08, 0x35,0x00, 0x46,0x3B,0x01, 0x66,0x14,0x00, 0x75,0x04, 0x95,0x01, 0x81,0x42,
    0x75,0x04, 0x95,0x01, 0x15,0x00, 0x25,0x00, 0x35,0x00, 0x45,0x00, 0x65,0x00, 0x81,0x03,
    0x05,0x09, 0x19,0x01, 0x29,0x0F, 0x15,0x00, 0x25,0x01, 0x75,0x01, 0x95,0x0F, 0x81,0x02,
    0x15,0x00, 0x25,0x00, 0x75,0x01, 0x95,0x01, 0x81,0x03,
    0x05,0x0C, 0x0A,0xB2,0x00, 0x15,0x00, 0x25,0x01, 0x95,0x01, 0x75,0x01, 0x81,0x02,
    0x15,0x00, 0x25,0x00, 0x75,0x07, 0x95,0x01, 0x81,0x03,
    0x05,0x0F, 0x09,0x21, 0x85,0x03, 0xA1,0x02, 0x09,0x97, 0x15,0x00, 0x25,0x01, 0x75,0x04, 0x95,0x01, 0x91,0x02, 0xC0,   // rumble (output)
    0x05,0x0C, 0x09,0x01, 0x85,0x02, 0xA1,0x01, 0x05,0x0C, 0x0A,0x23,0x02, 0x15,0x00, 0x25,0x01, 0x95,0x01, 0x75,0x01, 0x81,0x02,
    0x15,0x00, 0x25,0x00, 0x75,0x07, 0x95,0x01, 0x81,0x03, 0xC0,
    0xC0,
};

static void put16(uint8_t *p, unsigned v) { p[0] = v & 0xFF; p[1] = v >> 8; }

static void test_hid(void)
{
    gph_map_t m;
    assert(gph_parse(xbox_map, sizeof xbox_map, &m));
    assert(m.has_ids && m.android_buttons && m.max_button == 15);
    gph_state_t s; gph_state_init(&s);
    float ax[4]; uint32_t b;

    uint8_t r[16] = {0};
    put16(r + 0, 32768); put16(r + 2, 0);        // left stick centered x, full up
    put16(r + 4, 65535); put16(r + 6, 32768);    // right stick full right
    put16(r + 8, 1023);                           // LT full
    put16(r + 10, 100);                           // RT light
    r[12] = 3;                                    // hat E (1 = N)
    // buttons 1 (A), 7 (LB), 14 (L3): bits 0, 6, 13 of bytes 13-14
    r[13] = 0x01 | 0x40; r[14] = 0x20;
    assert(gph_apply(&m, &s, 1, r, sizeof r));
    gph_standard(&m, &s, ax, &b);
    assert(fabsf(ax[0]) < 0.001f && ax[1] == -1.0f && ax[2] == 1.0f && fabsf(ax[3]) < 0.001f);
    assert(b == ((1u << 0) | (1u << 4) | (1u << 10) | (1u << 6) | (1u << 15)));   // A, LB, L3, LT, right

    r[12] = 0; r[13] = 0; r[14] = 0; put16(r + 8, 0);
    assert(gph_apply(&m, &s, 1, r, sizeof r));
    uint8_t home[1] = {0x01};                     // report 2: AC Home
    assert(gph_apply(&m, &s, 2, home, 1));
    gph_standard(&m, &s, ax, &b);
    assert(b == (1u << 16));                      // Home only; hat 0 = released
    home[0] = 0;
    gph_apply(&m, &s, 2, home, 1);
    // X (button 4) and Y (5), View (11), Menu (12)
    r[13] = 0x08 | 0x10; r[14] = 0x04 | 0x08;
    gph_apply(&m, &s, 1, r, sizeof r);
    gph_standard(&m, &s, ax, &b);
    assert(b == ((1u << 2) | (1u << 3) | (1u << 8) | (1u << 9)));
    assert(!gph_apply(&m, &s, 9, r, sizeof r));    // unknown report
    printf("hid: ok (%d fields)\n", m.n);
}

// ── remote gamepad protocol ────────────────────────────────────────────────────
static uint8_t KEY[16];
static char last[RGP_MAX_DATAGRAM + 1];
static int nsent;
static void cap(void *ctx, const uint8_t *buf, size_t n) { (void)ctx; memcpy(last, buf, n); last[n] = 0; nsent++; }

static cJSON *body(void)
{
    // check the seal, return the parsed body
    uint8_t mac[32]; char hx[65];
    hmac_sha256_host(KEY, 16, (const uint8_t *)last + 64, strlen(last) - 64, mac);
    for (int i = 0; i < 32; i++) sprintf(hx + 2 * i, "%02x", mac[i]);
    assert(!strncmp(last, hx, 64));
    cJSON *o = cJSON_Parse(last + 64);
    assert(o);
    return o;
}

static const char *s_of(cJSON *o, const char *k) { return cJSON_GetObjectItem(o, k)->valuestring; }
static double n_of(cJSON *o, const char *k) { return cJSON_GetObjectItem(o, k)->valuedouble; }

static void reply(rgp_t *r, const char *json, uint64_t now)
{
    uint8_t dg[RGP_MAX_DATAGRAM];
    size_t n = rgp_seal(r, json, strlen(json), dg, sizeof dg);
    rgp_rx(r, dg, n, now);
}

static void test_rgp(void)
{
    assert(rgp_hex_key("00112233445566778899aabbccddeeff", KEY));
    assert(!rgp_hex_key("c1d3", KEY) && !rgp_hex_key("x1d3b2fc038753a0374fbfd8adcfa12d", KEY));
    rgp_hex_key("00112233445566778899aabbccddeeff", KEY);
    rgp_t r; rgp_init(&r, cap, hmac_sha256_host, NULL);
    rgp_pad_t pad = { .connected = false, .battery = -1, .rssi = RGP_RSSI_NONE };
    uint64_t t = 1000;
    rgp_tick(&r, &pad, RGP_RSSI_NONE, t);
    assert(nsent == 0);                                        // off until started
    rgp_start(&r, "fillapanel-z1p-000123", KEY, "9f2c4b1a0d3e5f67", t);
    rgp_tick(&r, &pad, RGP_RSSI_NONE, t);
    assert(nsent == 1);
    cJSON *o = body();
    assert(!strcmp(s_of(o, "type"), "hello") && n_of(o, "t") == 1000 && cJSON_GetArraySize(o) == 5);
    cJSON_Delete(o);
    for (t = 1005; t < 1500; t += 5) rgp_tick(&r, &pad, RGP_RSSI_NONE, t);
    assert(nsent == 1);
    rgp_tick(&r, &pad, RGP_RSSI_NONE, 1500); assert(nsent == 2); // hello every 500 ms

    // A welcome for another boot is ignored; a forged one too.
    reply(&r, "{\"v\":1,\"type\":\"welcome\",\"panel\":\"fillapanel-z1p-000123\",\"boot\":\"0000000000000000\",\"session\":\"3a1b9c2d4e5f6071\",\"t\":1765200000000,\"periodMs\":20,\"staleMs\":150}", 1502);
    assert(r.phase == RGP_HELLO);
    uint8_t forged[200] = "0000000000000000000000000000000000000000000000000000000000000000{\"v\":1}";
    rgp_rx(&r, forged, strlen((char *)forged), 1503);
    assert(r.n_rx_bad == 1);
    reply(&r, "{\"v\":1,\"type\":\"welcome\",\"panel\":\"fillapanel-z1p-000123\",\"boot\":\"9f2c4b1a0d3e5f67\",\"session\":\"3a1b9c2d4e5f6071\",\"t\":1765200000000,\"periodMs\":20,\"staleMs\":150}", 1504);
    assert(r.phase == RGP_SESSION);

    // States: seq from 1, every 20 ms when nothing changes.
    nsent = 0;
    rgp_tick(&r, &pad, -55, 1505);
    o = body();
    assert(!strcmp(s_of(o, "type"), "state") && n_of(o, "seq") == 1 && !strcmp(s_of(o, "session"), "3a1b9c2d4e5f6071"));
    cJSON *p = cJSON_GetObjectItem(o, "pad");
    assert(cJSON_IsFalse(cJSON_GetObjectItem(p, "connected")) && cJSON_IsNull(cJSON_GetObjectItem(p, "battery")));
    assert(n_of(cJSON_GetObjectItem(o, "link"), "wifiRssi") == -55 && cJSON_IsNull(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "link"), "padRssi")));
    assert(cJSON_GetArraySize(o) == 9 && cJSON_GetArraySize(p) == 5);
    cJSON_Delete(o);
    for (t = 1510; t <= 1600; t += 5) rgp_tick(&r, &pad, -55, t);
    assert(nsent == 1 + 4);                                    // 1525, 1545, 1565, 1585
    reply(&r, "{\"v\":1,\"type\":\"ack\",\"panel\":\"fillapanel-z1p-000123\",\"session\":\"3a1b9c2d4e5f6071\",\"seq\":3,\"armed\":true,\"t\":1765200000123}", 1600);
    assert(rgp_linked(&r, 1600) && rgp_armed(&r, 1600));

    // A change goes out at once (10 ms after the last state at the earliest).
    pad.connected = true; strcpy(pad.name, "Xbox \"Wireless\" Controller"); pad.battery = 80; pad.rssi = -61;
    pad.axes[0] = 0.5f; pad.axes[1] = -2.0f; pad.buttons = 1u << 4 | 1u << 20;
    nsent = 0;
    rgp_tick(&r, &pad, RGP_RSSI_NONE, 1605);
    assert(nsent == 1);
    o = body(); p = cJSON_GetObjectItem(o, "pad");
    assert(cJSON_IsTrue(cJSON_GetObjectItem(p, "connected")) && n_of(p, "battery") == 80 && n_of(p, "buttons") == 16);
    assert(!strcmp(s_of(p, "name"), "Xbox \"Wireless\" Controller"));
    assert(cJSON_GetArrayItem(cJSON_GetObjectItem(p, "axes"), 1)->valuedouble == -1.0);
    uint32_t seq_before = (uint32_t)n_of(o, "seq");
    cJSON_Delete(o);

    // Pad lost: connected:false with released buttons at once, even 1 ms later.
    rgp_pad_t gone = pad; gone.connected = false;
    nsent = 0;
    rgp_tick(&r, &gone, RGP_RSSI_NONE, 1606);
    assert(nsent == 1);
    o = body(); p = cJSON_GetObjectItem(o, "pad");
    assert(cJSON_IsFalse(cJSON_GetObjectItem(p, "connected")) && n_of(p, "buttons") == 0 && n_of(o, "seq") == seq_before + 1);
    assert(cJSON_GetArrayItem(cJSON_GetObjectItem(p, "axes"), 0)->valuedouble == 0.0);
    cJSON_Delete(o);

    // No ack for 1 s: hello again (a new session).
    for (t = 1610; t < 2600; t += 5) rgp_tick(&r, &gone, RGP_RSSI_NONE, t);
    assert(r.phase == RGP_SESSION);
    rgp_tick(&r, &gone, RGP_RSSI_NONE, 2600);
    assert(r.phase == RGP_HELLO && !rgp_linked(&r, 2600));
    o = body(); assert(!strcmp(s_of(o, "type"), "hello")); cJSON_Delete(o);

    // New session, then a rehello, then stop with a bye.
    reply(&r, "{\"v\":1,\"type\":\"welcome\",\"panel\":\"fillapanel-z1p-000123\",\"boot\":\"9f2c4b1a0d3e5f67\",\"session\":\"aaaaaaaaaaaaaaaa\",\"t\":1,\"periodMs\":20,\"staleMs\":150}", 2610);
    rgp_tick(&r, &pad, RGP_RSSI_NONE, 2611);
    o = body(); assert(n_of(o, "seq") == 1); cJSON_Delete(o);
    reply(&r, "{\"v\":1,\"type\":\"rehello\",\"panel\":\"fillapanel-z1p-000123\",\"boot\":\"9f2c4b1a0d3e5f67\",\"t\":2}", 2620);
    assert(r.phase == RGP_HELLO);
    o = body(); assert(!strcmp(s_of(o, "type"), "hello")); cJSON_Delete(o);
    reply(&r, "{\"v\":1,\"type\":\"welcome\",\"panel\":\"fillapanel-z1p-000123\",\"boot\":\"9f2c4b1a0d3e5f67\",\"session\":\"bbbbbbbbbbbbbbbb\",\"t\":3,\"periodMs\":20,\"staleMs\":150}", 2630);
    rgp_tick(&r, &pad, RGP_RSSI_NONE, 2631);
    rgp_stop(&r, 2640);
    o = body(); assert(!strcmp(s_of(o, "type"), "bye") && n_of(o, "seq") == 2 && cJSON_GetArraySize(o) == 7); cJSON_Delete(o);
    nsent = 0;
    rgp_tick(&r, &pad, RGP_RSSI_NONE, 2700);
    assert(nsent == 0);
    printf("rgp: ok\n");
}

int main(void)
{
    test_hid();
    test_rgp();
    printf("gamepad all ok\n");
    return 0;
}

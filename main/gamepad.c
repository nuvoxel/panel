// FillaPanel — the gamepad as it is now, its pairing window, and the link that sends
// it to Spinnvill. See gamepad.h; the protocol itself is rgp.c.
#include "gamepad.h"
#include "psram_task.h"
#include "netcfg.h"
#include "panel_id.h"
#include "panel_wifi.h"
#include "panel_model.h"

#include <stdio.h>
#include <string.h>
#include <arpa/inet.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/md.h"

static const char *TAG = "gamepad";

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool     supported;
    bool     checked;
    char     detail[120];
    bool     paired;
    char     name[65];
    char     address[18];
    bool     connected;           // the transport says HID is ready
    float    axes[4];
    uint32_t buttons;
    int      battery;
    int      rssi;
    int64_t  alive_us;            // last link heartbeat
    int64_t  pair_until_us;       // pairing window, 0 = closed
} s = { .battery = -1, .rssi = RGP_RSSI_NONE };

static TaskHandle_t       s_link_task;
static volatile bool      s_target_dirty = true;
static esp_timer_handle_t s_pair_timer;

// The link to Spinnvill, read by gamepad_info() (owned by the link task).
static volatile bool s_linked, s_armed;
static volatile bool s_local;

static int64_t now_us(void) { return esp_timer_get_time(); }

// ── transport callbacks ───────────────────────────────────────────────────────
static void kick(void) { if (s_link_task) xTaskNotifyGive(s_link_task); }

void gamepad_tp_supported(bool up, const char *detail)
{
    taskENTER_CRITICAL(&s_mux);
    s.supported = up;
    snprintf(s.detail, sizeof(s.detail), "%s", detail ? detail : "");
    if (!up) { s.connected = false; s.pair_until_us = 0; s.checked = true; }
    taskEXIT_CRITICAL(&s_mux);
    kick();
}

void gamepad_tp_checked(void)
{
    taskENTER_CRITICAL(&s_mux);
    s.checked = true;
    taskEXIT_CRITICAL(&s_mux);
}

void gamepad_tp_detail(const char *detail)
{
    taskENTER_CRITICAL(&s_mux);
    snprintf(s.detail, sizeof(s.detail), "%s", detail ? detail : "");
    taskEXIT_CRITICAL(&s_mux);
}

void gamepad_tp_paired(const char *name, const char *address)
{
    taskENTER_CRITICAL(&s_mux);
    s.paired = name != NULL;
    snprintf(s.name, sizeof(s.name), "%s", name ? name : "");
    snprintf(s.address, sizeof(s.address), "%s", address ? address : "");
    if (!name) { s.connected = false; s.battery = -1; s.rssi = RGP_RSSI_NONE; }
    taskEXIT_CRITICAL(&s_mux);
    kick();
}

void gamepad_tp_connected(bool on)
{
    taskENTER_CRITICAL(&s_mux);
    s.connected = on;
    memset(s.axes, 0, sizeof(s.axes));      // never carry a held stick or button across
    s.buttons = 0;
    if (on) s.alive_us = now_us();
    else s.rssi = RGP_RSSI_NONE;
    taskEXIT_CRITICAL(&s_mux);
    kick();                                  // a lost pad goes to Spinnvill at once
}

void gamepad_tp_report(const float axes[4], uint32_t buttons)
{
    taskENTER_CRITICAL(&s_mux);
    memcpy(s.axes, axes, sizeof(s.axes));
    s.buttons = buttons;
    taskEXIT_CRITICAL(&s_mux);
    kick();
}

void gamepad_tp_battery(int pct)
{
    taskENTER_CRITICAL(&s_mux);
    s.battery = pct >= 0 && pct <= 100 ? pct : -1;
    taskEXIT_CRITICAL(&s_mux);
}

void gamepad_tp_alive(int rssi)
{
    taskENTER_CRITICAL(&s_mux);
    s.alive_us = now_us();
    s.rssi = rssi;
    taskEXIT_CRITICAL(&s_mux);
}

bool gamepad_tp_pairing(void)
{
    taskENTER_CRITICAL(&s_mux);
    bool on = s.pair_until_us && now_us() < s.pair_until_us;
    taskEXIT_CRITICAL(&s_mux);
    return on;
}

void gamepad_tp_pairing_done(void)
{
    taskENTER_CRITICAL(&s_mux);
    s.pair_until_us = 0;
    taskEXIT_CRITICAL(&s_mux);
    esp_timer_stop(s_pair_timer);
}

// ── readers ──────────────────────────────────────────────────────────────────
// Connected only while the transport says so AND its heartbeat is fresh: a link
// that went quiet without telling us reads as a lost pad.
static bool live_locked(int64_t now)
{
    return s.connected && now - s.alive_us < (int64_t)GAMEPAD_LINK_ALIVE_MS * 1000;
}

void gamepad_set_local(bool on) { s_local = on; kick(); }
bool gamepad_local(void) { return s_local; }

void gamepad_pad(rgp_pad_t *p)
{
    int64_t now = now_us();
    memset(p, 0, sizeof(*p));
    taskENTER_CRITICAL(&s_mux);
    p->connected = live_locked(now);
    memcpy(p->name, s.name, sizeof(p->name));
    p->battery = s.battery;
    p->rssi = p->connected ? s.rssi : RGP_RSSI_NONE;
    if (p->connected) { memcpy(p->axes, s.axes, sizeof(p->axes)); p->buttons = s.buttons; }
    taskEXIT_CRITICAL(&s_mux);
}

void gamepad_info(gamepad_info_t *o)
{
    int64_t now = now_us();
    memset(o, 0, sizeof(*o));
    taskENTER_CRITICAL(&s_mux);
    o->supported = s.supported;
    o->checked = s.checked;
    memcpy(o->detail, s.detail, sizeof(o->detail));
    o->pairing = s.pair_until_us && now < s.pair_until_us;
    o->pairing_left_s = o->pairing ? (int)((s.pair_until_us - now + 999999) / 1000000) : 0;
    o->paired = s.paired;
    memcpy(o->name, s.name, sizeof(o->name));
    memcpy(o->address, s.address, sizeof(o->address));
    o->connected = live_locked(now);
    o->battery = o->paired ? s.battery : -1;
    o->rssi = o->connected ? s.rssi : RGP_RSSI_NONE;
    taskEXIT_CRITICAL(&s_mux);
    o->target = netcfg_gamepad_target(o->host, sizeof(o->host), &o->port);
    o->linked = o->target && s_linked;
    o->armed = o->linked && s_armed;
}

// ── pairing window ───────────────────────────────────────────────────────────
static void pair_timeout(void *arg)
{
    (void)arg;
    taskENTER_CRITICAL(&s_mux);
    s.pair_until_us = 0;
    taskEXIT_CRITICAL(&s_mux);
    gp_ble_set_pairing(false);
    ESP_LOGI(TAG, "pairing window closed");
}

bool gamepad_pair(char *msg, size_t n)
{
    taskENTER_CRITICAL(&s_mux);
    bool ok = s.supported;
    if (ok) s.pair_until_us = now_us() + (int64_t)GAMEPAD_PAIR_WINDOW_S * 1000000;
    taskEXIT_CRITICAL(&s_mux);
    if (!ok) {
        gamepad_info_t i;
        gamepad_info(&i);
        snprintf(msg, n, "Bluetooth is not available on this panel%s%s", i.detail[0] ? ": " : ".", i.detail);
        return false;
    }
    esp_timer_stop(s_pair_timer);
    esp_timer_start_once(s_pair_timer, (uint64_t)GAMEPAD_PAIR_WINDOW_S * 1000000);
    gp_ble_set_pairing(true);
    ESP_LOGI(TAG, "pairing window open for %d s", GAMEPAD_PAIR_WINDOW_S);
    snprintf(msg, n, "Pairing for %d seconds: put the gamepad in pairing mode (Xbox: hold the pair button "
             "until the logo flashes fast).", GAMEPAD_PAIR_WINDOW_S);
    return true;
}

bool gamepad_forget(char *msg, size_t n)
{
    gamepad_info_t i;
    gamepad_info(&i);
    if (!i.supported && !i.paired) {
        snprintf(msg, n, "Bluetooth is not available on this panel%s%s", i.detail[0] ? ": " : ".", i.detail);
        return false;
    }
    pair_timeout(NULL);
    gp_ble_forget();
    gamepad_tp_paired(NULL, NULL);
    snprintf(msg, n, "%s", i.paired ? "The panel forgot its gamepad." : "No gamepad was paired.");
    return true;
}

void gamepad_target_changed(void)
{
    s_target_dirty = true;
    kick();
}

// ── the link to Spinnvill ────────────────────────────────────────────────────
static int s_sock = -1;
static struct sockaddr_in s_to;

static void udp_send(void *ctx, const uint8_t *buf, size_t n)
{
    (void)ctx;
    if (s_sock >= 0) sendto(s_sock, buf, n, 0, (struct sockaddr *)&s_to, sizeof(s_to));
}

static void hmac(const uint8_t *key, size_t kl, const uint8_t *m, size_t n, uint8_t out[32])
{
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, kl, m, n, out);
}

static uint64_t now_ms(void) { return (uint64_t)(esp_timer_get_time() / 1000); }

static void link_task(void *arg)
{
    (void)arg;
    static rgp_t r;
    rgp_init(&r, udp_send, hmac, NULL);
    char panel[40] = "";
    bool was_linked = false, was_armed = false;
    uint64_t shown = 0;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
        uint64_t now = now_ms();

        // (Re)configure on a target change, and when the hostname (the panel ID) changes.
        char host[40];
        panel_id_hostname(host, sizeof(host));
        if (s_target_dirty || strcmp(host, panel)) {
            s_target_dirty = false;
            rgp_stop(&r, now);                       // bye to the old destination, if any
            char ip[16], hex[33];
            int port = 0;
            uint8_t key[16];
            bool set = netcfg_gamepad_target(ip, sizeof(ip), &port);
            netcfg_gamepad_key(hex, sizeof(hex));
            bool keyok = rgp_hex_key(hex, key);
            memset(hex, 0, sizeof(hex));
            snprintf(panel, sizeof(panel), "%s", host);
            if (set && keyok && host[0]) {
                if (s_sock < 0) {
                    s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
                    if (s_sock >= 0) {
                        int fl = fcntl(s_sock, F_GETFL, 0);
                        fcntl(s_sock, F_SETFL, fl | O_NONBLOCK);
                    }
                }
                memset(&s_to, 0, sizeof(s_to));
                s_to.sin_family = AF_INET;
                s_to.sin_port = htons((uint16_t)port);
                inet_pton(AF_INET, ip, &s_to.sin_addr);
                uint8_t rnd[8];
                esp_fill_random(rnd, sizeof(rnd));
                char boot[17];
                for (int i = 0; i < 8; i++) snprintf(boot + 2 * i, 3, "%02x", rnd[i]);
                rgp_start(&r, panel, key, boot, now);
                ESP_LOGI(TAG, "remote gamepad: sending to Spinnvill at %s:%d as %s", ip, port, panel);
            } else if (set && !keyok) {
                ESP_LOGW(TAG, "remote gamepad: the stored key is not 32 hex characters");
            }
            memset(key, 0, sizeof(key));
        }

        // Replies, only from the configured address and port.
        if (s_sock >= 0) {
            uint8_t b[RGP_MAX_DATAGRAM + 1];
            struct sockaddr_in from;
            socklen_t fl = sizeof(from);
            int n;
            while ((n = recvfrom(s_sock, b, sizeof(b), 0, (struct sockaddr *)&from, &fl)) > 0) {
                if (from.sin_addr.s_addr == s_to.sin_addr.s_addr && from.sin_port == s_to.sin_port &&
                    n <= RGP_MAX_DATAGRAM)
                    rgp_rx(&r, b, (size_t)n, now_ms());
                fl = sizeof(from);
            }
        }

        rgp_pad_t pad;
        gamepad_pad(&pad);
        if (s_local) {   // the panel drives the machine with it: Spinnvill sees no pad
            pad.connected = false;
            memset(pad.axes, 0, sizeof(pad.axes));
            pad.buttons = 0;
        }
        int wifi = RGP_RSSI_NONE;
        if (panel_wifi_netif()) { int d; if (panel_wifi_rssi(&d)) wifi = d; }
        rgp_tick(&r, &pad, wifi, now_ms());

        now = now_ms();
        s_linked = rgp_linked(&r, now);
        s_armed = rgp_armed(&r, now);
        if (s_linked != was_linked || s_armed != was_armed) {
            ESP_LOGI(TAG, "Spinnvill %s%s", s_linked ? "linked" : "not linked", s_armed ? ", armed" : "");
            was_linked = s_linked; was_armed = s_armed;
        }
        // The status bar (the model drops a refresh that changes nothing).
        if (now - shown >= 100) {
            shown = now;
            gamepad_info_t g;
            gamepad_info(&g);
            pm_gamepad_t st = g.pairing ? PM_GP_PAIRING : g.connected ? PM_GP_CONNECTED : g.paired ? PM_GP_AWAY : PM_GP_NONE;
            panel_model_set_gamepad(st, g.connected ? g.battery : -1, g.pairing_left_s, g.linked, g.armed);
        }
    }
}

void gamepad_start(void)
{
    const esp_timer_create_args_t ta = { .callback = pair_timeout, .name = "gp_pair" };
    esp_timer_create(&ta, &s_pair_timer);
    psram_task(link_task, "gp_link", 6144, NULL, 6, &s_link_task);
    gp_ble_start();
}

// FillaPanel Makera Z1 adapter — transparent Makera-protocol pass-through + passive taps.
//
// Northbound: a TCP server on CONFIG_FILLA_PANEL_Z1_LISTEN_PORT (2222), the Z1's own port,
// so Makera Studio, the Carvera Community Controller, Spinnvill (TCP), bitcue or
// z1-monitor connect to the bridge exactly as they would to a Z1 on Wi-Fi.
// Southbound: link.h (USB host or TCP to the Z1).
//
// Invariants (docs/FILLA-PANEL-MAKERA-Z1.md "Safety"):
//  1. Bytes are forwarded unmodified and in order, both directions. The taps see
//     a copy; a parser error never affects forwarding.
//  2. ONE app at a time, like the Z1 itself. A second app is refused with a
//     console line saying why; it is never multiplexed onto the first's session.
//  3. With NO app connected, the bridge is the Z1's only client and asks for status
//     ('?', read-only) every CONFIG_FILLA_PANEL_Z1_IDLE_POLL_MS so the screen stays live.
//  4. With an app connected, the bridge only adds a '?' if the app has not polled
//     for CONFIG_FILLA_PANEL_Z1_CLIENT_QUIET_POLL_MS, never during a file transfer, and only
//     at a frame boundary of the app's stream. Never anything else, except
//  5. the optional feed hold ('!'), off by default (z1_bridge_feed_hold()).
//     And the screen's machine controls (Panel settings > Machine controls): Stop
//     (0x18) whenever the Z1 is linked; jog, unlock ($X) and reset only when
//     z1_policy.h allows them (no program sent or played, the app quiet, the machine
//     at rest). Each is one whole frame at a frame boundary of the app's stream.
//     And machine diagnostics (Panel settings > Diagnostics > Machine diagnostics):
//     while that screen is open, "diagnose" (read-only) twice a second, and the
//     output switches Makera's own Diagnose page sends, under z1_policy.h's rules.
//  6. When the app disconnects nothing is sent to the Z1: a running job keeps
//     running. When the Z1 link drops, the app's socket is closed so the app sees
//     an honest disconnect instead of a silent one.
//  7. Identity: once per link-up, with NO app connected, the machine Idle and no
//     transfer, the bridge asks "version" (0xA2, read-only: the LPC's handler is a
//     no-op and the ctrlboard answers "version = <fw>"; every Makera app sends it on
//     connect). At most three tries, then never again on that link.
//  8. Before the panel restarts (update, reboot), the app's socket is shut down
//     cleanly and new apps are refused with a console line; nothing goes to the Z1.
#include "z1_bridge.h"
#include "esp_attr.h"
#include "psram_task.h"
#include "z1_camera.h"
#include "z1_discovery.h"
#include "link.h"
#include "z1_frame.h"
#include "panel_model.h"
#include "z1_adapter.h"
#include "panel_id.h"
#include "z1_policy.h"

#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "sdkconfig.h"

static const char *TAG = "bridge";

static SemaphoreHandle_t s_south_mx;      // serializes every write toward the Z1
static SemaphoreHandle_t s_north_mx;      // serializes writes toward the app
static volatile int      s_client = -1;
static z1f_parser_t      s_up_parser;     // app -> Z1
static z1f_parser_t      s_down_parser;   // Z1 -> app
static int64_t           s_client_poll_us; // last '?' the app sent
static volatile bool     s_closing;        // panel restarting: refuse apps
static volatile bool     s_ident_done;     // identity reply seen on this link
static int               s_ident_tries;
static int64_t           s_ident_us;
static int64_t           s_pilot_cmd_us;   // the app's last command that was not a status poll
static int64_t           s_screen_cmd_us;  // the screen's last jog / unlock / reset
static volatile bool     s_diag_open;      // the machine diagnostics screen is open
static int64_t           s_diag_us;        // the last "diagnose" the bridge sent

static void on_up_frame(void *ctx, uint8_t type, const uint8_t *p, size_t n)
{
    (void)ctx;
    if (type == Z1F_CTRL_SINGLE && n == 1 && p[0] == '?') s_client_poll_us = esp_timer_get_time();
    if (!z1f_is_file_type(type) && !z1p_is_pilot_query(type, p, n)) s_pilot_cmd_us = esp_timer_get_time();
    z1_on_host_frame(type, p, n);
}

static bool s_proven;                         // the parser gave a whole frame, its checksum right
static void on_down_frame(void *ctx, uint8_t type, const uint8_t *p, size_t n)
{
    (void)ctx;
    if (!s_proven) { s_proven = true; link_usb_proven(); panel_id_attached(true, link_serial()); }
    z1_on_machine_frame(type, p, n);
}

// ── Z1 -> app ────────────────────────────────────────────────────────────────
static void south_rx(const uint8_t *d, size_t n)
{
    int c = s_client;
    if (c >= 0) {
        xSemaphoreTake(s_north_mx, portMAX_DELAY);
        size_t off = 0;
        while (off < n) {
            int w = send(c, d + off, n - off, 0);
            if (w <= 0) { ESP_LOGW(TAG, "app not reading; dropping it"); shutdown(c, SHUT_RDWR); break; }
            off += (size_t)w;
        }
        xSemaphoreGive(s_north_mx);
    }
    z1f_parser_feed(&s_down_parser, d, n);
}

static void south_state(bool up)
{
    s_ident_done = false;
    s_ident_tries = 0;
    s_proven = up && !link_usb_open();           // on USB it has yet to answer as a Makera
    if (!up || s_proven) panel_id_attached(up, up ? link_serial() : NULL);
    if (!up && s_client >= 0) {
        ESP_LOGW(TAG, "Z1 link lost: closing the app's connection");
        shutdown(s_client, SHUT_RDWR);
    }
    z1f_parser_reset(&s_down_parser);
}

// Write one whole frame we originate. Caller holds s_south_mx.
static bool inject_locked(uint8_t type, const uint8_t *payload, size_t n)
{
    uint8_t f[32];
    size_t len = z1f_build(type, payload, n, f, sizeof(f));
    return len && link_write(f, len, pdMS_TO_TICKS(500)) == (int)len;
}

// ── app -> Z1 ────────────────────────────────────────────────────────────────
static void refuse(int s, const char *why)
{
    uint8_t f[160];
    size_t len = z1f_build(Z1F_NORMAL_INFO, (const uint8_t *)why, strlen(why), f, sizeof(f));
    if (len) send(s, f, len, 0);
    close(s);
}

static void serve_client(int s, const char *ip)
{
    static EXT_RAM_BSS_ATTR uint8_t buf[4096];
    s_client_poll_us = esp_timer_get_time();
    z1f_parser_reset(&s_up_parser);
#if CONFIG_FILLA_PANEL_Z1_GREET_APP
    // Say in the app's console that it reached the Z1 through the panel. Sent before
    // s_client is set, so it cannot land inside a frame forwarded from the Z1.
    {
        panel_model_t m;
        panel_model_snapshot(&m);
        char t[140];
        snprintf(t, sizeof(t), "NuVoxel Panel: connected through the panel at %s (firmware %s)\n",
                 m.eth_up ? m.my_ip : m.wifi_ip, esp_app_get_description()->version);
        uint8_t f[192];
        size_t len = z1f_build(Z1F_NORMAL_INFO, (const uint8_t *)t, strlen(t), f, sizeof(f));
        if (len) send(s, f, len, 0);
    }
#endif
    s_client = s;
    panel_model_set_client(true, ip);
    ESP_LOGI(TAG, "app connected from %s", ip);
    for (;;) {
        int r = recv(s, buf, sizeof(buf), 0);
        if (r <= 0) break;
        if (!link_is_up()) break;
        xSemaphoreTake(s_south_mx, portMAX_DELAY);
        int w = link_write(buf, (size_t)r, pdMS_TO_TICKS(10000));
        z1f_parser_feed(&s_up_parser, buf, (size_t)r);
        xSemaphoreGive(s_south_mx);
        if (w != r) { ESP_LOGW(TAG, "write to Z1 failed; closing app"); break; }
    }
    xSemaphoreTake(s_north_mx, portMAX_DELAY);
    s_client = -1;
    xSemaphoreGive(s_north_mx);
    close(s);
    panel_model_set_client(false, NULL);
    // Deliberately nothing sent to the Z1 here (invariant 6).
    ESP_LOGI(TAG, "app %s disconnected", ip);
}

static void server_task(void *arg)
{
    (void)arg;
    int ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int one = 1;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(CONFIG_FILLA_PANEL_Z1_LISTEN_PORT),
                             .sin_addr.s_addr = htonl(INADDR_ANY) };
    if (bind(ls, (struct sockaddr *)&a, sizeof(a)) || listen(ls, 2)) {
        ESP_LOGE(TAG, "cannot listen on :%d", CONFIG_FILLA_PANEL_Z1_LISTEN_PORT);
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "serving the Makera protocol on :%d", CONFIG_FILLA_PANEL_Z1_LISTEN_PORT);
    for (;;) {
        struct sockaddr_in pa; socklen_t pl = sizeof(pa);
        int s = accept(ls, (struct sockaddr *)&pa, &pl);
        if (s < 0) continue;
        char ip[16];
        inet_ntoa_r(pa.sin_addr, ip, sizeof(ip));
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
        struct timeval tv = { .tv_sec = 10 };
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (s_closing) { refuse(s, "NuVoxel Panel: the panel is restarting\n"); continue; }
        if (!link_is_up()) { refuse(s, "NuVoxel Panel: the Z1 is not connected to the panel\n"); continue; }
        // Accept is serialized in this task, so a second app waits in the backlog
        // only until the first leaves. TODO: refuse immediately with a reason
        // instead (needs a second accept task); bitcue/Z1 behave the same way.
        serve_client(s, ip);
    }
}

// ── identity (invariant 7) ───────────────────────────────────────────────────
void z1_bridge_identity_reply(void) { s_ident_done = true; }

static void identity_query(void)
{
    if (s_ident_done || s_ident_tries >= 3 || s_client >= 0 || z1_transfer_active()) return;
    int64_t now = esp_timer_get_time();
    if (s_ident_tries && now - s_ident_us < 10LL * 1000000) return;
    panel_model_t m;
    panel_model_snapshot(&m);
    if (!m.have_status || m.status_age_ms > 3000 || (m.state != PM_IDLE && m.state != PM_SLEEP)) return;
    static const char q[] = "version";
    xSemaphoreTake(s_south_mx, portMAX_DELAY);
    if (s_client < 0 && z1f_parser_idle(&s_up_parser)) {
        if (inject_locked(Z1F_CTRL_MULTI, (const uint8_t *)q, sizeof(q) - 1)) {
            s_ident_tries++;
            s_ident_us = now;
            ESP_LOGI(TAG, "asked the Z1 for its firmware version (read-only, try %d)", s_ident_tries);
        }
    }
    xSemaphoreGive(s_south_mx);
}

// ── restarts (invariant 8) ───────────────────────────────────────────────────
bool z1_bridge_busy(void) { return z1_transfer_active(); }

void z1_bridge_prepare_restart(void)
{
    s_closing = true;
    int c = s_client;
    if (c >= 0) {
        ESP_LOGW(TAG, "panel restarting: closing the app's connection cleanly");
        shutdown(c, SHUT_RDWR);               // FIN to the app; serve_client() then closes it
        for (int i = 0; i < 25 && s_client >= 0; i++) vTaskDelay(pdMS_TO_TICKS(20));
    }
}

// ── status polling (read-only '?') ───────────────────────────────────────────
static void poll_task(void *arg)
{
    (void)arg;
    const uint8_t q = '?';
    for (;;) {
        bool client = s_client >= 0;
        vTaskDelay(pdMS_TO_TICKS(client || s_diag_open ? 250 : CONFIG_FILLA_PANEL_Z1_IDLE_POLL_MS));
        if (!link_is_up() || z1_transfer_active()) continue;
        if (s_diag_open && esp_timer_get_time() - s_diag_us >= 500000) {
            static const char d[] = "diagnose";
            xSemaphoreTake(s_south_mx, portMAX_DELAY);
            if (z1f_parser_idle(&s_up_parser) && inject_locked(Z1F_CTRL_MULTI, (const uint8_t *)d, sizeof(d) - 1))
                s_diag_us = esp_timer_get_time();
            xSemaphoreGive(s_south_mx);
        }
        if (s_diag_open) z1_diag_tick();
        if (client) {
#if CONFIG_FILLA_PANEL_Z1_CLIENT_QUIET_POLL_MS > 0
            int64_t quiet = (esp_timer_get_time() - s_client_poll_us) / 1000;
            if (quiet < CONFIG_FILLA_PANEL_Z1_CLIENT_QUIET_POLL_MS ||
                panel_model_status_age_ms() < CONFIG_FILLA_PANEL_Z1_CLIENT_QUIET_POLL_MS) continue;
#else
            continue;
#endif
        }
        xSemaphoreTake(s_south_mx, portMAX_DELAY);
        if (z1f_parser_idle(&s_up_parser)) inject_locked(Z1F_CTRL_SINGLE, &q, 1);
        xSemaphoreGive(s_south_mx);
        if (!client) identity_query();
    }
}

// ── the screen's machine controls (z1_policy.h) ─────────────────────────────
static void policy_state(z1p_state_t *s)
{
    int64_t now = esp_timer_get_time();
    bool playing;
    s->machine_linked = link_is_up();
    s->pilot_connected = s_client >= 0;
    // z1_transfer_active() already holds for 5 s after the last file frame (120 s while open).
    s->last_transfer_age_ms = z1_transfer_active() ? 0 : -1;
    s->last_pilot_command_age_ms = s_pilot_cmd_us ? (int32_t)((now - s_pilot_cmd_us) / 1000) : -1;
    z1_last_status(&s->machine_state, &playing, &s->inch, &s->tool);
    s->laser_mode = z1_last_laser_mode();
    s->program_running = playing;
    panel_model_t m;
    panel_model_snapshot(&m);
    s->status_age_ms = m.have_status ? (int32_t)m.status_age_ms : -1;
}

const char *z1_bridge_manual_refusal(bool jog)
{
    z1p_state_t s;
    policy_state(&s);
    return jog ? z1p_jog_refusal(&s) : z1p_manual_refusal(&s);
}

// Send one frame the screen made, if the policy lets it, at a frame boundary of the app's stream.
static const char *screen_send(uint8_t type, const char *payload, bool gap)
{
    size_t n = strlen(payload);
    xSemaphoreTake(s_south_mx, portMAX_DELAY);
    z1p_state_t s;
    policy_state(&s);
    const char *why = z1p_screen_frame_verdict(type, (const uint8_t *)payload, n, &s);
    int64_t now = esp_timer_get_time();
    if (!why && gap && s_screen_cmd_us && now - s_screen_cmd_us < Z1P_COMMAND_GAP_MS * 1000LL) why = "too soon after the last command";
    bool ok = false;
    for (int i = 0; !why && i < 40 && !ok; i++) {
        if (z1f_parser_idle(&s_up_parser)) {
            ok = inject_locked(type, (const uint8_t *)payload, n);
            if (!ok) why = "write to the machine failed";
        } else { xSemaphoreGive(s_south_mx); vTaskDelay(pdMS_TO_TICKS(5)); xSemaphoreTake(s_south_mx, portMAX_DELAY); }
    }
    if (!why && !ok) why = "the app is mid-frame; try again";
    if (ok && gap) s_screen_cmd_us = now;
    xSemaphoreGive(s_south_mx);
    if (type == Z1F_CTRL_SINGLE) ESP_LOGW(TAG, "STOP from the touch screen: %s", why ? why : "sent");
    else ESP_LOGW(TAG, "screen \"%s\": %s", payload, why ? why : "sent");
    return why;
}

const char *z1_bridge_stop(void)    { return screen_send(Z1F_CTRL_SINGLE, "\x18", false); }
const char *z1_bridge_unlock(void)  { return screen_send(Z1F_CTRL_MULTI, "$X", true); }
const char *z1_bridge_reset(void)   { return screen_send(Z1F_CTRL_MULTI, "reset", true); }
const char *z1_bridge_jog(char axis, float mm, float speed_scale)
{
    char c[32];
    if (!z1p_jog_command(axis, mm, speed_scale, c, sizeof(c))) return "jog outside the limits";
    return screen_send(Z1F_CTRL_MULTI, c, true);
}

void z1_bridge_diag_open(bool open) { s_diag_open = open; }

const char *z1_bridge_diag_refusal(int kind)
{
    z1p_state_t s;
    policy_state(&s);
    return z1p_diag_refusal(&s, (z1p_out_kind_t)kind);
}

const char *z1_bridge_diag_send(const char *command) { return screen_send(Z1F_CTRL_MULTI, command, false); }

bool z1_bridge_feed_hold(void)
{
#if CONFIG_FILLA_PANEL_Z1_FEED_HOLD_BUTTON
    panel_model_t m;
    panel_model_snapshot(&m);
    if (m.link != PM_LINK_UP || !m.have_status || m.status_age_ms > 2000) return false;
    if (m.state != PM_RUNNING || z1_transfer_active()) return false;
    const uint8_t hold = '!';
    xSemaphoreTake(s_south_mx, portMAX_DELAY);
    // A frame boundary is required; if the app is mid-frame, try briefly.
    bool ok = false;
    for (int i = 0; i < 20 && !ok; i++) {
        if (z1f_parser_idle(&s_up_parser)) ok = inject_locked(Z1F_CTRL_SINGLE, &hold, 1);
        else { xSemaphoreGive(s_south_mx); vTaskDelay(pdMS_TO_TICKS(5)); xSemaphoreTake(s_south_mx, portMAX_DELAY); }
    }
    xSemaphoreGive(s_south_mx);
    ESP_LOGW(TAG, "FEED HOLD from the touch screen: %s", ok ? "sent" : "not sent");
    return ok;
#else
    return false;
#endif
}

void z1_bridge_machine_changed(void)
{
    link_machine_changed();
    for (int i = 0; i < 40 && link_is_up(); i++) vTaskDelay(pdMS_TO_TICKS(25));
    panel_model_t *m = panel_model_lock();
    m->link = PM_LINK_CONNECTING;
    snprintf(m->link_desc, sizeof(m->link_desc), "Looking for it");
    m->have_status = false;
    m->_status_us = 0;
    m->job_active = m->job_known = m->transfer_active = false;
    m->job_path[0] = m->firmware[0] = m->alarm_text[0] = 0;
    m->percent = m->alarm_code = m->changes_total = m->changes_done = 0;
    m->current = m->to_load = m->next = -1;
    panel_model_unlock();
}

void z1_bridge_start(void)
{
    s_south_mx = xSemaphoreCreateMutex();
    s_north_mx = xSemaphoreCreateMutex();
    // CRC is checked by the taps only to avoid acting on garbage; forwarding never depends on it.
    ESP_ERROR_CHECK(z1f_parser_init(&s_up_parser, true, on_up_frame, NULL) ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(z1f_parser_init(&s_down_parser, true, on_down_frame, NULL) ? ESP_OK : ESP_ERR_NO_MEM);
    link_start(south_rx, south_state);
    psram_task(server_task, "bridge_srv", 6144, NULL, 5, NULL);
    psram_task(poll_task, "bridge_poll", 4096, NULL, 4, NULL);
    z1_discovery_start();
    z1_camera_start();
}

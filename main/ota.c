// NuVoxel Panel — firmware updates and restarts. See ota.h.
// The writer, restart and rollback are nv_update's; this is the Panel's glue.
#include "ota.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "panel_model.h"
#include "fiq_report.h"
#include "release_key.h"
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "sdkconfig.h"

static const machine_adapter_t *s_adapter;
static volatile bool s_ui_up, s_http_up;

static void set_sys(pm_sys_t sys, int pct, const char *msg)
{
    panel_model_t *m = panel_model_lock();
    m->sys = sys;
    m->sys_pct = pct;
    strlcpy(m->sys_msg, msg ? msg : "", sizeof(m->sys_msg));
    panel_model_unlock();
}

const char *ota_gate(char *msg, size_t n)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    const char *code = NULL, *why = NULL;
    bool fresh = m.have_status && m.status_age_ms <= 5000;
    if (s_adapter && s_adapter->transfer_active && s_adapter->transfer_active()) {
        code = "file_transfer"; why = "an app is transferring a file through the panel";
    } else if (m.link == PM_LINK_UP && !fresh) {
        code = "machine_state_unknown"; why = "the machine is attached but has not reported its state";
    } else if (m.link == PM_LINK_UP) {
        switch (m.state) {
        case PM_IDLE: case PM_SLEEP: break;
        case PM_RUNNING: code = "machine_running";     why = "the machine is running a job"; break;
        case PM_HOLD:    code = "machine_hold";        why = "the machine is in feed hold"; break;
        case PM_PAUSED:  code = "machine_paused";      why = "the job is paused"; break;
        case PM_CHANGE:  code = "machine_tool_change"; why = "the machine is waiting for a tool change"; break;
        case PM_ALARM:   code = "machine_alarm";       why = "the machine is in alarm"; break;
        case PM_WAITING: code = "machine_waiting";     why = "the machine is waiting"; break;
        case PM_HOMING:  code = "machine_homing";      why = "the machine is homing"; break;
        default:         code = "machine_state_unknown"; why = "the machine's state is unknown"; break;
        }
        if (!code && m.job_active) { code = "job_active"; why = "a job is active on the machine"; }
    }
    if (msg && n) snprintf(msg, n, "%s", why ? why : "");
    return code;
}

// ── nv_update hooks ──────────────────────────────────────────────────────────
static const char *gate_cb(char *msg, size_t n, void *ctx) { (void)ctx; return ota_gate(msg, n); }

// The same progress for nuvoxel.com (fiq_report.h, update/status). A pull's bytes
// are written as they arrive, so 100 % received is the verify-and-switch step.
static void report_cb(nv_update_state_t st, int pct, const char *msg)
{
    switch (st) {
    case NV_UPDATE_CHECKING:        fiq_report_update_status("checking", -1, NULL, msg); break;
    case NV_UPDATE_DOWNLOADING:
    case NV_UPDATE_RECEIVING:
        if (pct >= 100) fiq_report_update_status("installing", 100, NULL, msg);
        else fiq_report_update_status("downloading", pct < 0 ? 0 : pct, NULL, msg);
        break;
    case NV_UPDATE_PENDING_RESTART: fiq_report_update_status("installed", 100, NULL, msg); break;
    case NV_UPDATE_RESTARTING:      fiq_report_update_status("restarting", -1, NULL, msg); break;
    case NV_UPDATE_ROLLING_BACK:    fiq_report_update_status("rolling_back", -1, "rolled_back", msg); break;
    case NV_UPDATE_FAILED:          fiq_report_update_status("failed", -1, "failed", msg); break;
    default: break;
    }
}

static void status_cb(nv_update_state_t st, int pct, const char *msg, void *ctx)
{
    (void)ctx;
    report_cb(st, pct, msg);
    switch (st) {
    case NV_UPDATE_DOWNLOADING:
    case NV_UPDATE_RECEIVING:       set_sys(PM_SYS_UPDATING, pct < 0 ? 0 : pct, msg); break;
    case NV_UPDATE_PENDING_RESTART: set_sys(PM_SYS_UPDATE_PENDING, 100, msg); break;
    case NV_UPDATE_RESTARTING:
    case NV_UPDATE_ROLLING_BACK:    set_sys(PM_SYS_RESTARTING, -1, msg); break;
    case NV_UPDATE_FAILED: {
        // Clear the screen's update banner only if an update was showing.
        panel_model_t m;
        panel_model_snapshot(&m);
        if (m.sys == PM_SYS_UPDATING) set_sys(PM_SYS_NORMAL, -1, "");
        break;
    }
    default: break;   // checking / idle: nothing on screen
    }
}

static void force_restart(void *arg)
{
    (void)arg;
    ESP_LOGE("ota", "restart cleanup did not finish in 4 s: restarting anyway");
    esp_restart();
}

static void prepare_restart_cb(void *ctx)
{
    (void)ctx;
    // The cleanup below can hang (an MQTT client stuck reconnecting blocks its
    // stop forever, which once left a panel unable to restart at all), so the
    // restart happens in 4 s whatever it is doing.
    static esp_timer_handle_t t;
    const esp_timer_create_args_t a = { .callback = force_restart, .name = "force_restart" };
    if (!t && esp_timer_create(&a, &t) == ESP_OK) esp_timer_start_once(t, 4000000);
    fiq_report_stop();                          // retained offline, clean MQTT close (after
                                                // 200 ms, so "restarting" has gone out too)
    if (s_adapter && s_adapter->prepare_restart) s_adapter->prepare_restart();
}

static bool healthy_cb(void *ctx)
{
    (void)ctx;
    panel_model_t m;
    panel_model_snapshot(&m);
    bool net = (m.eth_up && m.my_ip[0]) || m.wifi_up;
    return s_ui_up && s_http_up && net;
}

void ota_init(const machine_adapter_t *adapter)
{
    s_adapter = adapter;
    nv_update_config_t cfg = {
        .release_base = CONFIG_FILLA_PANEL_RELEASE_BASE,
        .image = CONFIG_FILLA_PANEL_IMAGE_ID,
        .official_pubkey_pem = NUVOXEL_RELEASE_PUBKEY,
        .health_timeout_s = CONFIG_FILLA_PANEL_OTA_VALIDATE_S,
        .gate = gate_cb,
        .status = status_cb,
        .prepare_restart = prepare_restart_cb,
        .healthy = healthy_cb,
    };
    nv_update_init(&cfg);
}

void ota_health_start(void) {}
void ota_note_ui_up(void)   { s_ui_up = true; }
void ota_note_http_up(void) { s_http_up = true; }

// ── the writer and restart: straight through to nv_update ────────────────────
bool ota_in_progress(void) { return nv_update_in_progress(); }
bool ota_begin(size_t total, const char *source, ota_err_t *err) { return nv_update_begin(total, source, NULL, err); }
bool ota_write(const void *data, size_t n, ota_err_t *err) { return nv_update_write(data, n, err); }
bool ota_finish(ota_err_t *err) { return nv_update_finish(err); }
void ota_abort(const char *why) { nv_update_abort(why); }
bool ota_restart(const char *why, bool gated, ota_err_t *err) { return nv_update_restart(why, gated, err); }
const char *ota_running_partition(void) { return nv_update_running_partition(); }
const char *ota_image_state(void) { return nv_update_image_state(); }

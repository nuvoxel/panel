// NuVoxel Panel — pulling releases from GitHub. See update.h.
#include "update.h"
#include "esp_attr.h"
#include "ota.h"
#include "fiq_report.h"
#include <strings.h>
#if CONFIG_FILLA_PANEL_SCREEN_320
#include "machine_choice.h"
#endif
#include "panel_model.h"
#include "psram_task.h"
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static const char *TAG = "update";

static SemaphoreHandle_t s_mx;
static update_info_t     s_info = { .age_s = -1 };
static int64_t           s_checked_at;
static volatile bool     s_check_req, s_install_req, s_allow_unofficial;

// The release list (Settings > Firmware) and the one release picked from it.
#define LIST_MAX 8
static volatile bool s_list_req, s_pick_req, s_install_pick;
static update_job_t  s_list_state, s_pick_state;
static char          s_list[LIST_MAX][40];
static int           s_list_n;
static char          s_list_err[112];
static char          s_pick_tag[40];
static EXT_RAM_BSS_ATTR nv_release_t s_pick;
static char          s_pick_err[112];

// An install nuvoxel.com asked for (update_install_remote).
static volatile bool s_remote_req;
static char          s_remote_tag[40];
static char          s_remote_sha[65];

static void lock(void)   { xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }

static bool net_up(void)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    return (m.eth_up && m.my_ip[0]) || m.wifi_up;
}

static void do_check(void)
{
    nv_release_t rel;
    nv_update_err_t err = {0};
    bool ok = nv_update_check(NULL, &rel, &err);
    lock();
    s_info.checked = true;
    s_info.ok = ok;
    if (ok) {
        s_info.rel = rel;
        s_info.error[0] = s_info.error_code[0] = 0;
    } else {
        strlcpy(s_info.error, err.msg, sizeof(s_info.error));
        strlcpy(s_info.error_code, err.code ? err.code : "failed", sizeof(s_info.error_code));
    }
    s_checked_at = esp_timer_get_time();
    unlock();
    if (ok) ESP_LOGI(TAG, "latest %s (%s), running %s: %s", rel.version, rel.label,
                     nv_update_running_version(), rel.newer ? "update available" : "up to date");
    else ESP_LOGW(TAG, "check failed: %s", err.msg);
    ESP_LOGI(TAG, "stack left after check: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void do_list(void)
{
    char tags[LIST_MAX][40];
    nv_update_err_t err = {0};
    int n = nv_update_list(tags, LIST_MAX, &err);
    lock();
    if (n >= 0) { memcpy(s_list, tags, sizeof(tags)); s_list_n = n; s_list_state = UPDATE_JOB_DONE; }
    else { strlcpy(s_list_err, err.msg, sizeof(s_list_err)); s_list_state = UPDATE_JOB_FAILED; }
    unlock();
    ESP_LOGI(TAG, "release list: %d", n);
}

static void do_pick(void)
{
    char tag[40];
    lock(); strlcpy(tag, s_pick_tag, sizeof(tag)); unlock();
    nv_release_t rel;
    nv_update_err_t err = {0};
    bool ok = nv_update_check(tag, &rel, &err);
    lock();
    if (ok && !strcmp(tag, s_pick_tag)) { s_pick = rel; s_pick_state = UPDATE_JOB_DONE; }
    else if (!ok) { strlcpy(s_pick_err, err.msg, sizeof(s_pick_err)); s_pick_state = UPDATE_JOB_FAILED; }
    unlock();
}

static bool do_install(bool allow_unofficial, nv_update_err_t *out)
{
    lock();
    bool have = s_install_pick ? s_pick_state == UPDATE_JOB_DONE : s_info.ok;
    nv_release_t rel = s_install_pick ? s_pick : s_info.rel;
    bool picked = s_install_pick;
    s_install_pick = false;
    unlock();
    if (!have && !picked) { do_check(); lock(); have = s_info.ok; rel = s_info.rel; unlock(); }
    if (!have) {
        out->code = "no_release";
        lock(); strlcpy(out->msg, s_info.error[0] ? s_info.error : "no release to install", sizeof(out->msg)); unlock();
        return false;
    }
    nv_update_err_t err = {0};
    bool ok = nv_update_install(&rel, allow_unofficial, &err);
    if (!ok) {
        *out = err;
        ESP_LOGW(TAG, "install %s refused: %s", rel.version, err.msg);
        lock();
        strlcpy(s_info.error, err.msg, sizeof(s_info.error));
        strlcpy(s_info.error_code, err.code ? err.code : "failed", sizeof(s_info.error_code));
        unlock();
    }
    ESP_LOGI(TAG, "stack left after install: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    return ok;
}

// An install ends in esp_ota_end / esp_ota_set_boot_partition, which remap flash
// with the cache off: that must run on an internal-RAM stack. The checking task
// below lives in PSRAM, so each install gets its own internal task for as long as
// it runs (TLS download, the writer, the status callbacks), then hands it back.
typedef struct { bool allow_unofficial; SemaphoreHandle_t done; bool ok; nv_update_err_t err; } install_job_t;

static void install_task(void *arg)
{
    install_job_t *j = arg;
    j->ok = do_install(j->allow_unofficial, &j->err);
    xSemaphoreGive(j->done);
    vTaskDelete(NULL);
}

static bool run_install(bool allow_unofficial, nv_update_err_t *err)
{
    install_job_t j = { .allow_unofficial = allow_unofficial, .done = xSemaphoreCreateBinary() };
    if (!j.done || xTaskCreate(install_task, "update_inst", CONFIG_FILLA_PANEL_UPDATE_STACK, &j, 4, NULL) != pdPASS) {
        if (j.done) vSemaphoreDelete(j.done);
        ESP_LOGE(TAG, "install: no internal RAM for its %d-byte stack", CONFIG_FILLA_PANEL_UPDATE_STACK);
        lock();
        strlcpy(s_info.error, "not enough memory to install", sizeof(s_info.error));
        strlcpy(s_info.error_code, "no_memory", sizeof(s_info.error_code));
        unlock();
        err->code = "no_memory";
        snprintf(err->msg, sizeof(err->msg), "not enough memory to install");
        return false;
    }
    xSemaphoreTake(j.done, portMAX_DELAY);
    vSemaphoreDelete(j.done);
    if (!j.ok) *err = j.err;
    return j.ok;
}

static void remote_fail(const char *code, const char *msg)
{
    ESP_LOGW(TAG, "update from nuvoxel.com failed: %s", msg);
    fiq_report_update_status("failed", -1, code, msg);
}

// Read the asked-for release ourselves, check who signed it and that it is the
// build nuvoxel.com named, then install it like Install on the screen does.
static void do_remote(void)
{
    char tag[40], sha[65];
    lock();
    strlcpy(tag, s_remote_tag, sizeof(tag));
    strlcpy(sha, s_remote_sha, sizeof(sha));
    unlock();
    fiq_report_update_status("checking", -1, NULL, "Reading the release");
    nv_release_t rel;
    nv_update_err_t err = {0};
    if (!nv_update_check(tag, &rel, &err)) { remote_fail(err.code ? err.code : "check_failed", err.msg); return; }
    if (rel.signer != NV_SIGNER_NUVOXEL) {
        remote_fail("unofficial", "Not signed by NuVoxel: install it from the device");
        return;
    }
    if (sha[0] && strcasecmp(sha, rel.sha256)) {
        remote_fail("sha256_mismatch", "The release is not the build nuvoxel.com asked for");
        return;
    }
    if (!nv_update_version_cmp(rel.version, nv_update_running_version())) {
        remote_fail("already_installed", "This version is already installed");
        return;
    }
    lock();
    s_pick = rel;
    strlcpy(s_pick_tag, tag, sizeof(s_pick_tag));
    s_pick_state = UPDATE_JOB_DONE;
    s_install_pick = true;
    unlock();
    // nv_update reports downloading, installed and restarting through ota.c.
    if (!run_install(false, &err)) remote_fail(err.code ? err.code : "failed", err.msg);
}

static void task(void *arg)
{
    (void)arg;
    const int64_t every = (int64_t)CONFIG_FILLA_PANEL_UPDATE_CHECK_H * 3600 * 1000000;
    int64_t net_since = 0, last = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        int64_t now = esp_timer_get_time();
        if (!net_up()) { net_since = 0; continue; }
        if (!net_since) net_since = now;
        if (ota_in_progress() || nv_update_restart_pending()) continue;

        if (s_list_req) { s_list_req = false; do_list(); continue; }
        if (s_pick_req) { s_pick_req = false; do_pick(); continue; }
        if (s_remote_req) {
            s_remote_req = false;
            do_remote();
            last = esp_timer_get_time();
            continue;
        }
        if (s_install_req) {
            s_install_req = false;
            nv_update_err_t ierr = {0};
            run_install(s_allow_unofficial, &ierr);
            last = esp_timer_get_time();
            continue;
        }
        bool due = s_check_req
                || (!last && now - net_since > 120LL * 1000000)   // first check 2 min after the network is up
                || (last && every > 0 && now - last > every);
        if (!due) continue;
        s_check_req = false;
        last = now;
        do_check();
#if CONFIG_FILLA_PANEL_AUTO_UPDATE
        lock();
        bool go = s_info.ok && s_info.rel.newer && s_info.rel.signed_official;
        unlock();
        char why[96];
#if CONFIG_FILLA_PANEL_SCREEN_320
        // It drives a machine: then an update is installed when asked, as on the larger Panel.
        if (mc_is(MC_USB) || mc_is(MC_NET)) go = false;
#endif
        nv_update_err_t aerr = {0};
        if (go && !ota_gate(why, sizeof(why))) run_install(false, &aerr);
#endif
    }
}

void update_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    psram_task(task, "update", CONFIG_FILLA_PANEL_UPDATE_STACK, NULL, 4, NULL);   // checks only: installs run in install_task
}

void update_check_now(void) { s_check_req = true; }

void update_info(update_info_t *out)
{
    lock();
    *out = s_info;
    out->age_s = s_checked_at ? (esp_timer_get_time() - s_checked_at) / 1000000 : -1;
    unlock();
}

bool update_install(bool allow_unofficial, nv_update_err_t *err)
{
    if (ota_in_progress()) { err->code = "update_in_progress"; snprintf(err->msg, sizeof(err->msg), "an update is in progress"); return false; }
    if (nv_update_restart_pending()) { err->code = "restart_pending"; snprintf(err->msg, sizeof(err->msg), "an update is installed and waiting to restart"); return false; }
    char why[96];
    const char *g = ota_gate(why, sizeof(why));
    if (g) { err->code = g; snprintf(err->msg, sizeof(err->msg), "%s", why); return false; }
    lock();
    bool unofficial = s_info.ok && !s_info.rel.signed_official;
    unlock();
    if (unofficial && !allow_unofficial) {
        err->code = "unofficial";
        snprintf(err->msg, sizeof(err->msg), "%.60s, not NuVoxel: confirm to install it anyway", s_info.rel.label);
        return false;
    }
    s_allow_unofficial = allow_unofficial;
    s_install_req = true;
    return true;
}

void update_list_now(void)
{
    lock(); s_list_state = UPDATE_JOB_BUSY; unlock();
    s_list_req = true;
}

update_job_t update_list(char tags[][40], int max, int *n, char *err, size_t errn)
{
    lock();
    update_job_t st = s_list_state;
    *n = s_list_n < max ? s_list_n : max;
    memcpy(tags, s_list, (size_t)*n * 40);
    strlcpy(err, s_list_err, errn);
    unlock();
    return st;
}

void update_pick(const char *tag)
{
    lock();
    strlcpy(s_pick_tag, tag, sizeof(s_pick_tag));
    s_pick_state = UPDATE_JOB_BUSY;
    unlock();
    s_pick_req = true;
}

update_job_t update_picked(nv_release_t *out, char *err, size_t errn)
{
    lock();
    update_job_t st = s_pick_state;
    *out = s_pick;
    strlcpy(err, s_pick_err, errn);
    unlock();
    return st;
}

bool update_install_picked(bool allow_unofficial, nv_update_err_t *err)
{
    if (ota_in_progress()) { err->code = "update_in_progress"; snprintf(err->msg, sizeof(err->msg), "an update is in progress"); return false; }
    if (nv_update_restart_pending()) { err->code = "restart_pending"; snprintf(err->msg, sizeof(err->msg), "an update is installed and waiting to restart"); return false; }
    char why[96];
    const char *g = ota_gate(why, sizeof(why));
    if (g) { err->code = g; snprintf(err->msg, sizeof(err->msg), "%s", why); return false; }
    lock();
    bool ready = s_pick_state == UPDATE_JOB_DONE;
    bool unofficial = ready && s_pick.signer != NV_SIGNER_NUVOXEL;
    unlock();
    if (!ready) { err->code = "not_ready"; snprintf(err->msg, sizeof(err->msg), "pick a release first"); return false; }
    if (unofficial && !allow_unofficial) {
        err->code = "unofficial";
        snprintf(err->msg, sizeof(err->msg), "%.60s, not NuVoxel: confirm to install it anyway", s_pick.label);
        return false;
    }
    lock(); s_install_pick = true; unlock();
    s_allow_unofficial = allow_unofficial;
    s_install_req = true;
    return true;
}

bool update_install_remote(const char *tag, const char *sha256, nv_update_err_t *err)
{
    if (ota_in_progress()) { err->code = "update_in_progress"; snprintf(err->msg, sizeof(err->msg), "an update is in progress"); return false; }
    if (nv_update_restart_pending()) { err->code = "restart_pending"; snprintf(err->msg, sizeof(err->msg), "an update is installed and waiting to restart"); return false; }
    if (s_remote_req || s_install_req) { err->code = "update_in_progress"; snprintf(err->msg, sizeof(err->msg), "an update is about to start"); return false; }
    char why[96];
    const char *g = ota_gate(why, sizeof(why));
    if (g) { err->code = g; snprintf(err->msg, sizeof(err->msg), "%s", why); return false; }
    lock();
    strlcpy(s_remote_tag, tag, sizeof(s_remote_tag));
    strlcpy(s_remote_sha, sha256 ? sha256 : "", sizeof(s_remote_sha));
    unlock();
    s_remote_req = true;
    return true;
}

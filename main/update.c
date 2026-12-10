// NuVoxel Panel — pulling releases from GitHub. See update.h.
#include "update.h"
#include "ota.h"
#include "panel_model.h"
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
    if (ok) ESP_LOGI(TAG, "latest %s (%s), running %s: %s", rel.version, rel.signed_official ? "official" : "unofficial",
                     nv_update_running_version(), rel.newer ? "update available" : "up to date");
    else ESP_LOGW(TAG, "check failed: %s", err.msg);
    ESP_LOGI(TAG, "stack left after check: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void do_install(bool allow_unofficial)
{
    lock();
    bool have = s_info.ok;
    nv_release_t rel = s_info.rel;
    unlock();
    if (!have) { do_check(); lock(); have = s_info.ok; rel = s_info.rel; unlock(); }
    if (!have) return;
    nv_update_err_t err = {0};
    if (!nv_update_install(&rel, allow_unofficial, &err)) {
        ESP_LOGW(TAG, "install %s refused: %s", rel.version, err.msg);
        lock();
        strlcpy(s_info.error, err.msg, sizeof(s_info.error));
        strlcpy(s_info.error_code, err.code ? err.code : "failed", sizeof(s_info.error_code));
        unlock();
    }
    ESP_LOGI(TAG, "stack left after install: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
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

        if (s_install_req) {
            s_install_req = false;
            do_install(s_allow_unofficial);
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
        if (go && !ota_gate(why, sizeof(why))) do_install(false);
#endif
    }
}

void update_start(void)
{
    s_mx = xSemaphoreCreateMutex();
    xTaskCreate(task, "update", CONFIG_FILLA_PANEL_UPDATE_STACK, NULL, 4, NULL);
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
        snprintf(err->msg, sizeof(err->msg), "this release is not signed by NuVoxel; confirm to install it anyway");
        return false;
    }
    s_allow_unofficial = allow_unofficial;
    s_install_req = true;
    return true;
}

// NuVoxel Panel — which machine this Panel is for. See machine_choice.h.
#include "machine_choice.h"
#include "machine_adapter.h"
#include "machine_view.h"
#include "panel_id.h"
#include "panel_model.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdkconfig.h"

static const char *TAG = "choice";
#define NS "fp_choice"
#define HEARD_US (60LL * 1000000)

static SemaphoreHandle_t s_mx;
static mc_machine_t s_cur;
static struct { char name[40], ip[16]; int64_t us; } s_heard[8];

static void lock(void)   { xSemaphoreTake(s_mx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mx); }

void mc_init(void)
{
    s_mx = xSemaphoreCreateMutex();
#if CONFIG_FILLA_PANEL_Z1_LINK_USB
    s_cur.kind = MC_USB;
#endif
    nvs_handle_t h;
    uint8_t k;
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_u8(h, "kind", &k) == ESP_OK && k <= MC_LINKED) {
        size_t a = sizeof(s_cur.id), b = sizeof(s_cur.name);
        s_cur.kind = (mc_kind_t)k;
        nvs_get_str(h, "id", s_cur.id, &a);
        nvs_get_str(h, "name", s_cur.name, &b);
    }
    nvs_close(h);
    ESP_LOGI(TAG, "this Panel is for %s", s_cur.kind == MC_USB ? "the machine on USB" : s_cur.kind ? s_cur.name : "no machine yet");
}

void mc_get(mc_machine_t *out) { lock(); *out = s_cur; unlock(); }
bool mc_is(mc_kind_t kind) { lock(); bool is = s_cur.kind == kind; unlock(); return is; }
bool mc_has_machine(const panel_model_t *m)
{
    return mc_is(MC_NET) || (mc_is(MC_USB) && (m->link == PM_LINK_UP || m->pair != PM_PAIR_NONE || m->paired_name[0]));
}

bool mc_through_panel(const char *id, char *name, size_t n)
{
    const char *suffix = CONFIG_FILLA_PANEL_Z1_NAME_SUFFIX;
    size_t l = strlen(id), k = strlen(suffix);
    bool via = k && l > k && !strcmp(id + l - k, suffix);
    if (name) { strlcpy(name, id, n); if (via && l - k < n) name[l - k] = 0; }
    return via;
}

bool mc_is_through_panel(void)
{
    mc_machine_t m;
    mc_get(&m);
    return m.kind == MC_NET && mc_through_panel(m.id, NULL, 0);
}

static bool same(const mc_machine_t *a, const mc_machine_t *b) { return a->kind == b->kind && !strcmp(a->id, b->id); }

bool mc_set(const mc_machine_t *to, char *msg, size_t n)
{
    mc_machine_t none = {0}, cur;
    if (!to) to = &none;
    mc_get(&cur);
    if (same(&cur, to)) { snprintf(msg, n, "Already chosen."); return true; }
    panel_model_t m;
    panel_model_snapshot(&m);
    if (m.link == PM_LINK_UP) {
        const char *why = m.job_active ? "the current machine is running a program" : m.transfer_active ? "a file is being sent through the Panel"
                        : m.client ? "an app is connected through the Panel" : NULL;
        if (why) { snprintf(msg, n, "Not changed: %s.", why); return false; }
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) { snprintf(msg, n, "The Panel could not save that."); return false; }
    bool ok = nvs_set_u8(h, "kind", to->kind) == ESP_OK && nvs_set_str(h, "id", to->id) == ESP_OK &&
              nvs_set_str(h, "name", to->name) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    if (!ok) { snprintf(msg, n, "The Panel could not save that."); return false; }
    lock(); s_cur = *to; s_cur.ip[0] = 0; unlock();
    ESP_LOGW(TAG, "now for %s", to->kind == MC_USB ? "the machine on USB" : to->kind ? to->name : "no machine");
    // The old machine's pairing goes with it, and whatever was known of it.
    if (g_machine_adapter.machine_changed) g_machine_adapter.machine_changed();
    char own[40];
    mc_through_panel(to->id, own, sizeof(own));
    panel_id_choose(to->kind == MC_NET ? own : NULL, to->ip);
    if (to->kind) snprintf(msg, n, "This Panel is now for %s.", to->name);
    else snprintf(msg, n, "No machine chosen.");
    return true;
}

bool mc_heard(const char *name, const char *ip)
{
    int64_t now = esp_timer_get_time();
    lock();
    int at = 0;
    for (int i = 0; i < (int)(sizeof(s_heard) / sizeof(*s_heard)); i++) {
        if (s_heard[i].us && !strcasecmp(s_heard[i].name, name)) { at = i; break; }
        if (s_heard[i].us < s_heard[at].us) at = i;       // else the empty or oldest one
    }
    // Two Panels can announce one machine: stay with the first while it keeps announcing.
    if (s_heard[at].us && !strcasecmp(s_heard[at].name, name) && strcmp(s_heard[at].ip, ip) && now - s_heard[at].us < 10000000) {
        unlock();
        return false;
    }
    strlcpy(s_heard[at].name, name, sizeof(s_heard[at].name));
    strlcpy(s_heard[at].ip, ip, sizeof(s_heard[at].ip));
    s_heard[at].us = now;
    bool ours = s_cur.kind == MC_NET && !strcasecmp(s_cur.id, name);
    unlock();
    return ours;
}

int mc_list(mc_machine_t *out, int max)
{
    int n = 0;
    memset(out, 0, max * sizeof(*out));
#if CONFIG_FILLA_PANEL_Z1_LINK_USB
    if (n < max) { out[n].kind = MC_USB; strcpy(out[n++].name, "Machine on USB"); }
#endif
    int64_t now = esp_timer_get_time();
    lock();
    for (int i = 0; i < (int)(sizeof(s_heard) / sizeof(*s_heard)) && n < max; i++) {
        if (!s_heard[i].us || now - s_heard[i].us > HEARD_US) continue;
        out[n].kind = MC_NET;
        strlcpy(out[n].id, s_heard[i].name, sizeof(out[n].id));
        mc_through_panel(s_heard[i].name, out[n].name, sizeof(out[n].name));
        strlcpy(out[n++].ip, s_heard[i].ip, sizeof(out[0].ip));
    }
    unlock();
#if CONFIG_FILLA_PANEL_MACHINES_SCREEN
    mv_machine_t *v = malloc(MV_MAX * sizeof(*v));
    int k = v ? mv_list(v, MV_MAX) : 0;
    for (int i = 0; i < k && n < max; i++) {
        out[n].kind = MC_LINKED;
        strlcpy(out[n].id, v[i].id, sizeof(out[n].id));
        strlcpy(out[n++].name, v[i].name, sizeof(out[0].name));
    }
    free(v);
#endif
    return n;
}

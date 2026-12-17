// FillaPanel — identity and pairing. See panel_id.h.
#include "panel_id.h"
#include "panel_model.h"
#include "netcfg.h"
#include "machine_choice.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "sdkconfig.h"

static const char *TAG = "pair";
#define NS "fp_pair"

// A configured machine name stands in until the machine is identified.
#ifdef CONFIG_FILLA_PANEL_Z1_MACHINE_NAME
#define CFG_NAME CONFIG_FILLA_PANEL_Z1_MACHINE_NAME
#else
#define CFG_NAME ""
#endif

typedef struct {
    char name[32], model[24], fw[24], wifi_ip[16], serial[40], sn[32];   // serial: USB; sn: the machine's own
} ident_t;

static SemaphoreHandle_t s_mx;
static ident_t s_paired;          // NVS
static ident_t s_cur;             // the attached machine, as learned this session
static bool    s_attached;
static pm_pair_t s_state;
static char    s_host[40];
static volatile bool s_name_known;
static void  (*s_host_cb)(const char *);

// Machines heard on the LAN recently (for "the only machine heard" matching).
#define SEEN_MAX 4
static struct { char name[32]; char ip[16]; int64_t us; } s_seen[SEEN_MAX];

void panel_id_on_hostname(void (*cb)(const char *)) { s_host_cb = cb; }

static bool empty(const ident_t *i) { return !i->name[0] && !i->serial[0]; }

static void load(void)
{
    nvs_handle_t h;
    memset(&s_paired, 0, sizeof(s_paired));
    if (nvs_open(NS, NVS_READONLY, &h) != ESP_OK) return;
    size_t n;
    n = sizeof(s_paired.name);    nvs_get_str(h, "name", s_paired.name, &n);
    n = sizeof(s_paired.model);   nvs_get_str(h, "model", s_paired.model, &n);
    n = sizeof(s_paired.fw);      nvs_get_str(h, "fw", s_paired.fw, &n);
    n = sizeof(s_paired.wifi_ip); nvs_get_str(h, "wifi_ip", s_paired.wifi_ip, &n);
    n = sizeof(s_paired.serial);  nvs_get_str(h, "serial", s_paired.serial, &n);
    n = sizeof(s_paired.sn);      nvs_get_str(h, "sn", s_paired.sn, &n);
    nvs_close(h);
}

static void store(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (empty(&s_paired)) {
        nvs_erase_all(h);
    } else {
        nvs_set_str(h, "name", s_paired.name);
        nvs_set_str(h, "model", s_paired.model);
        nvs_set_str(h, "fw", s_paired.fw);
        nvs_set_str(h, "wifi_ip", s_paired.wifi_ip);
        nvs_set_str(h, "serial", s_paired.serial);
        nvs_set_str(h, "sn", s_paired.sn);
    }
    nvs_commit(h);
    nvs_close(h);
}

// "Makera_Z1P_000123" -> "z1p-000123"
static void slug(const char *name, char *out, size_t n)
{
    if (!strncasecmp(name, "makera_", 7) || !strncasecmp(name, "makera-", 7)) name += 7;
    size_t o = 0;
    bool dash = true;                      // no leading dash
    for (; *name && o + 1 < n; name++) {
        unsigned char c = (unsigned char)*name;
        if (isalnum(c)) { out[o++] = (char)tolower(c); dash = false; }
        else if (!dash) { out[o++] = '-'; dash = true; }
    }
    while (o && out[o - 1] == '-') o--;
    out[o] = 0;
}

static void compute_hostname(char *buf, size_t n)
{
    char ov[33];
    netcfg_hostname_override(ov, sizeof(ov));
    if (ov[0]) { strlcpy(buf, ov, n); return; }
    char s[24] = "";
    const char *name = s_state == PM_PAIR_MISMATCH ? "" : s_cur.name[0] ? s_cur.name : s_paired.name;
    // Only the Panel on its USB port is named for a machine: several can be for one on the network.
    if (name[0] && mc_is(MC_USB)) slug(name, s, sizeof(s));
    if (s[0]) { snprintf(buf, n, "nuvoxel-panel-%s", s); return; }
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    snprintf(buf, n, "nuvoxel-panel-%02x%02x%02x", mac[3], mac[4], mac[5]);
}

// Merge what we know into the model and NVS. Caller holds s_mx.
static void reconcile_locked(void)
{
    pm_pair_t st = PM_PAIR_NONE;
    bool dirty = false;
    if (s_attached) {
        bool comparable = false, match = false;
        if (s_cur.sn[0] && s_paired.sn[0]) { comparable = true; match = !strcmp(s_cur.sn, s_paired.sn); }
        else if (s_cur.serial[0] && s_paired.serial[0]) { comparable = true; match = !strcmp(s_cur.serial, s_paired.serial); }
        else if (s_cur.name[0] && s_paired.name[0]) { comparable = true; match = !strcasecmp(s_cur.name, s_paired.name); }
        if (empty(&s_paired) && !empty(&s_cur)) {
            s_paired = s_cur;
            dirty = true;
            st = PM_PAIR_NEW;
            ESP_LOGW(TAG, "paired with %s (serial \"%s\")", s_cur.name[0] ? s_cur.name : "(name not known yet)", s_cur.serial);
        } else if (comparable && !match) {
            st = PM_PAIR_MISMATCH;
        } else if (comparable || empty(&s_cur)) {
            st = s_state == PM_PAIR_NEW ? PM_PAIR_NEW : (comparable ? PM_PAIR_OK : PM_PAIR_NONE);
        } else {
            st = s_state == PM_PAIR_NEW ? PM_PAIR_NEW : PM_PAIR_OK;   // nothing contradicts it yet
        }
        if (st != PM_PAIR_MISMATCH && st != PM_PAIR_NONE) {
            // Same machine: fill in / refresh what the pairing records.
            ident_t before = s_paired;
            if (s_cur.name[0])    strlcpy(s_paired.name, s_cur.name, sizeof(s_paired.name));
            if (s_cur.serial[0])  strlcpy(s_paired.serial, s_cur.serial, sizeof(s_paired.serial));
            if (s_cur.sn[0])      strlcpy(s_paired.sn, s_cur.sn, sizeof(s_paired.sn));
            if (s_cur.model[0])   strlcpy(s_paired.model, s_cur.model, sizeof(s_paired.model));
            if (s_cur.fw[0])      strlcpy(s_paired.fw, s_cur.fw, sizeof(s_paired.fw));
            if (s_cur.wifi_ip[0]) strlcpy(s_paired.wifi_ip, s_cur.wifi_ip, sizeof(s_paired.wifi_ip));
            if (memcmp(&before, &s_paired, sizeof(before))) dirty = true;
        }
    }
    if (st == PM_PAIR_MISMATCH && s_state != PM_PAIR_MISMATCH)
        ESP_LOGW(TAG, "a DIFFERENT machine is attached: %s (serial \"%s\"); paired with %s (serial \"%s\")",
                 s_cur.name, s_cur.serial, s_paired.name, s_paired.serial);
    s_state = st;
    if (dirty) store();

    char host[40];
    compute_hostname(host, sizeof(host));
    bool host_changed = strcmp(host, s_host) != 0;
    strlcpy(s_host, host, sizeof(s_host));

    panel_model_t *m = panel_model_lock();
    m->pair = st;
    strlcpy(m->paired_name, s_paired.name, sizeof(m->paired_name));
    strlcpy(m->hostname, s_host, sizeof(m->hostname));
    // What to show: the attached machine if we know anything about it, else the
    // machine this panel is paired with (the screen then says "Looking for <it>").
    const ident_t *show = (s_attached && (s_cur.name[0] || st == PM_PAIR_MISMATCH)) ? &s_cur :
                          (st == PM_PAIR_MISMATCH ? &s_cur : &s_paired);
    const char *name = show->name[0] ? show->name :
                       CFG_NAME[0] ? CFG_NAME : "Machine";
    s_name_known = show->name[0] || CFG_NAME[0];
    strlcpy(m->machine_name, name, sizeof(m->machine_name));
    strlcpy(m->mach_model, s_attached && s_cur.model[0] ? s_cur.model : show->model, sizeof(m->mach_model));
    strlcpy(m->mach_serial, s_attached ? s_cur.serial : show->serial, sizeof(m->mach_serial));
    // The machine's own serial: the paired one's until the attached machine says
    // (a Z1 answers only when asked, and the answer is the same for the same machine).
    strlcpy(m->mach_sn, s_attached && s_cur.sn[0] ? s_cur.sn : st == PM_PAIR_MISMATCH ? "" : s_paired.sn, sizeof(m->mach_sn));
    strlcpy(m->mach_wifi_ip, (s_attached && s_cur.wifi_ip[0]) ? s_cur.wifi_ip : (st == PM_PAIR_MISMATCH ? "" : s_paired.wifi_ip),
            sizeof(m->mach_wifi_ip));
    if (s_attached && s_cur.fw[0]) strlcpy(m->firmware, s_cur.fw, sizeof(m->firmware));
    panel_model_unlock();

    if (host_changed) {
        ESP_LOGI(TAG, "hostname %s", s_host);
        if (s_host_cb) s_host_cb(s_host);
    }
}

#define LOCKED(body) do { xSemaphoreTake(s_mx, portMAX_DELAY); body; reconcile_locked(); xSemaphoreGive(s_mx); } while (0)

void panel_id_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    load();
    if (!empty(&s_paired))
        ESP_LOGI(TAG, "paired with %s (%s, serial \"%s\", Wi-Fi %s)", s_paired.name, s_paired.model,
                 s_paired.serial, s_paired.wifi_ip[0] ? s_paired.wifi_ip : "unknown");
    else ESP_LOGI(TAG, "not paired with a machine yet");
    LOCKED((void)0);
}

void panel_id_attached(bool attached, const char *serial)
{
    LOCKED({
        if (attached && !s_attached) memset(&s_cur, 0, sizeof(s_cur));
        s_attached = attached;
        if (!attached) { memset(&s_cur, 0, sizeof(s_cur)); s_state = PM_PAIR_NONE; }
        else if (serial) strlcpy(s_cur.serial, serial, sizeof(s_cur.serial));
        // A link with no serial number of its own: the beacon or a manual name
        // will identify it; until then the configured name stands in.
        if (attached && !s_cur.name[0] && CFG_NAME[0])
            strlcpy(s_cur.name, CFG_NAME, sizeof(s_cur.name));
    });
}

void panel_id_set_model(const char *model)
{
    if (!model || !strcmp(model, s_cur.model)) return;
    LOCKED(strlcpy(s_cur.model, model, sizeof(s_cur.model)));
}

void panel_id_set_sn(const char *sn)
{
    if (!sn || !sn[0] || !strcmp(sn, s_cur.sn)) return;
    ESP_LOGI(TAG, "machine serial number %s", sn);
    LOCKED(strlcpy(s_cur.sn, sn, sizeof(s_cur.sn)));
}

void panel_id_set_firmware(const char *fw)
{
    if (!fw || !strcmp(fw, s_cur.fw)) return;
    LOCKED(strlcpy(s_cur.fw, fw, sizeof(s_cur.fw)));
}

bool panel_id_beacon(const char *name, const char *ip)
{
    if (!name || !name[0] || !ip) return false;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int64_t now = esp_timer_get_time();
    int slot = -1, distinct = 0;
    for (int i = 0; i < SEEN_MAX; i++) {
        if (s_seen[i].us && now - s_seen[i].us > 60LL * 1000000) s_seen[i].us = 0;
        if (s_seen[i].us && !strcmp(s_seen[i].name, name)) slot = i;
    }
    if (slot < 0) for (int i = 0; i < SEEN_MAX; i++) if (!s_seen[i].us) { slot = i; break; }
    if (slot < 0) slot = 0;
    strlcpy(s_seen[slot].name, name, sizeof(s_seen[slot].name));
    strlcpy(s_seen[slot].ip, ip, sizeof(s_seen[slot].ip));
    s_seen[slot].us = now;
    for (int i = 0; i < SEEN_MAX; i++) if (s_seen[i].us) distinct++;

    bool ours;
    if (s_cur.name[0]) ours = !strcasecmp(s_cur.name, name);
    else if (s_paired.name[0] && s_state != PM_PAIR_MISMATCH) ours = !strcasecmp(s_paired.name, name);
    else ours = distinct == 1;
    // The beacon identifies the attached machine only if one is attached; with
    // nothing attached it may still refresh the paired machine's Wi-Fi address.
    bool changed = false;
    if (ours && s_attached) {
        if (strcmp(s_cur.name, name) || strcmp(s_cur.wifi_ip, ip)) changed = true;
        strlcpy(s_cur.name, name, sizeof(s_cur.name));
        strlcpy(s_cur.wifi_ip, ip, sizeof(s_cur.wifi_ip));
    } else if (!s_attached && s_paired.name[0] && !strcasecmp(s_paired.name, name) && strcmp(s_paired.wifi_ip, ip)) {
        strlcpy(s_paired.wifi_ip, ip, sizeof(s_paired.wifi_ip));
        store();
        changed = true;
    }
    if (changed) reconcile_locked();
    xSemaphoreGive(s_mx);
    return ours;
}

void panel_id_set_manual(const char *name, const char *wifi_ip)
{
    LOCKED({
        ident_t *t = s_attached ? &s_cur : &s_paired;
        if (name && name[0]) strlcpy(t->name, name, sizeof(t->name));
        if (wifi_ip) strlcpy(t->wifi_ip, wifi_ip, sizeof(t->wifi_ip));
        if (!s_attached) store();
    });
}

bool panel_id_accept(void)
{
    bool ok;
    LOCKED({
        ok = s_attached && !empty(&s_cur);
        if (ok) {
            ESP_LOGW(TAG, "re-paired: %s -> %s", s_paired.name, s_cur.name);
            s_paired = s_cur;
            store();
            s_state = PM_PAIR_NEW;
        }
    });
    return ok;
}

void panel_id_forget(void)
{
    LOCKED({
        memset(&s_paired, 0, sizeof(s_paired));
        store();
        s_state = PM_PAIR_NONE;
        ESP_LOGW(TAG, "pairing forgotten");
    });
}

void panel_id_choose(const char *name, const char *wifi_ip)
{
    LOCKED({
        memset(&s_paired, 0, sizeof(s_paired));
        memset(&s_cur, 0, sizeof(s_cur));
        s_attached = false;                  // its link closes now; the next one attaches anew
        s_state = PM_PAIR_NONE;
        if (name) strlcpy(s_paired.name, name, sizeof(s_paired.name));
        if (name && wifi_ip) strlcpy(s_paired.wifi_ip, wifi_ip, sizeof(s_paired.wifi_ip));
        store();
    });
}

void panel_id_hostname(char *buf, size_t n)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(buf, s_host, n);
    xSemaphoreGive(s_mx);
}

void panel_id_refresh(void) { LOCKED((void)0); }

bool panel_id_name_known(void) { return s_name_known; }

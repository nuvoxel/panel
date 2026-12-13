// FillaPanel — machine-independent model. See panel_model.h.
#include "panel_model.h"
#include "esp_attr.h"
#include "halo.h"
#include "machine_adapter.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

static SemaphoreHandle_t s_mx;
static EXT_RAM_BSS_ATTR panel_model_t s_m;

void panel_model_init(const char *adapter_id, pm_consumable_t kind)
{
    s_mx = xSemaphoreCreateMutex();
    memset(&s_m, 0, sizeof(s_m));
    strncpy(s_m.adapter, adapter_id, sizeof(s_m.adapter) - 1);
    strcpy(s_m.machine_name, "Machine");
    s_m.kind = kind;
    s_m.current = s_m.to_load = s_m.next = -1;
    s_m.laser_pct = -1;
    s_m.gp_battery = -1;
    s_m.sys_pct = -1;
}

static uint32_t age_ms(int64_t t) { return t ? (uint32_t)((esp_timer_get_time() - t) / 1000) : UINT32_MAX; }

// Next change from the scanned job, if the job's bytes crossed the panel.
static void refresh_job_locked(void)
{
    s_m.job_known = false;
    s_m.next = -1;
    s_m.changes_total = s_m.changes_done = 0;
    if (!s_m.job_path[0]) return;
    gscan_file_t f;
    if (!gscan_find(s_m.job_path, &f)) return;
    s_m.job_known = true;
    s_m.changes_total = f.n_changes;
    uint32_t line = s_m.job_active ? s_m.line : 0;
    for (int i = 0; i < f.n_changes; i++) if (f.changes[i].line < line) s_m.changes_done++;
    // While waiting at a change, "next" is the one after this one.
    uint32_t from = line + (s_m.state == PM_CHANGE ? 1 : 0);
    s_m.next = gscan_next_tool(&f, from, &s_m.next_line);
}

static void update_halo(const panel_model_t *m);

panel_model_t *panel_model_lock(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    return &s_m;
}

static void job_title_ended(void);

void panel_model_unlock(void)
{
    // A title an app gave is for the job it sent: it goes when that job ends.
    static bool was_active;
    if (was_active && !s_m.job_active) job_title_ended();
    was_active = s_m.job_active;
    refresh_job_locked();
    s_m.version++;
    panel_model_t copy = s_m;
    copy.status_age_ms = age_ms(s_m._status_us);
    xSemaphoreGive(s_mx);
    update_halo(&copy);
}

void panel_model_mark_status(panel_model_t *m)
{
    m->have_status = true;
    m->_status_us = esp_timer_get_time();
}

void panel_model_set_alarm(panel_model_t *m, int code, const char *text)
{
    m->alarm_code = code;
    if (text) {
        strncpy(m->alarm_text, text, sizeof(m->alarm_text) - 1);
        m->alarm_text[sizeof(m->alarm_text) - 1] = 0;
    }
    m->_alarm_us = esp_timer_get_time();
}

void panel_model_set_link(pm_link_t st, const char *desc)
{
    panel_model_t *m = panel_model_lock();
    m->link = st;
    if (desc) { strncpy(m->link_desc, desc, sizeof(m->link_desc) - 1); m->link_desc[sizeof(m->link_desc) - 1] = 0; }
    if (st != PM_LINK_UP) { m->have_status = false; m->_status_us = 0; }
    panel_model_unlock();
}

void panel_model_set_client(bool on, const char *ip)
{
    panel_model_t *m = panel_model_lock();
    m->client = on;
    strncpy(m->client_ip, on && ip ? ip : "", sizeof(m->client_ip) - 1);
    panel_model_unlock();
}

void panel_model_set_gamepad(pm_gamepad_t gp, int battery, int pair_left_s, bool linked, bool armed)
{
    panel_model_t *m = panel_model_lock();
    bool changed = m->gp != gp || m->gp_battery != battery || m->gp_pair_left_s != pair_left_s ||
                   m->gp_linked != linked || m->gp_armed != armed;
    m->gp = gp;
    m->gp_battery = battery;
    m->gp_pair_left_s = pair_left_s;
    m->gp_linked = linked;
    m->gp_armed = armed;
    if (!changed) m->version--;     // unlock bumps it; a no-op refresh is not a change
    panel_model_unlock();
}

void panel_model_set_eth(bool up, const char *ip)
{
    panel_model_t *m = panel_model_lock();
    bool changed = m->eth_up != up || strcmp(m->my_ip, up && ip ? ip : "");
    m->eth_up = up;
    strncpy(m->my_ip, up && ip ? ip : "", sizeof(m->my_ip) - 1);
    if (!changed) m->version--;     // unlock bumps it; a no-op refresh is not a change
    panel_model_unlock();
}

void panel_model_set_machine_name(const char *name)
{
    if (!name || !*name) return;
    panel_model_t *m = panel_model_lock();
    bool changed = strcmp(name, m->machine_name) != 0;
    strncpy(m->machine_name, name, sizeof(m->machine_name) - 1);
    m->machine_name[sizeof(m->machine_name) - 1] = 0;
    if (!changed) m->version--;
    panel_model_unlock();
}

void panel_model_snapshot(panel_model_t *out)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    *out = s_m;
    out->status_age_ms = age_ms(s_m._status_us);
    out->alarm_age_ms = age_ms(s_m._alarm_us);
    xSemaphoreGive(s_mx);
}

uint32_t panel_model_status_age_ms(void)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    uint32_t a = age_ms(s_m._status_us);
    xSemaphoreGive(s_mx);
    return a;
}

const char *pm_state_name(pm_state_t s)
{
    switch (s) {
    case PM_IDLE:    return "Idle";
    case PM_RUNNING: return "Running";
    case PM_HOLD:    return "Feed hold";
    case PM_PAUSED:  return "Paused";
    case PM_CHANGE:  return "Change";
    case PM_WAITING: return "Waiting";
    case PM_HOMING:  return "Homing";
    case PM_ALARM:   return "Alarm";
    case PM_SLEEP:   return "Asleep";
    default:         return "Unknown";
    }
}

// ── colors ───────────────────────────────────────────────────────────────────
// Placeholder sticker palette for tools T1..T8 (then repeating), T0/probe white.
// TODO(fiq): tools take their color from the Filla IQ bit catalog (cnc/bits.yaml
// already records ring_color per bit); filaments from the spool's color_hex in
// Filla IQ inventory (or the AMS slot a Bambu adapter reports).
typedef struct { bool known, has_color, has_geom; uint8_t r, g, b; char desc[64]; pm_bit_geom_t geom; } pm_info_t;
static EXT_RAM_BSS_ATTR pm_info_t s_cat[PM_CATALOG_MAX];
static portMUX_TYPE s_cat_mux = portMUX_INITIALIZER_UNLOCKED;

void panel_model_set_consumable_info(int id, const char *desc, bool has_color,
                                     uint8_t r, uint8_t g, uint8_t b)
{
    if (id < 0 || id >= PM_CATALOG_MAX) return;
    taskENTER_CRITICAL(&s_cat_mux);
    pm_info_t *e = &s_cat[id];
    e->known = true;
    e->has_color = has_color;
    e->r = r; e->g = g; e->b = b;
    snprintf(e->desc, sizeof(e->desc), "%s", desc ? desc : "");
    taskEXIT_CRITICAL(&s_cat_mux);
    panel_model_lock();          // bump the version so the screen and halo redraw
    panel_model_unlock();
}

void panel_model_set_bit_geom(int id, const pm_bit_geom_t *g)
{
    if (id < 0 || id >= PM_CATALOG_MAX) return;
    taskENTER_CRITICAL(&s_cat_mux);
    s_cat[id].known = true;
    s_cat[id].has_geom = g != NULL;
    if (g) s_cat[id].geom = *g;
    taskEXIT_CRITICAL(&s_cat_mux);
    panel_model_lock();
    panel_model_unlock();
}

static pm_probe_t s_probe;
static char s_probe_name[48];

void panel_model_set_probe(pm_probe_t style, const char *name)
{
    taskENTER_CRITICAL(&s_cat_mux);
    s_probe = style;
    snprintf(s_probe_name, sizeof(s_probe_name), "%s", name ? name : "");
    taskEXIT_CRITICAL(&s_cat_mux);
    panel_model_lock();
    panel_model_unlock();
}

pm_probe_t pm_probe(char *name, int len)
{
    taskENTER_CRITICAL(&s_cat_mux);
    pm_probe_t s = s_probe;
    if (name && len > 0) snprintf(name, len, "%s", s_probe_name);
    taskEXIT_CRITICAL(&s_cat_mux);
    return s;
}

void panel_model_clear_consumable_info(void)
{
    taskENTER_CRITICAL(&s_cat_mux);
    memset(s_cat, 0, sizeof(s_cat));
    s_probe = PM_PROBE_UNKNOWN;
    s_probe_name[0] = 0;
    taskEXIT_CRITICAL(&s_cat_mux);
    panel_model_lock();
    panel_model_unlock();
}

static char s_job_title[64], s_job_file[GSCAN_PATH_MAX];

void panel_model_set_job_title(const char *title, const char *file)
{
    taskENTER_CRITICAL(&s_cat_mux);
    snprintf(s_job_title, sizeof(s_job_title), "%s", title ? title : "");
    snprintf(s_job_file, sizeof(s_job_file), "%s", title && file ? file : "");
    taskEXIT_CRITICAL(&s_cat_mux);
    panel_model_lock();
    panel_model_unlock();
}

static void job_title_ended(void)
{
    taskENTER_CRITICAL(&s_cat_mux);
    s_job_title[0] = s_job_file[0] = 0;
    taskEXIT_CRITICAL(&s_cat_mux);
}

bool pm_job_title(const char *job_path, char *buf, int len)
{
    const char *base = job_path ? strrchr(job_path, '/') : NULL;
    base = base ? base + 1 : job_path ? job_path : "";
    taskENTER_CRITICAL(&s_cat_mux);
    bool ok = s_job_title[0] && (!s_job_file[0] || strcmp(s_job_file, base) == 0);
    if (ok) snprintf(buf, len, "%s", s_job_title);
    taskEXIT_CRITICAL(&s_cat_mux);
    return ok;
}

static bool cat_get(int id, pm_info_t *out)
{
    if (id < 0 || id >= PM_CATALOG_MAX) return false;
    taskENTER_CRITICAL(&s_cat_mux);
    *out = s_cat[id];
    taskEXIT_CRITICAL(&s_cat_mux);
    return out->known;
}

bool pm_bit_geom(int id, pm_bit_geom_t *out)
{
    pm_info_t e;
    if (!cat_get(id, &e) || !e.has_geom || e.geom.shape == PM_SHAPE_NONE) return false;
    *out = e.geom;
    return true;
}

bool pm_consumable_desc(int id, char *buf, int len)
{
    pm_info_t e;
    bool ok = cat_get(id, &e);
    snprintf(buf, len, "%s", ok ? e.desc : "");
    return ok;
}

pm_tool_kind_t pm_tool_kind(pm_consumable_t kind, int id)
{
    if (kind == PM_CONSUMABLE_FILAMENT) return id < 0 ? PM_TOOL_NONE : PM_TOOL_BIT;
    if (g_machine_adapter.tool_kind) return g_machine_adapter.tool_kind(id);
    return id < 0 ? PM_TOOL_NONE : id == 0 ? PM_TOOL_PROBE : PM_TOOL_BIT;
}

const char *pm_tool_kind_label(pm_tool_kind_t k)
{
    switch (k) {
    case PM_TOOL_LASER: return "Laser module";
    case PM_TOOL_PROBE: return "Probe";
    case PM_TOOL_NONE:  return "No tool";
    default:            return "";
    }
}

const char *pm_consumable_name(pm_consumable_t kind, int id, char *buf, int len)
{
    if (kind == PM_CONSUMABLE_FILAMENT) {
        if (id < 0) snprintf(buf, len, "None");
        else snprintf(buf, len, "F%d", id);
        return buf;
    }
    switch (pm_tool_kind(kind, id)) {
    case PM_TOOL_NONE:  snprintf(buf, len, "No tool"); break;
    case PM_TOOL_PROBE: snprintf(buf, len, "Probe"); break;
    default:            snprintf(buf, len, "T%d", id); break;   // bits and the laser ("T8888")
    }
    return buf;
}

void pm_consumable_color(pm_consumable_t kind, int id, uint8_t *r, uint8_t *g, uint8_t *b)
{
    static const uint8_t pal[8][3] = {
        {230, 30, 30}, {255, 130, 0}, {255, 220, 0}, {30, 200, 60},
        {0, 140, 255}, {150, 60, 255}, {255, 60, 170}, {0, 210, 200},
    };
    pm_info_t e;
    if (cat_get(id, &e) && e.has_color) { *r = e.r; *g = e.g; *b = e.b; return; }
    switch (pm_tool_kind(kind, id)) {
    case PM_TOOL_NONE:  *r = *g = *b = 90; return;                  // nothing loaded: neutral gray
    case PM_TOOL_PROBE: *r = *g = *b = 255; return;                 // probe: white
    case PM_TOOL_LASER: *r = 255; *g = 184; *b = 0; return;         // laser: warning amber
    default: break;
    }
    if (id < 1) id = 1;
    const uint8_t *c = pal[(id - 1) % 8];
    *r = c[0]; *g = c[1]; *b = c[2];
}

// ── halo ─────────────────────────────────────────────────────────────────────
// Table in docs/FILLA-PANEL.md "Halo states". Keep the two in step.
static void update_halo(const panel_model_t *m)
{
    halo_rgb_t a = {0}, b = {0};
    halo_pattern_t p;

    if (m->link != PM_LINK_UP) {
        p = HALO_CHASE; a = (halo_rgb_t){0, 60, 255};                 // looking for the machine
    } else if (!m->have_status || m->status_age_ms > 5000) {
        p = HALO_CHASE; a = (halo_rgb_t){120, 120, 120};              // linked, no fresh status
    } else {
        switch (m->state) {
        case PM_ALARM:
            p = HALO_BLINK; a = (halo_rgb_t){255, 0, 0}; break;
        case PM_CHANGE:
            // The color of what to load; the other half shows what comes out.
            pm_consumable_color(m->kind, m->to_load, &a.r, &a.g, &a.b);
            pm_tool_kind_t out = pm_tool_kind(m->kind, m->current);
            if (out == PM_TOOL_BIT || out == PM_TOOL_LASER) { pm_consumable_color(m->kind, m->current, &b.r, &b.g, &b.b); p = HALO_SPLIT; }
            else p = HALO_BREATHE;
            break;
        case PM_HOLD: case PM_PAUSED: case PM_WAITING:
            p = HALO_BREATHE; a = (halo_rgb_t){255, 140, 0}; break;
        case PM_RUNNING:
            p = HALO_SOLID; a = (halo_rgb_t){0, 200, 60}; break;
        case PM_HOMING:
            p = HALO_CHASE; a = (halo_rgb_t){0, 200, 255}; break;
        case PM_SLEEP:
            p = HALO_OFF; break;
        case PM_IDLE:
        default:
            p = HALO_SOLID; a = (halo_rgb_t){40, 40, 40}; break;
        }
    }
    halo_show(p, a, b);
}

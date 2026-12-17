// FillaPanel — Makera Z1 adapter.
//
// Maps what crosses the Z1 bridge onto the machine-independent panel_model:
// status reports -> state/position/tool/job progress, console text -> alarms,
// "play <path>" -> job file, file transfers -> G-code change sequence (gcode_scan).
// Everything here is passive: it only reads copies of frames.
#include "sdkconfig.h"
#include "z1_adapter.h"
#include "z1_bridge.h"
#include "z1_frame.h"
#include "z1_status.h"
#include "z1_diag.h"
#include "z1_policy.h"
#include "machine_adapter.h"
#include "panel_model.h"
#include "gcode_scan.h"
#include "panel_id.h"
#include "link.h"
#include <stdio.h>

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "z1";

static portMUX_TYPE s_xfer_mux = portMUX_INITIALIZER_UNLOCKED;
static int64_t      s_xfer_us;
static bool         s_xfer_open;
static char         s_info_line[160];      // NORMAL_INFO arrives in fragments
static size_t       s_info_len;

static void on_diag(const uint8_t *p, size_t n);

static pm_state_t map_state(z1_state_t s)
{
    switch (s) {
    case Z1_ST_IDLE:  return PM_IDLE;
    case Z1_ST_RUN:   return PM_RUNNING;
    case Z1_ST_HOLD:  return PM_HOLD;
    case Z1_ST_PAUSE: return PM_PAUSED;
    case Z1_ST_TOOL:  return PM_CHANGE;
    case Z1_ST_WAIT:  return PM_WAITING;
    case Z1_ST_HOME:  return PM_HOMING;
    case Z1_ST_ALARM: return PM_ALARM;
    case Z1_ST_SLEEP: return PM_SLEEP;
    default:          return PM_UNKNOWN;
    }
}

static void note_transfer(bool open, bool close)
{
    taskENTER_CRITICAL(&s_xfer_mux);
    bool was = s_xfer_open;
    s_xfer_us = esp_timer_get_time();
    if (open) s_xfer_open = true;
    if (close) s_xfer_open = false;
    bool now = s_xfer_open;
    taskEXIT_CRITICAL(&s_xfer_mux);
    if (was != now) {               // only on edges: data blocks must not take the model lock
        panel_model_t *m = panel_model_lock();
        m->transfer_active = now;
        panel_model_unlock();
    }
}

bool z1_transfer_active(void)
{
    taskENTER_CRITICAL(&s_xfer_mux);
    int64_t age = (esp_timer_get_time() - s_xfer_us) / 1000;
    bool open = s_xfer_open;
    taskEXIT_CRITICAL(&s_xfer_mux);
    if (!s_xfer_us) return false;
    return open ? age < 120000 : age < 5000;
}

// Status "C:" model codes (MakeraZ1Firmware src/libs/Kernel.h).
static const char *model_name(int code)
{
    switch (code) {
    case 1: return "Carvera";
    case 2: return "Carvera Air";
    case 3: return "Z1";
    case 4: return "Z1 Pro";
    default: return NULL;
    }
}

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

static portMUX_TYPE s_last_mux = portMUX_INITIALIZER_UNLOCKED;
static z1_state_t   s_last_state;
static bool         s_last_playing;
static int          s_last_inch = -1;
static int          s_last_tool = -1;
static bool         s_last_laser_mode;

void z1_last_status(z1_state_t *state, bool *playing, int *inch, int *tool)
{
    taskENTER_CRITICAL(&s_last_mux);
    *state = s_last_state; *playing = s_last_playing; *inch = s_last_inch; *tool = s_last_tool;
    taskEXIT_CRITICAL(&s_last_mux);
}

bool z1_last_laser_mode(void)
{
    taskENTER_CRITICAL(&s_last_mux);
    bool on = s_last_laser_mode;
    taskEXIT_CRITICAL(&s_last_mux);
    return on;
}

static void on_status(const uint8_t *p, size_t n)
{
    z1_status_t st;
    if (!z1_status_parse((const char *)p, n, &st)) return;
    taskENTER_CRITICAL(&s_last_mux);
    s_last_state = st.state; s_last_playing = st.playing;
    if (st.has_tool) s_last_tool = st.tool;
    if (st.has_laser) s_last_laser_mode = st.laser_mode;
    if (st.inch >= 0 || st.model >= 0) s_last_inch = st.inch;   // a report with a C field says it
    taskEXIT_CRITICAL(&s_last_mux);
    panel_model_t *m = panel_model_lock();
    panel_model_mark_status(m);
    pm_state_t prev = m->state;
    m->state = map_state(st.state);
    strncpy(m->state_word, st.state_word, sizeof(m->state_word) - 1);
    m->has_pos = st.has_wpos || st.has_mpos;
    m->pos_is_work = st.has_wpos;
    for (int i = 0; i < 3; i++) m->pos[i] = st.has_wpos ? st.wpos[i] : st.mpos[i];
    m->feed = st.feed;
    m->spindle = st.spindle;
    // Laser power: the L field's power while the laser module is fitted or the machine
    // is in laser mode (the S field stays the spindle's RPM, 0 while lasering).
    if (st.has_laser && (st.laser_mode || (st.has_tool && st.tool == Z1_TOOL_LASER)))
        m->laser_pct = st.laser_power < 0 ? 0 : st.laser_power > 100 ? 100 : st.laser_power;
    else m->laser_pct = -1;
    if (st.has_tool) m->current = st.tool;
    m->to_load = st.state == Z1_ST_TOOL ? st.target_tool : -1;
    m->job_active = st.playing;
    if (st.playing) { m->line = st.line; m->percent = st.percent; m->elapsed_s = st.elapsed_s; }
    if (st.halt) panel_model_set_alarm(m, st.halt, z1_halt_text(st.halt));
    else if (m->state != PM_ALARM) m->alarm_code = 0;
    if (m->state == PM_CHANGE && prev != PM_CHANGE)
        ESP_LOGI(TAG, "tool change: load T%d (T%d coming out)", m->to_load, m->current);
    panel_model_unlock();
    const char *model = model_name(st.model);
    if (model) panel_id_set_model(model);       // after the model lock: panel_id takes it itself
}

static void on_info_line(const char *line)
{
    // "version = 1.1.4.0.1.13": the reply to a read-only "version" query, whether an
    // app asked or the bridge did (z1_bridge.c, once per link, no app connected).
    if (!strncmp(line, "version = ", 10)) {
        char fw[24];
        strlcpy(fw, line + 10, sizeof(fw));
        for (char *e = fw + strlen(fw); e > fw && (e[-1] == ' ' || e[-1] == '\r'); ) *--e = 0;
        if (fw[0]) panel_id_set_firmware(fw);
        z1_bridge_identity_reply();
        return;
    }
    // "sn = Z1P000000K000000": the machine's serial number (Makera Studio reads it
    // when it connects). Learned whenever it passes, whoever asked.
    if (!strncmp(line, "sn = ", 5)) {
        char sn[32];
        strlcpy(sn, line + 5, sizeof(sn));
        for (char *e = sn + strlen(sn); e > sn && (e[-1] == ' ' || e[-1] == '\r'); ) *--e = 0;
        panel_id_set_sn(sn);
        return;
    }
    if (!strncmp(line, "ALARM", 5) || !strncmp(line, "Alarm", 5) ||
        !strncmp(line, "ERROR", 5) || !strncmp(line, "error", 5) || !strncmp(line, "HALTED", 6)) {
        panel_model_t *m = panel_model_lock();
        panel_model_set_alarm(m, m->alarm_code, line);
        panel_model_unlock();
    }
    // TODO(hw): the reply to "progress" names the running file ("file: <path>, N % complete");
    // learn job_path from it when an app asked (bitcue does the same). Passive only.
}

void z1_on_machine_frame(uint8_t type, const uint8_t *p, size_t n)
{
    switch (type) {
    case Z1F_STATUS_RES:
        on_status(p, n);
        break;
    case Z1F_NORMAL_INFO:
        for (size_t i = 0; i < n; i++) {
            char c = (char)p[i];
            if (c == '\n' || c == '\r') {
                if (s_info_len) { s_info_line[s_info_len] = 0; on_info_line(s_info_line); }
                s_info_len = 0;
            } else if (s_info_len + 1 < sizeof(s_info_line)) s_info_line[s_info_len++] = c;
        }
        break;
    case Z1F_DIAG_RES:
        on_diag(p, n);
        break;
    case Z1F_FIRM_VER: {
        char fw[24];
        size_t k = n < sizeof(fw) - 1 ? n : sizeof(fw) - 1;
        memcpy(fw, p, k);
        fw[k] = 0;
        panel_id_set_firmware(fw);
        break;
    }
    default:
        if (!z1f_is_file_type(type)) break;
        note_transfer(false, type == Z1F_FILE_END || type == Z1F_FILE_CAN);
        // Download (an app's read-back): the Z1 sends the data blocks.
        if (type == Z1F_FILE_DATA && n >= 4) gscan_data(be32(p), p + 4, n - 4);
        else if (type == Z1F_FILE_END) { gscan_end(true); panel_model_lock(); panel_model_unlock(); }
        else if (type == Z1F_FILE_CAN) gscan_end(false);
        break;
    }
}

void z1_on_host_frame(uint8_t type, const uint8_t *p, size_t n)
{
    char text[GSCAN_PATH_MAX + 16];
    size_t k = n < sizeof(text) - 1 ? n : sizeof(text) - 1;
    memcpy(text, p, k);
    text[k] = 0;

#if CONFIG_FILLA_PANEL_Z1_LOG_APP_COMMANDS
    // What the app sends, so its commands can be read off the panel's log
    // (GET /api/v1/log): status polls and "diagnose" are left out.
    size_t tl = strlen(text);
    while (tl && (text[tl - 1] == '\n' || text[tl - 1] == '\r' || text[tl - 1] == ' ')) tl--;
    if (type == Z1F_CTRL_MULTI && !(tl == 8 && !strncmp(text, "diagnose", 8)))
        ESP_LOGI(TAG, "app sent \"%.*s\"", (int)(tl < 64 ? tl : 64), text);
    else if (type == Z1F_CTRL_SINGLE && n == 1 && p[0] != '?') ESP_LOGI(TAG, "app sent realtime 0x%02X", p[0]);
#endif

    if (type == Z1F_CTRL_MULTI) {
        const char *c = text;
        if (!strncmp(c, "buffer ", 7)) c += 7;
        if (!strncmp(c, "play ", 5)) {
            panel_model_t *m = panel_model_lock();
            strncpy(m->job_path, c + 5, sizeof(m->job_path) - 1);
            m->job_path[sizeof(m->job_path) - 1] = 0;
            panel_model_unlock();
            ESP_LOGI(TAG, "app started %s", c + 5);
        }
    } else if (type == Z1F_FILE_START) {
        note_transfer(true, false);
        if (!strncmp(text, "upload ", 7)) gscan_begin(text + 7);
        else if (!strncmp(text, "download ", 9)) gscan_begin(text + 9);
    } else if (z1f_is_file_type(type)) {
        note_transfer(false, type == Z1F_FILE_CAN);
        // Upload: the app sends the data blocks.
        if (type == Z1F_FILE_DATA && n >= 4) gscan_data(be32(p), p + 4, n - 4);
        else if (type == Z1F_FILE_CAN) gscan_end(false);
    }
}

// Makera's tool numbers: -1 the spindle is empty, 0 the probe, 8888 the laser module.
static pm_tool_kind_t z1_tool_kind(int id)
{
    if (id < 0) return PM_TOOL_NONE;
    if (id == Z1_TOOL_PROBE || id == Z1_TOOL_3D_PROBE) return PM_TOOL_PROBE;
    if (id == Z1_TOOL_LASER) return PM_TOOL_LASER;
    return PM_TOOL_BIT;
}

static bool z1_reconnect(char *msg, size_t n)
{
    panel_model_t m;
    panel_model_snapshot(&m);
    if (m.job_active) { snprintf(msg, n, "A job is running: reconnect once it ends."); return false; }
    if (z1_bridge_busy()) { snprintf(msg, n, "An app is moving a file through the panel."); return false; }
    link_reconnect();
    snprintf(msg, n, "Reconnecting to the machine\xE2\x80\xA6");
    return true;
}

static portMUX_TYPE s_diag_mux = portMUX_INITIALIZER_UNLOCKED;
static z1_diag_t    s_diag;
static int64_t      s_diag_us;            // when s_diag arrived, 0 none since opening
static z1_diag_t    s_diag_first;         // the first reading after opening: what to put back
static bool         s_diag_have_first;
static uint32_t     s_diag_changed;       // outputs the screen switched since opening

static void on_diag(const uint8_t *p, size_t n)
{
    z1_diag_t d;
    if (!z1_diag_parse((const char *)p, n, &d)) return;
    taskENTER_CRITICAL(&s_diag_mux);
    s_diag = d;
    s_diag_us = esp_timer_get_time();
    if (!s_diag_have_first) { s_diag_first = d; s_diag_have_first = true; }
    taskEXIT_CRITICAL(&s_diag_mux);
}

#if CONFIG_FILLA_PANEL_Z1_DIAGNOSTICS
// ── machine diagnostics: what Makera's own Diagnose page offers ─────────────
// Outputs, in the order Makera's page lists them. The laser and anti-static are
// not here yet: their commands are to be read from Makera's app first (the app
// command log above).
enum { DO_SPINDLE, DO_SPINDLE_FAN, DO_POWER_FAN, DO_EXT_OUT, DO_LIGHT, DO_PROBE_LASER, DO_ANTISTATIC, DO_LASER, DO_N };
static const md_output_t k_outputs[DO_N] = {
    [DO_SPINDLE]     = {"Spindle", Z1P_SPINDLE_MAX_RPM, "rpm", 10000},
    [DO_SPINDLE_FAN] = {"Spindle fan", 100, "%", 50},
    [DO_POWER_FAN]   = {"Power fan", 100, "%", 50},
    [DO_EXT_OUT]     = {"Extend output", 100, "%", 100},
    [DO_LIGHT]       = {"Light", 0, NULL, 0},
    [DO_PROBE_LASER] = {"Probe laser", 0, NULL, 0},
    [DO_ANTISTATIC]  = {"Anti-static", 0, NULL, 0},
    // Laser test mode: the module fires at its configured test power, 1% duty on a Z1.
    [DO_LASER]       = {"Laser pulse (1%)", 0, NULL, 0, .momentary = true},
};
#define LASER_PULSE_MAX_US 2000000   // a held pulse ends here whatever the screen does
static const char *const k_on[DO_N]  = {"M3 S%d", "M811 S%d", "M801 S%d", "M851 S%d", "M821", "M831", "M331.4", "M323"};
static const char *const k_off[DO_N] = {"M5", "M812", "M802", "M852", "M822", "M832", "M332.4", "M324"};
// The diagnose reply does not report anti-static (as Makera's app sends it, read off
// the app command log): the screen shows what the panel last set.
static bool s_antistatic_on;
static volatile int64_t s_pulse_us;   // when the laser pulse started, 0 none
enum { DI_X, DI_Y, DI_Z, DI_A, DI_PROBE, DI_CALIBRATE, DI_ESTOP, DI_COVER, DI_EXT_IN, DI_N };
static const char *const k_inputs[DI_N] = {
    "X+ limit", "Y+ limit", "Z+ limit", "A+ limit", "Probe", "Calibrate", "E-stop", "Cover switch", "Extend input",
};
static const char *const k_reads[2] = {"Spindle", "Power supply"};
static const md_layout_t k_diag = {
    .n_out = DO_N, .out = k_outputs, .n_in = DI_N, .in = k_inputs, .n_read = 2, .read = k_reads,
    .probe_out = DO_PROBE_LASER, .probe_in = DI_PROBE,
};

static void out_state(const z1_diag_t *d, int i, bool *on, int *level)
{
    switch (i) {
    case DO_SPINDLE:     *on = d->spindle_on;     *level = d->spindle_rpm; break;
    case DO_SPINDLE_FAN: *on = d->spindle_fan_on; *level = d->spindle_fan; break;
    case DO_POWER_FAN:   *on = d->power_fan_on;   *level = d->power_fan; break;
    case DO_EXT_OUT:     *on = d->ext_out_on;     *level = d->ext_out; break;
    case DO_LIGHT:       *on = d->light_on;       *level = 0; break;
    case DO_PROBE_LASER: *on = d->probe_laser_on; *level = 0; break;
    case DO_LASER:       *on = s_pulse_us != 0;   *level = 0; break;
    default:             *on = s_antistatic_on;   *level = 0; break;
    }
}

static const char *diag_send(int out, bool on, int level)
{
    char c[24];
    if (on) snprintf(c, sizeof(c), k_on[out], level);
    else snprintf(c, sizeof(c), "%s", k_off[out]);
    return z1_bridge_diag_send(c);
}

static const char *z1_diag_set(int out, bool on, int level)
{
    if (out < 0 || out >= DO_N) return "no such output";
    if (on && k_outputs[out].max && (level < 1 || level > k_outputs[out].max)) return "level out of range";
    const char *why = diag_send(out, on, level);
    if (!why) {
        s_diag_changed |= 1u << out;
        if (out == DO_ANTISTATIC) s_antistatic_on = on;
        if (out == DO_LASER) s_pulse_us = on ? esp_timer_get_time() : 0;
    } else if (out == DO_LASER && on) diag_send(DO_LASER, false, 0);   // never leave it half-started
    return why;
}

static const char *z1_diag_refusal(int out)
{
    return z1_bridge_diag_refusal(out == DO_SPINDLE ? Z1P_OUT_SPINDLE : out == DO_LASER ? Z1P_OUT_LASER_TEST : Z1P_OUT_PLAIN);
}

void z1_diag_tick(void)
{
    int64_t at = s_pulse_us;
    if (!at || esp_timer_get_time() - at < LASER_PULSE_MAX_US) return;
    const char *why = diag_send(DO_LASER, false, 0);
    if (!why) s_pulse_us = 0;
    ESP_LOGW(TAG, "laser pulse held past %d s: %s", LASER_PULSE_MAX_US / 1000000, why ? why : "ended");
}

static void z1_diag_open(bool open)
{
    if (open) {
        taskENTER_CRITICAL(&s_diag_mux);
        s_diag_us = 0;
        s_diag_have_first = false;
        taskEXIT_CRITICAL(&s_diag_mux);
        s_diag_changed = 0;
        z1_bridge_diag_open(true);
        return;
    }
    z1_bridge_diag_open(false);
    // Put back every output the screen switched: as it was when the screen opened,
    // or off if no reading came in before the change.
    z1_diag_t first;
    taskENTER_CRITICAL(&s_diag_mux);
    bool have = s_diag_have_first;
    first = s_diag_first;
    taskEXIT_CRITICAL(&s_diag_mux);
    for (int i = 0; i < DO_N; i++) {
        if (!(s_diag_changed & (1u << i))) continue;
        bool on = false;
        int level = 0;
        if (have && i != DO_ANTISTATIC && i != DO_LASER) out_state(&first, i, &on, &level);   // anti-static: unknown before, so off
        if (on && k_outputs[i].max && level < 1) on = false;
        const char *why = diag_send(i, on, level);
        if (why && on) why = diag_send(i, false, 0);
        if (!why && i == DO_ANTISTATIC) s_antistatic_on = on;
        if (!why && i == DO_LASER) s_pulse_us = 0;    // cannot put it back on: leave it off
        ESP_LOGI(TAG, "diagnostics closed: %s %s%s%s", k_outputs[i].name, on ? "back on" : "off",
                 why ? ", not sent: " : "", why ? why : "");
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    s_diag_changed = 0;
}

static bool z1_diag_read(md_state_t *o)
{
    z1_diag_t d;
    int64_t at;
    taskENTER_CRITICAL(&s_diag_mux);
    d = s_diag;
    at = s_diag_us;
    taskEXIT_CRITICAL(&s_diag_mux);
    memset(o, 0, sizeof(*o));
    if (!at) return false;
    o->have = true;
    o->age_ms = (uint32_t)((esp_timer_get_time() - at) / 1000);
    for (int i = 0; i < DO_N; i++) out_state(&d, i, &o->out_on[i], &o->out_level[i]);
    const bool in[DI_N] = {d.x_limit, d.y_limit, d.z_limit, d.a_limit, d.probe, d.calibrate, d.estop, d.cover, d.ext_in != 0};
    memcpy(o->in_on, in, sizeof(in));
    o->read[0] = d.spindle_temp;
    o->read[1] = d.power_temp;
    return true;
}

#else
void z1_diag_tick(void) {}
#endif

const machine_adapter_t g_machine_adapter = {
    .id = "makera-z1",
    .display_name = "Makera Z1",
    .fiq_protocol = "makera",
    .consumable = PM_CONSUMABLE_TOOL,
    .tool_kind = z1_tool_kind,
    .start = z1_bridge_start,
#if CONFIG_FILLA_PANEL_Z1_FEED_HOLD_BUTTON
    .feed_hold = z1_bridge_feed_hold,
#else
    .feed_hold = NULL,
#endif
#if CONFIG_FILLA_PANEL_Z1_MANUAL_CONTROLS
    .manual_refusal = z1_bridge_manual_refusal,
    .stop = z1_bridge_stop,
    .jog = z1_bridge_jog,
    .unlock = z1_bridge_unlock,
    .reset = z1_bridge_reset,
#endif
#if CONFIG_FILLA_PANEL_Z1_DIAGNOSTICS
    .diag = &k_diag,
    .diag_open = z1_diag_open,
    .diag_set = z1_diag_set,
    .diag_refusal = z1_diag_refusal,
    .diag_read = z1_diag_read,
#endif
    .reconnect = z1_reconnect,
    .machine_changed = z1_bridge_machine_changed,
    .transfer_active = z1_bridge_busy,
    .prepare_restart = z1_bridge_prepare_restart,
};

// FillaPanel — UI demo mode. See ui_demo.h.
//
// Writes sample states into panel_model exactly as an adapter would (under the
// lock), so the real screen code and the real halo logic render them. The machine
// adapter is not started in this mode: nothing is bridged and nothing is sent to
// any machine. Ethernet still comes up and is shown as it really is.
#include "ui_demo.h"
#include "psram_task.h"
#include "sdkconfig.h"

#if CONFIG_FILLA_PANEL_UI_DEMO
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "panel_model.h"
#include "gcode_scan.h"

static const char *TAG = "ui_demo";

#define JOB "gcodes/front-panel.nc"
#define JOB_LINES 18000u

// Sample bits (Filla IQ would supply these from the bit catalog).
static void load_catalog(void)
{
    panel_model_set_consumable_info(0, "Wired 3D probe", true, 240, 240, 240);
    panel_model_set_consumable_info(1, "3.175 x 12 mm flat end mill", true, 220, 38, 38);
    panel_model_set_consumable_info(2, "2 x 8 mm ball end mill", true, 250, 204, 21);
    panel_model_set_consumable_info(3, "60\xC2\xB0 V-bit, 0.1 mm tip", true, 37, 99, 235);
    panel_model_set_consumable_info(4, "6 mm O-flute, single", true, 22, 163, 74);
    // And their drawings, as PUT /api/v1/job would give them.
    static const struct { int id; pm_bit_geom_t g; } geom[] = {
        { 1, { PM_SHAPE_FLAT, 3.175f, 12, 3.175f, 0, 0 } },
        { 2, { PM_SHAPE_BALL, 2, 8, 3.175f, 0, 0 } },
        { 3, { PM_SHAPE_VBIT, 0.1f, 0, 3.175f, 60, 0.1f } },
        { 4, { PM_SHAPE_FLAT, 6, 17, 6, 0, 0 } },
    };
    for (size_t i = 0; i < sizeof(geom) / sizeof(geom[0]); i++)
        panel_model_set_bit_geom(geom[i].id, &geom[i].g);
}

// A synthetic job so gcode_scan learns its change sequence, as it would from a
// real upload crossing the bridge: T1 at line 1, T2 at 4820, probe at 9650,
// T3 at 9800, the laser module (T8888, the Makera number) at 17000.
static void feed_job(void)
{
    gscan_begin("/sd/" JOB);
    char chunk[1024];
    size_t n = 0;
    uint32_t seq = 0;
    for (uint32_t line = 1; line <= JOB_LINES; line++) {
        const char *s = line == 1 ? "T1 M6\n" : line == 4820 ? "T2 M6\n"
                      : line == 9650 ? "T0 M6\n" : line == 9800 ? "T3 M6\n"
                      : line == 17000 ? "M6 T8888\n" : "G1 X1\n";
        size_t k = strlen(s);
        if (n + k > sizeof(chunk)) { gscan_data(++seq, (const uint8_t *)chunk, n); n = 0; }
        memcpy(chunk + n, s, k);
        n += k;
    }
    if (n) gscan_data(++seq, (const uint8_t *)chunk, n);
    gscan_end(true);
}

typedef enum {
    SC_LOOKING, SC_CONNECTING, SC_NO_STATUS, SC_IDLE_EMPTY, SC_IDLE_T1,
    SC_RUN_T1, SC_HOLD_T1, SC_CHANGE_T2, SC_RUN_T2, SC_CHANGE_PROBE, SC_CHANGE_T3,
    SC_RUN_T3_LAST, SC_PAUSED_T3, SC_CHANGE_LASER, SC_RUN_LASER, SC_ALARM, SC_RUN_UNKNOWN,
    SC_RUN_LASER_UNSEEN, SC_HOMING, SC_COUNT
} scene_t;

static void set_scene(scene_t sc, uint32_t t_in_scene_ms)
{
    if (sc == SC_LOOKING) { panel_model_set_link(PM_LINK_DOWN, "USB: no Z1"); panel_model_set_client(false, NULL); return; }
    if (sc == SC_CONNECTING) { panel_model_set_link(PM_LINK_CONNECTING, "USB: waiting for Z1"); return; }
    if (sc == SC_NO_STATUS) { panel_model_set_link(PM_LINK_UP, "USB 303A:4002 if0"); return; }

    panel_model_set_link(PM_LINK_UP, "USB 303A:4002 if0");
    panel_model_set_client(sc >= SC_RUN_T1 && sc != SC_HOMING, "192.168.1.40");

    panel_model_t *m = panel_model_lock();
    panel_model_mark_status(m);
    strcpy(m->firmware, "1.0.6 (demo)");
    m->has_pos = true;
    m->pos_is_work = true;
    float wob = (float)(t_in_scene_ms % 4000) / 4000.0f;
    m->pos[0] = 112.5f + 40.0f * wob;
    m->pos[1] = 40.25f + 12.0f * wob;
    m->pos[2] = sc == SC_RUN_T1 || sc == SC_RUN_T2 || sc == SC_RUN_T3_LAST || sc == SC_RUN_UNKNOWN ? -1.2f : 25.0f;
    m->feed = 0; m->spindle = 0; m->laser_pct = -1;
    m->to_load = -1;
    m->job_active = false;
    m->alarm_code = 0; m->alarm_text[0] = 0; m->_alarm_us = 0;
    strcpy(m->job_path, JOB);

    uint32_t adv = t_in_scene_ms / 100;        // a running job creeps forward
    switch (sc) {
    case SC_IDLE_EMPTY: m->state = PM_IDLE; m->current = -1; m->job_path[0] = 0; strcpy(m->state_word, "Idle"); break;
    case SC_IDLE_T1:    m->state = PM_IDLE; m->current = 1;  m->job_path[0] = 0; strcpy(m->state_word, "Idle"); break;
    case SC_HOMING:     m->state = PM_HOMING; m->current = 1; m->job_path[0] = 0; strcpy(m->state_word, "Home"); break;
    case SC_RUN_T1: case SC_HOLD_T1:
        m->state = sc == SC_HOLD_T1 ? PM_HOLD : PM_RUNNING; m->current = 1; m->job_active = true;
        m->line = 2100 + (sc == SC_RUN_T1 ? adv * 7 : 0); m->percent = (int)(m->line * 100 / JOB_LINES);
        m->elapsed_s = 6 * 60 + adv / 10;
        m->feed = sc == SC_RUN_T1 ? 1200 : 0; m->spindle = 18000;
        strcpy(m->state_word, sc == SC_HOLD_T1 ? "Hold" : "Run");
        break;
    case SC_CHANGE_T2:
        m->state = PM_CHANGE; m->current = 1; m->to_load = 2; m->job_active = true;
        m->line = 4820; m->percent = 26; m->elapsed_s = 14 * 60; strcpy(m->state_word, "Tool");
        break;
    case SC_RUN_T2:
        m->state = PM_RUNNING; m->current = 2; m->job_active = true;
        m->line = 7300 + adv * 7; m->percent = (int)(m->line * 100 / JOB_LINES);
        m->elapsed_s = 22 * 60 + adv / 10; m->feed = 900; m->spindle = 20000; strcpy(m->state_word, "Run");
        break;
    case SC_CHANGE_PROBE:
        m->state = PM_CHANGE; m->current = 2; m->to_load = 0; m->job_active = true;
        m->line = 9650; m->percent = 53; m->elapsed_s = 31 * 60; strcpy(m->state_word, "Tool");
        break;
    case SC_CHANGE_T3:
        m->state = PM_CHANGE; m->current = 0; m->to_load = 3; m->job_active = true;
        m->line = 9800; m->percent = 54; m->elapsed_s = 33 * 60; strcpy(m->state_word, "Tool");
        break;
    case SC_RUN_T3_LAST: case SC_PAUSED_T3:
        m->state = sc == SC_PAUSED_T3 ? PM_PAUSED : PM_RUNNING; m->current = 3; m->job_active = true;
        m->line = 16400 + (sc == SC_RUN_T3_LAST ? adv * 3 : 0); m->percent = (int)(m->line * 100 / JOB_LINES);
        m->elapsed_s = 52 * 60 + adv / 10; m->feed = sc == SC_PAUSED_T3 ? 0 : 1500; m->spindle = 24000;
        strcpy(m->state_word, sc == SC_PAUSED_T3 ? "Pause" : "Run");
        break;
    case SC_CHANGE_LASER:
        m->state = PM_CHANGE; m->current = 3; m->to_load = 8888; m->job_active = true;
        m->line = 17000; m->percent = 94; m->elapsed_s = 58 * 60; strcpy(m->state_word, "Tool");
        break;
    case SC_RUN_LASER:
        m->state = PM_RUNNING; m->current = 8888; m->job_active = true;
        m->line = 17200 + adv * 2; m->percent = (int)(m->line * 100 / JOB_LINES);
        m->elapsed_s = 61 * 60 + adv / 10; m->feed = 3000; m->laser_pct = 20; strcpy(m->state_word, "Run");
        break;
    case SC_RUN_LASER_UNSEEN:    // a laser job started over the Z1's own Wi-Fi: no file, no name
        m->state = PM_RUNNING; m->current = 8888; m->job_active = true; m->job_path[0] = 0;
        m->line = 2249 + adv; m->percent = 6; m->elapsed_s = 7 * 60 + 42 + adv / 10;
        m->feed = 3000; m->laser_pct = 20; strcpy(m->state_word, "Run");
        break;
    case SC_ALARM:
        m->state = PM_ALARM; m->current = 3; m->job_active = false;
        strcpy(m->state_word, "Alarm");
        panel_model_set_alarm(m, 3, "Probe not detected: check the probe cable");
        break;
    case SC_RUN_UNKNOWN:
        m->state = PM_RUNNING; m->current = 4; m->job_active = true;
        strcpy(m->job_path, "gcodes/started-from-another-computer.nc");
        m->line = 812 + adv * 5; m->percent = 8; m->elapsed_s = 3 * 60 + adv / 10;
        m->feed = 2000; m->spindle = 16000; strcpy(m->state_word, "Run");
        break;
    default: break;
    }
    panel_model_unlock();
}

static void demo_task(void *arg)
{
    (void)arg;
    load_catalog();
    feed_job();
    panel_model_set_machine_name("Z1-Workshop");
    const uint32_t step = CONFIG_FILLA_PANEL_UI_DEMO_STEP_MS, tick = 250;
    for (uint32_t t = 0;; t += tick) {
        scene_t sc = (scene_t)((t / step) % SC_COUNT);
        if (t % step == 0) ESP_LOGI(TAG, "scene %d", (int)sc);
        set_scene(sc, t % step);
        vTaskDelay(pdMS_TO_TICKS(tick));
    }
}

void ui_demo_start(const machine_adapter_t *adapter)
{
    (void)adapter;
    psram_task(demo_task, "ui_demo", 4096, NULL, 4, NULL);
}
#else
void ui_demo_start(const machine_adapter_t *adapter) { (void)adapter; }
#endif

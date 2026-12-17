// Bench only (CONFIG_NUVOXEL_CYD_DEMO, off in every release): made-up machines, and every
// screen sent over USB as base64 RGB565, to look at without a network. tools/cyd-shots.py
// turns the log into pictures.
#include "sdkconfig.h"
#if CONFIG_NUVOXEL_CYD_DEMO
#include <stdio.h>
#include <string.h>
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "machine_view.h"
#include "machine_choice.h"
#include "esp_timer.h"
#include "mbedtls/base64.h"
#include "panel_model.h"

void ui_demo_page(int p);

static mc_machine_t demo_choose(const mc_machine_t *m, char *msg, size_t n)
{
    mc_machine_t was;
    mc_get(&was);
    if (!mc_set(m, msg, n)) printf("DEMO choose: %s\n", msg);
    return was;
}

// Through the driver: the plain console drops what the computer has not read yet.
static void say(const char *s)
{
    for (size_t at = 0, n = strlen(s); at < n;) {
        int w = usb_serial_jtag_write_bytes(s + at, n - at, pdMS_TO_TICKS(2000));
        if (w <= 0) return;
        at += w;
    }
}

static void shot(const char *name)
{
    panel_model_t *m = panel_model_lock();
    m->_status_us = esp_timer_get_time();     // it has just reported
    panel_model_unlock();
    vTaskDelay(pdMS_TO_TICKS(600));
    lvgl_port_lock(0);
    lv_draw_buf_t *d = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    lvgl_port_unlock();
    static char b[960];
    if (!d) { snprintf(b, sizeof(b), "SHOT %s failed\n", name); say(b); return; }
    snprintf(b, sizeof(b), "\nSHOT %s %d %d\n", name, (int)d->header.w, (int)d->header.h);
    say(b);
    for (int y = 0; y < (int)d->header.h; y++) {
        size_t n;
        mbedtls_base64_encode((unsigned char *)b, sizeof(b) - 1, &n, d->data + y * d->header.stride, d->header.w * 2);
        b[n] = '\n';
        b[n + 1] = 0;
        say(b);
    }
    say("SHOT END\n");
    lv_draw_buf_destroy(d);
}

static void state(pm_state_t st, const char *word)
{
    panel_model_t *m = panel_model_lock();
    m->link = PM_LINK_UP;
    strcpy(m->link_desc, "TCP 192.168.2.22:2222");
    strcpy(m->machine_name, "Makera_Z1P_000123");
    strcpy(m->mach_model, "Z1 Pro");
    strcpy(m->firmware, "1.1.4");
    m->have_status = true;
    m->_status_us = esp_timer_get_time();
    m->state = st;
    strcpy(m->state_word, word);
    m->has_pos = m->pos_is_work = true;
    m->pos[0] = 123.456f; m->pos[1] = -78.9f; m->pos[2] = 12.5f;
    m->kind = PM_CONSUMABLE_TOOL;
    m->current = 1;
    m->to_load = st == PM_CHANGE ? 2 : -1;
    m->job_active = st == PM_RUNNING || st == PM_CHANGE;
    strcpy(m->job_path, "gcodes/front-panel.nc");
    m->percent = 42; m->elapsed_s = 1520; m->line = 4200; m->feed = 600; m->spindle = 12000;
    m->job_known = true; m->next = 3; m->next_line = 9800; m->changes_total = 3; m->changes_done = 1;
    strcpy(m->alarm_text, st == PM_ALARM ? "Hard limit: the machine hit a limit switch." : "");
    m->alarm_code = st == PM_ALARM ? 1 : 0;
    panel_model_unlock();
}

static void page(int n, const char *name)
{
    lvgl_port_lock(0); ui_demo_page(n); lvgl_port_unlock();
    shot(name);
}

void demo_run(void)
{
    usb_serial_jtag_driver_config_t u = { .rx_buffer_size = 256, .tx_buffer_size = 4096 };
    usb_serial_jtag_driver_install(&u);
    shot("splash");
    vTaskDelay(pdMS_TO_TICKS(6000));
    shot("start");
    page(15, "setup-wifi");
    panel_model_t *c = panel_model_lock(); strcpy(c->fiq_code, "K7P4QX"); panel_model_unlock();
    page(16, "setup-account");
    c = panel_model_lock(); c->fiq_code[0] = 0; panel_model_unlock();
    page(-1, "start-2");
    panel_model_set_consumable_info(1, "3.175 x 12 mm flat end mill", true, 220, 38, 38);
    panel_model_set_consumable_info(2, "2 x 8 mm ball end mill", true, 250, 204, 21);
    panel_model_set_consumable_info(3, "60\xC2\xB0 V-bit, 0.1 mm tip", true, 37, 99, 235);
    const pm_bit_geom_t g[3] = { { PM_SHAPE_FLAT, 3.175f, 12, 3.175f, 0, 0 }, { PM_SHAPE_BALL, 2, 8, 3.175f, 0, 0 }, { PM_SHAPE_VBIT, 0.1f, 0, 3.175f, 60, 0.1f } };
    for (int i = 0; i < 3; i++) panel_model_set_bit_geom(i + 1, &g[i]);
    mc_heard("Makera_Z1P_000123", "192.168.2.22");
    mv_set("a", "bambu", "Bambu Lab H2D");
    mv_report("machine/a", "{\"gcodeState\":\"RUNNING\",\"printPercent\":42,\"remainingTime\":95,\"currentLayer\":14,\"totalLayers\":37,"
              "\"subtaskName\":\"monitor-v2.1-final-lid with a long name\",\"nozzleTemp\":219.6,\"nozzleTarget\":220,\"bedTemp\":55,\"bedTarget\":55}");
    mv_set("b", "ruida", "Laser V18");
    mv_report("machine/b", "{\"state\":\"idle\",\"message\":\"Idle\"}");
    page(12, "choose");
    page(-1, "none-chosen");
    char r[120];
    mc_machine_t pick = { .kind = MC_LINKED, .id = "a", .name = "Bambu Lab H2D" };
    const mc_machine_t before = demo_choose(&pick, r, sizeof(r));
    shot("linked-running");
    strcpy(pick.id, "b"); demo_choose(&pick, r, sizeof(r));
    shot("linked-idle");
    pick = (mc_machine_t){ .kind = MC_NET, .id = "Makera_Z1P_000123", .name = "Makera_Z1P_000123", .ip = "192.168.2.22" };
    demo_choose(&pick, r, sizeof(r));
    state(PM_IDLE, "Idle");   shot("idle");
    page(10, "controls");
    page(11, "machine-diagnostics");
    static const char *const pg[] = {"set-display", "set-network", "set-machine", "set-printer", "set-diagnostics", "set-firmware", "set-about"};
    for (int i = 0; i < 7; i++) page(i, pg[i]);
    page(13, "set-keyboard");
    page(14, "set-machine-2");
    page(-1, "idle-2");
    state(PM_RUNNING, "Run"); shot("running");
    state(PM_CHANGE, "Tool"); shot("tool-change");
    state(PM_ALARM, "Alarm"); shot("alarm");
    panel_model_t *m = panel_model_lock(); m->job_active = false; m->link = PM_LINK_DOWN; m->sys = PM_SYS_UPDATING; m->sys_pct = 40; panel_model_unlock();
    shot("update");
    m = panel_model_lock(); m->sys = PM_SYS_RESTARTING; strcpy(m->sys_msg, "Restarting as asked"); panel_model_unlock();
    shot("restarting");
    m = panel_model_lock(); m->sys = PM_SYS_NORMAL; panel_model_unlock();
    demo_choose(&before, r, sizeof(r));                  // leave the board's own choice as it was
    char b[120];
    snprintf(b, sizeof(b), "DEMO DONE screen stack left %u, heap internal %u, lowest %u\n",
             (unsigned)uxTaskGetStackHighWaterMark(xTaskGetHandle("taskLVGL")), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    say(b);
}
#endif

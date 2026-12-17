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
#include "mbedtls/base64.h"
#include "panel_model.h"

void ui_cyd_demo_open(const char *id, int page);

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

void demo_run(void)
{
    usb_serial_jtag_driver_config_t u = { .rx_buffer_size = 256, .tx_buffer_size = 4096 };
    usb_serial_jtag_driver_install(&u);
    vTaskDelay(pdMS_TO_TICKS(4000));
    shot("setup");
    mv_set("a", "bambu", "Bambu Lab H2D");
    mv_report("machine/a", "{\"gcodeState\":\"RUNNING\",\"printPercent\":42,\"remainingTime\":95,\"currentLayer\":14,\"totalLayers\":37,"
              "\"subtaskName\":\"monitor-v2.1-final-lid with a long name\",\"nozzleTemp\":219.6,\"nozzleTarget\":220,\"bedTemp\":55,\"bedTarget\":55}");
    shot("only-one");
    mv_set("b", "ruida", "Laser V18");
    mv_report("machine/b", "{\"state\":\"idle\",\"message\":\"Idle\"}");
    mv_set("c", "zebra", "Zebra ZD620 (192.168.55.85)");
    mv_report("machine/c", "{\"state\":\"error\",\"message\":\"Out of labels\"}");
    mv_set("d", "prusalink", "Prusa MK3.5");
    mv_report("machine/d", "{\"state\":\"offline\",\"message\":\"The panel cannot reach the printer\"}");
    mv_set("e", "sdcp", "Elegoo Saturn 4");
    mv_report("machine/e", "{\"sdcp\":{\"CurrentStatus\":[1],\"PrintInfo\":{\"Status\":6,\"CurrentLayer\":50,\"TotalLayer\":200}}}");
    shot("list");
    static const char *const id[] = {"a", "b", "c", "d", "e"};
    for (int i = 0; i < 5; i++) {
        lvgl_port_lock(0); ui_cyd_demo_open(id[i], 0); lvgl_port_unlock();
        char n[8]; snprintf(n, sizeof(n), "one-%s", id[i]);
        shot(n);
    }
    static const char *const pg[] = {"home", "bluetooth", "settings", "diagnostics"};
    for (int i = 0; i < 4; i++) {
        lvgl_port_lock(0); ui_cyd_demo_open("", i + 1); lvgl_port_unlock();
        shot(pg[i]);
    }
    panel_model_t *m = panel_model_lock();
    m->sys = PM_SYS_UPDATING; m->sys_pct = 40;
    panel_model_unlock();
    shot("update");
    m = panel_model_lock(); m->sys = PM_SYS_NORMAL; panel_model_unlock();
    lvgl_port_lock(0); ui_cyd_demo_open("", 0); lvgl_port_unlock();
    char b[120];
    snprintf(b, sizeof(b), "DEMO DONE screen stack left %u, heap internal %u, lowest %u\n",
             (unsigned)uxTaskGetStackHighWaterMark(xTaskGetHandle("taskLVGL")), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
           (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    say(b);
}
#endif

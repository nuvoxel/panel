// NuVoxel Panel — "perf" on the serial console: how fast the screen draws, whether what is on
// the glass is what LVGL drew, and which tasks take the processor. To compare one build with
// the next. The task list needs a build with sdkconfig.defaults.perf.
#include "perf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bsp.h"
#include "ui.h"
#include "psram_task.h"
#include "esp_lvgl_port.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

static float draw(int times, int w, int h)              // ms each; w 0: the whole screen; w -1: any size
{
    bool any = w < 0;
    lv_obj_t *s = lv_screen_active();
    int sw = lv_display_get_horizontal_resolution(NULL), sh = lv_display_get_vertical_resolution(NULL);
    lv_refr_now(NULL);
    int64_t t = esp_timer_get_time();
    for (int i = 0; i < times; i++) {
        lv_area_t a = {0, 0, sw - 1, sh - 1};
        if (any) { w = 1 + (int)(esp_random() % (uint32_t)(sw - 1)); h = 1 + (int)(esp_random() % (uint32_t)(i & 1 ? 40 : sh - 1)); }
        if (w) {
            a.x1 = (int)(esp_random() % (uint32_t)(sw - w)); a.y1 = (int)(esp_random() % (uint32_t)(sh - h));
            a.x2 = a.x1 + w - 1; a.y2 = a.y1 + h - 1;
        }
        lv_obj_invalidate_area(s, &a);
        lv_refr_now(NULL);
        if (any && i % 20 == 19) vTaskDelay(2);         // it takes a while: let the watchdog see an idle moment
    }
    return (float)(esp_timer_get_time() - t) / 1000.0f / (float)times;
}

// The panel's own memory against a second drawing of the same screen.
static void compare(void)
{
    const uint8_t *fb = bsp_framebuffer();
    int r = lv_display_get_rotation(NULL);
    bool over = false;                                   // something in front of the screen, which the second drawing lacks
    for (uint32_t i = 0; i < lv_obj_get_child_count(lv_layer_top()); i++) {
        lv_obj_t *o = lv_obj_get_child(lv_layer_top(), (int32_t)i);
        if (!lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) { over = true; printf("glass: in front: %ldx%ld, opacity %d\n", (long)lv_obj_get_width(o), (long)lv_obj_get_height(o), lv_obj_get_style_opa(o, 0)); }
    }
    if (!fb || over || (r != LV_DISPLAY_ROTATION_90 && r != LV_DISPLAY_ROTATION_270)) { printf("glass: not compared\n"); return; }
    lv_draw_buf_t *img = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB888);
    if (!img) { printf("glass: no memory\n"); return; }
    int w = img->header.w, h = img->header.h, bad = 0, worst = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *a = img->data + y * img->header.stride + x * 3;
            const uint8_t *b = r == LV_DISPLAY_ROTATION_90 ? fb + ((w - 1 - x) * h + y) * 3 : fb + (x * h + h - 1 - y) * 3;
            int d = 0;
            for (int c = 0; c < 3; c++) if (abs(a[c] - b[c]) > d) d = abs(a[c] - b[c]);
            if (d) bad++;
            if (d > worst) worst = d;
        }
    lv_draw_buf_destroy(img);
    printf("glass: %d of %d pixels differ, by up to %d\n", bad, w * h, worst);
}

#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
#define MAX_TASKS 72
static void tasks(int seconds)
{
    TaskStatus_t *a = calloc(MAX_TASKS, sizeof(*a)), *b = calloc(MAX_TASKS, sizeof(*b));
    configRUN_TIME_COUNTER_TYPE t0 = 0, t1 = 0;
    int na = a && b ? (int)uxTaskGetSystemState(a, MAX_TASKS, &t0) : 0;
    vTaskDelay(pdMS_TO_TICKS(seconds * 1000));
    int nb = na ? (int)uxTaskGetSystemState(b, MAX_TASKS, &t1) : 0;
    for (int i = 0; i < nb; i++)
        for (int k = 0; k < na; k++)
            if (a[k].xHandle == b[i].xHandle) {
                float p = 100.0f * (float)(b[i].ulRunTimeCounter - a[k].ulRunTimeCounter) / (float)(t1 - t0);
                if (p >= 0.1f) printf("cpu: %-16s %5.1f%% of a core\n", b[i].pcTaskName, p);
            }
    free(a); free(b);
}
#else
static void tasks(int seconds) { (void)seconds; }
#endif

static void run(void *arg)                              // drawing needs more stack than the console has
{
    (void)arg;
    if (bsp_has_display() && lvgl_port_lock(2000)) {
        float full = draw(20, 0, 0), small = draw(300, 121, 61), tiny = draw(300, 13, 9), any = draw(2000, -1, 0);
        vTaskDelay(pdMS_TO_TICKS(60));
        printf("draw: whole screen %.1f ms, 121x61 %.2f ms, 13x9 %.2f ms, 2000 of any size %.1f ms\n", full, small, tiny, any);
        printf("engine: %s\n", bsp_drawing_ok() ? "ok" : "STOPPED");
        compare();
        lvgl_port_unlock();
    }
    tasks(6);
    printf("perf: done\n");
    vTaskDelete(NULL);
}
int perf_cmd(int argc, char **argv)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    if (argc == 3 && !strcmp(argv[1], "ui") && lvgl_port_lock(1000)) { ui_bench(argv[2]); lvgl_port_unlock(); return 0; }
#else
    (void)argc; (void)argv;
#endif
    return psram_task(run, "perf", 16384, NULL, 4, NULL) == pdPASS ? 0 : 1;
}

// The tape along the front of the shelf: each full slot shows its spool's color, dim, and
// a slot somebody is looking for blinks white. 60 LEDs a meter, or 30, and 158 mm a bay, so a
// bay is not a whole number of LEDs: each is found from its millimeters.
#include "shelf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "prefs.h"
#include "machine_choice.h"
#include "shelf_halo.h"
#include "psram_task.h"

#define PIN_LEDS  22                  // through the breakout's 74AHCT
#define BAY_UM    158000
#define LED_UM    16667               // at 60 a meter, the most
#define GREEN_PCT 88                  // even parts of the three look blue on these
#define BLUE_PCT  70
#define LEDS_MAX  (BAYS_MAX * BAY_UM / LED_UM + 1)
#define SHOW_PCT  12                  // colors: a 5 V 4 A supply feeds 7 bays
#define FIND_PCT  60                  // one slot at a time
#define TEST_PCT  25                  // all of it, for SHELF_TEST

static led_strip_handle_t s_strip;

// The halo is the machine's. A Panel that has none shows the shelf on it.
static void halo(const shelf_view_t *v)
{
    static sh_state_t s;
    static lk_view_t *l;
    static panel_model_t *m;
    if (!l) l = heap_caps_calloc(1, sizeof(*l), MALLOC_CAP_SPIRAM);
    if (!m) m = heap_caps_calloc(1, sizeof(*m), MALLOC_CAP_SPIRAM);
    if (!l || !m) return;
    panel_model_snapshot(m);
    shelf_link_view(l);
    bool ask = l->state == LK_CHOICES || l->state == LK_ON_OTHER || l->state == LK_SURE || l->state == LK_SIDE;
    sh_out_t o = shelf_halo(&s, v, ask, (uint32_t)(esp_timer_get_time() / 1000));
    bool on = v->present && !mc_has_machine(m);
    halo_shelf(on, o.p, o.a);
    if (on && o.sweep) halo_sweep(o.c, SH_SWEEP_MS);
}

static void task(void *arg)
{
    (void)arg;
    shelf_view_t *v = heap_caps_calloc(1, sizeof(*v), MALLOC_CAP_SPIRAM);
    uint32_t seen = 0;
    bool finding = false, power = false;
    for (int tick = 0; v; tick++, vTaskDelay(pdMS_TO_TICKS(100))) {
        bool same = shelf_version() == seen;
        if (!same || tick % 10 == 0) { shelf_view(v); halo(v); }
        if (same && !finding && tick % 50) continue;    // refreshed now and then: the tape can be plugged in later
        seen = v->version;
        finding = false;
        if (!v->power && !power) continue;
        power = v->power;
        prefs_t p;
        prefs_get(&p);
        for (int i = 0; i < LEDS_MAX; i++) {
            int um = 1000000 / v->tape, slot = (int)(((int64_t)i * um + um / 2) / (BAY_UM / 2));
            uint32_t r = 0, g = 0, b = 0;
            if (slot < v->bays * 2 && power) {
                const shelf_slot_t *s = &v->slot[slot];
                if (v->tape_lit) {
                    finding = true;
                    r = g = b = 255 * TEST_PCT / 100;
                } else if (s->located) {
                    finding = true;
                    r = g = b = tick % 6 < 4 ? 255 * FIND_PCT / 100 : 0;
                } else if (s->state == SL_FULL && s->has_color) {
                    halo_rgb_t c = tape_color((halo_rgb_t){s->r, s->g, s->b});
                    r = c.r * SHOW_PCT * p.halo / 10000; g = c.g * SHOW_PCT * p.halo / 10000; b = c.b * SHOW_PCT * p.halo / 10000;
                }
            }
            led_strip_set_pixel(s_strip, i, r, g * GREEN_PCT / 100, b * BLUE_PCT / 100);
        }
        led_strip_refresh(s_strip);
    }
    vTaskDelete(NULL);
}

void leds_start(void)
{
    led_strip_config_t c = {.strip_gpio_num = PIN_LEDS, .max_leds = LEDS_MAX, .led_pixel_format = LED_PIXEL_FORMAT_GRB, .led_model = LED_MODEL_WS2812};
    led_strip_rmt_config_t r = {.clk_src = RMT_CLK_SRC_DEFAULT, .resolution_hz = 10 * 1000 * 1000, .mem_block_symbols = 1024, .flags.with_dma = true};
    if (led_strip_new_rmt_device(&c, &r, &s_strip) != ESP_OK) { ESP_LOGE("leds", "the LED tape's output did not start"); return; }
    led_strip_clear(s_strip);
    psram_task(task, "leds", 4096, NULL, 2, NULL);
}

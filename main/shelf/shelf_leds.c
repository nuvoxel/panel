// The tape along the front of the shelf: dark, but for what front_light.h has it say: a slot somebody is
// looking for, or where a spool goes that is being put away. 60 LEDs a meter, or 30, and 158 mm a bay, so a
// bay is not a whole number of LEDs: each is found from its millimeters.
#include "shelf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "machine_choice.h"
#include "shelf_halo.h"
#include "psram_task.h"

#define PIN_LEDS  22                  // through the breakout's 74AHCT
#define BAY_UM    158000
#define LED_UM    16667               // at 60 a meter, the most
#define GREEN_PCT 88                  // even parts of the three look blue on these
#define BLUE_PCT  70
#define LEDS_MAX  (BAYS_MAX * BAY_UM / LED_UM + 1)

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
    bool blinking = false, power = false;
    for (int tick = 0; v; tick++, vTaskDelay(pdMS_TO_TICKS(100))) {
        bool same = shelf_version() == seen;
        if (!same || tick % 10 == 0) { shelf_view(v); halo(v); }
        if (same && !blinking && tick % 50) continue;    // refreshed now and then: the tape can be plugged in later
        seen = v->version;
        blinking = false;
        if (!v->power && !power) continue;
        power = v->power;
        int lit = 0;
        for (int i = 0; i < v->bays * 2; i++) { lit += v->slot[i].front != FL_OFF; blinking |= v->slot[i].front == FL_FIND; }
        for (int i = 0; i < LEDS_MAX; i++) {
            int um = 1000000 / v->tape, slot = (int)(((int64_t)i * um + um / 2) / (BAY_UM / 2));
            uint8_t c[3] = {0};
            if (slot < v->bays * 2 && power) front_rgb((front_t)v->slot[slot].front, lit, tick, c);
            led_strip_set_pixel(s_strip, i, c[0], (uint32_t)c[1] * GREEN_PCT / 100, (uint32_t)c[2] * BLUE_PCT / 100);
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

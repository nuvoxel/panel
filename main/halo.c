// FillaPanel — halo ring renderer. See halo.h for provenance.
#include "halo.h"
#include "psram_task.h"
#include "board.h"

#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "led_strip.h"

static const char *TAG = "halo";

static led_strip_handle_t s_strip;
static portMUX_TYPE       s_mux = portMUX_INITIALIZER_UNLOCKED;
static halo_pattern_t     s_pat = HALO_CHASE;
static halo_rgb_t         s_a = {0, 0, 255}, s_b = {0, 0, 0};
static bool               s_shelf;            // halo_shelf's is shown, not s_pat
static halo_pattern_t     s_sh_pat;
static halo_rgb_t         s_sh_a;
static uint8_t            s_bright = 60;
static halo_rgb_t         s_sw_c;
static TickType_t         s_sw_start, s_sw_len;   // s_sw_len == 0: no sweep

#define EFFECTIVE(br) (((br) * HALO_BRIGHT_SCALE) / 100)

static void px(int i, int r, int g, int b, int level /*0..255*/)
{
    int br = EFFECTIVE(s_bright);
    led_strip_set_pixel(s_strip, i, (r * level / 255) * br / 100,
                                    (g * level / 255) * br / 100,
                                    (b * level / 255) * br / 100);
}

static void render(halo_pattern_t p, halo_rgb_t a, halo_rgb_t b, uint32_t tick)
{
    switch (p) {
    case HALO_OFF:
        for (int i = 0; i < HALO_COUNT; i++) px(i, 0, 0, 0, 0);
        break;
    case HALO_SOLID:
        for (int i = 0; i < HALO_COUNT; i++) px(i, a.r, a.g, a.b, 255);
        break;
    case HALO_BREATHE: {
        float ph = (float)(tick % 100) / 100.0f * 2.0f * (float)M_PI;   // ~2.5 s period at 25 ms
        int lvl = (int)(255.0f * (0.15f + 0.85f * 0.5f * (1.0f - cosf(ph))));
        for (int i = 0; i < HALO_COUNT; i++) px(i, a.r, a.g, a.b, lvl);
        break;
    }
    case HALO_CHASE: {
        // Comet from mmkeypad's show_chase(): bright head, 6 px fading tail.
        const int tail = 6;
        int head = (int)((tick / 2) % HALO_COUNT);
        for (int i = 0; i < HALO_COUNT; i++) {
            int d = (head - i + HALO_COUNT) % HALO_COUNT;
            int w = d < tail ? 255 * (tail - d) / tail : 0;
            px(i, a.r, a.g, a.b, w);
        }
        break;
    }
    case HALO_BLINK: {
        bool on = (tick / 10) % 2 == 0;   // 250 ms on / 250 ms off
        for (int i = 0; i < HALO_COUNT; i++) px(i, a.r, a.g, a.b, on ? 255 : 0);
        break;
    }
    case HALO_SPLIT:
        // TODO(hw): confirm pixel 0's physical position on the ring so "top half"
        // really is the top once the box is mounted on the Z1.
        for (int i = 0; i < HALO_COUNT; i++) {
            halo_rgb_t c = i < HALO_COUNT / 2 ? a : b;
            px(i, c.r, c.g, c.b, 255);
        }
        break;
    }
    led_strip_refresh(s_strip);
}

// The boot sweep: wipe round once in `c` with a white head (first 3/4), then fade.
static void render_sweep(halo_rgb_t c, TickType_t t, TickType_t len)
{
    TickType_t wipe = len * 3 / 4;
    int lit = t < wipe ? (int)((uint64_t)t * (HALO_COUNT + 1) / wipe) : HALO_COUNT;
    int lvl = t < wipe ? 255 : (int)(255 - (uint64_t)(t - wipe) * 255 / (len - wipe));
    for (int i = 0; i < HALO_COUNT; i++) {
        if (i >= lit) px(i, 0, 0, 0, 0);
        else if (i == lit - 1 && t < wipe) px(i, 255, 255, 255, 255);
        else px(i, c.r, c.g, c.b, lvl);
    }
    led_strip_refresh(s_strip);
}

static void halo_task(void *arg)
{
    (void)arg;
    uint32_t tick = 0;
    for (;;) {
        halo_pattern_t p; halo_rgb_t a, b, sc;
        TickType_t s0, sl, now = xTaskGetTickCount();
        taskENTER_CRITICAL(&s_mux);
        p = s_shelf ? s_sh_pat : s_pat; a = s_shelf ? s_sh_a : s_a; b = s_b;
        sc = s_sw_c; s0 = s_sw_start; sl = s_sw_len;
        if (sl && now - s0 >= sl) s_sw_len = sl = 0;
        taskEXIT_CRITICAL(&s_mux);
        if (sl) render_sweep(sc, now - s0, sl);
        else render(p, a, b, tick);
        tick++;
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

void halo_init(void)
{
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = PIN_RGB_LED,
        .max_leds = HALO_COUNT,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_WS2812,          // SK6812SIDE is WS2812-timed
        .flags = { .invert_out = false },
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .flags = { .with_dma = false },
    };
    if (led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip) != ESP_OK) {
        ESP_LOGE(TAG, "led_strip init failed (GPIO%d)", PIN_RGB_LED);
        s_strip = NULL;
        return;
    }
    led_strip_clear(s_strip);
    psram_task(halo_task, "halo", 3072, NULL, 3, NULL);
    ESP_LOGI(TAG, "halo: %d px on GPIO%d", HALO_COUNT, PIN_RGB_LED);
}

void halo_show(halo_pattern_t p, halo_rgb_t a, halo_rgb_t b)
{
    taskENTER_CRITICAL(&s_mux);
    s_pat = p; s_a = a; s_b = b;
    taskEXIT_CRITICAL(&s_mux);
}

void halo_shelf(bool on, halo_pattern_t p, halo_rgb_t a)
{
    taskENTER_CRITICAL(&s_mux);
    s_shelf = on; s_sh_pat = p; s_sh_a = a;
    taskEXIT_CRITICAL(&s_mux);
}

void halo_sweep(halo_rgb_t c, uint32_t ms)
{
    TickType_t len = pdMS_TO_TICKS(ms);
    if (len < 4) return;
    taskENTER_CRITICAL(&s_mux);
    s_sw_c = c; s_sw_start = xTaskGetTickCount(); s_sw_len = len;
    taskEXIT_CRITICAL(&s_mux);
}

void halo_get(halo_pattern_t *p, halo_rgb_t *a, halo_rgb_t *b, uint8_t *brightness)
{
    taskENTER_CRITICAL(&s_mux);
    if (p) *p = s_shelf ? s_sh_pat : s_pat;
    if (a) *a = s_shelf ? s_sh_a : s_a;
    if (b) *b = s_b;
    if (brightness) *brightness = s_bright;
    taskEXIT_CRITICAL(&s_mux);
}

const char *halo_pattern_name(halo_pattern_t p)
{
    switch (p) {
    case HALO_SOLID: return "solid";
    case HALO_BREATHE: return "breathe";
    case HALO_CHASE: return "chase";
    case HALO_BLINK: return "blink";
    case HALO_SPLIT: return "split";
    default: return "off";
    }
}

void halo_set_brightness(uint8_t pct) { s_bright = pct > 100 ? 100 : pct; }

// See eink_keys.h.
#include "eink_keys.h"
#include "sdkconfig.h"
#if CONFIG_NUVOXEL_RELAY_EINK213
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "keys";

enum { K_UP, K_DOWN, K_PRESS, K_TOP, K_BOTTOM, K_N };
static const gpio_num_t PIN[K_N] = { GPIO_NUM_6, GPIO_NUM_4, GPIO_NUM_5, GPIO_NUM_2, GPIO_NUM_1 };

#define TICK_MS      10
#define DEBOUNCE_MS  30      // the same level this long counts
#define HOLD_MS      800     // a press this long is a hold
#define REPEAT_MS    600     // the dial held up or down steps again after this,
#define EVERY_MS     250     // then this often

static void (*s_on_key)(ui_ev_t);

static void keys_task(void *arg)
{
    (void)arg;
    bool raw[K_N] = {0}, down[K_N] = {0}, held[K_N] = {0};
    int stable[K_N] = {0}, since[K_N] = {0}, next[K_N] = {0};
    for (;; vTaskDelay(pdMS_TO_TICKS(TICK_MS))) {
        for (int k = 0; k < K_N; k++) {
            bool r = gpio_get_level(PIN[k]) == 0;
            if (r != raw[k]) { raw[k] = r; stable[k] = 0; continue; }
            if (stable[k] < DEBOUNCE_MS) { stable[k] += TICK_MS; if (stable[k] < DEBOUNCE_MS) continue; }
            if (r && !down[k]) {                      // pressed
                down[k] = true; held[k] = false; since[k] = 0; next[k] = REPEAT_MS;
                if (k == K_UP) s_on_key(UI_EV_UP);
                else if (k == K_DOWN) s_on_key(UI_EV_DOWN);
            } else if (r) {                           // still pressed
                since[k] += TICK_MS;
                if ((k == K_UP || k == K_DOWN) && since[k] >= next[k]) {
                    next[k] += EVERY_MS;
                    s_on_key(k == K_UP ? UI_EV_UP : UI_EV_DOWN);
                } else if (!held[k] && since[k] >= HOLD_MS && k >= K_PRESS) {
                    held[k] = true;
                    s_on_key(k == K_PRESS ? UI_EV_HOLD : k == K_TOP ? UI_EV_TOP_HOLD : UI_EV_BOTTOM_HOLD);
                }
            } else if (down[k]) {                     // let go: a press, unless it was held
                down[k] = false;
                if (!held[k] && k >= K_PRESS) s_on_key(k == K_PRESS ? UI_EV_PRESS : k == K_TOP ? UI_EV_TOP : UI_EV_BOTTOM);
            }
        }
    }
}

bool eink_keys_start(void (*on_key)(ui_ev_t ev))
{
    s_on_key = on_key;
    uint64_t mask = 0;
    for (int k = 0; k < K_N; k++) mask |= 1ULL << PIN[k];
    // The board pulls them up; the chip's own pull-up as well does no harm.
    const gpio_config_t io = { .pin_bit_mask = mask, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    if (gpio_config(&io) != ESP_OK) { ESP_LOGW(TAG, "the keys' pins are not free"); return false; }
    return xTaskCreate(keys_task, "eink_keys", 2560, NULL, 5, NULL) == pdPASS;
}
#endif

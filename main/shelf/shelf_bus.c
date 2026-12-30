// The wires to the bay boards, on the J7 breakout r1.0. See shelf.h. Until a breakout is
// found its pins are left alone: something else could be on J7.
#include "shelf.h"
#include "swd.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <string.h>

#define PIN_DATA_A   GPIO_NUM_5
#define PIN_DATA_B   GPIO_NUM_2
#define PIN_CLOCK    GPIO_NUM_21         // both chains
#define PIN_CAN_TX   GPIO_NUM_3
#define PIN_CAN_RX   GPIO_NUM_4
#define PIN_SHELF_ON GPIO_NUM_32         // high: the breakout has 5 V

static const char *TAG = "bus";
static const gpio_num_t DATA[2] = {PIN_DATA_A, PIN_DATA_B};
static twai_node_handle_t s_can;
static QueueHandle_t s_rx;
static bool s_on;

// The driver keeps the pointer it is given until the frame is out, so frames live in a
// ring longer than its queue.
#define TXQ 16
static twai_frame_t s_tx[TXQ + 4];
static uint8_t s_txd[TXQ + 4][8];
static int s_txi;

static bool IRAM_ATTR on_rx(twai_node_handle_t h, const twai_rx_done_event_data_t *e, void *ctx)
{
    (void)e; (void)ctx;
    BaseType_t woke = pdFALSE;
    bus_frame_t f;
    twai_frame_t r = {.buffer = f.d, .buffer_len = 8};
    if (twai_node_receive_from_isr(h, &r) == ESP_OK && !r.header.rtr) {
        f.id = r.header.id;
        f.ext = r.header.ide;
        f.len = r.header.dlc > 8 ? 8 : r.header.dlc;
        xQueueSendFromISR(s_rx, &f, &woke);
    }
    return woke;
}

static void lines_low(void)              // no 5 V: the boards must not be fed through these
{
    for (int c = 0; c < 2; c++) { gpio_set_level(DATA[c], 0); gpio_set_direction(DATA[c], GPIO_MODE_OUTPUT); }
    gpio_set_level(PIN_CLOCK, 0);
    gpio_set_direction(PIN_CLOCK, GPIO_MODE_OUTPUT);
}

void bus_init(void)
{
    gpio_config_t in = {.pin_bit_mask = 1ULL << PIN_SHELF_ON, .mode = GPIO_MODE_INPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE};
    gpio_config(&in);
}

void bus_start(void)
{
    s_rx = xQueueCreate(256, sizeof(bus_frame_t));
    gpio_config_t io = {.pin_bit_mask = 1ULL << PIN_DATA_A | 1ULL << PIN_DATA_B | 1ULL << PIN_CLOCK, .mode = GPIO_MODE_INPUT};
    gpio_config(&io);
    lines_low();
    twai_onchip_node_config_t c = {
        .io_cfg = {.tx = PIN_CAN_TX, .rx = PIN_CAN_RX, .quanta_clk_out = -1, .bus_off_indicator = -1},
        .bit_timing = {.bitrate = SP_BITRATE, .sp_permill = 830},
        .fail_retry_cnt = -1,
        .tx_queue_depth = TXQ,
    };
    ESP_ERROR_CHECK(twai_new_node_onchip(&c, &s_can));
    twai_event_callbacks_t cb = {.on_rx_done = on_rx};
    ESP_ERROR_CHECK(twai_node_register_event_callbacks(s_can, &cb, NULL));
}

bool bus_power(void) { return gpio_get_level(PIN_SHELF_ON); }

void bus_enable(bool on)
{
    if (on == s_on) return;
    s_on = on;
    if (on) {
        for (int c = 0; c < 2; c++) gpio_set_direction(DATA[c], GPIO_MODE_INPUT);
        xQueueReset(s_rx);
        twai_node_enable(s_can);
    } else {
        twai_node_disable(s_can);
        lines_low();
    }
}

bool bus_send(uint32_t id, const uint8_t *d, int len)
{
    if (!s_on) return false;
    twai_node_status_t st;
    if (twai_node_get_info(s_can, &st, NULL) == ESP_OK && st.state == TWAI_ERROR_BUS_OFF) {
        twai_node_recover(s_can);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    int i = s_txi;
    memcpy(s_txd[i], d, (size_t)len);
    s_tx[i] = (twai_frame_t){.header = {.id = id, .dlc = (uint16_t)len}, .buffer = s_txd[i], .buffer_len = (size_t)len};
    if (twai_node_transmit(s_can, &s_tx[i], 50) != ESP_OK) return false;      // full: nobody answers
    s_txi = (i + 1) % (TXQ + 4);
    return true;
}

bool bus_recv(bus_frame_t *f, int ms) { return xQueueReceive(s_rx, f, pdMS_TO_TICKS(ms)) == pdTRUE; }

void bus_select(int chain, bool on)
{
    if (on) { gpio_set_level(DATA[chain], 0); gpio_set_direction(DATA[chain], GPIO_MODE_OUTPUT); }
    else gpio_set_direction(DATA[chain], GPIO_MODE_INPUT);
}

bool bus_present(int chain)
{
    // A board pulls its line up with 10k, which wins over the pull-down in here.
    gpio_set_direction(DATA[chain], GPIO_MODE_INPUT);
    gpio_set_pull_mode(DATA[chain], GPIO_PULLDOWN_ONLY);
    vTaskDelay(pdMS_TO_TICKS(2));
    bool high = gpio_get_level(DATA[chain]);
    gpio_set_pull_mode(DATA[chain], GPIO_FLOATING);
    return high;
}

// ── programming ──────────────────────────────────────────────────────────────
static gpio_num_t s_dio;
static void p_drive(bool on) { gpio_set_direction(s_dio, on ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT); }
static void p_dio(bool l) { gpio_set_level(s_dio, l); }
static bool p_read(void) { return gpio_get_level(s_dio); }
static void p_clk(bool l) { gpio_set_level(PIN_CLOCK, l); }
static void p_us(uint32_t us) { if (us >= 2000) vTaskDelay(pdMS_TO_TICKS(us / 1000) + 1); else esp_rom_delay_us(us); }
static void p_idle(void) { vTaskDelay(1); }

const char *bus_program(int chain, const uint8_t *image, uint32_t len, bool force, bool *not_blank)
{
    static const swd_pins_t pins = {p_drive, p_dio, p_read, p_clk, p_us, p_idle};
    s_dio = DATA[chain];
    bool blank = false;
    swd_err_t e = swd_connect(&pins, &blank);
    *not_blank = e == SWD_OK && !blank;
    if (e == SWD_OK && (blank || force)) e = swd_program(&pins, image, len);
    if (e != SWD_NO_ANSWER) swd_release(&pins);
    gpio_set_level(PIN_CLOCK, 0);
    gpio_set_direction(s_dio, GPIO_MODE_INPUT);
    if (e != SWD_OK) { ESP_LOGW(TAG, "chain %c: %s", 'A' + chain, swd_err_text(e)); return swd_err_text(e); }
    return !blank && !force ? "it has other firmware on it" : NULL;
}
